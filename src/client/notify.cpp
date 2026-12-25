#include "client/notify.hpp"

#include <fcntl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#include <cstring>
#include <string>

namespace rpp::client {
namespace {

bool in_path(const char* name) {
  const char* path_env = std::getenv("PATH");
  if (!path_env || !*path_env) return false;
  std::string path(path_env);
  std::size_t pos = 0;
  while (pos <= path.size()) {
    std::size_t colon = path.find(':', pos);
    std::string dir = path.substr(pos, colon == std::string::npos ? std::string::npos : colon - pos);
    if (!dir.empty()) {
      std::string candidate = dir + "/" + name;
      if (::access(candidate.c_str(), X_OK) == 0) return true;
    }
    if (colon == std::string::npos) break;
    pos = colon + 1;
  }
  return false;
}

}  // namespace

void desktop_notify(const std::string& title, const std::string& body, bool critical) {
  if (!in_path("notify-send")) return;
  pid_t pid = ::fork();
  if (pid < 0) return;
  if (pid == 0) {
    int devnull = ::open("/dev/null", O_RDWR);
    if (devnull >= 0) {
      ::dup2(devnull, STDIN_FILENO);
      ::dup2(devnull, STDOUT_FILENO);
      ::dup2(devnull, STDERR_FILENO);
      if (devnull > STDERR_FILENO) ::close(devnull);
    }
    ::execlp("notify-send", "notify-send", "-a", "rpp-client", "-u",
             critical ? "critical" : "normal", "--", title.c_str(), body.c_str(),
             static_cast<char*>(nullptr));
    ::_exit(127);
  }
  int status = 0;
  while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {
  }
}

}  // namespace rpp::client
