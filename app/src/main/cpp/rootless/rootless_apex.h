#pragma once

#include <string>

namespace vine::rootless {

// Android 14 and newer ship their modules as .apex files: zips holding an
// ext4 image, which apexd mounts through loop devices an app can't have.
// Unpacks every .apex (or compressed .capex) of the rootfs into
// /system/vine_apex/<module name>/, which vine_apex_mount shows as /apex,
// with a list of them in apex-info-list.xml there like apexd writes;
// vine_apexd serves that list to the guest. The .apex files
// stay, as PackageManager reads their manifests and signatures, but give
// back the disk space of their images. Images without .apex files are
// left as they are.
inline const char* const kUnpackedApexes = "/system/vine_apex";
bool unpack_apexes(const std::string& rootfs, const std::string& owners, std::string* error);

} // namespace vine::rootless
