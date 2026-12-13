#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#include "model.hpp"
#include "web/util.hpp"

namespace rpp::web {

struct ArchiveMeta {
  std::string name;
  std::uint64_t size = 0;
};

struct UploadMeta {
  std::string id;
  fs::path root;  // configured upload directory (not serialized)
  std::time_t created = 0;
  std::vector<ArchiveMeta> archives;
  std::string status = "uploaded";  // uploaded | extracting | ready | failed | published
  std::string error;
  std::uint64_t bytes = 0;
  std::size_t files = 0;
  // Optional publish target pinned by a selective sync ("repo|codename|component")
  // and the config job that produced the upload.
  std::string target;
  std::string sync;

  fs::path dir() const;
  fs::path content_dir() const;
};

fs::path upload_root(const WebConfig& web);
bool ensure_upload_root(const WebConfig& web, std::string* error);
std::string make_upload_dir(const WebConfig& web, std::string* error);
UploadMeta read_meta(const fs::path& dir);
bool write_meta(const UploadMeta& meta);
std::vector<UploadMeta> list_uploads(const WebConfig& web);
void cleanup_uploads(const WebConfig& web, const JobManager& jobs);

// Extract every uploaded archive below <upload>/content, copy loose .deb/.dsc/
// .changes/... artifacts as-is, and update the meta file.  Intended to run
// inside a JobManager worker.
void extract_upload(UploadMeta& meta, const WebConfig& web, Job& job);

std::uint64_t directory_bytes(const fs::path& dir);

}  // namespace rpp::web
