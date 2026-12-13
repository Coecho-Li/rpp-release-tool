#include "stage.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <chrono>
#include <cstdlib>
#include <map>
#include <set>
#include <sstream>
#include <vector>

#if defined(__linux__)
#include <linux/fs.h>
#include <sys/ioctl.h>
#endif

#include "config.hpp"
#include "i18n.hpp"
#include "scan.hpp"

namespace rpp {
namespace {

std::string env(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : std::string{};
}

bool clone_file(const fs::path& src, const fs::path& dst, std::string* err) {
#if defined(__linux__) && defined(FICLONE)
  int in = ::open(src.c_str(), O_RDONLY | O_CLOEXEC);
  if (in >= 0) {
    int out = ::open(dst.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
    if (out >= 0) {
      int rc = ::ioctl(out, FICLONE, in);
      ::close(out);
      ::close(in);
      if (rc == 0) return true;
      std::error_code ec;
      fs::remove(dst, ec);
    } else {
      ::close(in);
    }
  }
#endif
  std::error_code ec;
  fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
  if (ec) {
    if (err) *err = trf("stage.copy_failed", src.string(), dst.string(), ec.message());
    return false;
  }
  return true;
}

void add_file(std::vector<fs::path>& files, std::set<std::string>& seen, const fs::path& p) {
  if (p.empty()) return;
  std::string key = p.lexically_normal().string();
  if (!seen.insert(key).second) return;
  files.push_back(p);
}

// Remove snapshots left behind by a crashed/killed run.  Only entries older
// than a week are touched so a concurrent instance is never disturbed.
void prune_stage_root(const fs::path& base) {
  std::error_code ec;
  auto now = fs::file_time_type::clock::now();
  for (auto& e : fs::directory_iterator(base, fs::directory_options::skip_permission_denied, ec)) {
    if (!e.is_directory(ec)) continue;
    if (e.path().filename().string().rfind("run-", 0) != 0) continue;
    std::error_code te;
    auto ts = fs::last_write_time(e.path(), te);
    if (te) continue;
    if (now - ts > std::chrono::hours(24 * 7)) fs::remove_all(e.path(), ec);
  }
}

}  // namespace

fs::path default_cache_root() {
  if (auto e = env("RPP_RELEASE_CACHE"); !e.empty()) return expand_user(e);
  std::string xdg = env("XDG_CACHE_HOME");
  fs::path base = xdg.empty() ? expand_user("~/.cache") : fs::path(xdg);
  return base / "rpp-release-tool";
}

fs::path default_stage_root() {
  if (auto e = env("RPP_RELEASE_STAGE"); !e.empty()) return expand_user(e);
  return default_cache_root() / "stage";
}

StageResult stage_artifacts(const Artifacts& art, const fs::path& root) {
  StageResult r;
  if (art.dscs.empty() && art.debs.empty() && art.changes.empty()) {
    r.error = tr("stage.nothing");
    return r;
  }

  std::vector<fs::path> files;
  std::set<std::string> seen;

  // A .changes upload is all-or-nothing for `reprepro include`, but only the
  // files the build record actually lists belong in the snapshot.  Copying
  // every regular file from the artifact directories breaks release bundles
  // that ship per-package helper files with identical names (e.g. two
  // `changelog` files next to the amd64/arm64 .debs): flattening them would
  // abort with a spurious name conflict.  Resolve each referenced basename
  // against the .changes directory first, then against every scanned artifact
  // directory, so recursive/bundled layouts keep working.
  if (!art.changes.empty()) {
    std::set<fs::path> dirs;
    for (const auto& d : art.dscs) dirs.insert(d.path.parent_path());
    for (const auto& d : art.debs) dirs.insert(d.path.parent_path());
    for (const auto& p : art.changes) dirs.insert(p.parent_path());
    for (const auto& p : art.buildinfos) dirs.insert(p.parent_path());
    for (const auto& p : art.detached_sigs) dirs.insert(p.parent_path());

    std::map<std::string, std::vector<fs::path>> index;
    std::error_code ec;
    for (const auto& d : dirs) {
      for (auto& e : fs::directory_iterator(d, fs::directory_options::skip_permission_denied, ec)) {
        if (e.is_regular_file(ec)) index[e.path().filename().string()].push_back(e.path());
      }
    }

    // Returns the referenced file, an empty path on ambiguity.  A missing file
    // falls back to `<control dir>/<name>` so the regular-file check below
    // reports it with a path the user recognises.
    auto resolve = [&](const fs::path& base_dir, const std::string& name) -> fs::path {
      std::error_code le;
      fs::path local = base_dir / name;
      if (fs::is_regular_file(local, le)) return local;
      auto it = index.find(name);
      if (it == index.end() || it->second.empty()) return local;
      if (it->second.size() == 1) return it->second.front();
      return {};
    };

    auto add_control = [&](const fs::path& p, bool* ambiguous) {
      add_file(files, seen, p);
      for (const auto& f : parse_dsc(p).files) {
        fs::path q = resolve(p.parent_path(), f.name);
        if (q.empty()) {
          r.error = trf("stage.duplicate", f.name, (p.parent_path() / f.name).string(),
                        index[f.name].front().string());
          *ambiguous = true;
          return;
        }
        add_file(files, seen, q);
      }
    };

    bool ambiguous = false;
    for (const auto& c : art.changes) {
      add_control(c, &ambiguous);
      if (ambiguous) return r;
    }
    for (const auto& d : art.dscs) {
      add_control(d.path, &ambiguous);
      if (ambiguous) return r;
    }
    for (const auto& d : art.debs) add_file(files, seen, d.path);
    for (const auto& p : art.buildinfos) add_file(files, seen, p);

    // Detached signatures are optional; stage only those that sign a file in
    // this snapshot so two unrelated `foo.asc` files cannot collide.
    std::set<std::string> staged_names;
    for (const auto& p : files) staged_names.insert(p.filename().string());
    for (const auto& p : art.detached_sigs) {
      if (staged_names.count(p.stem().string())) add_file(files, seen, p);
    }
  } else {
    for (const auto& d : art.dscs) {
      add_file(files, seen, d.path);
      // Tarballs referenced by the .dsc must sit next to the staged .dsc.
      for (const auto& f : d.files) {
        fs::path p = d.path.parent_path() / f.name;
        std::error_code ec;
        if (fs::exists(p, ec)) add_file(files, seen, p);
      }
    }
    for (const auto& d : art.debs) add_file(files, seen, d.path);
    for (const auto& p : art.buildinfos) add_file(files, seen, p);
    for (const auto& p : art.detached_sigs) add_file(files, seen, p);
  }

  if (files.empty()) {
    r.error = tr("stage.nothing");
    return r;
  }
  // Flattening must not silently overwrite one artifact with another.
  std::map<std::string, fs::path> by_name;
  for (const auto& p : files) {
    auto name = p.filename().string();
    auto [it, inserted] = by_name.emplace(name, p);
    if (!inserted && it->second != p) {
      r.error = trf("stage.duplicate", name, it->second.string(), p.string());
      return r;
    }
  }
  for (const auto& p : files) {
    std::error_code ec;
    if (!fs::is_regular_file(p, ec)) {
      r.error = trf("stage.missing", p.string());
      return r;
    }
  }

  fs::path base = root.empty() ? default_stage_root() : root;
  std::error_code ec;
  fs::create_directories(base, ec);
  if (ec) {
    r.error = trf("stage.mkdir_failed", base.string(), ec.message());
    return r;
  }
  prune_stage_root(base);
  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path dir = base / ("run-" + std::to_string(::getpid()) + "-" + std::to_string(stamp));
  fs::create_directories(dir, ec);
  if (ec) {
    r.error = trf("stage.mkdir_failed", dir.string(), ec.message());
    return r;
  }

  for (const auto& src : files) {
    fs::path dst = dir / src.filename();
    std::string err;
    std::uint64_t before = fs::file_size(src, ec);
    if (!clone_file(src, dst, &err)) {
      fs::remove_all(dir);
      r.error = err.empty() ? trf("stage.copy_failed", src.string(), dst.string(), "?") : err;
      return r;
    }
    if (ec || fs::file_size(dst, ec) != before) {
      fs::remove_all(dir);
      r.error = trf("stage.size_mismatch", src.string());
      return r;
    }
    ++r.copied;
  }

  Artifacts out = art;
  out.dir = dir;
  for (auto& d : out.dscs) d.path = dir / d.path.filename();
  for (auto& d : out.debs) d.path = dir / d.path.filename();
  for (auto& p : out.buildinfos) p = dir / p.filename();
  for (auto& p : out.detached_sigs) p = dir / p.filename();
  for (auto& p : out.changes) p = dir / p.filename();

  r.ok = true;
  r.dir = dir;
  r.art = std::move(out);
  return r;
}

void cleanup_stage(const fs::path& dir) {
  if (dir.empty()) return;
  std::error_code ec;
  fs::remove_all(dir, ec);
}

}  // namespace rpp
