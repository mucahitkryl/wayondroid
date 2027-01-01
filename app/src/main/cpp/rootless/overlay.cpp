#include "overlay.h"

#include <cstdint>
#include <zlib.h>

namespace vine::rootless {
namespace {

constexpr size_t kEndSize = 22, kEntrySize = 46, kLocalSize = 30;

uint32_t get(const std::string& s, size_t at, int bytes) {
    uint32_t v = 0;
    for (int i = bytes - 1; i >= 0; --i) v = v << 8 | (uint8_t)s[at + i];
    return v;
}

void put32(std::string& s, size_t at, uint32_t v) {
    for (int i = 0; i < 4; ++i) s[at + i] = (char)(v >> (8 * i));
}

// A whole number of pixels as a Res_value: size 8, type dimension, px
std::string res_value(int px) {
    std::string v(8, '\0');
    v[0] = 8;
    v[3] = 5;
    put32(v, 4, (uint32_t)px << 8);
    return v;
}

}

std::string set_overlay_px(const std::string& apk, int px) {
    if (px <= 0 || px >= kOverlayPlaceholderPx || apk.size() < kEndSize) return {};
    const size_t end = apk.rfind("PK\x05\x06");
    if (end == std::string::npos || end + kEndSize > apk.size()) return {};
    const uint32_t count = get(apk, end + 10, 2);
    size_t at = get(apk, end + 16, 4);
    for (uint32_t i = 0; i < count; ++i) {
        if (at > end || at + kEntrySize > end || apk.compare(at, 4, "PK\x01\x02", 4) != 0) return {};
        const size_t name_len = get(apk, at + 28, 2);
        if (apk.compare(at + kEntrySize, name_len, "resources.arsc") == 0) {
            const size_t local = get(apk, at + 42, 4), len = get(apk, at + 24, 4);
            if (get(apk, at + 10, 2) != 0 || local > end || local + kLocalSize > end) return {};  // stored only
            const size_t data = local + kLocalSize + get(apk, local + 26, 2) + get(apk, local + 28, 2);
            if (data > end || len > end - data) return {};
            std::string table = apk.substr(data, len);
            const std::string from = res_value(kOverlayPlaceholderPx), to = res_value(px);
            bool any = false;
            for (size_t p = 0; (p = table.find(from, p)) != std::string::npos; p += to.size()) {
                table.replace(p, to.size(), to);
                any = true;
            }
            if (!any) return {};
            std::string out = apk;
            out.replace(data, len, table);
            const uint32_t crc = (uint32_t)crc32(0, (const Bytef*)table.data(), (uInt)table.size());
            put32(out, local + 14, crc);
            put32(out, at + 16, crc);
            return out;
        }
        at += kEntrySize + name_len + get(apk, at + 30, 2) + get(apk, at + 32, 2);
    }
    return {};
}

}
