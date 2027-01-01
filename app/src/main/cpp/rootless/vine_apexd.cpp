// vine_apexd [--snapshotde]: stands in for a guest's apexd.
//
// The real one mounts modules through loop devices and device-mapper.
// The engine has already unpacked them (rootless_apex.h) and
// vine_apex_mount shows them as /apex, so
// what is left is what the rest of the system expects of it: the
// apexd.status steps init waits for, and the "apexservice" binder service
// PackageManager reads the module list from. Module updates are refused.
//
// The interface is that of Android 16 and 17, which are the same.
// libbinder_ndk is loaded at run time: the app's minimum API has none.
#include <android/binder_ibinder.h>
#include <android/binder_parcel.h>
#include <android/binder_status.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <string>
#include <sys/system_properties.h>
#include <vector>

namespace {

const char* const kList = "/apex/apex-info-list.xml";

#define BINDER_FUNCTIONS(X)                                                                                       \
    X(AIBinder_Class_define) X(AIBinder_new) X(AParcel_getDataPosition) X(AParcel_setDataPosition)                 \
    X(AParcel_writeInt32) X(AParcel_writeInt64) X(AParcel_writeBool) X(AParcel_writeByte) X(AParcel_writeString)    \
    X(AParcel_writeStatusHeader) X(AStatus_newOk) X(AStatus_fromServiceSpecificErrorWithMessage) X(AStatus_delete)

#define DECLARE(name) decltype(&::name) p_##name;
BINDER_FUNCTIONS(DECLARE)
#undef DECLARE
// The platform's part of libbinder_ndk, not in the NDK
binder_exception_t (*p_addService)(AIBinder*, const char*);
bool (*p_setMaxThreads)(uint32_t);
void (*p_startThreadPool)();
void (*p_joinThreadPool)();

bool load_binder() {
    void* lib = dlopen("libbinder_ndk.so", RTLD_NOW);
    if (!lib) return false;
    bool ok = true;
    const auto get = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(dlsym(lib, name));
        if (!fn) {
            fprintf(stderr, "vine_apexd: libbinder_ndk has no %s\n", name);
            ok = false;
        }
    };
#define LOAD(name) get(p_##name, #name);
    BINDER_FUNCTIONS(LOAD)
#undef LOAD
    get(p_addService, "AServiceManager_addService");
    get(p_setMaxThreads, "ABinderProcess_setThreadPoolMaxThreadCount");
    get(p_startThreadPool, "ABinderProcess_startThreadPool");
    get(p_joinThreadPool, "ABinderProcess_joinThreadPool");
    return ok;
}

struct Module {
    std::string name, path, version_name;
    int64_t version = 0;
    int8_t partition = 0;
};
std::vector<Module> g_modules;

// One attribute of an <apex-info> line as write_info_list writes it
std::string attribute(const std::string& line, const char* name) {
    const std::string head = std::string(" ") + name + "=\"";
    const size_t at = line.find(head);
    if (at == std::string::npos) return "";
    const size_t from = at + head.size(), to = line.find('"', from);
    return to == std::string::npos ? "" : line.substr(from, to - from);
}

bool load_modules() {
    FILE* f = fopen(kList, "re");
    if (!f) return false;
    char* buf = nullptr;
    size_t cap = 0;
    while (getline(&buf, &cap, f) > 0) {
        const std::string line = buf;
        Module m;
        m.name = attribute(line, "moduleName");
        if (m.name.empty()) continue;
        m.path = attribute(line, "modulePath");
        m.version = strtoll(attribute(line, "versionCode").c_str(), nullptr, 10);
        m.version_name = attribute(line, "versionName");
        const std::string partition = attribute(line, "partition");
        const char* const kPartitions[] = {"SYSTEM", "SYSTEM_EXT", "PRODUCT", "VENDOR", "ODM"};
        for (int8_t i = 0; i < 5; ++i)
            if (partition == kPartitions[i]) m.partition = i;
        g_modules.push_back(m);
    }
    free(buf);
    fclose(f);
    return true;
}

// ---- android.apex.IApexService ---------------------------------------------

enum : transaction_code_t {
    kSubmitStagedSession = 1,
    kMarkStagedSessionReady,
    kMarkStagedSessionSuccessful,
    kGetSessions,
    kGetStagedSessionInfo,
    kGetStagedApexInfos,
    kGetActivePackages,
    kGetAllPackages,
    kAbortStagedSession,
    kRevertActiveSessions,
    kSnapshotCeData,
    kRestoreCeData,
    kDestroyDeSnapshots,
    kDestroyCeSnapshots,
    kDestroyCeSnapshotsNotSpecified,
    kUnstagePackages,
    kStagePackages,
    kResumeRevertIfNeeded,
    kRecollectPreinstalledData,
    kMarkBootCompleted,
    kCalculateSizeForCompressedApex,
    kReserveSpaceForCompressedApex,
    kInstallAndActivatePackage,
    kLast = kInstallAndActivatePackage,
};

void put_string(AParcel* p, const std::string& s) { p_AParcel_writeString(p, s.c_str(), (int32_t)s.size()); }

// A non-null parcelable: its size, itself included, then its fields
template <typename Fields> void put_parcelable(AParcel* p, Fields fields) {
    p_AParcel_writeInt32(p, 1);
    const int32_t start = p_AParcel_getDataPosition(p);
    p_AParcel_writeInt32(p, 0);
    fields();
    const int32_t end = p_AParcel_getDataPosition(p);
    p_AParcel_setDataPosition(p, start);
    p_AParcel_writeInt32(p, end - start);
    p_AParcel_setDataPosition(p, end);
}

void put_module(AParcel* p, const Module& m) {
    put_parcelable(p, [&] {
        put_string(p, m.name);
        put_string(p, m.path);
        put_string(p, m.path); // preinstalledModulePath
        p_AParcel_writeInt64(p, m.version);
        put_string(p, m.version_name);
        p_AParcel_writeBool(p, true);  // isFactory
        p_AParcel_writeBool(p, true);  // isActive
        p_AParcel_writeBool(p, false); // hasClassPathJars
        p_AParcel_writeBool(p, false); // activeApexChanged
        p_AParcel_writeByte(p, m.partition);
    });
}

void put_ok(AParcel* out) {
    AStatus* s = p_AStatus_newOk();
    p_AParcel_writeStatusHeader(out, s);
    p_AStatus_delete(s);
}

binder_status_t on_transact(AIBinder*, transaction_code_t code, const AParcel*, AParcel* out) {
    if (code < kSubmitStagedSession || code > kLast) return STATUS_UNKNOWN_TRANSACTION;
    switch (code) {
    case kGetActivePackages:
    case kGetAllPackages:
        put_ok(out);
        p_AParcel_writeInt32(out, (int32_t)g_modules.size());
        for (const auto& m : g_modules) put_module(out, m);
        break;
    case kGetSessions:
    case kGetStagedApexInfos:
        put_ok(out);
        p_AParcel_writeInt32(out, 0);
        break;
    case kGetStagedSessionInfo:
        put_ok(out);
        put_parcelable(out, [&] {
            p_AParcel_writeInt32(out, -1);
            p_AParcel_writeBool(out, true); // isUnknown
            for (int i = 0; i < 8; ++i) p_AParcel_writeBool(out, false);
            put_string(out, "");
            put_string(out, "");
        });
        break;
    case kCalculateSizeForCompressedApex:
        put_ok(out);
        p_AParcel_writeInt64(out, 0);
        break;
    // Nothing is ever staged or snapshotted, so there is nothing to do
    case kMarkStagedSessionSuccessful:
    case kAbortStagedSession:
    case kDestroyDeSnapshots:
    case kDestroyCeSnapshots:
    case kDestroyCeSnapshotsNotSpecified:
    case kUnstagePackages:
    case kResumeRevertIfNeeded:
    case kMarkBootCompleted:
    case kReserveSpaceForCompressedApex:
        put_ok(out);
        break;
    default: {
        AStatus* s = p_AStatus_fromServiceSpecificErrorWithMessage(1, "module updates are not supported here");
        p_AParcel_writeStatusHeader(out, s);
        p_AStatus_delete(s);
    }
    }
    return STATUS_OK;
}

void set_status(const char* status) {
    if (__system_property_set("apexd.status", status) != 0) fprintf(stderr, "vine_apexd: cannot set apexd.status=%s\n", status);
}

} // namespace

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "";
    if (mode == "--snapshotde") {
        set_status("ready");
        __system_property_set("apex.all.ready", "true");
        return 0;
    }
    set_status("starting");
    if (!load_modules()) {
        perror("vine_apexd: /apex/apex-info-list.xml");
        return 1;
    }
    if (!load_binder()) {
        fprintf(stderr, "vine_apexd: libbinder_ndk: %s\n", dlerror());
        return 1;
    }
    AIBinder_Class* cls = p_AIBinder_Class_define(
        "android.apex.IApexService", [](void* arg) { return arg; }, [](void*) {}, on_transact);
    AIBinder* service = cls ? p_AIBinder_new(cls, nullptr) : nullptr;
    p_setMaxThreads(1);
    p_startThreadPool();
    const binder_exception_t e = service ? p_addService(service, "apexservice") : EX_NULL_POINTER;
    if (e != EX_NONE) {
        fprintf(stderr, "vine_apexd: cannot register apexservice: %d\n", e);
        return 1;
    }
    set_status("activated");
    p_joinThreadPool();
    return 1;
}
