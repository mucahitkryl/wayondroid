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

// ApexManifest's field 1, the module name. apexd mounts under it; the
// file name may differ. Empty if it isn't a plain directory name.
std::string manifest_name(const std::string& pb) {
    if (pb.size() < 2 || pb[0] != 0x0a || (uint8_t)pb[1] > 127 || pb.size() < 2 + (size_t)pb[1]) return "";
    const std::string name = pb.substr(2, (size_t)pb[1]);
    for (char c : name)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-')) return "";
    return name.empty() || name[0] == '.' ? "" : name;
}

bool unpack_apex(const std::string& path, const std::string& apex_dir, const std::string& owners, std::string* error) {
    Fd fd(open(path.c_str(), O_RDONLY | O_CLOEXEC));
    if (fd.fd < 0) return fail(error, "open " + path + ": " + strerror(errno));
    Entry e;
    if (find_entry(fd.fd, "original_apex", &e)) {
        // A compressed APEX: the real one is inside
        const std::string inner = apex_dir + "/.original.tmp";
        const bool ok = entry_to_file(fd.fd, e, inner) ? unpack_apex(inner, apex_dir, owners, error)
                                                       : fail(error, path + ": could not decompress it");
        unlink(inner.c_str());
        return ok;
    }
    std::string manifest;
    if (!find_entry(fd.fd, "apex_manifest.pb", &e) || e.size > (1u << 20) ||
        !read_entry(fd.fd, e, [&](const uint8_t* p, size_t n) { return manifest.append((const char*)p, n), true; }))
        return fail(error, path + ": no readable apex_manifest.pb");
    const std::string name = manifest_name(manifest);
    if (name.empty()) return fail(error, path + ": no module name in its manifest");
    const std::string dest = apex_dir + "/" + name;
    if (is_directory(dest)) return fail(error, path + ": a second APEX named " + name);
    if (!find_entry(fd.fd, "apex_payload.img", &e)) return fail(error, path + ": no apex_payload.img");
    const std::string payload = apex_dir + "/.payload.tmp";
    char err[512] = "could not unpack its image";
    const bool ok = entry_to_file(fd.fd, e, payload) && mkdirs(dest) && chmod(dest.c_str(), 0755) == 0 &&
                    vine_image_extract(payload.c_str(), dest.c_str(), owners.c_str(), err, sizeof err) == 0;
    unlink(payload.c_str());
    return ok || fail(error, path + ": " + err);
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
    const std::string apex_dir = rootfs + "/system/apex";
    for (const char* dir : {"/system/apex", "/system/system_ext/apex", "/system_ext/apex", "/system/product/apex", "/product/apex",
                            "/system/vendor/apex", "/vendor/apex"}) {
        if (!inside_rootfs(rootfs, dir)) continue;
        std::vector<std::string> files;
        if (DIR* d = opendir((rootfs + dir).c_str())) {
            while (dirent* e = readdir(d)) {
                const std::string n = e->d_name;
                if (ends_with(n, ".apex") || ends_with(n, ".capex")) files.push_back(rootfs + dir + "/" + n);
            }
            closedir(d);
        }
        std::sort(files.begin(), files.end());
        for (const auto& f : files) {
            struct stat st{};
            if (lstat(f.c_str(), &st) != 0 || !S_ISREG(st.st_mode)) continue;
            if (!inside_rootfs(rootfs, "/system") || !mkdirs(apex_dir) || !inside_rootfs(rootfs, "/system/apex"))
                return fail(error, "could not create " + apex_dir);
            if (!unpack_apex(f, apex_dir, owners, error)) return false;
            if (unlink(f.c_str()) != 0) return fail(error, "remove " + f + ": " + strerror(errno));
        }
    }
    return true;
}

} // namespace vine::rootless
