#include "rootless_apex.h"
#include "erofs_extract.h"
#include "../utils/vine_utils.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <functional>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>

namespace vine::rootless {

namespace {

bool fail(std::string* error, const std::string& what) {
    if (error) *error = what;
    return false;
}

struct Fd {
    int fd;
    explicit Fd(int f) : fd(f) {}
    ~Fd() {
        if (fd >= 0) close(fd);
    }
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
};

uint32_t le16(const uint8_t* p) { return p[0] | (uint32_t)p[1] << 8; }
uint32_t le32(const uint8_t* p) { return le16(p) | le16(p + 2) << 16; }

bool read_at(int fd, void* out, size_t len, uint64_t off) {
    for (size_t done = 0; done < len;) {
        const ssize_t n = pread(fd, (uint8_t*)out + done, len - done, (off_t)(off + done));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += (size_t)n;
    }
    return true;
}

bool write_all(int fd, const uint8_t* p, size_t len) {
    while (len) {
        const ssize_t n = write(fd, p, len);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        p += n;
        len -= (size_t)n;
    }
    return true;
}

struct Entry {
    uint32_t method = 0, packed = 0, size = 0, header = 0;
};

// Finds `name` in the zip's central directory. APEX files stay far below
// zip64's limits.
bool find_entry(int fd, const std::string& name, Entry* out) {
    struct stat st{};
    if (fstat(fd, &st) != 0 || st.st_size < 22) return false;
    const size_t tail_len = (size_t)std::min<off_t>(st.st_size, 22 + 0xffff);
    std::vector<uint8_t> tail(tail_len);
    if (!read_at(fd, tail.data(), tail_len, (uint64_t)st.st_size - tail_len)) return false;
    size_t at = tail_len - 22;
    while (le32(&tail[at]) != 0x06054b50) {
        if (at-- == 0) return false;
    }
    const uint32_t dir_len = le32(&tail[at + 12]), dir_off = le32(&tail[at + 16]);
    if ((uint64_t)dir_off + dir_len > (uint64_t)st.st_size) return false;
    std::vector<uint8_t> dir(dir_len);
    if (!read_at(fd, dir.data(), dir_len, dir_off)) return false;
    for (size_t p = 0; p + 46 <= dir.size() && le32(&dir[p]) == 0x02014b50;) {
        const size_t name_len = le16(&dir[p + 28]);
        const size_t next = p + 46 + name_len + le16(&dir[p + 30]) + le16(&dir[p + 32]);
        if (next > dir.size()) return false;
        if (name.size() == name_len && memcmp(&dir[p + 46], name.data(), name_len) == 0) {
            *out = {le16(&dir[p + 10]), le32(&dir[p + 20]), le32(&dir[p + 24]), le32(&dir[p + 42])};
            return true;
        }
        p = next;
    }
    return false;
}

using Sink = std::function<bool(const uint8_t*, size_t)>;

// Streams an entry's contents, stored or deflated
bool read_entry(int fd, const Entry& e, const Sink& sink) {
    uint8_t local[30];
    if (!read_at(fd, local, sizeof local, e.header) || le32(local) != 0x04034b50) return false;
    uint64_t off = (uint64_t)e.header + sizeof local + le16(local + 26) + le16(local + 28);
    std::vector<uint8_t> in(1 << 18), out(1 << 18);
    uint64_t left = e.packed, total = 0;
    if (e.method == 0) {
        while (left) {
            const size_t n = (size_t)std::min<uint64_t>(left, in.size());
            if (!read_at(fd, in.data(), n, off) || !sink(in.data(), n)) return false;
            off += n;
            left -= n;
        }
        return e.packed == e.size;
    }
    if (e.method != 8) return false;
    z_stream z{};
    if (inflateInit2(&z, -MAX_WBITS) != Z_OK) return false;
    int r = Z_OK;
    bool ok = true;
    while (ok && r != Z_STREAM_END) {
        if (z.avail_in == 0 && left) {
            const size_t n = (size_t)std::min<uint64_t>(left, in.size());
            ok = read_at(fd, in.data(), n, off);
            off += n;
            left -= n;
            z.next_in = in.data();
            z.avail_in = (uInt)n;
        }
        z.next_out = out.data();
        z.avail_out = (uInt)out.size();
        r = ok ? inflate(&z, Z_NO_FLUSH) : Z_DATA_ERROR;
        const size_t n = out.size() - z.avail_out;
        total += n;
        // Z_BUF_ERROR: the packed data ended early
        ok = ok && (r == Z_OK || r == Z_STREAM_END) && total <= e.size && sink(out.data(), n);
    }
    inflateEnd(&z);
    return ok && total == e.size;
}

bool entry_to_file(int fd, const Entry& e, const std::string& path) {
    Fd out(open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
    return out.fd >= 0 && read_entry(fd, e, [&](const uint8_t* p, size_t n) { return write_all(out.fd, p, n); });
}

struct Module {
    std::string name, version_name;
    uint64_t version = 0;
    std::string path, partition;
};

// A name or version: what may go into a path and an XML attribute as it is
bool plain(const std::string& s) {
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return false;
    return s.empty() || s[0] != '.';
}

bool varint(const std::string& pb, size_t* at, uint64_t* v) {
    *v = 0;
    for (int shift = 0; shift < 64 && *at < pb.size(); shift += 7) {
        const uint8_t b = (uint8_t)pb[(*at)++];
        *v |= (uint64_t)(b & 127) << shift;
        if (b < 128) return true;
    }
    return false;
}

// The fields we need of an ApexManifest protobuf. apexd mounts under the
// name given there; the file's own name may differ.
bool parse_manifest(const std::string& pb, Module* m) {
    for (size_t at = 0; at < pb.size();) {
        uint64_t key, v;
        if (!varint(pb, &at, &key)) return false;
        switch (key & 7) {
        case 0:
            if (!varint(pb, &at, &v)) return false;
            if (key >> 3 == 2) m->version = v;
            break;
        case 1:
        case 5:
            at += (key & 7) == 1 ? 8 : 4;
            break;
        case 2:
            if (!varint(pb, &at, &v) || v > pb.size() - at) return false;
            if (key >> 3 == 1) m->name = pb.substr(at, v);
            if (key >> 3 == 5) m->version_name = pb.substr(at, v);
            at += v;
            break;
        default:
            return false;
        }
    }
    if (!plain(m->version_name)) m->version_name.clear();
    return !m->name.empty() && plain(m->name);
}

// Frees the blocks of a stored entry; its bytes then read as zeros. The
// file stays whole where the file system can't do that.
void punch_entry(const std::string& path, const Entry& e) {
    Fd fd(open(path.c_str(), O_RDWR | O_CLOEXEC));
    uint8_t local[30];
    if (fd.fd < 0 || e.method != 0 || !read_at(fd.fd, local, sizeof local, e.header)) return;
    const uint64_t from = ((uint64_t)e.header + sizeof local + le16(local + 26) + le16(local + 28) + 4095) & ~4095ull;
    const uint64_t to = ((uint64_t)e.header + sizeof local + le16(local + 26) + le16(local + 28) + e.packed) & ~4095ull;
    if (to > from) (void)!fallocate(fd.fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, (off_t)from, (off_t)(to - from));
}

bool unpack_apex(const std::string& path, const std::string& apex_dir, const std::string& owners, Module* m, std::string* error) {
    Fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (fd.fd < 0) return fail(error, "open " + path + ": " + strerror(errno));
    Entry e;
    if (find_entry(fd.fd, "original_apex", &e)) {
        // A compressed APEX: the real one inside takes its place
        const std::string inner = path + ".tmp";
        const bool ok = entry_to_file(fd.fd, e, inner) && chmod(inner.c_str(), 0644) == 0 && rename(inner.c_str(), path.c_str()) == 0;
        if (ok) return unpack_apex(path, apex_dir, owners, m, error);
        unlink(inner.c_str());
        return fail(error, path + ": could not decompress it");
    }
    std::string manifest;
    if (!find_entry(fd.fd, "apex_manifest.pb", &e) || e.size > (1u << 20) ||
        !read_entry(fd.fd, e, [&](const uint8_t* p, size_t n) { return manifest.append((const char*)p, n), true; }))
        return fail(error, path + ": no readable apex_manifest.pb");
    if (!parse_manifest(manifest, m)) return fail(error, path + ": no module name in its manifest");
    const std::string dest = apex_dir + "/" + m->name;
    struct stat st{};
    if (lstat(dest.c_str(), &st) == 0) return fail(error, path + ": a second APEX named " + m->name);
    if (!find_entry(fd.fd, "apex_payload.img", &e)) return fail(error, path + ": no apex_payload.img");
    const std::string payload = apex_dir + "/.payload.tmp";
    char err[512] = "could not unpack its image";
    const bool ok = entry_to_file(fd.fd, e, payload) && mkdirs(dest) && chmod(dest.c_str(), 0755) == 0 &&
                    vine_image_extract(payload.c_str(), dest.c_str(), owners.c_str(), err, sizeof err) == 0;
    unlink(payload.c_str());
    if (!ok) return fail(error, path + ": " + err);
    punch_entry(path, e);
    return true;
}

// One line per module: vine_apexd reads it line by line
std::string info_list(const std::vector<Module>& modules) {
    std::string xml = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<apex-info-list>\n";
    for (const auto& m : modules)
        xml += "    <apex-info moduleName=\"" + m.name + "\" modulePath=\"" + m.path + "\" preinstalledModulePath=\"" + m.path +
               "\" versionCode=\"" + std::to_string(m.version) + "\" versionName=\"" + m.version_name +
               "\" isFactory=\"true\" isActive=\"true\" provideSharedApexLibs=\"false\" lastUpdateMillis=\"0\" partition=\"" + m.partition + "\"/>\n";
    return xml + "</apex-info-list>\n";
}

bool ends_with(const std::string& s, const std::string& end) {
    return s.size() > end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

// Whether rootfs + path is a directory without any symlink on the way.
// The image's own links are absolute (/system/system_ext -> /system_ext)
// and would lead to the host's directories.
bool inside_rootfs(const std::string& rootfs, const std::string& path) {
    for (size_t end = 1; end != std::string::npos;) {
        end = path.find('/', end + 1);
        struct stat st{};
        if (lstat((rootfs + path.substr(0, end)).c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    }
    return true;
}

} // namespace

bool unpack_apexes(const std::string& rootfs, const std::string& owners, std::string* error) {
    const std::string apex_dir = rootfs + kUnpackedApexes;
    // Where each partition's modules are in the rootfs, and for the guest
    const struct { const char *dir, *guest, *partition; } kDirs[] = {
        {"/system/apex", "/system/apex", "SYSTEM"},
        {"/system/system_ext/apex", "/system_ext/apex", "SYSTEM_EXT"},
        {"/system_ext/apex", "/system_ext/apex", "SYSTEM_EXT"},
        {"/system/product/apex", "/product/apex", "PRODUCT"},
        {"/product/apex", "/product/apex", "PRODUCT"},
        {"/system/vendor/apex", "/vendor/apex", "VENDOR"},
        {"/vendor/apex", "/vendor/apex", "VENDOR"},
    };
    std::vector<Module> modules;
    for (const auto& d : kDirs) {
        if (!inside_rootfs(rootfs, d.dir)) continue;
        std::vector<std::string> files;
        if (DIR* dir = opendir((rootfs + d.dir).c_str())) {
            while (dirent* e = readdir(dir)) {
                const std::string n = e->d_name;
                if (plain(n) && (ends_with(n, ".apex") || ends_with(n, ".capex"))) files.push_back(n);
            }
            closedir(dir);
        }
        std::sort(files.begin(), files.end());
        for (const auto& n : files) {
            const std::string f = rootfs + d.dir + "/" + n;
            struct stat st{};
            if (lstat(f.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (!inside_rootfs(rootfs, "/system") || !mkdirs(apex_dir) || !inside_rootfs(rootfs, kUnpackedApexes)) return fail(error, "could not create " + apex_dir);
            Module m;
            if (!unpack_apex(f, apex_dir, owners, &m, error)) return false;
            m.path = std::string(d.guest) + "/" + n;
            m.partition = d.partition;
            modules.push_back(m);
        }
    }
    const std::string list = apex_dir + "/apex-info-list.xml";
    return modules.empty() || (write_file_atomic(list, info_list(modules)) && chmod(list.c_str(), 0644) == 0) ||
           fail(error, "could not write " + list);
}

} // namespace vine::rootless
