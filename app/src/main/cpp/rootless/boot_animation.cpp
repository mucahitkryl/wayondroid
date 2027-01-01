#include "boot_animation.h"

#include <cstdint>
#include <cstdio>
#include <map>
#include <zlib.h>

namespace vine::rootless {
namespace {

constexpr size_t kEndSize = 22, kEntrySize = 46, kLocalSize = 30;

uint32_t get(const std::string& s, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) v = v << 8 | (uint8_t)s[at + i];
    return v;
}

void put(std::string& s, size_t at, int bytes, uint32_t v) {
    for (int i = 0; i < bytes; ++i) s[at + i] = (char)(v >> (8 * i));
}

}

// Dropped frames only leave the central directory; their data stays
std::string thin_boot_animation(const std::string& zip, int fps) {
    if (fps <= 0 || zip.size() < kEndSize) return {};
    const size_t end = zip.rfind("PK\x05\x06");
    if (end == std::string::npos || end + kEndSize > zip.size()) return {};
    const uint32_t count = get(zip, end + 10, 2);
    const size_t dir = get(zip, end + 16, 4);
    if (dir > end) return {};

    std::string out = zip;
    int step = 0;
    // desc.txt first: it says how many frames go
    for (int pass = 0; pass < 2; ++pass) {
        std::string kept;
        uint32_t kept_count = 0;
        std::map<std::string, int> seen;
        size_t at = dir;
        for (uint32_t i = 0; i < count; ++i) {
            if (at + kEntrySize > end || zip.compare(at, 4, "PK\x01\x02", 4) != 0) return {};
            const size_t name_len = get(zip, at + 28, 2);
            const size_t size = kEntrySize + name_len + get(zip, at + 30, 2) + get(zip, at + 32, 2);
            if (at + size > end) return {};
            const std::string name = zip.substr(at + kEntrySize, name_len);
            if (pass == 0 && name == "desc.txt") {
                const size_t local = get(zip, at + 42, 4), len = get(zip, at + 24, 4);
                if (get(zip, at + 10, 2) != 0 || local + kLocalSize > dir) return {};  // stored only
                const size_t data = local + kLocalSize + get(zip, local + 26, 2) + get(zip, local + 28, 2);
                if (data > dir || len > dir - data) return {};
                std::string desc = zip.substr(data, len);
                int w, h, rate, from = 0, to = 0;
                if (sscanf(desc.c_str(), "%d %d %n%d%n", &w, &h, &from, &rate, &to) != 3 || rate <= fps) return {};
                step = (rate + fps - 1) / fps;
                std::string slower = std::to_string(rate / step);
                slower.insert(0, (size_t)(to - from) - slower.size(), ' ');
                desc.replace((size_t)from, slower.size(), slower);
                out.replace(data, len, desc);
                const uint32_t crc = (uint32_t)crc32(0, (const Bytef*)desc.data(), (uInt)desc.size());
                put(out, local + 14, 4, crc);
                put(out, at + 16, 4, crc);
            } else if (pass == 1) {
                const size_t slash = name.rfind('/');
                const bool frame = slash != std::string::npos && name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0;
                if (!frame || seen[name.substr(0, slash)]++ % step == 0) {
                    kept.append(out, at, size);
                    ++kept_count;
                }
            }
            at += size;
        }
        if (pass == 0 && step < 2) return {};
        if (pass == 1) {
            std::string tail = out.substr(end);
            put(tail, 8, 2, kept_count);
            put(tail, 10, 2, kept_count);
            put(tail, 12, 4, (uint32_t)kept.size());
            out = out.substr(0, dir) + kept + tail;
        }
    }
    return out;
}

}
