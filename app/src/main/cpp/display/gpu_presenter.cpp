#include "gpu_presenter.h"
#include "vinefb.h"
#include "../utils/vine_log.h"

#include <android/rect.h>
#include <atomic>
#include <cerrno>
#include <condition_variable>
#include <cstddef>
#include <cstring>
#include <ctime>
#include <deque>
#include <dlfcn.h>
#include <fcntl.h>
#include <mutex>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <thread>
#include <type_traits>
#include <unistd.h>

struct ASurfaceTransaction;
struct ASurfaceTransactionStats;

namespace vine::display {

namespace {

constexpr size_t kMaxBuffers = 8;      // the guest cycles through 3 or so
constexpr int64_t kRetryMs = 1000;     // after the GPU server would not answer
constexpr int kReleaseWaitMs = 100;    // vine_wl gives up on us then too (kHoldMaxMs)
constexpr int8_t kVisibilityShow = 1, kVisibilityHide = 0, kTransparencyOpaque = 2;

// Android 10 (API 29) NDK, looked up at run time: minSdk is lower
struct Api {
    ASurfaceControl* (*create_from_window)(ANativeWindow*, const char*);
    void (*release)(ASurfaceControl*);
    ASurfaceTransaction* (*tx_create)();
    void (*tx_delete)(ASurfaceTransaction*);
    void (*tx_apply)(ASurfaceTransaction*);
    void (*set_buffer)(ASurfaceTransaction*, ASurfaceControl*, AHardwareBuffer*, int);
    void (*set_geometry)(ASurfaceTransaction*, ASurfaceControl*, const ARect*, const ARect*, int32_t);
    void (*set_visibility)(ASurfaceTransaction*, ASurfaceControl*, int8_t);
    void (*set_transparency)(ASurfaceTransaction*, ASurfaceControl*, int8_t);
    void (*set_frame_rate)(ASurfaceTransaction*, ASurfaceControl*, float, int8_t); // API 30, may be null
    void (*set_on_complete)(ASurfaceTransaction*, void*, void (*)(void*, ASurfaceTransactionStats*));
    void (*get_controls)(ASurfaceTransactionStats*, ASurfaceControl***, size_t*);
    void (*release_controls)(ASurfaceControl**);
    int (*previous_release_fence)(ASurfaceTransactionStats*, ASurfaceControl*);
    int (*present_fence)(ASurfaceTransactionStats*);
    bool ok = false;
};

const Api& api() {
    static const Api a = [] {
        Api x{};
        void* lib = dlopen("libandroid.so", RTLD_NOW);
        if (!lib) return x;
        auto sym = [&](auto& f, const char* name) {
            f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(dlsym(lib, name));
            return f != nullptr;
        };
        x.ok = sym(x.create_from_window, "ASurfaceControl_createFromWindow") && sym(x.release, "ASurfaceControl_release") &&
               sym(x.tx_create, "ASurfaceTransaction_create") && sym(x.tx_delete, "ASurfaceTransaction_delete") &&
               sym(x.tx_apply, "ASurfaceTransaction_apply") && sym(x.set_buffer, "ASurfaceTransaction_setBuffer") &&
               sym(x.set_geometry, "ASurfaceTransaction_setGeometry") &&
               sym(x.set_visibility, "ASurfaceTransaction_setVisibility") &&
               sym(x.set_transparency, "ASurfaceTransaction_setBufferTransparency") &&
               sym(x.set_on_complete, "ASurfaceTransaction_setOnComplete") &&
               sym(x.get_controls, "ASurfaceTransactionStats_getASurfaceControls") &&
               sym(x.release_controls, "ASurfaceTransactionStats_releaseASurfaceControls") &&
               sym(x.previous_release_fence, "ASurfaceTransactionStats_getPreviousReleaseFenceFd") &&
               sym(x.present_fence, "ASurfaceTransactionStats_getPresentFenceFd");
        sym(x.set_frame_rate, "ASurfaceTransaction_setFrameRate");
        return x;
    }();
    return a;
}

int64_t now_ms() {
    timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

} // namespace

// Keeps which buffers the display is done with, for our own copies and, in
// vinefb's host_shown_seq, for the guest's. That a transaction completed is
// not enough, the display may still read the previous buffer until its
// release fence signals. When the display takes several transactions at
// once, as it does while it leaves a low refresh rate, only one of them gets
// that fence. Another one waits until it is on screen itself, and one that
// never gets there says nothing about the buffer before it.
// Transactions finish on a binder thread, maybe after the presenter is gone,
// and the fences are waited for on a thread of our own.
class GpuPresenter::ShownAck {
public:
    explicit ShownAck(const std::string& path)
        : fd_(open(path.c_str(), O_WRONLY | O_CLOEXEC)), thread_([this] { loop(); }) {}
    ~ShownAck() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            stop_ = true;
        }
        cv_.notify_one();
        thread_.join();
        for (const Shown& s : queue_)
            for (int fence : {s.release, s.present})
                if (fence >= 0) close(fence);
        if (fd_ >= 0) close(fd_);
    }
    // True once the display is done with the buffer that held this frame
    bool done_with(uint32_t seq) const { return have_.load() && (int32_t)(last_.load() - seq) > 0; }
    // Takes the fences, -1 for one that isn't there
    void shown(uint32_t seq, int release, int present) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            queue_.push_back({seq, release, present});
        }
        cv_.notify_one();
    }

private:
    struct Shown {
        uint32_t seq;
        int release, present;
    };
    static void wait_for(int fence) {
        if (fence < 0) return;
        pollfd p{fence, POLLIN, 0};
        while (poll(&p, 1, kReleaseWaitMs) < 0 && errno == EINTR) {}
        close(fence);
    }
    void loop() {
        std::unique_lock<std::mutex> lock(mu_);
        for (;;) {
            cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
            if (stop_) return;
            const Shown s = queue_.front();
            queue_.pop_front();
            lock.unlock();
            const bool known = s.release >= 0 || s.present >= 0;
            if (s.release < 0) {
                wait_for(s.present);
            } else {
                wait_for(s.release);
                if (s.present >= 0) close(s.present);
            }
            if (known && (!have_.load() || (int32_t)(s.seq - last_.load()) > 0)) {
                last_.store(s.seq);
                have_.store(true);
                if (fd_ >= 0) (void)!pwrite(fd_, &s.seq, sizeof s.seq, offsetof(VineFbHeader, host_shown_seq));
            }
            lock.lock();
        }
    }

    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<Shown> queue_;
    bool stop_ = false;
    std::atomic<bool> have_{false};
    std::atomic<uint32_t> last_{0};
    int fd_;
    std::thread thread_; // last: it uses the rest
};

namespace {
struct Pending {
    std::shared_ptr<GpuPresenter::ShownAck> ack;
    uint32_t seq;
};
void on_complete(void* data, ASurfaceTransactionStats* stats) {
    auto* p = static_cast<Pending*>(data);
    const Api& a = api();
    ASurfaceControl** controls = nullptr;
    size_t count = 0;
    int fence = -1;
    a.get_controls(stats, &controls, &count);
    if (count > 0) fence = a.previous_release_fence(stats, controls[0]); // ours is the only one
    if (controls) a.release_controls(controls);
    p->ack->shown(p->seq, fence, a.present_fence(stats));
    delete p;
}
} // namespace

void GpuPresenter::set_vinefb(const std::string& path) {
    vinefb_path_ = path;
    ack_ = std::make_shared<ShownAck>(path);
}

GpuPresenter::~GpuPresenter() {
    set_window(nullptr);
    disconnect();
}

bool GpuPresenter::supported() { return api().ok; }

void GpuPresenter::set_window(ANativeWindow* window) {
    if (window == window_) return;
    if (control_) api().release(control_);
    control_ = nullptr;
    shown_ = false;
    window_ = window;
    // The buffers stay cached: they belong to the guest, not the window
}

void GpuPresenter::set_frame_rate(float hz) {
    if (hz == frame_rate_) return;
    frame_rate_ = hz;
    rate_dirty_ = true;
}

void GpuPresenter::hide() {
    if (!control_ || !shown_) return;
    const Api& a = api();
    ASurfaceTransaction* tx = a.tx_create();
    a.set_visibility(tx, control_, kVisibilityHide);
    a.tx_apply(tx);
    a.tx_delete(tx);
    shown_ = false;
}

bool GpuPresenter::present(uint32_t resource, uint32_t width, uint32_t height, uint32_t seq) {
    const Api& a = api();
    if (!a.ok || !window_ || !resource || !width || !height) return false;
    AHardwareBuffer* ahb = buffer(resource);
    if (!ahb) return false;
    int fence = -1;
    if (ack_ && copier_.usable()) {
        // With the screen off nothing ever replaces a frame, and the display
        // would seem to keep them all: after a while the oldest goes
        const bool stuck = no_buffer_since_ms_ && now_ms() - no_buffer_since_ms_ > kReleaseWaitMs;
        AHardwareBuffer* own = copier_.copy(
            ahb, width, height, seq, [&](uint32_t s) { return stuck || ack_->done_with(s); }, &fence);
        if (own) {
            ahb = own;
            no_buffer_since_ms_ = 0;
        } else if (copier_.usable()) {
            if (!no_buffer_since_ms_) no_buffer_since_ms_ = now_ms();
            return false; // all on their way to the screen, the next look tries again
        }
    }
    if (!control_) {
        control_ = a.create_from_window(window_, "wayondroid-gpu");
        if (!control_) {
            if (fence >= 0) close(fence);
            return false;
        }
        rate_dirty_ = true;
    }
    // Over the window's own buffer, which the caller keeps at the frame's
    // size: the child takes the parent's scaling to the view
    const ARect rect{0, 0, (int32_t)width, (int32_t)height};
    ASurfaceTransaction* tx = a.tx_create();
    a.set_buffer(tx, control_, ahb, fence); // takes the fence
    a.set_geometry(tx, control_, &rect, &rect, 0);
    a.set_transparency(tx, control_, kTransparencyOpaque);
    if (!shown_) a.set_visibility(tx, control_, kVisibilityShow);
    if (rate_dirty_ && a.set_frame_rate && frame_rate_ > 0) a.set_frame_rate(tx, control_, frame_rate_, 0);
    rate_dirty_ = false;
    if (ack_) a.set_on_complete(tx, new Pending{ack_, seq}, on_complete);
    a.tx_apply(tx);
    a.tx_delete(tx);
    shown_ = true;
    return true;
}

AHardwareBuffer* GpuPresenter::buffer(uint32_t resource) {
    for (auto it = buffers_.begin(); it != buffers_.end(); ++it) {
        if (it->first != resource) continue;
        auto hit = *it;
        buffers_.erase(it);
        buffers_.push_back(hit);
        return hit.second;
    }
    if (!connect()) return nullptr;
    uint32_t status = 1;
    AHardwareBuffer* ahb = nullptr;
    if (send(sock_, &resource, 4, MSG_NOSIGNAL) != 4 || recv(sock_, &status, 4, 0) != 4) {
        disconnect();
        return nullptr;
    }
    if (status != 0) return nullptr; // not a ColorBuffer (yet)
    if (AHardwareBuffer_recvHandleFromUnixSocket(sock_, &ahb) != 0 || !ahb) {
        disconnect();
        return nullptr;
    }
    if (buffers_.size() >= kMaxBuffers) {
        AHardwareBuffer_release(buffers_.front().second);
        buffers_.erase(buffers_.begin());
    }
    buffers_.emplace_back(resource, ahb);
    return ahb;
}

bool GpuPresenter::connect() {
    if (sock_ >= 0) return true;
    if (now_ms() < retry_after_ms_) return false;
    retry_after_ms_ = now_ms() + kRetryMs;
    const std::string name = gpu_ahb_socket(vinefb_path_);
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    if (name.empty() || name.size() + 1 > sizeof sa.sun_path) return false;
    memcpy(sa.sun_path + 1, name.data(), name.size()); // abstract
    const int fd = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    if (fd < 0) return false;
    const timeval tv{1, 0};
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&sa), (socklen_t)(offsetof(sockaddr_un, sun_path) + 1 + name.size())) != 0) {
        close(fd);
        return false;
    }
    sock_ = fd;
    return true;
}

void GpuPresenter::reset() {
    disconnect();
    if (!vinefb_path_.empty()) set_vinefb(vinefb_path_); // a new file
}

void GpuPresenter::disconnect() {
    if (sock_ >= 0) close(sock_);
    sock_ = -1;
    // A new GPU server (a guest restart) has other buffers
    drop_buffers();
}

void GpuPresenter::drop_buffers() {
    copier_.reset();
    for (auto& b : buffers_) AHardwareBuffer_release(b.second);
    buffers_.clear();
}

} // namespace vine::display
