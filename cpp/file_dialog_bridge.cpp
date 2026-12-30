// Opt-in :ui/file-dialog implementation: ImGuiFileDialog.
#include "file_dialog_bridge.hpp"

#include <map>

#include "ImGuiFileDialog.h"

namespace
{
struct Result
{
  bool done = false;
  bool ok = false;
  std::string path;
};
std::map<std::string, Result> results;

void split_path(std::string const &path, std::string &dir,
                std::string &name)
{
  size_t slash = path.find_last_of("/\\");
  if (slash == std::string::npos)
  {
    dir = ".";
    name = path;
  }
  else
  {
    dir = slash == 0 ? "/" : path.substr(0, slash);
    name = path.substr(slash + 1);
  }
}
} // namespace

namespace ui
{

void file_dialog_open(std::string const &key, std::string const &title,
                      std::string const &filters,
                      std::string const &initial_path, bool save)
{
  IGFD::FileDialogConfig config;
  // DisableCreateDirectoryButton: IGFD's unix create-dir shells out
  // via std::system("mkdir -p \"...\"") -- quoting hazard, and no
  // mkdir -p semantics on a Windows host under Cosmopolitan.
  config.flags = ImGuiFileDialogFlags_Modal |
                 ImGuiFileDialogFlags_DisableCreateDirectoryButton |
                 ImGuiFileDialogFlags_CaseInsensitiveExtentionFiltering |
                 (save ? ImGuiFileDialogFlags_ConfirmOverwrite
                       : ImGuiFileDialogFlags_ReadOnlyFileNameField);
  if (!initial_path.empty())
  {
    std::string dir, name;
    split_path(initial_path, dir, name);
    config.path = dir;
    if (save) config.fileName = name;
  }
  results[key] = Result{};
  ImGuiFileDialog::Instance()->OpenDialog(
      key, title, filters.empty() ? nullptr : filters.c_str(), config);
}

long file_dialog_poll(std::string const &key)
{
  auto it = results.find(key);
  if (it == results.end()) return 0;
  if (it->second.done) return it->second.ok ? 1 : -1;
  if (!ImGuiFileDialog::Instance()->IsOpened(key)) return 0;
  if (ImGuiFileDialog::Instance()->Display(
          key, ImGuiWindowFlags_NoCollapse, ImVec2(640, 420)))
  {
    it->second.done = true;
    it->second.ok = ImGuiFileDialog::Instance()->IsOk();
    if (it->second.ok)
      it->second.path = ImGuiFileDialog::Instance()->GetFilePathName();
    ImGuiFileDialog::Instance()->Close();
    return it->second.ok ? 1 : -1;
  }
  return 0;
}

std::string file_dialog_path(std::string const &key)
{
  auto it = results.find(key);
  return it == results.end() ? std::string() : it->second.path;
}

} // namespace ui
