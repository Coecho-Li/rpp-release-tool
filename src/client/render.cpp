#include "client/render.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <sstream>

#include "client/json_util.hpp"

namespace rpp::client {
namespace {

std::string yes_no(bool v) { return v ? "yes" : "no"; }

std::string change_symbol(const std::string& change) {
  if (change == "added") return "+";
  if (change == "modified") return "~";
  if (change == "deleted") return "-";
  return "=";
}

std::string severity_mark(const std::string& sev) {
  if (sev == "block") return "x";
  if (sev == "warn") return "!";
  return "+";
}

bool node_has_changes(const web::Json& node) {
  if (jstr(node, "change", "unchanged") != "unchanged") return true;
  const web::Json* children = node.find("children");
  if (!children || !children->is_array()) return false;
  for (const auto& child : children->as_array()) {
    if (node_has_changes(child)) return true;
  }
  return false;
}

void node_counts(const web::Json& node, int* changed, int* total) {
  const std::string kind = jstr(node, "kind");
  if (kind == "file") {
    ++*total;
    if (jstr(node, "change", "unchanged") != "unchanged") ++*changed;
    return;
  }
  if (kind == "index") return;
  const web::Json* children = node.find("children");
  if (!children || !children->is_array()) return;
  for (const auto& child : children->as_array()) node_counts(child, changed, total);
}

void print_tree_node(const web::Json& node, int depth, bool show_unchanged,
                     std::ostream& out) {
  if (!show_unchanged && !node_has_changes(node)) return;
  const std::string kind = jstr(node, "kind");
  const std::string change = jstr(node, "change", "unchanged");
  const bool leaf = kind == "file" || kind == "index";
  std::string line(static_cast<std::size_t>(depth) * 2, ' ');
  if (leaf) {
    line += change_symbol(change);
    line += ' ';
  } else if (change == "unchanged") {
    line += ". ";
  } else {
    line += "  ";
  }
  if (kind == "index") {
    line += "[index] ";
    std::string meta = jstr(node, "meta");
    if (meta.empty()) {
      line += jstr(node, "name");
    } else {
      line += meta + " " + jstr(node, "name");
    }
  } else if (kind == "package") {
    line += jstr(node, "name");
    const std::string meta = jstr(node, "meta");
    if (!meta.empty()) line += "  " + meta;
    int changed = 0;
    int total = 0;
    node_counts(node, &changed, &total);
    line += "  (" + std::to_string(changed) + "/" + std::to_string(total) + " files changed)";
  } else {
    line += jstr(node, "name");
    if (!leaf) line += "/";
    const std::string meta = jstr(node, "meta");
    if (!meta.empty()) line += "  " + meta;
  }
  out << line << "\n";
  if (leaf) return;
  const web::Json* children = node.find("children");
  if (!children || !children->is_array()) return;
  for (const auto& child : children->as_array()) {
    print_tree_node(child, depth + 1, show_unchanged, out);
  }
}

std::string target_section_label(const std::string& title, const web::Json* target) {
  if (!target || target->is_null()) return title + ": (inferred)";
  const std::string s = target_string(*target);
  return title + ": " + (s.empty() ? "(inferred)" : s);
}

}  // namespace

std::string human_bytes(std::uint64_t bytes) {
  static const char* units[] = {"B", "KiB", "MiB", "GiB", "TiB"};
  double value = static_cast<double>(bytes);
  std::size_t unit = 0;
  while (value >= 1024.0 && unit + 1 < sizeof(units) / sizeof(units[0])) {
    value /= 1024.0;
    ++unit;
  }
  char buf[64];
  if (unit == 0) {
    std::snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
  } else {
    std::snprintf(buf, sizeof(buf), "%.1f %s", value, units[unit]);
  }
  return buf;
}

std::string target_string(const web::Json& target) {
  if (!target.is_object()) return "";
  std::string repo = jstr(target, "repo");
  std::string codename = jstr(target, "codename");
  std::string component = jstr(target, "component");
  if (repo.empty() && codename.empty() && component.empty()) return "";
  std::string out = repo.empty() ? "?" : repo;
  out += "/" + (codename.empty() ? "?" : codename);
  if (!component.empty()) out += "/" + component;
  return out;
}

void print_info(const web::Json& info, std::ostream& out) {
  out << jstr(info, "name", "rpp-release-tool") << " " << jstr(info, "version", "unknown") << "\n";
  out << "API version: " << jint(info, "api_version") << "\n";
  out << "Features: " << join(jstrs(info, "features"), ", ") << "\n";
  if (const web::Json* limits = info.find("limits"); limits && limits->is_object()) {
    if (limits->contains("max_upload_bytes")) {
      out << "Max upload: " << human_bytes(juint(*limits, "max_upload_bytes")) << "\n";
    }
    if (limits->contains("max_extract_bytes")) {
      out << "Max extract: " << human_bytes(juint(*limits, "max_extract_bytes")) << "\n";
    }
    if (limits->contains("max_files")) {
      out << "Max files: " << jint(*limits, "max_files") << "\n";
    }
  }
}

void print_repos(const web::Json& root, std::ostream& out) {
  const web::Json* repos = root.find("repos");
  if (!repos || !repos->is_array() || repos->as_array().empty()) {
    out << "No repositories configured.\n";
    return;
  }
  out << "Repositories:\n";
  for (const auto& repo : repos->as_array()) {
    out << "  " << (jbool(repo, "default") ? "* " : "  ") << jstr(repo, "name");
    if (jbool(repo, "default")) out << " (default)";
    out << "\n";
    const std::string error = jstr(repo, "error");
    if (!error.empty()) {
      out << "      error: " << error << "\n";
      continue;
    }
    const web::Json* dists = repo.find("distributions");
    if (!dists || !dists->is_array() || dists->as_array().empty()) {
      out << "      (no distributions)\n";
      continue;
    }
    for (const auto& d : dists->as_array()) {
      out << "      " << jstr(d, "codename", "?");
      const std::string suite = jstr(d, "suite");
      if (!suite.empty() && suite != jstr(d, "codename")) out << "  suite=" << suite;
      const auto components = jstrs(d, "components");
      if (!components.empty()) out << "  components=" << join(components, ",");
      const auto archs = jstrs(d, "architectures");
      if (!archs.empty()) out << "  archs=" << join(archs, ",");
      out << "\n";
    }
  }
}

void print_packages(const web::Json& p, std::ostream& out) {
  out << "Target: " << jstr(p, "repo") << " / " << jstr(p, "codename") << " / "
      << jstr(p, "component") << "\n";
  const auto archs = jstrs(p, "architectures");
  if (!archs.empty()) out << "Architectures: " << join(archs, ", ") << "\n";
  const std::string error = jstr(p, "error");
  if (!error.empty()) {
    out << "Error: " << error << "\n";
  }
  const web::Json* items = p.find("items");
  if (!items || !items->is_array() || items->as_array().empty()) {
    out << "No published packages.\n";
  } else {
    out << "Packages:\n";
    for (const auto& item : items->as_array()) {
      out << "  " << (jbool(item, "source") ? "source" : "deb   ") << "  "
          << std::left << std::setw(28) << jstr(item, "name") << " " << jstr(item, "version");
      const auto item_archs = jstrs(item, "archs");
      if (!item_archs.empty()) out << "  [" << join(item_archs, ",") << "]";
      out << std::right << "\n";
    }
  }
  const web::Json* pool = p.find("pool");
  if (pool && pool->is_array() && !pool->as_array().empty()) {
    out << "Pool files (" << pool->as_array().size() << "):\n";
    for (const auto& file : pool->as_array()) {
      out << "  " << std::left << std::setw(42) << jstr(file, "name") << " "
          << std::right << std::setw(10) << human_bytes(juint(file, "size")) << "  "
          << jstr(file, "path") << "\n";
    }
  }
}

void print_uploads(const web::Json& root, std::ostream& out) {
  const web::Json* uploads = root.find("uploads");
  if (!uploads || !uploads->is_array() || uploads->as_array().empty()) {
    out << "No uploads.\n";
    return;
  }
  out << std::left << std::setw(14) << "ID" << " " << std::setw(20) << "CREATED" << " "
      << std::setw(10) << "STATUS" << " " << std::right << std::setw(5) << "FILES" << " "
      << std::setw(9) << "SIZE" << "  " << "TARGET" << "  SYNC\n";
  for (const auto& u : uploads->as_array()) {
    const web::Json* pinned = u.find("target_pinned");
    std::string target = target_string(pinned && pinned->is_object() ? *pinned : web::Json());
    if (target.empty()) target = "-";
    out << std::left << std::setw(14) << jstr(u, "id") << " " << std::setw(20)
        << jstr(u, "created_at") << " " << std::setw(10) << jstr(u, "status") << " "
        << std::right << std::setw(5) << jint(u, "files") << " " << std::setw(9)
        << human_bytes(juint(u, "bytes")) << "  " << std::left << target << "  "
        << jstr(u, "sync", "-") << "\n";
    const std::string error = jstr(u, "error");
    if (!error.empty()) out << "  error: " << error << "\n";
  }
}

void print_upload_detail(const web::Json& u, std::ostream& out) {
  out << "Upload " << jstr(u, "id") << "\n";
  out << "  Created: " << jstr(u, "created_at") << "\n";
  out << "  Status: " << jstr(u, "status") << "\n";
  if (!jstr(u, "error").empty()) out << "  Error: " << jstr(u, "error") << "\n";
  out << "  Bytes: " << human_bytes(juint(u, "bytes")) << " (" << juint(u, "bytes") << ")\n";
  out << "  Files: " << jint(u, "files") << "\n";
  const web::Json* pinned = u.find("target_pinned");
  if (pinned && pinned->is_object()) {
    out << "  Target pinned: " << target_string(*pinned) << "\n";
  } else {
    out << "  Target pinned: (none)\n";
  }
  if (!jstr(u, "sync").empty()) out << "  Sync job: " << jstr(u, "sync") << "\n";
  if (const web::Json* art = u.find("artifacts"); art && art->is_object()) {
    out << "  Artifacts: " << jint(*art, "debs") << " deb, " << jint(*art, "dscs") << " dsc, "
        << jint(*art, "changes") << " changes\n";
  }
  out << "  Have artifacts: " << yes_no(jbool(u, "have_artifacts")) << "\n";

  const web::Json* archives = u.find("archives");
  if (archives && archives->is_array() && !archives->as_array().empty()) {
    out << "  Uploaded files:\n";
    for (const auto& a : archives->as_array()) {
      if (a.is_object()) {
        out << "    " << jstr(a, "name") << "  " << human_bytes(juint(a, "size")) << "\n";
      } else if (a.is_string()) {
        out << "    " << a.as_string() << "\n";
      }
    }
  }

  const web::Json* targets = u.find("targets");
  const bool ambiguous = jbool(u, "ambiguous");
  if (targets && targets->is_array() && !targets->as_array().empty()) {
    out << "  Candidate targets" << (ambiguous ? " (ambiguous)" : "") << ":\n";
    for (const auto& t : targets->as_array()) {
      out << "    " << (jbool(t, "best") || targets->as_array().size() == 1 ? "* " : "  ")
          << target_string(t) << "  score=" << jint(t, "score");
      const auto tarch = jstrs(t, "archs");
      if (!tarch.empty()) out << "  archs=" << join(tarch, ",");
      out << "\n";
    }
  } else if (const web::Json* best = u.find("best_target"); best && best->is_object()) {
    out << "  Best target: " << target_string(*best) << "\n";
  }
  if (!jstr(u, "infer_error").empty()) out << "  Target inference error: " << jstr(u, "infer_error") << "\n";

  const web::Json* sets = u.find("sets");
  if (sets && sets->is_array() && !sets->as_array().empty()) {
    out << "  Package sets:\n";
    out << "    " << std::left << std::setw(5) << "IDX" << " " << std::setw(8) << "SEL" << " "
        << std::setw(24) << "SOURCE" << " " << std::setw(16) << "VERSION" << " "
        << std::setw(10) << "STATUS" << " " << std::setw(16) << "REPO VERSION" << " "
        << "ARCHS\n";
    for (const auto& s : sets->as_array()) {
      std::string flags = jbool(s, "selected") ? "yes" : "no";
      if (jbool(s, "superseded")) flags += ",old";
      out << "    " << std::left << std::setw(5) << jint(s, "index") << " " << std::setw(8)
          << flags << " " << std::setw(24) << jstr(s, "source") << " " << std::setw(16)
          << jstr(s, "version") << " " << std::setw(10) << jstr(s, "status") << " "
          << std::setw(16) << jstr(s, "repo_version", "-") << " " << join(jstrs(s, "archs"), ",")
          << "\n";
    }
  }

  const web::Json* fixes = u.find("fixes");
  if (fixes && fixes->is_array() && !fixes->as_array().empty()) {
    out << "  Smart fixes:\n";
    for (const auto& f : fixes->as_array()) {
      out << "    [" << (jbool(f, "selected") ? "x" : " ") << "] " << jstr(f, "id") << ": "
          << jstr(f, "title") << "\n";
      const std::string detail = jstr(f, "detail");
      if (!detail.empty()) out << "         " << detail << "\n";
    }
  }
}

void print_upload_fix(const web::Json& result, std::ostream& out) {
  const auto applied = jstrs(result, "applied");
  if (applied.empty()) out << "No fixes applied.\n";
  else out << "Applied fixes: " << join(applied, ", ") << "\n";
  const std::string log = jstr(result, "log");
  if (!log.empty()) out << log;
  if (!log.empty() && log.back() != '\n') out << "\n";
}

void print_preview(const web::Json& p, bool show_unchanged, std::ostream& out) {
  out << "Preview " << jstr(p, "id") << "\n";
  out << "  Upload: " << jstr(p, "upload_id") << "\n";
  if (const web::Json* target = p.find("target"); target && target->is_object()) {
    out << "  Target: " << target_string(*target) << "\n";
  }
  out << "  Created: " << jstr(p, "created_at") << "\n";
  out << "  Expires: " << jstr(p, "expires_at") << "\n";
  const bool blocked = jbool(p, "blocked");
  out << "  Status: " << (blocked ? "BLOCKED" : "ready");
  if (jbool(p, "needs_ack")) out << "  (warnings need acknowledgement)";
  if (jbool(p, "replace")) out << "  (same-version replacement)";
  out << "\n";
  if (jbool(p, "replace") && !jbool(p, "allow_replace")) {
    out << "  Replacement: disabled by policy (allow_replace=false)\n";
  }

  const auto warnings = jstrs(p, "warnings");
  if (!warnings.empty()) {
    out << "  Warnings requiring confirmation:\n";
    for (const auto& w : warnings) out << "    ! " << w << "\n";
  }

  const web::Json* issues = p.find("issues");
  if (issues && issues->is_array()) {
    int ok_count = 0;
    int warn_count = 0;
    int block_count = 0;
    std::vector<const web::Json*> shown;
    for (const auto& issue : issues->as_array()) {
      const std::string sev = jstr(issue, "severity");
      if (sev == "block") ++block_count;
      else if (sev == "warn") ++warn_count;
      else ++ok_count;
      if (sev != "ok") shown.push_back(&issue);
    }
    out << "  Checks: " << ok_count << " ok, " << warn_count << " warnings, " << block_count
        << " blocking\n";
    for (const web::Json* issue : shown) {
      out << "    [" << severity_mark(jstr(*issue, "severity")) << "] "
          << jstr(*issue, "message");
      const std::string file = jstr(*issue, "file");
      if (!file.empty()) out << "  (" << file << ")";
      out << "\n";
      const std::string detail = jstr(*issue, "detail");
      if (!detail.empty()) out << "        " << detail << "\n";
    }
  }

  if (const web::Json* diff = p.find("diff"); diff && diff->is_object()) {
    out << "  Diff: +" << jint(*diff, "added") << " ~" << jint(*diff, "modified") << " -"
        << jint(*diff, "deleted", 0) << " =" << jint(*diff, "unchanged") << "\n";
    const web::Json* tree = diff->find("tree");
    if (tree && tree->is_array()) {
      bool printed_any = false;
      std::ostringstream tree_out;
      for (const auto& root : tree->as_array()) {
        std::ostringstream one;
        print_tree_node(root, 2, show_unchanged, one);
        if (!one.str().empty()) {
          printed_any = true;
          tree_out << one.str();
        }
      }
      if (printed_any) {
        out << tree_out.str();
      } else if (!show_unchanged) {
        out << "    (no visible changes)\n";
      }
    }
  }

  const web::Json* cmds = p.find("commands");
  if (cmds && cmds->is_array() && !cmds->as_array().empty()) {
    out << "  Commands:\n";
    for (const auto& c : cmds->as_array()) {
      out << "    " << (jbool(c, "destructive") ? "! " : "  ") << jstr(c, "display") << "\n";
    }
  }

  const auto overrides = jstrs(p, "override_packages");
  if (!overrides.empty()) {
    out << "  Missing Priority (can be added with `repo override`): "
        << join(overrides, ", ") << "\n";
  }
}

void print_job(const web::Json& job, bool show_log, std::ostream& out) {
  out << "Job " << jstr(job, "id") << "\n";
  out << "  Kind: " << jstr(job, "kind") << "\n";
  out << "  State: " << jstr(job, "state") << "\n";
  if (job.contains("progress")) out << "  Progress: " << jint(job, "progress") << "%\n";
  if (!jstr(job, "created_at").empty()) out << "  Created: " << jstr(job, "created_at") << "\n";
  if (!jstr(job, "error").empty()) out << "  Error: " << jstr(job, "error") << "\n";
  if (const web::Json* result = job.find("result"); result && result->is_object()) {
    const std::string url = jstr(*result, "url");
    if (!url.empty()) out << "  Result: " << url << "\n";
    const std::string upload_id = jstr(*result, "upload_id");
    if (!upload_id.empty()) out << "  Upload: " << upload_id << "\n";
  }
  if (show_log) {
    const std::string log = jstr(job, "log");
    if (!log.empty()) {
      out << "  Log:\n" << log;
      if (log.back() != '\n') out << "\n";
    }
  }
}

void print_sync_job(const web::Json& job, std::ostream& out) {
  out << "Sync job " << jstr(job, "name") << "\n";
  out << "  URI: " << jstr(job, "uri") << "\n";
  out << "  Suite: " << jstr(job, "suite") << "\n";
  out << "  Components: " << join(jstrs(job, "components"), ", ") << "\n";
  out << "  Architectures: " << join(jstrs(job, "architectures"), ", ") << "\n";
  out << "  Include source: " << yes_no(jbool(job, "include_source")) << "\n";
  out << "  Trusted: " << yes_no(jbool(job, "trusted")) << "\n";
  if (const web::Json* target = job.find("target"); target && target->is_object()) {
    out << "  Target: " << target_string(*target) << "\n";
  } else {
    out << "  Target: (inferred)\n";
  }
  const auto packages = jstrs(job, "packages");
  if (packages.empty()) {
    out << "  Packages: (none)\n";
  } else {
    out << "  Packages:\n";
    for (const auto& p : packages) out << "    " << p << "\n";
  }
}

void print_sync_jobs(const web::Json& root, std::ostream& out) {
  const web::Json* jobs = root.find("jobs");
  if (!jobs || !jobs->is_array() || jobs->as_array().empty()) {
    out << "No sync jobs configured.\n";
    return;
  }
  for (const auto& job : jobs->as_array()) {
    print_sync_job(job, out);
    out << "\n";
  }
}

void print_override_result(const web::Json& result, std::ostream& out) {
  const auto added = jstrs(result, "added");
  const auto skipped = jstrs(result, "skipped");
  out << "Added: " << (added.empty() ? "(none)" : join(added, ", ")) << "\n";
  out << "Skipped: " << (skipped.empty() ? "(none)" : join(skipped, ", ")) << "\n";
}

}  // namespace rpp::client
