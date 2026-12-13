#include "scan.hpp"

#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>

#include "exec.hpp"
#include "i18n.hpp"
#include "stage.hpp"

namespace rpp {
namespace {

struct Stanza {
  std::map<std::string, std::string> fields;
};

Stanza parse_rfc822(std::istream& in, bool stop_at_signature = false) {
  Stanza st;
  std::string line, last_key;
  bool in_signed_body = true;
  bool saw_begin = false;
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.rfind("-----BEGIN PGP SIGNED MESSAGE", 0) == 0) {
      saw_begin = true;
      in_signed_body = false;
      continue;
    }
    if (stop_at_signature && line.rfind("-----BEGIN PGP SIGNATURE", 0) == 0) break;
    if (saw_begin && !in_signed_body) {
      if (line.empty()) in_signed_body = true;
      continue;
    }
    if (line.empty()) {
      if (!st.fields.empty()) break;  // only the first stanza matters
      continue;
    }
    if (line[0] == ' ' || line[0] == '\t') {
      if (!last_key.empty()) st.fields[last_key] += "\n" + line.substr(1);
      continue;
    }
    auto c = line.find(':');
    if (c == std::string::npos) continue;
    last_key = line.substr(0, c);
    std::string val = line.substr(c + 1);
    while (!val.empty() && (val.front() == ' ' || val.front() == '\t')) val.erase(0, 1);
    st.fields[last_key] = val;
  }
  return st;
}

std::uint64_t to_u64(const std::string& s) {
  std::uint64_t v = 0;
  for (char c : s) {
    if (c < '0' || c > '9') return 0;
    v = v * 10 + static_cast<std::uint64_t>(c - '0');
  }
  return v;
}

// ---- binary metadata cache ------------------------------------------------
// Reading a .deb costs one dpkg-deb process.  A repository bundle easily holds
// dozens of architectures and rescans happen every time the package-set
// selector or the directory changes, so the control fields are cached on disk.
// Only the control stanza is ever kept: payloads are never read into memory.

struct CachedDeb {
  std::uint64_t size = 0;
  std::int64_t mtime = 0;
  DebInfo info;
};

using DebCache = std::map<std::string, CachedDeb>;

std::int64_t file_mtime_count(const fs::path& p) {
  std::error_code ec;
  auto t = fs::last_write_time(p, ec);
  if (ec) return 0;
  return static_cast<std::int64_t>(t.time_since_epoch().count());
}

std::string escape_field(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) {
    switch (c) {
      case '%': out += "%25"; break;
      case '\t': out += "%09"; break;
      case '\n': out += "%0A"; break;
      case '\r': out += "%0D"; break;
      default: out.push_back(c);
    }
  }
  return out;
}

std::string unescape_field(const std::string& s) {
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  std::string out;
  out.reserve(s.size());
  for (std::size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size()) {
      int h = hex(s[i + 1]);
      int l = hex(s[i + 2]);
      if (h >= 0 && l >= 0) {
        out.push_back(static_cast<char>(h * 16 + l));
        i += 2;
        continue;
      }
    }
    out.push_back(s[i]);
  }
  return out;
}

DebCache load_deb_cache(const fs::path& file) {
  DebCache c;
  std::ifstream in(file);
  if (!in) return c;
  std::string line;
  bool header = false;
  while (std::getline(in, line)) {
    if (line.empty()) continue;
    if (line[0] == '#') {
      header = line.find("v1") != std::string::npos;
      continue;
    }
    if (!header) continue;
    std::vector<std::string> f;
    std::size_t start = 0;
    while (true) {
      auto tab = line.find('\t', start);
      f.push_back(line.substr(start, tab == std::string::npos ? std::string::npos : tab - start));
      if (tab == std::string::npos) break;
      start = tab + 1;
    }
    if (f.size() != 10) continue;
    CachedDeb e;
    e.size = to_u64(f[1]);
    e.mtime = std::strtoll(f[2].c_str(), nullptr, 10);
    e.info.package = unescape_field(f[3]);
    e.info.version = unescape_field(f[4]);
    e.info.arch = unescape_field(f[5]);
    e.info.source = unescape_field(f[6]);
    e.info.section = unescape_field(f[7]);
    e.info.priority = unescape_field(f[8]);
    e.info.depends = unescape_field(f[9]);
    c.emplace(unescape_field(f[0]), std::move(e));
  }
  return c;
}

void save_deb_cache(const fs::path& file, const DebCache& cache) {
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  // Drop entries whose file disappeared so the index cannot grow forever.
  DebCache keep;
  for (const auto& [k, v] : cache) {
    if (fs::exists(k, ec)) keep.emplace(k, v);
  }
  auto tmp = fs::path(file.string() + ".tmp." + std::to_string(::getpid()));
  {
    std::ofstream out(tmp, std::ios::trunc);
    if (!out) return;
    out << "# rpp deb metadata cache v1\n";
    for (const auto& [k, e] : keep) {
      out << escape_field(k) << '\t' << e.size << '\t' << e.mtime << '\t'
          << escape_field(e.info.package) << '\t' << escape_field(e.info.version) << '\t'
          << escape_field(e.info.arch) << '\t' << escape_field(e.info.source) << '\t'
          << escape_field(e.info.section) << '\t' << escape_field(e.info.priority) << '\t'
          << escape_field(e.info.depends) << '\n';
    }
  }
  fs::rename(tmp, file, ec);
  if (ec) fs::remove(tmp, ec);
}

DebInfo read_deb_cached(const fs::path& path, DebCache& cache) {
  std::error_code ec;
  auto size = static_cast<std::uint64_t>(fs::file_size(path, ec));
  if (ec) size = 0;
  auto mtime = file_mtime_count(path);
  auto key = path.lexically_normal().string();
  auto it = cache.find(key);
  if (it != cache.end() && it->second.size == size && it->second.mtime == mtime &&
      !it->second.info.package.empty()) {
    DebInfo d = it->second.info;
    d.path = path;
    return d;
  }
  DebInfo d = read_deb(path);
  if (!d.package.empty() && !d.version.empty()) {
    cache[key] = CachedDeb{size, mtime, d};
  }
  return d;
}

}  // namespace

std::vector<std::string> split_words(const std::string& s) {
  std::vector<std::string> out;
  std::istringstream is(s);
  std::string w;
  while (is >> w) out.push_back(w);
  return out;
}

std::string strip_source_version(const std::string& s) {
  auto sp = s.find(" (");
  return sp == std::string::npos ? s : s.substr(0, sp);
}

std::string dsc_source_name(const DscInfo& d) {
  auto s = d.field("Source");
  if (!s.empty()) return s;
  return d.field("Package");
}

std::string deb_source_name(const DebInfo& d) {
  if (!d.source.empty()) return strip_source_version(d.source);
  return d.package;
}

DscInfo parse_dsc(const fs::path& path) {
  DscInfo d;
  d.path = path;
  std::ifstream in(path);
  if (!in) return d;

  Stanza st = parse_rfc822(in, true);
  d.fields = st.fields;

  // Files / Checksums-Sha256 blocks are multi-line values in fields.
  auto merge = [&](const std::string& key, bool md5_side) {
    auto it = d.fields.find(key);
    if (it == d.fields.end()) return;
    std::istringstream is(it->second);
    std::string line;
    std::getline(is, line);  // first line is inline after the colon (usually empty)
    while (std::getline(is, line)) {
      std::istringstream ls(line);
      std::string a, sz;
      if (!(ls >> a >> sz)) continue;
      // .dsc lines are "md5 size filename"; .changes lines add section and
      // priority: "md5 size section priority filename".  The filename is
      // always the last token, so this works for both control files.
      std::vector<std::string> rest;
      std::string tok;
      while (ls >> tok) rest.push_back(tok);
      if (rest.empty()) continue;
      const std::string& name = rest.back();
      FileEntry* e = nullptr;
      for (auto& f : d.files) {
        if (f.name == name) e = &f;
      }
      if (!e) {
        d.files.push_back(FileEntry{name, 0, {}, {}});
        e = &d.files.back();
      }
      e->size = to_u64(sz);
      if (md5_side) e->md5 = a;
      else e->sha256 = a;
    }
  };
  d.has_files_block = d.fields.count("Files") != 0;
  d.has_sha256_block = d.fields.count("Checksums-Sha256") != 0;
  merge("Files", true);
  merge("Checksums-Sha256", false);

  // Order follows the Files block; entries only in Checksums-Sha256 go last.
  return d;
}

DebInfo read_deb(const fs::path& path) {
  DebInfo d;
  d.path = path;
  auto r = run_capture({"dpkg-deb", "-f", path.string()});
  if (r.exit_code != 0 || r.out.empty()) return d;
  std::istringstream is(r.out);
  Stanza st = parse_rfc822(is);
  auto get = [&](const char* k) -> std::string {
    auto it = st.fields.find(k);
    return it == st.fields.end() ? std::string{} : it->second;
  };
  d.package = get("Package");
  d.version = get("Version");
  d.arch = get("Architecture");
  d.source = get("Source");
  d.section = get("Section");
  d.priority = get("Priority");
  d.depends = get("Depends");
  return d;
}

Artifacts scan_dir(const fs::path& dir, int max_depth, bool use_cache) {
  Artifacts a;
  a.dir = dir;
  std::vector<fs::path> debs, dscs;
  std::error_code ec;

  auto visit = [&](const fs::path& p) {
    auto ext = p.extension().string();
    if (ext == ".deb") debs.push_back(p);
    else if (ext == ".dsc") dscs.push_back(p);
    else if (ext == ".changes") a.changes.push_back(p);
    else if (ext == ".buildinfo") a.buildinfos.push_back(p);
    else if (ext == ".asc" || ext == ".sig") a.detached_sigs.push_back(p);
  };

  if (max_depth == 1) {
    for (auto& e : fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, ec)) {
      if (!e.is_regular_file(ec)) continue;
      visit(e.path());
    }
  } else {
    // Release bundles keep one directory per extension (and a separate source
    // directory), so the scan has to look below the top level.  max_depth == 0
    // means unlimited; otherwise files deeper than max_depth are ignored.
    fs::recursive_directory_iterator it(
        dir, fs::directory_options::skip_permission_denied, ec);
    const fs::recursive_directory_iterator end;
    for (; it != end; it.increment(ec)) {
      if (ec) {
        ec.clear();
        continue;
      }
      std::error_code de;
      if (it->is_directory(de)) {
        // apply_fixes() quarantines duplicate/unsafe files in <root>/rejected/.
        // Never scan that directory again, otherwise a fix would immediately be
        // re-detected as a new duplicate.
        if (it.depth() == 0 && it->path().filename() == "rejected") {
          it.disable_recursion_pending();
          continue;
        }
        if (max_depth > 0 && it.depth() + 1 >= max_depth) it.disable_recursion_pending();
        continue;
      }
      if (!it->is_regular_file(de)) continue;
      if (max_depth > 0 && it.depth() >= max_depth) continue;
      visit(it->path());
    }
  }
  auto by_name = [](const fs::path& x, const fs::path& y) { return x < y; };
  std::sort(debs.begin(), debs.end(), by_name);
  std::sort(dscs.begin(), dscs.end(), by_name);
  std::sort(a.changes.begin(), a.changes.end(), by_name);
  std::sort(a.buildinfos.begin(), a.buildinfos.end(), by_name);
  std::sort(a.detached_sigs.begin(), a.detached_sigs.end(), by_name);

  for (auto& p : dscs) a.dscs.push_back(parse_dsc(p));

  DebCache cache;
  fs::path cache_file;
  if (use_cache) {
    cache_file = default_cache_root() / "deb-index.tsv";
    cache = load_deb_cache(cache_file);
  }
  for (auto& p : debs) {
    a.debs.push_back(use_cache ? read_deb_cached(p, cache) : read_deb(p));
  }
  if (use_cache) save_deb_cache(cache_file, cache);

  if (!a.debs.empty() && !a.dscs.empty()) a.scene = Scene::Both;
  else if (!a.debs.empty()) a.scene = Scene::BinaryOnly;
  else if (!a.dscs.empty()) a.scene = Scene::SourceOnly;
  else a.scene = Scene::Empty;
  return a;
}

namespace {

Scene scene_of(std::size_t dscs, std::size_t debs) {
  if (dscs && debs) return Scene::Both;
  if (debs) return Scene::BinaryOnly;
  if (dscs) return Scene::SourceOnly;
  return Scene::Empty;
}

}  // namespace

std::vector<PackageSet> group_artifacts(const Artifacts& art) {
  std::vector<PackageSet> sets;
  if (!art.changes.empty()) {
    // Include-based uploads are all-or-nothing; offer one opaque set.
    PackageSet all;
    all.source = tr("sources.changes_set");
    for (std::size_t i = 0; i < art.dscs.size(); ++i) all.dscs.push_back(i);
    for (std::size_t i = 0; i < art.debs.size(); ++i) all.debs.push_back(i);
    if (!all.dscs.empty() || !all.debs.empty()) sets.push_back(std::move(all));
    return sets;
  }

  // Key: (source name, version).  A directory may contain several versions of
  // the same source (e.g. an old upload next to a rebuild).
  std::map<std::pair<std::string, std::string>, PackageSet> by_key;
  for (std::size_t i = 0; i < art.dscs.size(); ++i) {
    const DscInfo& d = art.dscs[i];
    std::string src = dsc_source_name(d);
    if (src.empty()) src = d.path.stem().string();
    auto& s = by_key[{src, d.field("Version")}];
    s.source = src;
    s.version = d.field("Version");
    s.dscs.push_back(i);
  }
  for (std::size_t i = 0; i < art.debs.size(); ++i) {
    const DebInfo& d = art.debs[i];
    std::string src = deb_source_name(d);
    if (src.empty()) src = d.package;
    if (src.empty()) src = d.path.stem().string();
    auto& s = by_key[{src, d.version}];
    s.source = src;
    s.version = d.version;
    s.debs.push_back(i);
  }
  for (auto& [key, set] : by_key) {
    (void)key;
    sets.push_back(std::move(set));
  }
  std::sort(sets.begin(), sets.end(), [](const PackageSet& x, const PackageSet& y) {
    if (x.source != y.source) return x.source < y.source;
    return x.version < y.version;
  });
  return sets;
}

Artifacts select_artifacts(const Artifacts& art, const std::vector<PackageSet>& sets,
                           const std::vector<bool>& selected) {
  Artifacts out;
  out.dir = art.dir;
  bool all = true;
  for (std::size_t i = 0; i < sets.size(); ++i) {
    if (i >= selected.size() || !selected[i]) {
      all = false;
      continue;
    }
    for (std::size_t idx : sets[i].dscs) {
      if (idx < art.dscs.size()) out.dscs.push_back(art.dscs[idx]);
    }
    for (std::size_t idx : sets[i].debs) {
      if (idx < art.debs.size()) out.debs.push_back(art.debs[idx]);
    }
  }
  // Extra metadata belongs to the whole upload.  Keep it only when nothing was
  // filtered out, otherwise it would describe files that are no longer part of
  // the selection.
  if (all) {
    out.changes = art.changes;
    out.buildinfos = art.buildinfos;
    out.detached_sigs = art.detached_sigs;
  }
  out.scene = scene_of(out.dscs.size(), out.debs.size());
  return out;
}

}  // namespace rpp
