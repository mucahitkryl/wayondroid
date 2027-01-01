// Checks what the display bridge posts to the window when the guest restarts and has not drawn yet.
#include "../../display/display_bridge.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <unistd.h>
#include <vector>

using namespace vine::display;

// CPU frames only: the GPU presenter needs a real SurfaceFlinger
namespace vine::display {
FrameCopier::~FrameCopier() = default;
GpuPresenter::~GpuPresenter() = default;
bool GpuPresenter::supported() { return false; }
void GpuPresenter::set_vinefb(const std::string&) {}
void GpuPresenter::set_window(ANativeWindow*) {}
void GpuPresenter::set_frame_rate(float) {}
bool GpuPresenter::present(uint32_t, uint32_t, uint32_t, uint32_t) { return false; }
void GpuPresenter::hide() {}
void GpuPresenter::reset() {}
} // namespace vine::display

static int g_failed = 0, g_checks = 0;
#define CHECK(cond, ...)                                          \
    do {                                                          \
        ++g_checks;                                               \
        if (!(cond)) {                                            \
            ++g_failed;                                           \
            printf("  FAIL line %d: %s  ", __LINE__, #cond);      \
            printf(__VA_ARGS__);                                  \
            printf("\n");                                         \
        }                                                         \
    } while (0)

constexpr uint32_t kW = 32, kH = 16;

// Renamed into place like vine_wl does; seq 0 is a guest that has not drawn
static void write_fb(const std::string& path, uint32_t seq, uint8_t colour) {
    VineFbHeader h{};
    h.magic = kVineFbMagic;
    h.version = kVineFbVersion;
    h.width = kW;
    h.height = kH;
    h.stride = kW * 4;
    h.data_offset = kVineFbHeaderSize;
    h.capacity = kW * kH * 4;
    h.frame_seq = seq;
    h.frame_count = seq / 2;
    std::vector<uint8_t> file(kVineFbHeaderSize + h.capacity, 0);
    memcpy(file.data(), &h, sizeof h);
    memset(file.data() + kVineFbHeaderSize, colour, h.capacity);
    const std::string tmp = path + ".new";
    const int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
    CHECK(fd >= 0 && write(fd, file.data(), file.size()) == (ssize_t)file.size(), "write %s", tmp.c_str());
    close(fd);
    CHECK(rename(tmp.c_str(), path.c_str()) == 0, "rename");
}

static bool filled_with(const ANativeWindow& w, uint8_t v) {
    for (size_t i = 0; w.pixels && i < (size_t)kW * kH * 4; ++i)
        if (w.pixels[i] != v) return false;
    return w.pixels != nullptr;
}

int main() {
    printf("[display bridge across a guest restart]\n");
    const char* dir = getenv("TMPDIR");
    const std::string path = std::string(dir ? dir : "/tmp") + "/vinefb_bridge_test." + std::to_string(getpid());
    write_fb(path, 2, 0x7f);

    ANativeWindow window;
    DisplayBridge bridge;
    std::string err;
    CHECK(bridge.open(path, &err), "open: %s", err.c_str());
    bridge.set_surface(&window);
    CHECK(bridge.start(), "start");
    usleep(200 * 1000);
    bridge.stop(); // joined: the window is ours to look at
    CHECK(filled_with(window, 0x7f), "the first run's frame is shown");

    write_fb(path, 0, 0);
    const int before = window.posts;
    bridge.start();
    usleep(1500 * 1000); // the replacement is looked for every 500 ms
    bridge.stop();
    CHECK(filled_with(window, 0), "the last run's frame is still on the window");
    CHECK(window.posts - before == 1, "%d posts without a guest frame", window.posts - before);

    write_fb(path, 2, 0x33);
    bridge.start();
    usleep(1000 * 1000);
    bridge.stop();
    CHECK(filled_with(window, 0x33), "the new run's first frame is shown");

    bridge.close();
    unlink(path.c_str());
    free(window.pixels);
    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
