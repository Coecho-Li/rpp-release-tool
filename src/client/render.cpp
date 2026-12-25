#include "client/render.hpp"

#include <algorithm>
#include <cstdio>
#include <iomanip>
#include <sstream>

#include "client/messages.hpp"
#include "client/json_util.hpp"

namespace rpp::client {
namespace {

std::string yes_no(bool v) { return v ? ctr("c.yes") : ctr("c.no"); }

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
    std::string meta = jstr(node, "meta");
    std::string name = jstr(node, "name");
    line += ctrf("c.tree.index", meta.empty() ? name : meta + " " + name);
  } else if (kind == "package") {
    line += jstr(node, "name");
    const std::string meta = jstr(node, "meta");
    if (!meta.empty()) line += "  " + meta;
    int changed = 0;
    int total = 0;
    node_counts(node, &changed, &total);
    line += "  " + ctrf("c.tree.files_changed", changed, total);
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

std::string status_label(const std::string& status) {
  if (status == "extracting") return ctr("c.label.extracting");
  if (status == "uploaded") return ctr("c.label.uploaded");
  if (status == "ready") return ctr("c.label.ready");
  if (status == "failed") return ctr("c.label.failed");
  if (status == "published") return ctr("c.label.published");
  if (status == "syncing") return ctr("c.label.syncing");
  return status;
}

std::string set_status_label(const std::string& status) {
  if (status == "new") return ctr("c.label.new");
  if (status == "upgrade") return ctr("c.label.upgrade");
  if (status == "downgrade") return ctr("c.label.downgrade");
  if (status == "same") return ctr("c.label.same");
  return status;
}

std::string job_state_label(const std::string& state) {
  if (state == "queued") return ctr("c.label.queued");
  if (state == "running") return ctr("c.label.running");
  if (state == "done") return ctr("c.label.done");
  if (state == "failed") return ctr("c.label.failed");
  return state;
}

std::string job_kind_label(const std::string& kind) {
  if (kind == "extract") return ctr("c.label.extract");
  if (kind == "publish") return ctr("c.label.publish");
  if (kind == "sync") return ctr("c.label.sync");
  if (kind == "maintenance") return ctr("c.label.maintenance");
  return kind;
}

void print_info(const web::Json& info, std::ostream& out) {
  out << jstr(info, "name", "rpp-release-tool") << " " << jstr(info, "version", "unknown") << "\n";
  out << ctrf("c.info.api_version", jint(info, "api_version")) << "\n";
  out << ctrf("c.info.features", join(jstrs(info, "features"), ", ")) << "\n";
  if (const web::Json* limits = info.find("limits"); limits && limits->is_object()) {
    if (limits->contains("max_upload_bytes")) {
      out << ctrf("c.info.max_upload", human_bytes(juint(*limits, "max_upload_bytes"))) << "\n";
    }
    if (limits->contains("max_extract_bytes")) {
      out << ctrf("c.info.max_extract", human_bytes(juint(*limits, "max_extract_bytes"))) << "\n";
    }
    if (limits->contains("max_files")) {
      out << ctrf("c.info.max_files", jint(*limits, "max_files")) << "\n";
    }
  }
}

void print_repos(const web::Json& root, std::ostream& out) {
  const web::Json* repos = root.find("repos");
  if (!repos || !repos->is_array() || repos->as_array().empty()) {
    out << ctr("c.repos.none") << "\n";
    return;
  }
  out << ctr("c.repos.title") << "\n";
  for (const auto& repo : repos->as_array()) {
    out << "  " << (jbool(repo, "default") ? "* " : "  ") << jstr(repo, "name");
    if (jbool(repo, "default")) out << " (" << ctr("c.default") << ")";
    out << "\n";
    const std::string error = jstr(repo, "error");
    if (!error.empty()) {
      out << "      " << ctrf("c.repos.error", error) << "\n";
      continue;
    }
    const web::Json* dists = repo.find("distributions");
    if (!dists || !dists->is_array() || dists->as_array().empty()) {
      out << "      " << ctr("c.repos.no_dist") << "\n";
      continue;
    }
    for (const auto& d : dists->as_array()) {
      out << "      " << jstr(d, "codename", "?");
      const std::string suite = jstr(d, "suite");
      if (!suite.empty() && suite != jstr(d, "codename")) {
        out << "  " << ctrf("c.repos.suite", suite);
      }
      const auto components = jstrs(d, "components");
      if (!components.empty()) out << "  " << ctrf("c.repos.components", join(components, ","));
      const auto archs = jstrs(d, "architectures");
      if (!archs.empty()) out << "  " << ctrf("c.repos.archs", join(archs, ","));
      out << "\n";
    }
  }
}

void print_packages(const web::Json& p, std::ostream& out) {
  out << ctrf("c.packages.target", jstr(p, "repo"), jstr(p, "codename"),
              jstr(p, "component"))
      << "\n";
  const auto archs = jstrs(p, "architectures");
  if (!archs.empty()) out << ctrf("c.packages.archs", join(archs, ", ")) << "\n";
  const std::string error = jstr(p, "error");
  if (!error.empty()) {
    out << ctrf("c.packages.error", error) << "\n";
  }
  const web::Json* items = p.find("items");
  if (!items || !items->is_array() || items->as_array().empty()) {
    out << ctr("c.packages.none") << "\n";
  } else {
    out << ctr("c.packages.title") << "\n";
    for (const auto& item : items->as_array()) {
      std::string type = jbool(item, "source") ? ctr("c.source") : ctr("c.binary");
      out << "  " << type << "  " << std::left << std::setw(28) << jstr(item, "name") << " "
          << jstr(item, "version");
      const auto item_archs = jstrs(item, "archs");
      if (!item_archs.empty()) out << "  [" << join(item_archs, ",") << "]";
      out << std::right << "\n";
    }
  }
  const web::Json* pool = p.find("pool");
  if (pool && pool->is_array() && !pool->as_array().empty()) {
    out << ctrf("c.packages.pool_title", pool->as_array().size()) << "\n";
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
    out << ctr("c.uploads.none") << "\n";
    return;
  }
  out << std::left << std::setw(14) << ctr("c.uploads.id") << " " << std::setw(20)
      << ctr("c.uploads.created") << " " << std::setw(10) << ctr("c.uploads.status") << " "
      << std::right << std::setw(5) << ctr("c.uploads.files") << " " << std::setw(9)
      << ctr("c.uploads.size") << "  " << ctr("c.uploads.target") << "  "
      << ctr("c.uploads.sync") << "\n";
  for (const auto& u : uploads->as_array()) {
    const web::Json* pinned = u.find("target_pinned");
    std::string target = target_string(pinned && pinned->is_object() ? *pinned : web::Json());
    if (target.empty()) target = "-";
    out << std::left << std::setw(14) << jstr(u, "id") << " " << std::setw(20)
        << jstr(u, "created_at") << " " << std::setw(10) << status_label(jstr(u, "status"))
        << " " << std::right << std::setw(5) << jint(u, "files") << " " << std::setw(9)
        << human_bytes(juint(u, "bytes")) << "  " << std::left << target << "  "
        << jstr(u, "sync", "-") << "\n";
    const std::string error = jstr(u, "error");
    if (!error.empty()) out << ctrf("c.uploads.error_line", error) << "\n";
  }
}

void print_upload_detail(const web::Json& u, std::ostream& out) {
  out << ctrf("c.upload.title", jstr(u, "id")) << "\n";
  out << "  " << ctrf("c.upload.created", jstr(u, "created_at")) << "\n";
  out << "  " << ctrf("c.upload.status", status_label(jstr(u, "status"))) << "\n";
  if (!jstr(u, "error").empty()) {
    out << "  " << ctrf("c.upload.error", jstr(u, "error")) << "\n";
  }
  out << "  " << ctrf("c.upload.bytes", human_bytes(juint(u, "bytes")), juint(u, "bytes"))
      << "\n";
  out << "  " << ctrf("c.upload.files", jint(u, "files")) << "\n";
  const web::Json* pinned = u.find("target_pinned");
  if (pinned && pinned->is_object()) {
    out << "  " << ctrf("c.upload.target_pinned", target_string(*pinned)) << "\n";
  } else {
    out << "  " << ctr("c.upload.target_none") << "\n";
  }
  if (!jstr(u, "sync").empty()) {
    out << "  " << ctrf("c.upload.sync_job", jstr(u, "sync")) << "\n";
  }
  if (const web::Json* art = u.find("artifacts"); art && art->is_object()) {
    out << "  " << ctrf("c.upload.artifacts", jint(*art, "debs"), jint(*art, "dscs"),
                        jint(*art, "changes"))
        << "\n";
  }
  out << "  " << ctrf("c.upload.have_artifacts", yes_no(jbool(u, "have_artifacts"))) << "\n";

  const web::Json* archives = u.find("archives");
  if (archives && archives->is_array() && !archives->as_array().empty()) {
    out << "  " << ctr("c.upload.uploaded_files") << "\n";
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
    out << "  " << ctrf("c.upload.candidates",
                        ambiguous ? ctr("c.upload.candidate_ambiguous") : "")
        << ":\n";
    for (const auto& t : targets->as_array()) {
      out << "    " << (jbool(t, "best") || targets->as_array().size() == 1 ? "* " : "  ")
          << target_string(t) << "  score=" << jint(t, "score");
      const auto tarch = jstrs(t, "archs");
      if (!tarch.empty()) out << "  archs=" << join(tarch, ",");
      out << "\n";
    }
  } else if (const web::Json* best = u.find("best_target"); best && best->is_object()) {
    out << "  " << ctrf("c.upload.best_target", target_string(*best)) << "\n";
  }
  if (!jstr(u, "infer_error").empty()) {
    out << "  " << ctrf("c.upload.infer_error", jstr(u, "infer_error")) << "\n";
  }

  const web::Json* sets = u.find("sets");
  if (sets && sets->is_array() && !sets->as_array().empty()) {
    out << "  " << ctr("c.upload.sets") << "\n";
    out << "    " << std::left << std::setw(5) << ctr("c.upload.set_header") << " "
        << std::setw(8) << ctr("c.upload.set_sel") << " " << std::setw(24)
        << ctr("c.upload.set_source") << " " << std::setw(16) << ctr("c.upload.set_version")
        << " " << std::setw(10) << ctr("c.upload.set_status") << " " << std::setw(16)
        << ctr("c.upload.set_repo_version") << " " << ctr("c.upload.set_archs") << "\n";
    for (const auto& s : sets->as_array()) {
      std::string flags = jbool(s, "selected") ? ctr("c.yes") : ctr("c.no");
      if (jbool(s, "superseded")) flags += "," + ctr("c.label.old");
      out << "    " << std::left << std::setw(5) << jint(s, "index") << " " << std::setw(8)
          << flags << " " << std::setw(24) << jstr(s, "source") << " " << std::setw(16)
          << jstr(s, "version") << " " << std::setw(10)
          << set_status_label(jstr(s, "status")) << " " << std::setw(16)
          << jstr(s, "repo_version", "-") << " " << join(jstrs(s, "archs"), ",") << "\n";
    }
  }

  const web::Json* fixes = u.find("fixes");
  if (fixes && fixes->is_array() && !fixes->as_array().empty()) {
    out << "  " << ctr("c.upload.fixes") << "\n";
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
  if (applied.empty()) out << ctr("c.progress.no_fixes") << "\n";
  else out << ctrf("c.upload.applied_fixes", join(applied, ", ")) << "\n";
  const std::string log = jstr(result, "log");
  if (!log.empty()) out << log;
  if (!log.empty() && log.back() != '\n') out << "\n";
}

void print_preview(const web::Json& p, bool show_unchanged, std::ostream& out) {
  out << ctrf("c.preview.title", jstr(p, "id")) << "\n";
  out << "  " << ctrf("c.preview.upload", jstr(p, "upload_id")) << "\n";
  if (const web::Json* target = p.find("target"); target && target->is_object()) {
    out << "  " << ctrf("c.preview.target", target_string(*target)) << "\n";
  }
  out << "  " << ctrf("c.preview.created", jstr(p, "created_at")) << "\n";
  out << "  " << ctrf("c.preview.expires", jstr(p, "expires_at")) << "\n";
  const bool blocked = jbool(p, "blocked");
  out << "  " << ctrf("c.preview.status",
                      blocked ? ctr("c.preview.status_blocked") : ctr("c.preview.status_ready"));
  if (jbool(p, "needs_ack")) out << ctr("c.preview.needs_ack");
  if (jbool(p, "replace")) out << ctr("c.preview.replace");
  out << "\n";
  if (jbool(p, "replace") && !jbool(p, "allow_replace")) {
    out << ctr("c.preview.replace_disabled") << "\n";
  }

  const auto warnings = jstrs(p, "warnings");
  if (!warnings.empty()) {
    out << "  " << ctr("c.preview.warnings") << "\n";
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
    out << ctrf("c.preview.checks", ok_count, warn_count, block_count) << "\n";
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
    out << ctrf("c.preview.diff", jint(*diff, "added"), jint(*diff, "modified"),
                jint(*diff, "deleted", 0), jint(*diff, "unchanged"))
        << "\n";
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
        out << ctr("c.preview.no_visible_changes") << "\n";
      }
    }
  }

  const web::Json* cmds = p.find("commands");
  if (cmds && cmds->is_array() && !cmds->as_array().empty()) {
    out << ctr("c.preview.commands") << "\n";
    for (const auto& c : cmds->as_array()) {
      out << "    " << (jbool(c, "destructive") ? "! " : "  ") << jstr(c, "display") << "\n";
    }
  }

  const auto overrides = jstrs(p, "override_packages");
  if (!overrides.empty()) {
    out << ctrf("c.preview.missing_priority", join(overrides, ", ")) << "\n";
  }
}

void print_job(const web::Json& job, bool show_log, std::ostream& out) {
  out << ctrf("c.job.title", jstr(job, "id")) << "\n";
  out << "  " << ctrf("c.job.kind", job_kind_label(jstr(job, "kind"))) << "\n";
  out << "  " << ctrf("c.job.state", job_state_label(jstr(job, "state"))) << "\n";
  if (job.contains("progress")) {
    out << "  " << ctrf("c.job.progress", jint(job, "progress")) << "\n";
  }
  if (!jstr(job, "created_at").empty()) {
    out << "  " << ctrf("c.job.created", jstr(job, "created_at")) << "\n";
  }
  if (!jstr(job, "error").empty()) {
    out << "  " << ctrf("c.job.error", jstr(job, "error")) << "\n";
  }
  if (const web::Json* result = job.find("result"); result && result->is_object()) {
    const std::string url = jstr(*result, "url");
    if (!url.empty()) out << "  " << ctrf("c.job.result", url) << "\n";
    const std::string upload_id = jstr(*result, "upload_id");
    if (!upload_id.empty()) out << "  " << ctrf("c.job.upload", upload_id) << "\n";
  }
  if (show_log) {
    const std::string log = jstr(job, "log");
    if (!log.empty()) {
      out << "  " << ctr("c.job.log") << "\n" << log;
      if (log.back() != '\n') out << "\n";
    }
  }
}

void print_sync_job(const web::Json& job, std::ostream& out) {
  out << ctrf("c.sync.title", jstr(job, "name")) << "\n";
  out << "  " << ctrf("c.sync.uri", jstr(job, "uri")) << "\n";
  out << "  " << ctrf("c.sync.suite", jstr(job, "suite")) << "\n";
  out << "  " << ctrf("c.sync.components", join(jstrs(job, "components"), ", ")) << "\n";
  out << "  " << ctrf("c.sync.archs", join(jstrs(job, "architectures"), ", ")) << "\n";
  out << "  " << ctrf("c.sync.include_source", yes_no(jbool(job, "include_source"))) << "\n";
  out << "  " << ctrf("c.sync.trusted", yes_no(jbool(job, "trusted"))) << "\n";
  if (const web::Json* target = job.find("target"); target && target->is_object()) {
    out << "  " << ctrf("c.sync.target", target_string(*target)) << "\n";
  } else {
    out << "  " << ctr("c.sync.target_inferred") << "\n";
  }
  const auto packages = jstrs(job, "packages");
  if (packages.empty()) {
    out << ctr("c.sync.packages_none") << "\n";
  } else {
    out << ctr("c.sync.packages") << "\n";
    for (const auto& p : packages) out << "    " << p << "\n";
  }
}

void print_sync_jobs(const web::Json& root, std::ostream& out) {
  const web::Json* jobs = root.find("jobs");
  if (!jobs || !jobs->is_array() || jobs->as_array().empty()) {
    out << ctr("c.sync.none") << "\n";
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
  out << ctrf("c.override.added", added.empty() ? ctr("c.none.paren") : join(added, ", "))
      << "\n";
  out << ctrf("c.override.skipped",
              skipped.empty() ? ctr("c.none.paren") : join(skipped, ", "))
      << "\n";
}

}  // namespace rpp::client
