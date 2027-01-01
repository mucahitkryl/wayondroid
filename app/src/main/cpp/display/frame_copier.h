#pragma once

#include <android/hardware_buffer.h>
#include <cstdint>
#include <functional>
#include <vector>

namespace vine::display {

// Copies guest frames on the GPU into buffers of our own. The guest's
// hwcomposer has no release fences to give (Waydroid's returns -1 for every
// layer), so its SurfaceFlinger draws into a buffer again two frames later,
// whether the phone's display is done with it or not.
class FrameCopier {
public:
    FrameCopier() = default;
    ~FrameCopier();
    FrameCopier(const FrameCopier&) = delete;
    FrameCopier& operator=(const FrameCopier&) = delete;

    // Copies src into a buffer the display is done with. is_free(frame) tells
    // that for the buffer that held this frame. Null if there is no GL for it
    // or no free buffer; *fence (-1 for none) signals once the copy is there
    // and is the caller's. The result stays ours.
    AHardwareBuffer* copy(AHardwareBuffer* src, uint32_t width, uint32_t height, uint32_t frame,
                          const std::function<bool(uint32_t)>& is_free, int* fence);
    bool usable() const { return !broken_; }
    // Forgets all buffers; what is on screen stays there
    void reset();

private:
    struct Image {
        AHardwareBuffer* ahb = nullptr;
        void* image = nullptr;
        uint32_t texture = 0, fbo = 0;
        uint32_t frame = 0;
        bool used = false;
    };
    bool init();
    bool wrap(AHardwareBuffer* ahb, Image* out);
    void drop(Image& i);
    void drop_all();
    Image* source(AHardwareBuffer* ahb);
    Image* target(uint32_t width, uint32_t height, const std::function<bool(uint32_t)>& is_free);

    void *display_ = nullptr, *context_ = nullptr, *surface_ = nullptr;
    bool broken_ = false;
    std::vector<Image> sources_, targets_; // newest source last
    uint32_t width_ = 0, height_ = 0;
};

} // namespace vine::display
