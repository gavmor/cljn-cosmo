#include "fs_bridge.hpp"

#include <algorithm>
#include <dirent.h>
#include <vector>

namespace fs
{

std::string list_dir(std::string const &path)
{
  DIR *dir = opendir(path.c_str());
  if (!dir)
    return "";
  std::vector<std::string> names;
  while (auto *entry = readdir(dir))
  {
    std::string name = entry->d_name;
    if (name != "." && name != "..")
      names.push_back(name);
  }
  closedir(dir);
  std::sort(names.begin(), names.end());
  std::string out;
  for (auto const &name : names)
  {
    if (!out.empty())
      out += "\n";
    out += name;
  }
  return out;
}

} // namespace fs
