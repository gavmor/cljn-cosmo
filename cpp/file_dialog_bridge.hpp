// In-app file picker bridge (opt-in :ui/file-dialog), backed by
// ImGuiFileDialog (MIT, pinned fetch into vendor/gui/imgui-file-dialog).
// Renders inside the app window on every platform, including the null
// backend, so the test driver can click it -- native dialogs cannot.
//
// Usage from draw-frame!: call file_dialog_open once (button click),
// then file_dialog_poll(key) every frame until it returns nonzero:
// 1 = chosen (file_dialog_path(key) is the path), -1 = cancelled,
// 0 = still open / not opened. Poll draws the dialog.
#pragma once

#include <string>

namespace ui
{
// filters: ImGuiFileDialog filter syntax, e.g. ".png,.jpg,.jpeg" or
// "Images{.png,.jpg},.*". initial_path may be a directory, a file
// path (its directory + name seed the dialog), or "" for cwd.
// save=true seeds the file-name field and confirms overwrite.
void file_dialog_open(std::string const &key, std::string const &title,
                      std::string const &filters,
                      std::string const &initial_path, bool save);
long file_dialog_poll(std::string const &key);
std::string file_dialog_path(std::string const &key);
} // namespace ui
