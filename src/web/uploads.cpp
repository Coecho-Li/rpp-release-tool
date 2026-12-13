#include "uploads.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <sstream>

#include <toml++/toml.hpp>

#include "archive_util.hpp"
#include "config.hpp"
#include "version.hpp"

namespace rpp::web {
namespace {

std::string quote(const std::string& s) {
  std::string out = "\"";
  for (char c : s) {
    switch (c) {
      case '\\': out += "\\\\"; break;
      case '"': out += "\\\""; break;
      case '\n': out += "\\n"; break;
      case '\t': out += "\\t"; break;
      default: out.push_back(c);
    }
  }
  out += '"';
  return out;
}

bool valid_id(const std::string& id) {
  if (id.empty() || id.size() > 64) return false;
  for (char c : id) {
    if (!(c >= '0' && c <= '9') && !(c >= 'a' && c <= 'f') && c != '-') return false;
  }
  return true;
}

}  // namespace

fs::path UploadMeta::dir() const { return root.empty() ? (upload_root(WebConfig{}) / id) : (root / id); }

fs::path UploadMeta::content_dir() const { return dir() / "content"; }

fs::path upload_root(const WebConfig& web) {
  return web.upload_dir.empty() ? default_upload_dir() : web.upload_dir;
}

bool ensure_upload_root(const WebConfig& web, std::string* error) {
  std::error_code ec;
  fs::path root = upload_root(web);
  fs::create_directories(root, ec);
  if (ec) {
    if (error) *error = "cannot create " + root.string() + ": " + ec.message();
    return false;
  }
  fs::permissions(root, fs::perms::owner_all, fs::perm_options::replace, ec);
  fs::create_directories(root / ".incoming", ec);
  if (ec) {
    if (error) *error = "cannot create " + (root / ".incoming").string() + ": " + ec.message();
    return false;
  }
  return true;
}

std::string make_upload_dir(const WebConfig& web, std::string* error) {
  std::error_code ec;
  fs::path root = upload_root(web);
  for (int attempt = 0; attempt < 20; ++attempt) {
    std::string id = random_id(8);
    fs::path dir = root / id;
    if (fs::create_directory(dir, ec)) {
      fs::permissions(dir, fs::perms::owner_all, fs::perm_options::replace, ec);
      return id;
    }
    if (ec) {
      if (error) *error = "cannot create upload directory: " + ec.message();
      return {};
    }
  }
  if (error) *error = "cannot allocate a unique upload directory";
  return {};
}

UploadMeta read_meta(const fs::path& dir) {
  UploadMeta m;
  m.id = dir.filename().string();
  m.root = dir.parent_path();
  std::error_code ec;
  fs::path file = dir / "meta.toml";
  if (!fs::exists(file, ec)) return m;
  try {
    toml::table t = toml::parse_file(file.string());
    if (auto v = t["id"].value<std::string>()) m.id = *v;
    if (auto v = t["created"].value<int64_t>()) m.created = static_cast<std::time_t>(*v);
    if (auto v = t["status"].value<std::string>()) m.status = *v;
    if (auto v = t["error"].value<std::string>()) m.error = *v;
    if (auto v = t["bytes"].value<int64_t>()) m.bytes = static_cast<std::uint64_t>(*v);
    if (auto v = t["files"].value<int64_t>()) m.files = static_cast<std::size_t>(*v);
    if (auto v = t["target"].value<std::string>()) m.target = *v;
    if (auto v = t["sync"].value<std::string>()) m.sync = *v;
    if (const toml::array* arr = t["archive"].as_array()) {
      for (auto&& node : *arr) {
        if (const toml::table* a = node.as_table()) {
          ArchiveMeta am;
          if (auto v = (*a)["name"].value<std::string>()) am.name = *v;
          if (auto v = (*a)["size"].value<int64_t>()) am.size = static_cast<std::uint64_t>(*v);
          m.archives.push_back(std::move(am));
        }
      }
    }
  } catch (const std::exception& e) {
    m.error = std::string("cannot read meta.toml: ") + e.what();
  }
  if (m.created == 0) {
    auto t = fs::last_write_time(dir, ec);
    if (!ec) {
      auto sctp = std::chrono::time_point_cast<std::chrono::system_clock::duration>(
          t - fs::file_time_type::clock::now() + std::chrono::system_clock::now());
      m.created = std::chrono::system_clock::to_time_t(sctp);
    }
  }
  return m;
}

bool write_meta(const UploadMeta& meta) {
  toml::table t;
  t.insert("id", meta.id);
  t.insert("created", static_cast<int64_t>(meta.created));
  t.insert("status", meta.status);
  if (!meta.error.empty()) t.insert("error", meta.error);
  t.insert("bytes", static_cast<int64_t>(meta.bytes));
  t.insert("files", static_cast<int64_t>(meta.files));
  if (!meta.target.empty()) t.insert("target", meta.target);
  if (!meta.sync.empty()) t.insert("sync", meta.sync);
  toml::array arr;
  for (const auto& a : meta.archives) {
    toml::table at;
    at.insert("name", a.name);
    at.insert("size", static_cast<int64_t>(a.size));
    arr.push_back(std::move(at));
  }
  t.insert("archive", std::move(arr));

  fs::path file = meta.dir() / "meta.toml";
  fs::path tmp = file;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) return false;
    out << t;
    out.flush();
    if (!out) return false;
  }
  std::error_code ec;
  fs::rename(tmp, file, ec);
  if (ec) {
    fs::remove(tmp);
    return false;
  }
  return true;
}

std::vector<UploadMeta> list_uploads(const WebConfig& web) {
  std::vector<UploadMeta> out;
  std::error_code ec;
  fs::path root = upload_root(web);
  if (!fs::is_directory(root, ec)) return out;
  for (auto it = fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (!it->is_directory(ec)) continue;
    std::string id = it->path().filename().string();
    if (id.empty() || id[0] == '.') continue;
    if (!valid_id(id)) continue;
    UploadMeta m = read_meta(it->path());
    if (m.id.empty()) m.id = id;
    out.push_back(std::move(m));
  }
  std::sort(out.begin(), out.end(), [](const UploadMeta& a, const UploadMeta& b) {
    if (a.created != b.created) return a.created > b.created;
    return a.id > b.id;
  });
  return out;
}

std::uint64_t directory_bytes(const fs::path& dir) {
  std::uint64_t total = 0;
  std::error_code ec;
  for (auto it = fs::recursive_directory_iterator(
           dir, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (!it->is_regular_file(ec)) continue;
    auto sz = it->file_size(ec);
    if (!ec) total += sz;
  }
  return total;
}

void cleanup_uploads(const WebConfig& web, const JobManager& jobs) {
  std::error_code ec;
  fs::path root = upload_root(web);
  if (!fs::is_directory(root, ec)) return;
  const std::time_t now = std::time(nullptr);
  std::vector<UploadMeta> uploads;

  for (auto it = fs::directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::directory_iterator(); it.increment(ec)) {
    if (!it->is_directory(ec)) continue;
    std::string id = it->path().filename().string();
    if (id == ".incoming") {
      // Abandoned multipart uploads: older than one day.
      for (auto jt = fs::directory_iterator(it->path(),
                                            fs::directory_options::skip_permission_denied, ec);
           !ec && jt != fs::directory_iterator(); jt.increment(ec)) {
        auto t = fs::last_write_time(jt->path(), ec);
        if (ec) continue;
        auto age = fs::file_time_type::clock::now() - t;
        if (age > std::chrono::hours(24)) fs::remove_all(jt->path(), ec);
      }
      continue;
    }
    UploadMeta m = read_meta(it->path());
    if (m.id.empty()) m.id = id;
    // Never delete an upload that still has an active job.
    if (jobs.running_for("/uploads/" + m.id)) continue;
    if (m.status == "extracting") {
      // Left over from a crashed or killed process: make it visible as failed
      // instead of keeping it around forever.
      m.status = "failed";
      m.error = "extraction interrupted";
      write_meta(m);
    } else if (m.status == "syncing") {
      m.status = "failed";
      m.error = "sync interrupted";
      write_meta(m);
    }
    uploads.push_back(std::move(m));
  }

  std::sort(uploads.begin(), uploads.end(), [](const UploadMeta& a, const UploadMeta& b) {
    return a.created < b.created;
  });

  std::uint64_t total = 0;
  for (const auto& m : uploads) total += directory_bytes(m.dir());
  const std::uint64_t max_total =
      static_cast<std::uint64_t>(std::max(0, web.max_total_mb)) * 1024ull * 1024ull;

  for (const auto& m : uploads) {
    const bool too_old =
        web.retention_days > 0 && now - m.created > static_cast<std::time_t>(web.retention_days) * 86400;
    const bool too_big = max_total > 0 && total > max_total;
    if (too_old || too_big) {
      std::uint64_t bytes = directory_bytes(m.dir());
      fs::remove_all(m.dir(), ec);
      if (!ec) total = bytes > total ? 0 : total - bytes;
    }
  }
}

void extract_upload(UploadMeta& meta, const WebConfig& web, Job& job) {
  job.set_result_url("/uploads/" + meta.id);
  job.append_log("extracting " + std::to_string(meta.archives.size()) + " archive(s)\n");
  job.set_progress(5);
  meta.status = "extracting";
  meta.error.clear();
  write_meta(meta);

  fs::path content = meta.content_dir();
  std::error_code ec;
  fs::remove_all(content, ec);

  ExtractLimits limits;
  limits.max_bytes = static_cast<std::uint64_t>(std::max(1, web.max_extract_mb)) * 1024ull * 1024ull;
  limits.max_files = static_cast<std::size_t>(std::max(1, web.max_files));

  std::vector<fs::path> archives;
  for (const auto& a : meta.archives) {
    fs::path p = meta.dir() / sanitize_filename(a.name);
    if (fs::is_regular_file(p, ec)) archives.push_back(p);
  }
  if (archives.empty()) {
    meta.status = "failed";
    meta.error = "no uploaded archive found";
    write_meta(meta);
    job.append_log(meta.error + "\n");
    job.finish({}, meta.error);
    return;
  }

  UnpackResult r = unpack_archives(archives, content, limits, web.nested_depth);
  for (const auto& line : r.log) job.append_log(line + "\n");
  job.set_progress(r.ok ? 90 : 50);
  if (!r.ok) {
    meta.status = "failed";
    meta.error = r.error;
    write_meta(meta);
    // Never leave half-extracted content behind: it would be scanned as if it
    // were a valid upload on the next page load.
    fs::remove_all(content, ec);
    job.append_log("failed: " + r.error + "\n");
    job.finish({}, r.error);
    return;
  }
  meta.status = "ready";
  meta.bytes = r.bytes;
  meta.files = r.files;
  meta.error.clear();
  write_meta(meta);
  job.append_log("ready: " + std::to_string(r.files) + " file(s), " + human_bytes(r.bytes) + "\n");
  job.finish("/uploads/" + meta.id);
}

}  // namespace rpp::web
