// Checks the pings that follow a wl_display.sync, on the wire: a client
// that dispatches one queue from two threads (Waydroid's hwcomposer) needs
// an event it can only read after the sync's done event was dispatched.
#include "../../display/wayland/wl_server.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <string>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <unistd.h>
#include <vector>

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

struct NullSink : vine::wl::FrameSink {
    uint32_t width() const override { return 64; }
    uint32_t height() const override { return 48; }
    void frame(const uint8_t*, uint32_t, uint32_t, uint32_t, uint32_t) override {}
};

struct Ev {
    uint32_t id, op, arg;
};

static void request(int fd, uint32_t id, uint32_t op, std::vector<uint32_t> args) {
    std::vector<uint32_t> m = {id, (uint32_t)((8 + args.size() * 4) << 16 | op)};
    m.insert(m.end(), args.begin(), args.end());
    CHECK(write(fd, m.data(), m.size() * 4) == (ssize_t)(m.size() * 4), "request");
}

// What arrives until the server is quiet for a while
static std::vector<Ev> events(int fd) {
    std::vector<uint8_t> in;
    pollfd p{fd, POLLIN, 0};
    while (poll(&p, 1, 150) > 0) {
        uint8_t b[4096];
        const ssize_t n = read(fd, b, sizeof b);
        if (n <= 0) break;
        in.insert(in.end(), b, b + n);
    }
    std::vector<Ev> out;
    for (size_t o = 0; o + 8 <= in.size();) {
        uint32_t w[3] = {0, 0, 0};
        memcpy(w, &in[o], std::min<size_t>(12, in.size() - o));
        if (w[1] >> 16 < 8) break;
        out.push_back({w[0], w[1] & 0xffff, w[2]});
        o += w[1] >> 16;
    }
    return out;
}

int main() {
    printf("[pings after a sync]\n");
    const char* dir = getenv("TMPDIR");
    const std::string path = std::string(dir ? dir : "/tmp") + "/wl_sync_test." + std::to_string(getpid());
    NullSink sink;
    vine::wl::Server server(&sink, nullptr);
    std::string err;
    CHECK(server.listen(path, &err), "listen: %s", err.c_str());
    std::thread th([&] { server.run(); });
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    snprintf(sa.sun_path, sizeof sa.sun_path, "%s", path.c_str());
    CHECK(connect(fd, reinterpret_cast<sockaddr*>(&sa), sizeof sa) == 0, "connect");

    request(fd, 1, 1, {2}); // get_registry
    request(fd, 1, 0, {3}); // sync, no xdg_wm_base bound yet
    std::vector<Ev> ev = events(fd);
    CHECK(ev.size() >= 2 && ev[ev.size() - 2].id == 3 && ev.back().id == 1 && ev.back().op == 1, "done and delete_id end a plain sync");
    uint32_t wm_name = 0;
    for (const Ev& e : ev)
        if (e.id == 2 && !wm_name && e.arg == 3) wm_name = e.arg;
    CHECK(wm_name == 3, "xdg_wm_base advertised");
    uint32_t iface[3];
    memcpy(iface, "xdg_wm_base", 12);
    request(fd, 2, 0, {wm_name, 12, iface[0], iface[1], iface[2], 1, 4});

    request(fd, 1, 0, {3});
    ev = events(fd);
    CHECK(ev.size() == 3 && ev[0].id == 3 && ev[1].id == 4 && ev[1].op == 0 && ev[2].id == 1, "done, a ping, then delete_id (%zu events)", ev.size());
    const uint32_t first = ev.size() < 2 ? 0 : ev[1].arg;
    request(fd, 4, 3, {first + 1000});
    CHECK(events(fd).empty(), "a pong for another serial is ignored");
    request(fd, 4, 3, {first});
    ev = events(fd);
    CHECK(ev.size() == 1 && ev[0].id == 4 && ev[0].op == 0 && ev[0].arg != first, "the answer brings a second ping (%zu events)", ev.size());
    request(fd, 4, 3, {ev.empty() ? 0 : ev[0].arg});
    CHECK(events(fd).empty(), "and that one ends it");

    close(fd);
    server.stop();
    th.join();
    printf("\n%d checks, %d failed\n", g_checks, g_failed);
    return g_failed == 0 ? 0 : 1;
}
