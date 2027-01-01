#pragma once

#include <string>

namespace vine::rootless {

// Android 14 and newer ship their modules as .apex files: zips holding an
// ext4 image, which apexd mounts through loop devices an app can't have.
// Unpacks every .apex (or compressed .capex) of the rootfs into
// /system/apex/<module name>/, the flattened layout older images ship,
// and removes the file. Images without .apex files are left as they are.
bool unpack_apexes(const std::string& rootfs, const std::string& owners, std::string* error);

} // namespace vine::rootless
