#pragma once
#include <string>

namespace vine::rootless {

// The same bootanimation.zip with at most `fps` frames a second: bootanimation
// draws every frame however late it is, so an animation faster than we can
// draw plays in slow motion. Empty if the archive needs no change or isn't
// one bootanimation could play.
std::string thin_boot_animation(const std::string& zip, int fps);

}
