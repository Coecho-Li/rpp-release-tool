#include "archive_util.hpp"

#include <archive.h>
#include <archive_entry.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <set>
#include <sstream>

namespace rpp {
namespace {

struct Counters {
  std::uint64_t bytes = 0;
  std::size_t files = 0;
  std::size_t dirs = 0;
};

std::string errstr(archive* a) {
  const char* s = archive_error_string(a);
  return s ? std::string(s) : std::string("archive error");
}

bool format_ok(int fmt) {
  const int base = fmt & ARCHIVE_FORMAT_BASE_MASK;
  return base == ARCHIVE_FORMAT_TAR || base == ARCHIVE_FORMAT_ZIP;
}

bool safe_relative(const char* raw, const ExtractLimits& limits, fs::path* out,
                   std::string* error) {
  if (!raw || !*raw) {
    *error = "empty path in archive";
    return false;
  }
  std::string s(raw);
  if (s.size() > limits.max_path) {
    *error = "path too long in archive";
    return false;
  }
  if (s.find('\0') != std::string::npos || s.find('\\') != std::string::npos) {
    *error = "unsupported path in archive: " + s;
    return false;
  }
  if (s.front() == '/') {
    *error = "absolute path in archive: " + s;
    return false;
  }
  fs::path p;
  std::size_t depth = 0;
  for (const auto& part : fs::path(s)) {
    std::string c = part.string();
    if (c.empty() || c == ".") continue;
    if (c == "..") {
      *error = "path traversal in archive: " + s;
      return false;
    }
    if (++depth > 64) {
      *error = "path too deep in archive: " + s;
      return false;
    }
    p /= part;
  }
  if (p.empty()) {
    *error = "empty path in archive";
    return false;
  }
  *out = p;
  return true;
}

bool within(const fs::path& root, const fs::path& p) {
  auto rel = p.lexically_relative(root);
  if (rel.empty() || rel.is_absolute()) return false;
  const std::string native = rel.native();
  return native != ".." && native.rfind("../", 0) != 0 && native.rfind("..\\", 0) != 0;
}

bool write_all(int fd, const void* data, std::size_t len) {
  const char* p = static_cast<const char*>(data);
  while (len > 0) {
    ssize_t n = ::write(fd, p, len);
    if (n < 0) {
      if (errno == EINTR) continue;
      return false;
    }
    p += n;
    len -= static_cast<std::size_t>(n);
  }
  return true;
}

ExtractResult extract_one(const fs::path& archive, const fs::path& dest,
                          const ExtractLimits& limits, Counters& total) {
  ExtractResult r;
  struct archive* a = archive_read_new();
  if (!a) {
    r.error = "cannot allocate archive reader";
    return r;
  }
  archive_read_support_filter_all(a);
  archive_read_support_format_tar(a);
  archive_read_support_format_zip(a);

  if (archive_read_open_filename(a, archive.c_str(), 1 << 16) != ARCHIVE_OK) {
    r.error = errstr(a);
    archive_read_free(a);
    return r;
  }

  std::error_code ec;
  fs::create_directories(dest, ec);
  if (ec) {
    r.error = "cannot create extraction directory: " + ec.message();
    archive_read_free(a);
    return r;
  }
  fs::permissions(dest, fs::perms::owner_all, fs::perm_options::replace, ec);
  fs::path root = fs::weakly_canonical(dest, ec);
  if (ec) {
    r.error = "cannot resolve extraction directory: " + ec.message();
    archive_read_free(a);
    return r;
  }

  std::set<std::string> seen;
  archive_entry* entry = nullptr;
  while (true) {
    int rc = archive_read_next_header(a, &entry);
    if (rc == ARCHIVE_EOF) break;
    if (rc != ARCHIVE_OK && rc != ARCHIVE_WARN) {
      r.error = errstr(a);
      break;
    }
    if (!format_ok(archive_format(a))) {
      r.error = "unsupported archive format (only tar and zip are accepted)";
      break;
    }

    fs::path rel;
    if (!safe_relative(archive_entry_pathname(entry), limits, &rel, &r.error)) break;

    auto kind = archive_entry_filetype(entry);
    if (kind != AE_IFREG && kind != AE_IFDIR) {
      r.error = "refusing non-regular entry: " + rel.string();
      break;
    }
    if (archive_entry_hardlink(entry) != nullptr) {
      r.error = "refusing hardlink entry: " + rel.string();
      break;
    }
    if (archive_entry_sparse_count(entry) > 0) {
      r.error = "refusing sparse entry: " + rel.string();
      break;
    }

    fs::path target = root / rel;
    if (!within(root, target)) {
      r.error = "entry escapes extraction directory: " + rel.string();
      break;
    }

    if (kind == AE_IFDIR) {
      fs::create_directories(target, ec);
      if (ec) {
        r.error = "cannot create directory: " + ec.message();
        break;
      }
      fs::permissions(target, fs::perms::owner_all, fs::perm_options::replace, ec);
      ++total.dirs;
      ++r.dirs;
      continue;
    }

    if (total.files >= limits.max_files) {
      r.error = "too many files in archive (limit " + std::to_string(limits.max_files) + ")";
      break;
    }
    std::string key = rel.generic_string();
    if (!seen.insert(key).second) {
      r.error = "duplicate entry in archive: " + key;
      break;
    }

    fs::create_directories(target.parent_path(), ec);
    if (ec) {
      r.error = "cannot create parent directory: " + ec.message();
      break;
    }
    fs::permissions(target.parent_path(), fs::perms::owner_all, fs::perm_options::replace, ec);

    int fd = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) {
      r.error = "cannot create " + target.string() + ": " + std::strerror(errno);
      break;
    }

    std::uint64_t written = 0;
    bool failed = false;
    const void* block = nullptr;
    std::size_t block_size = 0;
    la_int64_t offset = 0;
    while (true) {
      int dr = archive_read_data_block(a, &block, &block_size, &offset);
      if (dr == ARCHIVE_EOF) break;
      if (dr != ARCHIVE_OK) {
        r.error = errstr(a);
        failed = true;
        break;
      }
      if (total.bytes + written + block_size > limits.max_bytes) {
        r.error = "archive exceeds the configured size limit";
        failed = true;
        break;
      }
      if (!write_all(fd, block, block_size)) {
        r.error = std::string("write failed: ") + std::strerror(errno);
        failed = true;
        break;
      }
      written += block_size;
    }
    if (::close(fd) != 0 && !failed) {
      r.error = std::string("close failed: ") + std::strerror(errno);
      failed = true;
    }
    if (failed) break;

    fs::permissions(target, fs::perms::owner_read | fs::perms::owner_write,
                    fs::perm_options::replace, ec);
    total.bytes += written;
    total.files += 1;
    r.bytes += written;
    r.files += 1;
  }

  archive_read_close(a);
  archive_read_free(a);
  r.ok = r.error.empty();
  if (r.ok) {
    r.bytes = total.bytes;
    r.files = total.files;
    r.dirs = total.dirs;
  }
  return r;
}

// Expand archives found inside `dir`.  `levels` is how many additional nesting
// levels are allowed below the already extracted directory.
void expand_nested(const fs::path& dir, int levels, const ExtractLimits& limits,
                   Counters& total, std::vector<std::string>& log, std::string* error,
                   std::set<std::string>& processed) {
  if (levels <= 0 || !error->empty()) return;
  std::vector<fs::path> archives;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(
           dir, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    std::string name = it->path().filename().string();
    if (is_debian_source_tarball(name)) continue;
    if (!is_supported_archive(it->path())) continue;
    archives.push_back(it->path());
  }
  for (const auto& nested : archives) {
    if (!error->empty()) return;
    if (total.files >= limits.max_files) {
      *error = "nested archive limit exceeded";
      return;
    }
    std::string key = nested.string();
    if (!processed.insert(key).second) continue;
    fs::path next = nested.parent_path() / (nested.filename().string() + ".d");
    int n = 1;
    while (fs::exists(next, ec)) {
      next = nested.parent_path() /
             (nested.filename().string() + "." + std::to_string(n++) + ".d");
    }
    ExtractResult nr = extract_one(nested, next, limits, total);
    log.push_back("nested " + nested.filename().string() + " -> " +
                  next.filename().string() + (nr.ok ? " (ok)" : " (failed: " + nr.error + ")"));
    if (!nr.ok) {
      *error = nested.filename().string() + ": " + nr.error;
      return;
    }
    expand_nested(next, levels - 1, limits, total, log, error, processed);
  }
}

// Debian artifacts that are uploaded directly instead of inside a container
// archive.  They are copied verbatim so that scan/check work on them as if the
// user had dropped them into a directory.
bool is_loose_artifact(const std::string& name) {
  static const char* kExts[] = {".deb", ".udeb", ".ddeb", ".dsc", ".changes", ".buildinfo"};
  for (const char* ext : kExts) {
    std::size_t n = std::strlen(ext);
    if (name.size() > n && name.compare(name.size() - n, n, ext) == 0) return true;
  }
  return is_debian_source_tarball(name);
}

bool copy_loose(const fs::path& src, const fs::path& dest, const ExtractLimits& limits,
                Counters& total, std::string* error) {
  if (total.files >= limits.max_files) {
    *error = "too many files in upload (limit " + std::to_string(limits.max_files) + ")";
    return false;
  }
  int in = ::open(src.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
  if (in < 0) {
    *error = "cannot open " + src.filename().string() + ": " + std::strerror(errno);
    return false;
  }
  struct stat st{};
  if (::fstat(in, &st) != 0 || !S_ISREG(st.st_mode)) {
    ::close(in);
    *error = "refusing non-regular upload: " + src.filename().string();
    return false;
  }
  std::error_code ec;
  fs::create_directories(dest.parent_path(), ec);
  if (ec) {
    ::close(in);
    *error = "cannot create upload directory: " + ec.message();
    return false;
  }
  int out = ::open(dest.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (out < 0) {
    ::close(in);
    *error = "cannot create " + dest.string() + ": " + std::strerror(errno);
    return false;
  }
  char buf[1 << 16];
  std::uint64_t written = 0;
  bool failed = false;
  while (true) {
    ssize_t n = ::read(in, buf, sizeof(buf));
    if (n < 0) {
      if (errno == EINTR) continue;
      *error = std::string("read failed: ") + std::strerror(errno);
      failed = true;
      break;
    }
    if (n == 0) break;
    if (total.bytes + written + static_cast<std::uint64_t>(n) > limits.max_bytes) {
      *error = "upload exceeds the configured size limit";
      failed = true;
      break;
    }
    if (!write_all(out, buf, static_cast<std::size_t>(n))) {
      *error = std::string("write failed: ") + std::strerror(errno);
      failed = true;
      break;
    }
    written += static_cast<std::uint64_t>(n);
  }
  ::close(in);
  if (::close(out) != 0 && !failed) {
    *error = std::string("close failed: ") + std::strerror(errno);
    failed = true;
  }
  if (failed) {
    ::unlink(dest.c_str());
    return false;
  }
  total.bytes += written;
  ++total.files;
  return true;
}

}  // namespace

ExtractResult extract_archive(const fs::path& archive, const fs::path& dest,
                              const ExtractLimits& limits) {
  Counters total;
  ExtractResult r = extract_one(archive, dest, limits, total);
  if (r.ok) {
    r.bytes = total.bytes;
    r.files = total.files;
    r.dirs = total.dirs;
  }
  return r;
}

bool is_supported_archive(const fs::path& path) {
  archive* a = archive_read_new();
  if (!a) return false;
  archive_read_support_filter_all(a);
  archive_read_support_format_tar(a);
  archive_read_support_format_zip(a);
  bool ok = false;
  if (archive_read_open_filename(a, path.c_str(), 1 << 16) == ARCHIVE_OK) {
    archive_entry* e = nullptr;
    if (archive_read_next_header(a, &e) == ARCHIVE_OK) ok = format_ok(archive_format(a));
    archive_read_close(a);
  }
  archive_read_free(a);
  return ok;
}

bool is_debian_source_tarball(const std::string& name) {
  return name.find(".orig.tar") != std::string::npos ||
         name.find(".debian.tar") != std::string::npos;
}

UnpackResult unpack_archives(const std::vector<fs::path>& archives, const fs::path& dest,
                             const ExtractLimits& limits, int nested_depth) {
  UnpackResult out;
  Counters total;
  std::error_code ec;
  fs::create_directories(dest, ec);
  if (ec) {
    out.error = "cannot create upload directory: " + ec.message();
    return out;
  }

  std::set<std::string> processed;
  std::size_t n = 0;
  for (const auto& archive : archives) {
    std::string name = archive.filename().string();
    if (is_loose_artifact(name)) {
      // A directly uploaded .deb/.dsc/.changes/... (or a Debian source tarball
      // that only makes sense next to its .dsc): keep it at the upload root.
      std::string copy_error;
      bool ok = copy_loose(archive, dest / name, limits, total, &copy_error);
      out.log.push_back(name + " -> " + (ok ? "copied as-is" : "failed: " + copy_error));
      if (!ok) {
        out.error = name + ": " + copy_error;
        return out;
      }
      continue;
    }
    fs::path sub = dest / ("archive-" + std::to_string(++n));
    ExtractResult r = extract_one(archive, sub, limits, total);
    out.log.push_back(name + " -> " + sub.filename().string() +
                      (r.ok ? " (ok)" : " (failed: " + r.error + ")"));
    if (!r.ok) {
      out.error = name + ": " + r.error;
      return out;
    }
    expand_nested(sub, nested_depth, limits, total, out.log, &out.error, processed);
    if (!out.error.empty()) return out;
  }
  out.ok = out.error.empty();
  out.bytes = total.bytes;
  out.files = total.files;
  out.dirs = total.dirs;
  return out;
}

}  // namespace rpp
