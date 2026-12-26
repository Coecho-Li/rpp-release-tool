#include "web/api.hpp"

#include <microhttpd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "checks.hpp"
#include "config.hpp"
#include "diff.hpp"
#include "i18n.hpp"
#include "overrides.hpp"
#include "repo_state.hpp"
#include "reprepro_conf.hpp"
#include "smart.hpp"
#include "web/json.hpp"

#ifndef RPP_VERSION
#define RPP_VERSION "unknown"
#endif

namespace rpp {
namespace {

constexpr std::size_t kMaxApiJsonBody = 1024 * 1024;
constexpr int kHttpUnprocessable = 422;
constexpr std::size_t kApiJobLogLimit = 64 * 1024;

std::string lower_ascii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

std::string iso_time(std::time_t t) {
  std::tm tm{};
  gmtime_r(&t, &tm);
  char buf[32];
  std::strftime(buf, sizeof(buf), "%Y-%m-%dT%H:%M:%SZ", &tm);
  return buf;
}

Resp make_api_json(int status, const web::Json& body) {
  return make_json(status, body.dump());
}

Resp api_error(int status, const std::string& code, const std::string& message,
               web::Json details = web::Json()) {
  web::Json err = web::Json::object();
  err["code"] = web::Json::string(code);
  err["message"] = web::Json::string(message);
  if (!details.is_null()) err["details"] = std::move(details);
  web::Json root = web::Json::object();
  root["error"] = std::move(err);
  return make_api_json(status, root);
}

Resp method_not_allowed(const char* allow) {
  Resp r = api_error(MHD_HTTP_METHOD_NOT_ALLOWED, "method_not_allowed", "method not allowed");
  r.headers.emplace_back("Allow", allow);
  return r;
}

web::Json target_from_pin(const std::string& pin) {
  if (pin.empty()) return web::Json();
  std::vector<std::string> parts;
  std::size_t pos = 0;
  while (true) {
    std::size_t bar = pin.find('|', pos);
    parts.push_back(pin.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
    if (bar == std::string::npos) break;
    pos = bar + 1;
  }
  if (parts.size() != 3) return web::Json();
  web::Json o = web::Json::object();
  o["repo"] = web::Json::string(parts[0]);
  o["codename"] = web::Json::string(parts[1]);
  o["component"] = web::Json::string(parts[2]);
  return o;
}

web::Json target_from_repo(const Repo& repo) {
  web::Json o = web::Json::object();
  o["repo"] = web::Json::string(repo.name);
  o["codename"] = web::Json::string(repo.codename);
  o["component"] = web::Json::string(repo.component);
  return o;
}

web::Json string_array(const std::vector<std::string>& values) {
  web::Json arr = web::Json::array();
  for (const auto& v : values) arr.push_back(web::Json::string(v));
  return arr;
}

std::vector<std::string> split_path_segments(const std::string& path) {
  std::vector<std::string> out;
  if (path.empty()) return out;
  std::size_t pos = 0;
  while (pos <= path.size()) {
    std::size_t slash = path.find('/', pos);
    std::string part =
        path.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos);
    if (!part.empty()) out.push_back(web::url_decode(part));
    if (slash == std::string::npos) break;
    pos = slash + 1;
  }
  return out;
}

bool parse_json_body(Req& req, web::Json* out, Resp* error, bool allow_empty) {
  if (req.too_large) {
    *error = api_error(MHD_HTTP_CONTENT_TOO_LARGE, "request_too_large", "request body too large");
    return false;
  }
  if (!req.error.empty()) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "bad_request", req.error);
    return false;
  }
  if (req.body.empty()) {
    if (!allow_empty) {
      *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_json", "request body is empty");
      return false;
    }
    *out = web::Json::object();
    return true;
  }
  if (req.body.size() > kMaxApiJsonBody) {
    *error = api_error(MHD_HTTP_CONTENT_TOO_LARGE, "request_too_large",
                       "JSON body exceeds 1 MiB");
    return false;
  }
  std::string ct = lower_ascii(req.content_type);
  if (ct.rfind("application/json", 0) != 0) {
    *error = api_error(MHD_HTTP_UNSUPPORTED_MEDIA_TYPE, "unsupported_media_type",
                       "Content-Type must be application/json");
    return false;
  }
  std::string perr;
  web::Json parsed;
  if (!web::Json::parse(req.body, &parsed, &perr)) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_json", perr);
    return false;
  }
  if (!parsed.is_object()) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_request", "JSON body must be an object");
    return false;
  }
  *out = std::move(parsed);
  return true;
}

bool read_string_array(const web::Json& obj, const char* key, bool required,
                       std::vector<std::string>* out, Resp* error) {
  const web::Json* v = obj.find(key);
  if (!v) {
    if (required) {
      *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                         std::string("missing field: ") + key);
      return false;
    }
    return true;
  }
  if (!v->is_array()) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                       std::string("field must be an array: ") + key);
    return false;
  }
  out->clear();
  for (const auto& item : v->as_array()) {
    if (!item.is_string()) {
      *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                         std::string("array must contain strings: ") + key);
      return false;
    }
    out->push_back(item.as_string());
  }
  return true;
}

bool read_optional_string(const web::Json& obj, const char* key, std::string* out, Resp* error) {
  const web::Json* v = obj.find(key);
  if (!v) return true;
  if (!v->is_string()) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                       std::string("field must be a string: ") + key);
    return false;
  }
  *out = v->as_string();
  return true;
}

bool read_target_object(const web::Json& obj, const char* key, std::string* pin, bool* present,
                        Resp* error) {
  *present = false;
  const web::Json* v = obj.find(key);
  if (!v) return true;
  if (v->is_null()) return true;
  *present = true;
  if (!v->is_object()) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                       std::string("field must be an object: ") + key);
    return false;
  }
  std::string repo, codename, component;
  if (!read_optional_string(*v, "repo", &repo, error) ||
      !read_optional_string(*v, "codename", &codename, error) ||
      !read_optional_string(*v, "component", &component, error)) {
    return false;
  }
  if (repo.empty() || codename.empty()) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                       "target requires non-empty repo and codename");
    return false;
  }
  *pin = repo + "|" + codename + "|" + component;
  return true;
}

// ---- serializers ----------------------------------------------------------

web::Json issue_json(const Issue& issue) {
  web::Json o = web::Json::object();
  o["severity"] =
      web::Json::string(issue.sev == Severity::Block ? "block"
                                                     : (issue.sev == Severity::Warn ? "warn" : "ok"));
  o["code"] = web::Json::string(issue.code);
  o["message"] = web::Json::string(issue.msg);
  o["detail"] = web::Json::string(issue.detail);
  o["file"] = web::Json::string(issue.file.string());
  return o;
}

std::string change_name(Change c) {
  switch (c) {
    case Change::Added: return "added";
    case Change::Modified: return "modified";
    case Change::Deleted: return "deleted";
    default: return "unchanged";
  }
}

std::string node_kind_name(ChangeNode::Kind k) {
  switch (k) {
    case ChangeNode::Kind::Codename: return "codename";
    case ChangeNode::Kind::Component: return "component";
    case ChangeNode::Kind::Arch: return "arch";
    case ChangeNode::Kind::Package: return "package";
    case ChangeNode::Kind::File: return "file";
    case ChangeNode::Kind::Index: return "index";
  }
  return "file";
}

web::Json diff_node_json(const ChangeNode& n) {
  web::Json o = web::Json::object();
  o["kind"] = web::Json::string(node_kind_name(n.kind));
  o["name"] = web::Json::string(n.name);
  o["meta"] = web::Json::string(n.meta);
  o["change"] = web::Json::string(change_name(n.change));
  web::Json children = web::Json::array();
  for (const auto& child : n.children) children.push_back(diff_node_json(child));
  o["children"] = std::move(children);
  return o;
}

web::Json upload_summary_json(const web::UploadMeta& meta) {
  web::Json o = web::Json::object();
  o["id"] = web::Json::string(meta.id);
  o["created_at"] = web::Json::string(iso_time(meta.created));
  o["status"] = web::Json::string(meta.status);
  o["error"] = web::Json::string(meta.error);
  o["bytes"] = web::Json::uinteger(meta.bytes);
  o["files"] = web::Json::uinteger(meta.files);
  o["archives"] = web::Json::uinteger(meta.archives.size());
  o["target_pinned"] = target_from_pin(meta.target);
  o["sync"] = meta.sync.empty() ? web::Json() : web::Json::string(meta.sync);
  return o;
}

web::Json upload_detail_json(Server& s, const web::UploadMeta& meta,
                             const web::UploadView& view) {
  web::Json o = upload_summary_json(meta);

  web::Json archives = web::Json::array();
  for (const auto& a : meta.archives) {
    web::Json aj = web::Json::object();
    aj["name"] = web::Json::string(a.name);
    aj["size"] = web::Json::uinteger(a.size);
    archives.push_back(std::move(aj));
  }
  o["archives"] = std::move(archives);

  web::Json artifacts = web::Json::object();
  artifacts["debs"] = web::Json::integer(view.debs);
  artifacts["dscs"] = web::Json::integer(view.dscs);
  artifacts["changes"] = web::Json::integer(view.changes);
  o["artifacts"] = std::move(artifacts);
  o["have_artifacts"] = web::Json::boolean(view.have_artifacts);

  web::Json targets = web::Json::array();
  web::Json best_target = web::Json();
  for (std::size_t i = 0; i < view.targets.size(); ++i) {
    const auto& t = view.targets[i];
    web::Json tj = web::Json::object();
    tj["repo"] = web::Json::string(t.repo);
    tj["codename"] = web::Json::string(t.codename);
    tj["component"] = web::Json::string(t.component);
    tj["archs"] = string_array(t.archs);
    tj["score"] = web::Json::integer(t.score);
    const bool best = view.best >= 0 && i == static_cast<std::size_t>(view.best);
    tj["best"] = web::Json::boolean(best);
    if (best) {
      best_target = web::Json::object();
      best_target["repo"] = web::Json::string(t.repo);
      best_target["codename"] = web::Json::string(t.codename);
      best_target["component"] = web::Json::string(t.component);
    }
    targets.push_back(std::move(tj));
  }
  o["targets"] = std::move(targets);
  o["best_target"] = std::move(best_target);
  o["ambiguous"] = web::Json::boolean(view.ambiguous);
  o["infer_ok"] = web::Json::boolean(view.infer_ok);
  o["infer_error"] = web::Json::string(view.infer_error);

  web::Json sets = web::Json::array();
  for (const auto& row : view.sets) {
    web::Json sj = web::Json::object();
    sj["index"] = web::Json::uinteger(row.index);
    sj["source"] = web::Json::string(row.source);
    sj["version"] = web::Json::string(row.version);
    sj["archs"] = string_array(row.archs);
    sj["dscs"] = web::Json::integer(row.dscs);
    sj["debs"] = web::Json::integer(row.debs);
    sj["status"] = web::Json::string(set_status_key(row.status));
    sj["repo_version"] = web::Json::string(row.repo_version);
    sj["selected"] = web::Json::boolean(row.selected);
    sj["superseded"] = web::Json::boolean(row.superseded);
    sets.push_back(std::move(sj));
  }
  o["sets"] = std::move(sets);

  web::Json fixes = web::Json::array();
  for (const auto& f : view.fixes) {
    web::Json fj = web::Json::object();
    fj["id"] = web::Json::string(f.id);
    fj["kind"] = web::Json::string(f.kind);
    fj["title"] = web::Json::string(f.title);
    fj["detail"] = web::Json::string(f.detail);
    fj["selected"] = web::Json::boolean(f.selected);
    fixes.push_back(std::move(fj));
  }
  o["fixes"] = std::move(fixes);
  (void)s;
  return o;
}

web::Json preview_summary_json(const Preview& pv) {
  web::Json o = web::Json::object();
  o["id"] = web::Json::string(pv.id);
  o["upload_id"] = web::Json::string(pv.upload_id);
  o["created_at"] = web::Json::string(iso_time(pv.created));
  o["expires_at"] = web::Json::string(iso_time(pv.created + 3600));
  o["target"] = target_from_repo(pv.repo);
  o["blocked"] = web::Json::boolean(pv.blocked);
  o["needs_ack"] = web::Json::boolean(pv.needs_ack);
  o["replace"] = web::Json::boolean(pv.replace);
  return o;
}

web::Json preview_json(Server& s, const Preview& pv) {
  web::Json o = web::Json::object();
  o["id"] = web::Json::string(pv.id);
  o["upload_id"] = web::Json::string(pv.upload_id);
  o["created_at"] = web::Json::string(iso_time(pv.created));
  o["expires_at"] = web::Json::string(iso_time(pv.created + 3600));
  o["target"] = target_from_repo(pv.repo);
  o["blocked"] = web::Json::boolean(pv.blocked);
  o["needs_ack"] = web::Json::boolean(pv.needs_ack);
  o["replace"] = web::Json::boolean(pv.replace);
  o["allow_replace"] = web::Json::boolean(pv.allow_replace);

  o["warnings"] = string_array(preview_warnings(pv.issues, s.cfg));

  web::Json issues = web::Json::array();
  for (const auto& issue : pv.issues) issues.push_back(issue_json(issue));
  o["issues"] = std::move(issues);

  web::Json diff = web::Json::object();
  diff["added"] = web::Json::integer(pv.diff.added);
  diff["modified"] = web::Json::integer(pv.diff.modified);
  diff["unchanged"] = web::Json::integer(pv.diff.unchanged);
  web::Json tree = web::Json::array();
  for (const auto& root : pv.diff.roots) tree.push_back(diff_node_json(root));
  diff["tree"] = std::move(tree);
  o["diff"] = std::move(diff);

  web::Json cmds = web::Json::array();
  for (const auto& c : pv.cmds) {
    web::Json cj = web::Json::object();
    cj["display"] = web::Json::string(c.display);
    cj["argv"] = string_array(c.argv);
    cj["destructive"] = web::Json::boolean(c.destructive);
    cmds.push_back(std::move(cj));
  }
  o["commands"] = std::move(cmds);

  Overrides ov = load_overrides(effective_base(pv.repo, pv.conf));
  o["override_packages"] = string_array(missing_overrides(pv.art, ov));
  return o;
}

web::Json job_summary_json(const web::Job& job) {
  web::Json o = web::Json::object();
  o["id"] = web::Json::string(job.id);
  o["kind"] = web::Json::string(job.kind);
  o["state"] = web::Json::string(job.snapshot_state());
  o["progress"] = web::Json::integer(job.snapshot_progress());
  o["error"] = web::Json::string(job.snapshot_error());
  o["created_at"] = web::Json::string(iso_time(job.created));
  const std::string result = job.snapshot_result();
  if (result.empty()) {
    o["result"] = web::Json();
  } else {
    web::Json rj = web::Json::object();
    rj["url"] = web::Json::string(result);
    static const std::string kUploads = "/uploads/";
    if (web::starts_with(result, kUploads)) {
      std::string rest = result.substr(kUploads.size());
      std::size_t slash = rest.find_first_of("/?#");
      std::string upload_id = rest.substr(0, slash);
      if (!upload_id.empty()) rj["upload_id"] = web::Json::string(upload_id);
    }
    o["result"] = std::move(rj);
  }
  return o;
}

web::Json job_json(const std::string& id, const web::Job& job) {
  web::Json o = web::Json::object();
  o["id"] = web::Json::string(id);
  o["kind"] = web::Json::string(job.kind);
  o["state"] = web::Json::string(job.snapshot_state());
  o["progress"] = web::Json::integer(job.snapshot_progress());
  std::string log = job.snapshot_log();
  const std::size_t total_log = log.size();
  bool log_truncated = false;
  if (log.size() > kApiJobLogLimit) {
    std::size_t start = log.size() - kApiJobLogLimit;
    while (start < log.size() && (static_cast<unsigned char>(log[start]) & 0xc0) == 0x80) ++start;
    log = "…\n" + log.substr(start);
    log_truncated = true;
  }
  o["log"] = web::Json::string(std::move(log));
  o["log_bytes"] = web::Json::integer(static_cast<std::int64_t>(total_log));
  o["log_truncated"] = web::Json::boolean(log_truncated);
  o["error"] = web::Json::string(job.snapshot_error());
  o["created_at"] = web::Json::string(iso_time(job.created));

  const std::string result = job.snapshot_result();
  if (result.empty()) {
    o["result"] = web::Json();
  } else {
    web::Json rj = web::Json::object();
    rj["url"] = web::Json::string(result);
    static const std::string kUploads = "/uploads/";
    if (web::starts_with(result, kUploads)) {
      std::string rest = result.substr(kUploads.size());
      std::size_t slash = rest.find_first_of("/?#");
      std::string upload_id = rest.substr(0, slash);
      if (!upload_id.empty()) rj["upload_id"] = web::Json::string(upload_id);
    }
    o["result"] = std::move(rj);
  }
  return o;
}

web::Json sync_json(const SyncJob& job) {
  web::Json o = web::Json::object();
  o["name"] = web::Json::string(job.name);
  o["uri"] = web::Json::string(job.uri);
  o["suite"] = web::Json::string(job.suite);
  o["components"] = string_array(job.components);
  o["architectures"] = string_array(job.architectures);
  o["packages"] = string_array(job.packages);
  o["include_source"] = web::Json::boolean(job.include_source);
  o["trusted"] = web::Json::boolean(job.trusted);
  if (job.target_repo.empty()) {
    o["target"] = web::Json();
  } else {
    web::Json t = web::Json::object();
    t["repo"] = web::Json::string(job.target_repo);
    t["codename"] = web::Json::string(job.target_codename);
    t["component"] = web::Json::string(job.target_component);
    o["target"] = std::move(t);
  }
  return o;
}

web::Json repo_list_json(const Server& s) {
  web::Json root = web::Json::object();
  web::Json repos = web::Json::array();
  for (const auto& r : s.cfg.repos) {
    web::Json rj = web::Json::object();
    rj["name"] = web::Json::string(r.name);
    rj["default"] =
        web::Json::boolean(!s.cfg.default_repo.empty() && s.cfg.default_repo == r.name);
    RepoConf conf = parse_repo_conf(repo_conf_path(r));
    web::Json dists = web::Json::array();
    if (!conf.ok) {
      rj["error"] = web::Json::string(conf.error);
    } else {
      rj["error"] = web::Json::string("");
      for (const auto& d : conf.distributions) {
        web::Json dj = web::Json::object();
        dj["codename"] = web::Json::string(d.codename);
        dj["suite"] = web::Json::string(d.suite);
        dj["components"] = string_array(d.components);
        dj["architectures"] = string_array(target_archs_for(r, &d));
        dists.push_back(std::move(dj));
      }
    }
    rj["distributions"] = std::move(dists);
    repos.push_back(std::move(rj));
  }
  root["repos"] = std::move(repos);
  return root;
}

bool resolve_api_target(Server& s, const std::string& repo_name, const std::string& codename,
                        const std::string& component, Repo* repo, RepoConf* conf,
                        const Distribution** dist, std::string* comp, Resp* error) {
  const Repo* rp = find_repo(s.cfg, repo_name);
  if (!rp) {
    *error = api_error(MHD_HTTP_NOT_FOUND, "repo_not_found", "repository not found: " + repo_name);
    return false;
  }
  *conf = parse_repo_conf(repo_conf_path(*rp));
  if (!conf->ok) {
    *error = api_error(MHD_HTTP_BAD_REQUEST, "repo_config_error", conf->error);
    return false;
  }
  const Distribution* d = find_dist(*conf, codename);
  if (!d) {
    *error = api_error(MHD_HTTP_NOT_FOUND, "target_invalid",
                       "distribution not found: " + codename);
    return false;
  }
  std::string c = component.empty() ? (d->components.empty() ? "main" : d->components.front())
                                    : component;
  if (!d->components.empty() &&
      std::find(d->components.begin(), d->components.end(), c) == d->components.end()) {
    *error = api_error(MHD_HTTP_NOT_FOUND, "target_invalid",
                       "component not found: " + component);
    return false;
  }
  *repo = *rp;
  repo->codename = d->codename;
  repo->component = c;
  *dist = d;
  *comp = c;
  return true;
}

web::Json packages_json(Server& s, const Repo& repo, const RepoConf& conf, const Distribution* dist,
                        const std::string& component, bool* ok) {
  const std::vector<std::string> archs = target_archs_for(repo, dist);
  RepoState st = load_repo_state(effective_base(repo, conf), repo.codename, component, archs);

  web::Json o = web::Json::object();
  o["ok"] = web::Json::boolean(st.ok);
  o["repo"] = web::Json::string(repo.name);
  o["codename"] = web::Json::string(repo.codename);
  o["component"] = web::Json::string(component);
  o["architectures"] = string_array(archs);
  web::Json items = web::Json::array();
  web::Json pool = web::Json::array();
  if (!st.ok) {
    o["error"] = web::Json::string(st.error);
    *ok = false;
  } else {
    o["error"] = web::Json::string("");
    *ok = true;
    std::map<std::string, std::string> sources;
    std::map<std::pair<std::string, std::string>, std::set<std::string>> binaries;
    for (const auto& [key, ver] : st.index) {
      auto bar = key.rfind('|');
      std::string pkg = bar == std::string::npos ? key : key.substr(0, bar);
      std::string arch = bar == std::string::npos ? "" : key.substr(bar + 1);
      if (arch == "source") {
        sources[pkg] = ver;
      } else {
        binaries[{pkg, ver}].insert(arch);
      }
    }
    for (const auto& [name, ver] : sources) {
      web::Json it = web::Json::object();
      it["source"] = web::Json::boolean(true);
      it["name"] = web::Json::string(name);
      it["version"] = web::Json::string(ver);
      it["archs"] = web::Json::array();
      items.push_back(std::move(it));
    }
    for (const auto& [pv, arches] : binaries) {
      web::Json it = web::Json::object();
      it["source"] = web::Json::boolean(false);
      it["name"] = web::Json::string(pv.first);
      it["version"] = web::Json::string(pv.second);
      it["archs"] = string_array(std::vector<std::string>(arches.begin(), arches.end()));
      items.push_back(std::move(it));
    }
    for (const auto& [name, pf] : st.pool) {
      (void)name;
      web::Json pj = web::Json::object();
      pj["name"] = web::Json::string(pf.name);
      pj["path"] = web::Json::string(pf.pool_path);
      pj["sha256"] = web::Json::string(pf.sha256);
      pj["size"] = web::Json::uinteger(pf.size);
      pool.push_back(std::move(pj));
    }
  }
  o["items"] = std::move(items);
  o["pool"] = std::move(pool);
  return o;
}

bool valid_version_string(const std::string& v) {
  if (v.empty() || v.size() > 200 || v.front() == '-') return false;
  for (unsigned char c : v) {
    if (std::isalnum(c) || c == '.' || c == '+' || c == '-' || c == '~' || c == ':' || c == '_') {
      continue;
    }
    return false;
  }
  return true;
}

}  // namespace

Resp handle_api(Server& s, Req& req, Lang lang) {
  static const std::string kPrefix = "/api/v1";
  if (!web::starts_with(req.url, kPrefix) ||
      (req.url.size() > kPrefix.size() && req.url[kPrefix.size()] != '/')) {
    return api_error(MHD_HTTP_NOT_FOUND, "not_found", "unknown endpoint");
  }
  const std::string path = req.url.substr(kPrefix.size());
  const std::vector<std::string> seg = split_path_segments(path);
  const bool is_get = req.method == "GET";
  const bool is_post = req.method == "POST";
  if (!is_get && !is_post) {
    Resp r = api_error(MHD_HTTP_METHOD_NOT_ALLOWED, "method_not_allowed", "method not allowed");
    r.headers.emplace_back("Allow", "GET, POST");
    return r;
  }

  auto json_response = [&](int status, const web::Json& body, const std::string& location = {}) {
    Resp r = make_api_json(status, body);
    if (!location.empty()) r.headers.emplace_back("Location", location);
    return r;
  };

  // ---- info / health ------------------------------------------------------
  if (seg.empty() || (seg.size() == 1 && seg[0] == "info")) {
    if (!is_get) return method_not_allowed("GET");
    web::Json o = web::Json::object();
    o["name"] = web::Json::string("rpp-release-tool");
    o["version"] = web::Json::string(RPP_VERSION);
    o["api_version"] = web::Json::integer(1);
    o["features"] = string_array({"publish", "sync", "repo"});
    web::Json limits = web::Json::object();
    const std::uint64_t max_upload =
        static_cast<std::uint64_t>(std::max(1, s.cfg.web.max_upload_mb)) * 1024ull * 1024ull;
    limits["max_upload_bytes"] = web::Json::uinteger(max_upload);
    limits["max_extract_bytes"] =
        web::Json::uinteger(static_cast<std::uint64_t>(std::max(1, s.cfg.web.max_extract_mb)) *
                            1024ull * 1024ull);
    limits["max_files"] = web::Json::integer(std::max(1, s.cfg.web.max_files));
    o["limits"] = std::move(limits);
    return json_response(MHD_HTTP_OK, o);
  }
  if (seg.size() == 1 && seg[0] == "health") {
    if (!is_get) return method_not_allowed("GET");
    web::Json o = web::Json::object();
    o["ok"] = web::Json::boolean(true);
    return json_response(MHD_HTTP_OK, o);
  }

  // ---- repos ---------------------------------------------------------------
  if (seg.size() == 1 && seg[0] == "repos") {
    if (!is_get) return method_not_allowed("GET");
    return json_response(MHD_HTTP_OK, repo_list_json(s));
  }
  if (seg.size() == 4 && seg[0] == "repos" && seg[3] == "packages") {
    if (!is_get) return method_not_allowed("GET");
    Repo repo;
    RepoConf conf;
    const Distribution* dist = nullptr;
    std::string comp;
    Resp err;
    if (!resolve_api_target(s, seg[1], seg[2], "", &repo, &conf, &dist, &comp, &err)) return err;
    bool ok = false;
    web::Json o = packages_json(s, repo, conf, dist, comp, &ok);
    return json_response(MHD_HTTP_OK, o);
  }
  if (seg.size() == 5 && seg[0] == "repos" && seg[4] == "packages") {
    if (!is_get) return method_not_allowed("GET");
    Repo repo;
    RepoConf conf;
    const Distribution* dist = nullptr;
    std::string comp;
    Resp err;
    if (!resolve_api_target(s, seg[1], seg[2], seg[3], &repo, &conf, &dist, &comp, &err)) return err;
    bool ok = false;
    web::Json o = packages_json(s, repo, conf, dist, comp, &ok);
    return json_response(MHD_HTTP_OK, o);
  }
  if (seg.size() == 3 && seg[0] == "repos" && seg[2] == "overrides") {
    if (!is_post) return method_not_allowed("POST");
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, false)) return err;
    std::vector<std::string> packages;
    if (!read_string_array(body, "packages", true, &packages, &err)) return err;
    OverrideOutcome res = add_overrides(s, seg[1], packages);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    web::Json o = web::Json::object();
    o["added"] = string_array(res.added);
    o["skipped"] = string_array(res.skipped);
    return json_response(MHD_HTTP_OK, o);
  }
  if (seg.size() == 5 && seg[0] == "repos" && seg[4] == "manage") {
    if (!is_post) return method_not_allowed("POST");
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, false)) return err;
    std::string action;
    if (!read_optional_string(body, "action", &action, &err)) return err;
    if (action.empty()) {
      return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument", "missing field: action");
    }
    std::string confirm;
    if (!read_optional_string(body, "confirm", &confirm, &err)) return err;
    std::vector<ManageItem> items;
    if (const web::Json* ij = body.find("items")) {
      if (!ij->is_array()) {
        return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument", "field must be an array: items");
      }
      for (const auto& v : ij->as_array()) {
        if (!v.is_object()) {
          return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                           "items must contain objects");
        }
        ManageItem item;
        if (!read_optional_string(v, "type", &item.type, &err) ||
            !read_optional_string(v, "name", &item.name, &err) ||
            !read_optional_string(v, "version", &item.version, &err)) {
          return err;
        }
        if (item.type != "deb" && item.type != "source") {
          return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                           "item type must be 'deb' or 'source'");
        }
        if (!valid_package_name(item.name)) {
          return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                           "invalid package name: " + item.name);
        }
        if (!item.version.empty() && !valid_version_string(item.version)) {
          return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                           "invalid package version: " + item.version);
        }
        items.push_back(std::move(item));
      }
    }
    ManageOutcome res =
        start_manage(s, seg[1], seg[2], seg[3], action, items, confirm, lang);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    web::Json o = web::Json::object();
    o["job_id"] = web::Json::string(res.job_id);
    o["result_url"] = web::Json::string(res.result_url);
    return json_response(MHD_HTTP_ACCEPTED, o, "/api/v1/jobs/" + res.job_id);
  }

  // ---- uploads -------------------------------------------------------------
  if (seg.size() == 1 && seg[0] == "uploads") {
    if (is_get) {
      web::Json root = web::Json::object();
      web::Json arr = web::Json::array();
      for (const auto& meta : web::list_uploads(s.cfg.web)) {
        arr.push_back(upload_summary_json(meta));
      }
      root["uploads"] = std::move(arr);
      return json_response(MHD_HTTP_OK, root);
    }
    // POST /api/v1/uploads (multipart/form-data)
    std::string ct = lower_ascii(req.content_type);
    if (ct.rfind("multipart/form-data", 0) != 0) {
      return api_error(MHD_HTTP_UNSUPPORTED_MEDIA_TYPE, "unsupported_media_type",
                       "Content-Type must be multipart/form-data");
    }
    if (req.too_large) {
      return api_error(MHD_HTTP_CONTENT_TOO_LARGE, "upload_too_large",
                       "upload exceeds size limit");
    }
    if (!req.error.empty()) {
      const bool too_many = req.error.find("too many files") != std::string::npos;
      return api_error(MHD_HTTP_BAD_REQUEST, too_many ? "too_many_files" : "bad_request",
                       req.error);
    }
    if (req.files.empty()) {
      return api_error(MHD_HTTP_BAD_REQUEST, "no_files", "no file selected");
    }
    std::string target_pin;
    std::string target_raw;
    auto tit = req.form.find("target");
    if (tit != req.form.end() && !tit->second.empty()) {
      target_raw = tit->second;
    } else {
      auto rt = req.form.find("target_repo");
      auto ct = req.form.find("target_codename");
      auto mt = req.form.find("target_component");
      if (rt != req.form.end() && !rt->second.empty()) {
        target_raw = rt->second + "|" + (ct == req.form.end() ? "" : ct->second) + "|" +
                     (mt == req.form.end() ? "" : mt->second);
      }
    }
    if (!target_raw.empty()) {
      Repo repo;
      RepoConf conf;
      const Distribution* dist = nullptr;
      std::vector<std::string> archs;
      std::string err;
      if (!resolve_target(s, target_raw, &repo, &conf, &dist, &archs, &err, lang)) {
        return api_error(MHD_HTTP_BAD_REQUEST, "target_invalid", err);
      }
      target_pin = repo.name + "|" + repo.codename + "|" + repo.component;
    }
    UploadStartOutcome res = start_upload(s, req.files, target_pin);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    web::Json o = web::Json::object();
    o["upload_id"] = web::Json::string(res.upload_id);
    o["job_id"] = web::Json::string(res.job_id);
    o["status"] = web::Json::string("extracting");
    if (!target_pin.empty()) o["target"] = target_from_pin(target_pin);
    return json_response(MHD_HTTP_ACCEPTED, o, "/api/v1/jobs/" + res.job_id);
  }
  if (seg.size() == 2 && seg[0] == "uploads") {
    if (!is_get) return method_not_allowed("GET");
    fs::path dir = upload_dir_for(s, seg[1]);
    if (dir.empty()) {
      return api_error(MHD_HTTP_NOT_FOUND, "upload_not_found", "upload not found");
    }
    web::UploadMeta meta = web::read_meta(dir);
    web::UploadView view = build_upload_view(s, meta);
    return json_response(MHD_HTTP_OK, upload_detail_json(s, meta, view));
  }
  if (seg.size() == 3 && seg[0] == "uploads" && seg[2] == "fixes") {
    if (!is_post) return method_not_allowed("POST");
    fs::path dir = upload_dir_for(s, seg[1]);
    if (dir.empty()) {
      return api_error(MHD_HTTP_NOT_FOUND, "upload_not_found", "upload not found");
    }
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, false)) return err;
    std::vector<std::string> fix_ids;
    if (!read_string_array(body, "fix_ids", true, &fix_ids, &err)) return err;
    web::UploadMeta meta = web::read_meta(dir);
    if (!upload_is_ready(s, meta)) {
      return api_error(MHD_HTTP_CONFLICT, "upload_not_ready",
                       tr_lang("web.upload.not_ready", lang));
    }
    FixApplyOutcome res = apply_upload_fixes(s, meta, fix_ids);
    web::Json o = web::Json::object();
    o["applied"] = string_array(res.applied);
    o["log"] = web::Json::string(res.log);
    return json_response(MHD_HTTP_OK, o);
  }
  if (seg.size() == 3 && seg[0] == "uploads" && seg[2] == "previews") {
    if (!is_post) return method_not_allowed("POST");
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, true)) return err;
    std::string target;
    bool has_target = false;
    if (!read_target_object(body, "target", &target, &has_target, &err)) return err;
    bool use_default = true;
    std::vector<std::size_t> selected;
    if (const web::Json* sv = body.find("sets")) {
      if (!sv->is_array()) {
        return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument", "field must be an array: sets");
      }
      use_default = false;
      if (sv->as_array().empty()) {
        return api_error(kHttpUnprocessable, "no_sets_selected",
                         "at least one set index is required");
      }
      for (const auto& item : sv->as_array()) {
        if (!item.is_int() || item.as_int() < 0) {
          return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                           "sets must contain non-negative integers");
        }
        selected.push_back(static_cast<std::size_t>(item.as_int()));
      }
    }
    (void)has_target;
    PreviewOutcome res = create_preview(s, seg[1], target, selected, use_default, lang);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    return json_response(MHD_HTTP_CREATED, preview_json(s, *res.preview),
                         "/api/v1/previews/" + res.preview->id);
  }

  // ---- previews / publish --------------------------------------------------
  if (seg.size() == 1 && seg[0] == "previews") {
    if (!is_get) return method_not_allowed("GET");
    web::Json root = web::Json::object();
    web::Json arr = web::Json::array();
    std::vector<std::shared_ptr<Preview>> previews;
    {
      std::lock_guard<std::mutex> lg(s.preview_mu);
      for (const auto& [id, pv] : s.previews) {
        (void)id;
        if (pv) previews.push_back(pv);
      }
    }
    std::sort(previews.begin(), previews.end(), [](const auto& a, const auto& b) {
      if (a->created != b->created) return a->created > b->created;
      return a->id > b->id;
    });
    for (const auto& pv : previews) arr.push_back(preview_summary_json(*pv));
    root["previews"] = std::move(arr);
    return json_response(MHD_HTTP_OK, root);
  }
  if (seg.size() == 2 && seg[0] == "previews") {
    if (!is_get) return method_not_allowed("GET");
    std::shared_ptr<Preview> pv = lookup_preview(s, seg[1]);
    if (!pv) {
      return api_error(MHD_HTTP_NOT_FOUND, "preview_not_found",
                       "preview not found or expired");
    }
    return json_response(MHD_HTTP_OK, preview_json(s, *pv));
  }
  if (seg.size() == 3 && seg[0] == "previews" && seg[2] == "publish") {
    if (!is_post) return method_not_allowed("POST");
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, true)) return err;
    bool ack = false;
    if (const web::Json* av = body.find("ack")) {
      if (!av->is_bool()) {
        return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument", "field must be a boolean: ack");
      }
      ack = av->as_bool();
    }
    std::string typed;
    if (!read_optional_string(body, "typed", &typed, &err)) return err;
    PublishOutcome res = start_publish(s, seg[1], ack, typed, lang);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    web::Json o = web::Json::object();
    o["job_id"] = web::Json::string(res.job_id);
    o["upload_id"] = web::Json::string(res.upload_id);
    return json_response(MHD_HTTP_ACCEPTED, o, "/api/v1/jobs/" + res.job_id);
  }

  // ---- jobs ----------------------------------------------------------------
  if (seg.size() == 1 && seg[0] == "jobs") {
    if (!is_get) return method_not_allowed("GET");
    web::Json root = web::Json::object();
    web::Json arr = web::Json::array();
    for (const auto& job : s.jobs.list()) {
      if (job) arr.push_back(job_summary_json(*job));
    }
    root["jobs"] = std::move(arr);
    return json_response(MHD_HTTP_OK, root);
  }
  if (seg.size() == 2 && seg[0] == "jobs") {
    if (!is_get) return method_not_allowed("GET");
    auto job = s.jobs.get(seg[1]);
    if (!job) return api_error(MHD_HTTP_NOT_FOUND, "job_not_found", "job not found or expired");
    return json_response(MHD_HTTP_OK, job_json(seg[1], *job));
  }

  // ---- sync ----------------------------------------------------------------
  if (seg.size() == 1 && seg[0] == "sync") {
    if (!is_get) return method_not_allowed("GET");
    web::Json root = web::Json::object();
    web::Json arr = web::Json::array();
    {
      std::lock_guard<std::mutex> lg(s.cfg_mu);
      for (const auto& job : s.cfg.syncs) arr.push_back(sync_json(job));
    }
    root["jobs"] = std::move(arr);
    return json_response(MHD_HTTP_OK, root);
  }
  if (seg.size() == 2 && seg[0] == "sync") {
    if (!is_get) return method_not_allowed("GET");
    web::Json out = web::Json::object();
    {
      std::lock_guard<std::mutex> lg(s.cfg_mu);
      const SyncJob* job = find_sync(s.cfg, seg[1]);
      if (!job) {
        return api_error(MHD_HTTP_NOT_FOUND, "sync_job_not_found", "sync job not found");
      }
      out = sync_json(*job);
    }
    return json_response(MHD_HTTP_OK, out);
  }
  if (seg.size() == 3 && seg[0] == "sync" && seg[2] == "packages") {
    if (!is_post) return method_not_allowed("POST");
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, false)) return err;
    std::vector<std::string> packages;
    if (!read_string_array(body, "packages", true, &packages, &err)) return err;
    for (const auto& p : packages) {
      if (p.empty()) {
        return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                         "package names must not be empty");
      }
      if (p.front() == '-') {
        return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                         "package names must not start with '-': " + p);
      }
      for (unsigned char c : p) {
        if (std::isspace(c) || c < 0x20 || c == 0x7f) {
          return api_error(MHD_HTTP_BAD_REQUEST, "invalid_argument",
                           "package names must not contain whitespace: " + p);
        }
      }
    }
    SyncSaveOutcome res = save_sync_packages(s, seg[1], packages, lang);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    web::Json out = web::Json::object();
    {
      std::lock_guard<std::mutex> lg(s.cfg_mu);
      const SyncJob* job = find_sync(s.cfg, seg[1]);
      if (!job) return api_error(MHD_HTTP_INTERNAL_SERVER_ERROR, "internal_error",
                                 "sync job disappeared after save");
      out = sync_json(*job);
    }
    return json_response(MHD_HTTP_OK, out);
  }
  if (seg.size() == 3 && seg[0] == "sync" && seg[2] == "run") {
    if (!is_post) return method_not_allowed("POST");
    web::Json body;
    Resp err;
    if (!parse_json_body(req, &body, &err, true)) return err;
    SyncRunOutcome res = start_sync_run(s, seg[1], lang);
    if (!res.ok) return api_error(res.status, res.code, res.message);
    web::Json o = web::Json::object();
    o["job_id"] = web::Json::string(res.job_id);
    o["upload_id"] = web::Json::string(res.upload_id);
    o["target"] = target_from_pin(res.target);
    return json_response(MHD_HTTP_ACCEPTED, o, "/api/v1/jobs/" + res.job_id);
  }

  return api_error(MHD_HTTP_NOT_FOUND, "not_found", "unknown endpoint");
}

}  // namespace rpp
