#include "smart.hpp"

#include "i18n.hpp"
#include <algorithm>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

#include "exec.hpp"
#include "reprepro_conf.hpp"
#include "version.hpp"

namespace rpp {
namespace {

bool contains(const std::vector<std::string>& v, const std::string& x) {
  return std::find(v.begin(), v.end(), x) != v.end();
}

std::string join(const std::vector<std::string>& v, const std::string& sep = " ") {
  std::string out;
  for (const auto& x : v) {
    if (!out.empty()) out += sep;
    out += x;
  }
  return out;
}

std::vector<std::string> change_distributions(const Artifacts& art) {
  std::vector<std::string> out;
  for (const auto& p : art.changes) {
    std::string raw = control_distribution(p);
    std::istringstream is(raw);
    std::string one;
    while (is >> one) out.push_back(one);
  }
  return out;
}

bool same_repo(const TargetCandidate& c, const UiState& st) {
  return !st.repo.empty() && c.repo == st.repo;
}

}  // namespace

std::string set_status_key(SetStatus s) {
  switch (s) {
    case SetStatus::Upgrade: return "upgrade";
    case SetStatus::New: return "new";
    case SetStatus::Downgrade: return "downgrade";
    default: return "same";
  }
}

std::vector<std::string> target_archs_for(const Repo& repo, const Distribution* dist) {
  if (dist && !dist->architectures.empty()) return dist->architectures;
  return repo.architectures;
}

std::vector<bool> default_set_selection(const std::vector<PackageSet>& sets,
                                        const std::vector<SetStatus>& status) {
  std::vector<bool> selected(sets.size(), false);
  for (std::size_t i = 0; i < sets.size(); ++i) {
    SetStatus s = i < status.size() ? status[i] : SetStatus::Same;
    selected[i] = s == SetStatus::Upgrade || s == SetStatus::New;
  }
  for (std::size_t i = 0; i < sets.size(); ++i) {
    if (!selected[i]) continue;
    for (std::size_t j = 0; j < sets.size(); ++j) {
      if (i == j || !selected[j]) continue;
      if (sets[i].source != sets[j].source) continue;
      if (deb_version_compare(sets[j].version, sets[i].version) > 0) {
        selected[i] = false;
        break;
      }
    }
  }
  return selected;
}

SetStatus classify_set(const RepoState& st, const Artifacts& art, const PackageSet& set,
                       const std::vector<std::string>& archs, std::string* repo_version) {
  bool missing = false;
  bool upgrade = false;
  bool downgrade = false;
  std::string found;

  auto check = [&](const std::string& pkg, const std::string& arch, const std::string& local_ver) {
    if (pkg.empty() || local_ver.empty()) return;
    if (!st.ok) {
      missing = true;
      return;
    }
    if (arch == "all") {
      bool any = false;
      for (const auto& a : archs) {
        if (a == "source" || a == "all") continue;
        auto it = st.index.find(pkg + "|" + a);
        if (it == st.index.end()) continue;
        any = true;
        if (found.empty()) found = it->second;
        int c = deb_version_compare(it->second, local_ver);
        if (c < 0) upgrade = true;
        else if (c > 0) downgrade = true;
        break;
      }
      if (!any) missing = true;
      return;
    }
    auto it = st.index.find(pkg + "|" + arch);
    if (it == st.index.end()) {
      missing = true;
      return;
    }
    if (found.empty()) found = it->second;
    int c = deb_version_compare(it->second, local_ver);
    if (c < 0) upgrade = true;
    else if (c > 0) downgrade = true;
  };

  for (std::size_t idx : set.dscs) {
    if (idx >= art.dscs.size()) continue;
    check(dsc_source_name(art.dscs[idx]), "source", art.dscs[idx].field("Version"));
  }
  for (std::size_t idx : set.debs) {
    if (idx >= art.debs.size()) continue;
    check(art.debs[idx].package, art.debs[idx].arch, art.debs[idx].version);
  }
  if (repo_version) *repo_version = found;
  if (missing) return SetStatus::New;
  if (upgrade) return SetStatus::Upgrade;
  if (downgrade) return SetStatus::Downgrade;
  return SetStatus::Same;
}

TargetInference infer_targets(const Config& cfg, const Artifacts& art, const UiState* previous) {
  TargetInference out;
  const std::vector<std::string> wanted_dists = change_distributions(art);

  for (std::size_t ri = 0; ri < cfg.repos.size(); ++ri) {
    const Repo& repo = cfg.repos[ri];
    if (repo.base.empty()) continue;
    RepoConf conf = parse_repo_conf(repo_conf_path(repo));
    if (!conf.ok || conf.distributions.empty()) continue;

    for (const auto& dist : conf.distributions) {
      std::vector<std::string> comps = dist.components;
      if (comps.empty()) comps.push_back(repo.component.empty() ? "main" : repo.component);
      const std::vector<std::string> archs = target_archs_for(repo, &dist);

      for (const auto& comp : comps) {
        TargetCandidate c;
        c.repo = repo.name;
        c.codename = dist.codename;
        c.component = comp;
        c.archs = archs;
        int score = 0;

        bool dist_match = wanted_dists.empty();
        bool dist_bad = false;
        if (!wanted_dists.empty()) {
          for (const auto& d : wanted_dists) {
            if (distribution_accepts(dist, d)) dist_match = true;
            else dist_bad = true;
          }
        }
        if (!wanted_dists.empty()) {
          if (dist_match) {
            score += 120;
            c.reasons.push_back("Distribution: " + join(wanted_dists, " "));
          }
          if (dist_bad) {
            score -= 200;
            c.reasons.push_back("Distribution mismatch");
          }
        }

        if (!art.dscs.empty()) {
          if (!archs.empty() && !contains(archs, "source")) {
            score -= 150;
            c.reasons.push_back("source architecture not enabled");
          } else {
            score += 10;
          }
        }
        for (const auto& d : art.debs) {
          if (!archs.empty() && d.arch != "all" && !contains(archs, d.arch)) {
            score -= 80;
            c.reasons.push_back("arch " + d.arch + " not enabled");
          } else {
            score += 5;
          }
        }

        if (!cfg.default_repo.empty() && repo.name == cfg.default_repo) score += 10;
        if (ri == 0) score += 2;
        if (!repo.component.empty() && repo.component == comp) score += 12;
        if (comp == "main") score += 1;
        if (previous) {
          if (same_repo(c, *previous)) score += 25;
          if (!previous->codename.empty() && c.codename == previous->codename) score += 20;
          if (!previous->component.empty() && c.component == previous->component) score += 15;
        }
        c.score = score;
        out.candidates.push_back(std::move(c));
      }
    }
  }

  if (out.candidates.empty()) {
    out.error = "no usable repository distribution";
    return out;
  }

  std::stable_sort(out.candidates.begin(), out.candidates.end(),
                   [](const TargetCandidate& a, const TargetCandidate& b) {
                     if (a.score != b.score) return a.score > b.score;
                     return a.repo < b.repo;
                   });
  out.best = 0;
  if (out.candidates.size() > 1 && out.candidates[1].score == out.candidates[0].score) {
    out.ambiguous = true;
  }
  // If the same repository has several components and the config does not
  // name one, prefer main but do not silently pretend the choice is obvious.
  std::set<std::string> top_comps;
  for (const auto& c : out.candidates) {
    if (c.score < out.candidates[0].score) break;
    if (c.repo == out.candidates[0].repo && c.codename == out.candidates[0].codename) {
      top_comps.insert(c.component);
    }
  }
  if (top_comps.size() > 1) out.ambiguous = true;
  return out;
}

std::vector<FixSuggestion> suggest_fixes(const Artifacts& art, const Overrides& overrides,
                                         const fs::path& root) {
  (void)root;  // paths are checked again in apply_fixes()
  std::vector<FixSuggestion> out;

  auto mtime_of = [](const fs::path& p) {
    std::error_code ec;
    auto t = fs::last_write_time(p, ec);
    return ec ? fs::file_time_type{} : t;
  };
  auto same_content = [](const fs::path& a, const fs::path& b) {
    std::uint64_t sa = file_size_of(a);
    if (sa == 0 || sa != file_size_of(b)) return false;
    auto ha = md5_file(a);
    return !ha.empty() && ha == md5_file(b);
  };

  // ---- duplicate source packages ----------------------------------------
  std::map<std::pair<std::string, std::string>, std::vector<const DscInfo*>> groups;
  for (const auto& d : art.dscs) {
    auto name = dsc_source_name(d);
    auto ver = d.field("Version");
    if (name.empty() || ver.empty()) continue;
    groups[{name, ver}].push_back(&d);
  }
  for (const auto& [key, dscs] : groups) {
    if (dscs.size() < 2) continue;
    const DscInfo* keep = dscs.front();
    for (const auto* d : dscs) {
      if (mtime_of(d->path) > mtime_of(keep->path)) keep = d;
    }
    for (const auto* d : dscs) {
      if (d == keep) continue;
      FixSuggestion f;
      f.id = "dedup:" + d->path.string();
      f.kind = "dedup_dsc";
      f.title = key.first + " " + key.second;
      f.detail = trf("fix.dedup.detail", keep->path.filename().string(),
                     d->path.filename().string());
      f.path = d->path;
      f.package = key.first;
      out.push_back(std::move(f));
    }
  }

  // ---- duplicate binaries ------------------------------------------------
  // Only when there is no .changes: `reprepro include` resolves every file the
  // build record lists, so quarantining a .deb out of an include-based upload
  // could break publishing.  Identical rebuild copies are safe to drop, while
  // differing content is offered unchecked so the operator decides.
  if (art.changes.empty()) {
    std::map<std::tuple<std::string, std::string, std::string>, std::vector<const DebInfo*>>
        deb_groups;
    for (const auto& d : art.debs) {
      if (d.package.empty() || d.version.empty() || d.arch.empty()) continue;
      deb_groups[{d.package, d.version, d.arch}].push_back(&d);
    }
    for (const auto& [key, debs] : deb_groups) {
      if (debs.size() < 2) continue;
      const DebInfo* keep = debs.front();
      for (const auto* d : debs) {
        if (mtime_of(d->path) > mtime_of(keep->path)) keep = d;
      }
      for (const auto* d : debs) {
        if (d == keep) continue;
        const bool identical = same_content(keep->path, d->path);
        FixSuggestion f;
        f.id = "dedup:" + d->path.string();
        f.kind = "dedup_deb";
        f.title = std::get<0>(key) + " " + std::get<1>(key) + " (" + std::get<2>(key) + ")";
        f.detail = trf("fix.dedup.detail", keep->path.filename().string(),
                       d->path.filename().string());
        if (!identical) {
          f.detail += tr("fix.dedup.differ");
          f.selected = false;
        }
        f.path = d->path;
        f.package = std::get<0>(key);
        out.push_back(std::move(f));
      }
    }
  }

  (void)overrides;
  return out;
}

std::string apply_fixes(const std::vector<FixSuggestion>& fixes, const fs::path& root) {
  std::ostringstream log;
  std::error_code ec;
  fs::path canonical_root = fs::weakly_canonical(root, ec);
  if (ec) {
    log << trf("fix.cannot_root", ec.message()) << "\n";
    return log.str();
  }
  fs::path rejected = canonical_root / "rejected";
  for (const auto& f : fixes) {
    if (f.kind != "dedup_dsc" && f.kind != "dedup_deb") continue;
    fs::path target = fs::weakly_canonical(f.path, ec);
    if (ec) {
      log << f.path.string() << ": " << ec.message() << "\n";
      continue;
    }
    auto rel = target.lexically_relative(canonical_root);
    const std::string rel_native = rel.native();
    if (rel.empty() || rel.is_absolute() || rel_native == ".." ||
        rel_native.rfind("../", 0) == 0 || rel_native.rfind("..\\", 0) == 0) {
      log << trf("fix.outside", f.path.string()) << "\n";
      continue;
    }
    fs::create_directories(rejected, ec);
    if (ec) {
      log << rejected.string() << ": " << ec.message() << "\n";
      break;
    }
    fs::path dest = rejected / f.path.filename();
    int n = 1;
    while (fs::exists(dest, ec)) {
      dest = rejected / (f.path.stem().string() + "." + std::to_string(n++) +
                         f.path.extension().string());
    }
    fs::rename(f.path, dest, ec);
    if (ec) {
      log << f.path.string() << ": " << ec.message() << "\n";
    } else {
      log << trf("fix.moved", f.path.filename().string(), dest.filename().string()) << "\n";
    }
  }
  return log.str();
}

}  // namespace rpp
