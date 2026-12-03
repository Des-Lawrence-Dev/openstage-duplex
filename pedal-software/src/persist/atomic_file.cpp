#include "persist/atomic_file.hpp"

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

#include <fcntl.h>
#include <unistd.h>

namespace pedal {

bool readWholeFile(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}

bool writeFileAtomic(const std::string& path, const std::string& text, std::string* err, bool keepBackup) {
  namespace fs = std::filesystem;
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  const std::string tmp = path + ".tmp";
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0) return fail("cannot write " + tmp + ": " + std::strerror(errno));
  size_t off = 0;
  while (off < text.size()) {
    const ssize_t n = ::write(fd, text.data() + off, text.size() - off);
    if (n <= 0) {
      const std::string m = std::strerror(errno);
      ::close(fd);
      ::unlink(tmp.c_str());
      return fail("write failed for " + tmp + ": " + m);
    }
    off += static_cast<size_t>(n);
  }
  if (::fsync(fd) != 0) {
    const std::string m = std::strerror(errno);
    ::close(fd);
    ::unlink(tmp.c_str());
    return fail("fsync failed for " + tmp + ": " + m);
  }
  ::close(fd);
  std::error_code ec;
  if (keepBackup && fs::exists(path, ec)) {
    fs::copy_file(path, path + ".bak", fs::copy_options::overwrite_existing, ec);  // best effort
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    ::unlink(tmp.c_str());
    return fail("cannot replace " + path + ": " + ec.message());
  }
  const std::string dir = fs::path(path).has_parent_path() ? fs::path(path).parent_path().string() : ".";
  const int dfd = ::open(dir.c_str(), O_RDONLY);
  if (dfd >= 0) {
    ::fsync(dfd);
    ::close(dfd);
  }
  return true;
}

}  // namespace pedal
