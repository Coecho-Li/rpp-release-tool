#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace rpp {

namespace fs = std::filesystem;

struct ExtractLimits {
  std::uint64_t max_bytes = 8ull * 1024 * 1024 * 1024;
  std::size_t max_files = 100000;
  std::size_t max_path = 4096;
};

struct ExtractResult {
  bool ok = false;
  std::string error;
  std::uint64_t bytes = 0;
  std::size_t files = 0;
  std::size_t dirs = 0;
};

// Extract one tar/tar.gz/tar.xz/tar.zst/zip archive below `dest`.  Absolute
// paths, "..", symlinks, hardlinks, device nodes, duplicate entries and sparse
// files are rejected.  Directories are created 0700 and files 0600.
ExtractResult extract_archive(const fs::path& archive, const fs::path& dest,
                              const ExtractLimits& limits);

// True when libarchive recognizes the file as a tar or zip archive.
bool is_supported_archive(const fs::path& path);

// True for Debian source tarballs that must stay next to their .dsc instead of
// being expanded as an upload container.
bool is_debian_source_tarball(const std::string& filename);

struct UnpackResult {
  bool ok = false;
  std::string error;
  std::uint64_t bytes = 0;
  std::size_t files = 0;
  std::size_t dirs = 0;
  std::vector<std::string> log;
};

// Extract every archive into its own subdirectory below `dest`, optionally
// expanding nested archives up to `nested_depth` levels.  Debian .orig.tar.* /
// .debian.tar.* files are never expanded.
UnpackResult unpack_archives(const std::vector<fs::path>& archives, const fs::path& dest,
                             const ExtractLimits& limits, int nested_depth);

}  // namespace rpp
