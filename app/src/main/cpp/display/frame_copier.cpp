#include "frame_copier.h"
#include "../utils/vine_log.h"

#define EGL_EGLEXT_PROTOTYPES 0
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>
#include <cstring>

namespace vine::display {

namespace {
constexpr size_t kMaxSources = 8; // the guest cycles through 3 or so
constexpr size_t kMaxTargets = 6; // one on screen, some on their way there

struct Ext {
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC client_buffer;
    PFNEGLCREATEIMAGEKHRPROC create_image;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_texture;
    PFNEGLCREATESYNCKHRPROC create_sync; // with the next two, or none
    PFNEGLDESTROYSYNCKHRPROC destroy_sync;
    PFNEGLDUPNATIVEFENCEFDANDROIDPROC dup_fence;
};
Ext g_ext{};

template <class F> bool proc(F& f, const char* name) {
    f = reinterpret_cast<F>(eglGetProcAddress(name));
    return f != nullptr;
}

// The context is current only inside a call: the presenter's calls come from
// more than one thread, one at a time
struct Current {
    EGLDisplay d;
    bool ok;
    Current(void* display, void* surface, void* context)
        : d(display), ok(context && eglMakeCurrent(d, surface, surface, context)) {}
    ~Current() {
        if (ok) eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }
};
} // namespace

bool FrameCopier::init() {
    if (context_) return true;
    if (broken_) return false;
    broken_ = true; // unless all of this works
    EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (d == EGL_NO_DISPLAY || !eglInitialize(d, nullptr, nullptr)) return false;
    if (!proc(g_ext.client_buffer, "eglGetNativeClientBufferANDROID") || !proc(g_ext.create_image, "eglCreateImageKHR") ||
        !proc(g_ext.destroy_image, "eglDestroyImageKHR") ||
        !proc(g_ext.image_texture, "glEGLImageTargetTexture2DOES"))
        return false;
    const char* ext = eglQueryString(d, EGL_EXTENSIONS);
    if (!ext || !strstr(ext, "EGL_ANDROID_native_fence_sync") || !proc(g_ext.create_sync, "eglCreateSyncKHR") ||
        !proc(g_ext.destroy_sync, "eglDestroySyncKHR") || !proc(g_ext.dup_fence, "eglDupNativeFenceFDANDROID"))
        g_ext.create_sync = nullptr;
    const EGLint want[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
                           EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_NONE};
    const EGLint version[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    const EGLint tiny[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
    EGLConfig config;
    EGLint n = 0;
    if (!eglChooseConfig(d, want, &config, 1, &n) || n < 1) return false;
    EGLContext c = eglCreateContext(d, config, EGL_NO_CONTEXT, version);
    if (c == EGL_NO_CONTEXT) return false;
    EGLSurface s = eglCreatePbufferSurface(d, config, tiny);
    if (s == EGL_NO_SURFACE) {
        eglDestroyContext(d, c);
        return false;
    }
    display_ = d;
    context_ = c;
    surface_ = s;
    broken_ = false;
    return true;
}

FrameCopier::~FrameCopier() {
    reset();
    if (!context_) return;
    // Not eglTerminate: the app's own drawing shares the display
    eglDestroySurface(display_, surface_);
    eglDestroyContext(display_, context_);
}

void FrameCopier::reset() {
    if (!context_) return;
    Current cur(display_, surface_, context_);
    drop_all();
}

void FrameCopier::drop_all() {
    for (Image& i : sources_) drop(i);
    for (Image& i : targets_) drop(i);
    sources_.clear();
    targets_.clear();
}

void FrameCopier::drop(Image& i) {
    if (i.fbo) glDeleteFramebuffers(1, &i.fbo);
    if (i.texture) glDeleteTextures(1, &i.texture);
    if (i.image) g_ext.destroy_image(display_, i.image);
    if (i.ahb) AHardwareBuffer_release(i.ahb);
    i = Image{};
}

// Takes a reference of its own on the buffer
bool FrameCopier::wrap(AHardwareBuffer* ahb, Image* out) {
    Image i;
    AHardwareBuffer_acquire(ahb);
    i.ahb = ahb;
    const EGLint attrs[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    i.image = g_ext.create_image(display_, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, g_ext.client_buffer(ahb), attrs);
    bool ok = i.image != EGL_NO_IMAGE_KHR;
    if (ok) {
        glGenTextures(1, &i.texture);
        glBindTexture(GL_TEXTURE_2D, i.texture);
        g_ext.image_texture(GL_TEXTURE_2D, i.image);
        glGenFramebuffers(1, &i.fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, i.fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, i.texture, 0);
        ok = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }
    if (!ok) {
        drop(i);
        return false;
    }
    *out = i;
    return true;
}

FrameCopier::Image* FrameCopier::source(AHardwareBuffer* ahb) {
    for (size_t k = 0; k < sources_.size(); ++k) {
        if (sources_[k].ahb != ahb) continue;
        const Image hit = sources_[k];
        sources_.erase(sources_.begin() + (ptrdiff_t)k);
        sources_.push_back(hit);
        return &sources_.back();
    }
    Image i;
    if (!wrap(ahb, &i)) return nullptr;
    if (sources_.size() >= kMaxSources) {
        drop(sources_.front());
        sources_.erase(sources_.begin());
    }
    sources_.push_back(i);
    return &sources_.back();
}

FrameCopier::Image* FrameCopier::target(uint32_t width, uint32_t height, const std::function<bool(uint32_t)>& is_free) {
    Image* oldest = nullptr;
    for (Image& t : targets_) {
        if (!t.used) return &t;
        if (is_free(t.frame) && (!oldest || (int32_t)(t.frame - oldest->frame) < 0)) oldest = &t;
    }
    if (oldest) return oldest;
    if (targets_.size() >= kMaxTargets) return nullptr;
    AHardwareBuffer_Desc d{};
    d.width = width;
    d.height = height;
    d.layers = 1;
    d.format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM;
    d.usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER;
    constexpr uint64_t kComposerOverlay = 1ull << 11; // named in API 33's headers only
    AHardwareBuffer* ahb = nullptr;
    d.usage |= kComposerOverlay;
    if (AHardwareBuffer_allocate(&d, &ahb) != 0) {
        d.usage &= ~kComposerOverlay;
        if (AHardwareBuffer_allocate(&d, &ahb) != 0) return nullptr;
    }
    Image i;
    const bool ok = wrap(ahb, &i);
    AHardwareBuffer_release(ahb);
    if (!ok) return nullptr;
    targets_.push_back(i);
    return &targets_.back();
}

AHardwareBuffer* FrameCopier::copy(AHardwareBuffer* src, uint32_t width, uint32_t height, uint32_t frame,
                                   const std::function<bool(uint32_t)>& is_free, int* fence) {
    *fence = -1;
    if (!init()) return nullptr;
    Current cur(display_, surface_, context_);
    if (!cur.ok) return nullptr;
    if (width != width_ || height != height_) {
        drop_all();
        width_ = width;
        height_ = height;
    }
    const Image* s = source(src);
    if (!s) {
        VINE_LOGW("display: GL cannot read the guest's buffers, frames are shown without a copy");
        drop_all();
        broken_ = true;
        return nullptr;
    }
    Image* t = target(width, height, is_free);
    if (!t) return nullptr;
    // Bound anew each time, so GL sees what the guest drew since
    glBindTexture(GL_TEXTURE_2D, s->texture);
    g_ext.image_texture(GL_TEXTURE_2D, s->image);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s->fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
    const GLint w = (GLint)width, h = (GLint)height;
    glBlitFramebuffer(0, 0, w, h, 0, 0, w, h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    EGLSyncKHR sync = g_ext.create_sync ? g_ext.create_sync(display_, EGL_SYNC_NATIVE_FENCE_ANDROID, nullptr) : EGL_NO_SYNC_KHR;
    glFlush();
    if (sync != EGL_NO_SYNC_KHR) {
        *fence = g_ext.dup_fence(display_, sync);
        g_ext.destroy_sync(display_, sync);
    }
    if (*fence < 0) glFinish();
    t->used = true;
    t->frame = frame;
    return t->ahb;
}

} // namespace vine::display
