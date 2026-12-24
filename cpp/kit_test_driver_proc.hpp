// Header-only POSIX bidirectional pipe adapter for host jank -> APE --test-driver IPC.
// Used by kit.test-driver when running acceptance tests from host jank against a
// compiled GUI APE binary (either --null-backend or under xvfb-run).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>

namespace kit::test_proc
{

struct Handle
{
  pid_t pid = -1;
  FILE *to_child = nullptr;
  FILE *from_child = nullptr;
};

inline std::unordered_map<int64_t, Handle> &registry()
{
  static std::unordered_map<int64_t, Handle> m;
  return m;
}

inline int64_t next_handle_id()
{
  static int64_t counter = 0;
  return ++counter;
}

inline int64_t spawn(std::string const &shell_cmd)
{
  int in_pipe[2] = {-1, -1};
  int out_pipe[2] = {-1, -1};
  if (pipe(in_pipe) != 0) return -1;
  if (pipe(out_pipe) != 0)
  {
    close(in_pipe[0]);
    close(in_pipe[1]);
    return -1;
  }

  pid_t pid = fork();
  if (pid < 0)
  {
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    return -1;
  }

  if (pid == 0)
  {
    dup2(in_pipe[0], STDIN_FILENO);
    dup2(out_pipe[1], STDOUT_FILENO);
    close(in_pipe[0]);
    close(in_pipe[1]);
    close(out_pipe[0]);
    close(out_pipe[1]);
    execl("/bin/sh", "sh", "-c", shell_cmd.c_str(), static_cast<char *>(nullptr));
    _exit(127);
  }

  close(in_pipe[0]);
  close(out_pipe[1]);
  FILE *to_c = fdopen(in_pipe[1], "w");
  FILE *from_c = fdopen(out_pipe[0], "r");
  if (!to_c || !from_c)
  {
    if (to_c) fclose(to_c); else close(in_pipe[1]);
    if (from_c) fclose(from_c); else close(out_pipe[0]);
    waitpid(pid, nullptr, 0);
    return -1;
  }

  int64_t id = next_handle_id();
  registry()[id] = Handle{pid, to_c, from_c};
  return id;
}

inline std::string rpc(int64_t id, std::string const &edn_line)
{
  auto it = registry().find(id);
  if (it == registry().end() || !it->second.to_child || !it->second.from_child)
    return "[:err {:code :not-connected :msg \"Test driver process is not running\"}]";

  Handle &h = it->second;
  if (std::fwrite(edn_line.data(), 1, edn_line.size(), h.to_child) != edn_line.size() ||
      std::fputc('\n', h.to_child) == EOF ||
      std::fflush(h.to_child) != 0)
  {
    return "[:err {:code :broken-pipe :msg \"Failed writing command to test driver subprocess\"}]";
  }

  char *line_buf = nullptr;
  size_t cap = 0;
  ssize_t n = getline(&line_buf, &cap, h.from_child);
  if (n <= 0)
  {
    if (line_buf) std::free(line_buf);
    return "[:err {:code :eof :msg \"Test driver subprocess closed stdout before replying\"}]";
  }
  while (n > 0 && (line_buf[n - 1] == '\n' || line_buf[n - 1] == '\r'))
    --n;
  std::string out(line_buf, static_cast<size_t>(n));
  std::free(line_buf);
  return out;
}

inline int close_proc(int64_t id)
{
  auto it = registry().find(id);
  if (it == registry().end()) return -1;
  Handle h = it->second;
  registry().erase(it);
  if (h.to_child) fclose(h.to_child);
  if (h.from_child) fclose(h.from_child);
  int status = 0;
  if (h.pid > 0) waitpid(h.pid, &status, 0);
  if (WIFEXITED(status)) return WEXITSTATUS(status);
  return -1;
}

} // namespace kit::test_proc
