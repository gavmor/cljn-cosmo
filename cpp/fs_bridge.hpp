// Portable directory listing for jank apps (kit fs primitive).
// Cosmopolitan provides POSIX opendir/readdir on Linux/macOS/Windows
// in a single APE, so apps get workspace discovery without a file
// picker. Returns entry names (excluding . and ..) sorted, joined by
// '\n'; empty string if the directory cannot be opened. Call at
// startup / on explicit rescan, never per frame.
#pragma once

#include <string>

namespace fs
{

std::string list_dir(std::string const &path);

} // namespace fs
