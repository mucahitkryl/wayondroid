#pragma once
#include <string>

namespace vine::rootless {

// What rom/statusbar holds in place of the height
constexpr int kOverlayPlaceholderPx = 7001;

// The overlay APK with its placeholder dimensions set to `px`. Its signature
// no longer fits, which the guest doesn't check on its system partitions.
// Empty if this isn't such an APK.
std::string set_overlay_px(const std::string& apk, int px);

}
