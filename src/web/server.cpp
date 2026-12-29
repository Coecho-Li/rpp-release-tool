#include "web/server.hpp"

#include <arpa/inet.h>
#include <fcntl.h>
#include <microhttpd.h>
#include <netdb.h>
#include <netinet/in.h>
#include <signal.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <csignal>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#include "checks.hpp"
#include "config.hpp"
#include "diff.hpp"
#include "exec.hpp"
#include "i18n.hpp"
#include "overrides.hpp"
#include "publish.hpp"
#include "repo_state.hpp"
#include "reprepro_conf.hpp"
#include "scan.hpp"
#include "smart.hpp"
#include "stage.hpp"
#include "sync.hpp"
#include "web/api.hpp"
#include "web/internal.hpp"
#include "web/pages.hpp"
#include "web/uploads.hpp"
#include "web/util.hpp"

namespace rpp {

using web::format_time;
using web::human_bytes;
using web::html_escape;
using web::json_escape;
using web::random_id;
using web::sanitize_filename;
using web::url_encode;

constexpr std::size_t kMaxRequestFiles = 64;
constexpr std::size_t kMaxFormField = 64 * 1024;
constexpr std::size_t kMaxJobLogJson = 64 * 1024;

std::atomic<bool>* g_stop = nullptr;

// Per-request state.  Deleted by MHD's request-completed callback, which also
// removes the temporary upload directory if the request failed half-way.
struct Conn {
  bool post = false;
  bool multipart = false;
  bool done = false;
  bool too_large = false;
  std::string error;
  std::string body;  // url-encoded POST bodies (application/x-www-form-urlencoded)
  fs::path tmpdir;
  std::vector<fs::path> files;
  std::vector<std::pair<std::string, std::string>> fields;
  std::string field_key;
  std::string field_val;
  MHD_PostProcessor* pp = nullptr;
  std::unique_ptr<std::ofstream> current;
  std::string current_name;
  std::uint64_t bytes = 0;
  std::uint64_t limit = 0;

  ~Conn() {
    if (pp) MHD_destroy_post_processor(pp);
    if (current) current->close();
    if (!tmpdir.empty()) {
      std::error_code ec;
      fs::remove_all(tmpdir, ec);
    }
  }
};

bool path_within(const fs::path& base, const fs::path& p) {
  auto rel = p.lexically_relative(base);
  if (rel.empty() || rel.is_absolute()) return false;
  const std::string native = rel.native();
  return native != ".." && native.rfind("../", 0) != 0 && native.rfind("..\\", 0) != 0;
}

std::string get_header(MHD_Connection* c, const char* name) {
  const char* v = MHD_lookup_connection_value(c, MHD_HEADER_KIND, name);
  return v ? std::string(v) : std::string{};
}

MHD_Result collect_pair(void* cls, enum MHD_ValueKind, const char* key, const char* value) {
  auto* out = static_cast<std::vector<std::pair<std::string, std::string>>*>(cls);
  if (key) out->emplace_back(key, value ? value : "");
  return MHD_YES;
}

void fill_query(Req& req, MHD_Connection* c) {
  MHD_get_connection_values(c, MHD_GET_ARGUMENT_KIND, &collect_pair, &req.pairs);
  for (auto& [k, v] : req.pairs) req.query[k] = v;
}

Lang parse_lang_or(const std::string& s, Lang fallback) {
  bool ok = false;
  Lang l = parse_lang(s, &ok);
  return ok ? l : fallback;
}

Lang accept_language_or(const std::string& header, Lang fallback) {
  Lang best = fallback;
  double best_q = -1.0;
  std::size_t start = 0;
  while (start <= header.size()) {
    std::size_t comma = header.find(',', start);
    std::string item = header.substr(
        start, comma == std::string::npos ? std::string::npos : comma - start);
    double q = 1.0;
    std::size_t semi = item.find(';');
    std::string tag = item;
    if (semi != std::string::npos) {
      tag = item.substr(0, semi);
      std::string rest = item.substr(semi + 1);
      std::size_t qpos = rest.find("q=");
      if (qpos != std::string::npos) {
        char* end = nullptr;
        double parsed = std::strtod(rest.c_str() + qpos + 2, &end);
        if (end != rest.c_str() + qpos + 2) q = parsed;
      }
    }
    bool ok = false;
    Lang candidate = parse_lang(tag, &ok);
    if (ok && q > 0.0 && q > best_q) {
      best = candidate;
      best_q = q;
    }
    if (comma == std::string::npos) break;
    start = comma + 1;
  }
  return best;
}

Lang request_lang(Server& s, Req& req, MHD_Connection* c) {
  auto it = req.query.find("lang");
  if (it != req.query.end()) return parse_lang_or(it->second, s.default_lang);
  std::string cookie = get_header(c, "Cookie");
  std::size_t pos = 0;
  while (pos < cookie.size()) {
    std::size_t semi = cookie.find(';', pos);
    std::string part = cookie.substr(pos, semi == std::string::npos ? std::string::npos : semi - pos);
    while (!part.empty() && (part.front() == ' ' || part.front() == '\t')) part.erase(part.begin());
    if (part.rfind("rpp_lang=", 0) == 0) {
      return parse_lang_or(part.substr(9), s.default_lang);
    }
    if (semi == std::string::npos) break;
    pos = semi + 1;
  }
  const std::string accept = get_header(c, "Accept-Language");
  if (!accept.empty()) return accept_language_or(accept, s.default_lang);
  return s.default_lang;
}

std::string flash(Req& req) {
  auto it = req.query.find("msg");
  return it == req.query.end() ? std::string{} : it->second;
}

Resp make_html(int status, std::string body) {
  Resp r;
  r.status = status;
  r.body = std::move(body);
  return r;
}

Resp redirect(std::string loc) {
  Resp r;
  r.status = MHD_HTTP_SEE_OTHER;
  r.body = "redirect";
  r.type = "text/plain; charset=utf-8";
  r.headers.emplace_back("Location", std::move(loc));
  return r;
}

Resp make_json(int status, std::string body) {
  Resp r;
  r.status = status;
  r.body = std::move(body);
  r.type = "application/json; charset=utf-8";
  return r;
}

Resp error_page(Lang lang, int status, const std::string& title, const std::string& msg) {
  return make_html(status, web::render_error(lang, title, msg));
}

void send_response(MHD_Connection* c, Resp& r, Lang lang) {
  MHD_Response* resp = nullptr;
  if (r.fd >= 0) {
    resp = MHD_create_response_from_fd64(static_cast<uint64_t>(r.fd_size), r.fd);
    if (resp) {
      r.fd = -1;  // owned by MHD now
    } else {
      ::close(r.fd);
      r.fd = -1;
    }
  } else {
    resp = MHD_create_response_from_buffer(r.body.size(), const_cast<char*>(r.body.data()),
                                           MHD_RESPMEM_MUST_COPY);
  }
  if (!resp) return;
  MHD_add_response_header(resp, "Content-Type", r.type.c_str());
  MHD_add_response_header(resp, "Cache-Control", "no-store");
  MHD_add_response_header(resp, "X-Content-Type-Options", "nosniff");
  MHD_add_response_header(resp, "X-Frame-Options", "DENY");
  MHD_add_response_header(resp, "Referrer-Policy", "same-origin");
  MHD_add_response_header(resp, "Content-Security-Policy",
                          "default-src 'self'; img-src 'self' data:; style-src 'self' 'unsafe-inline'; "
                          "script-src 'self'; form-action 'self'; base-uri 'none'; frame-ancestors 'none'");
  std::string cookie = std::string("rpp_lang=") + lang_code(lang) +
                       "; Path=/; HttpOnly; SameSite=Lax";
  MHD_add_response_header(resp, "Set-Cookie", cookie.c_str());
  for (const auto& [k, v] : r.headers) MHD_add_response_header(resp, k.c_str(), v.c_str());
  MHD_queue_response(c, r.status, resp);
  MHD_destroy_response(resp);
}

std::vector<web::UploadRow> upload_rows(Server& s) {
  std::vector<web::UploadRow> out;
  for (const auto& m : web::list_uploads(s.cfg.web)) {
    web::UploadRow r;
    r.id = m.id;
    r.created = m.created;
    r.status = m.status;
    r.bytes = m.bytes;
    r.files = m.files;
    r.archives = m.archives.size();
    out.push_back(std::move(r));
  }
  return out;
}

std::string safe_id(const std::string& id) {
  if (id.empty() || id.size() > 64) return {};
  for (char ch : id) {
    if (!std::isalnum(static_cast<unsigned char>(ch))) return {};
  }
  return id;
}

fs::path upload_dir_for(Server& s, const std::string& id) {
  std::string safe = safe_id(id);
  if (safe.empty()) return {};
  std::error_code ec;
  fs::path p = web::upload_root(s.cfg.web) / safe;
  if (!fs::is_directory(p, ec)) return {};
  return p;
}

bool upload_is_ready(const Server& s, const web::UploadMeta& meta) {
  if (meta.id.empty()) return false;
  if (meta.status == "extracting" || meta.status == "syncing" || meta.status == "failed") {
    return false;
  }
  if (s.jobs.running_for("/uploads/" + meta.id)) return false;
  return true;
}

bool resolve_target(Server& s, const std::string& target, Repo* repo, RepoConf* conf,
                    const Distribution** dist, std::vector<std::string>* archs, std::string* err,
                    Lang lang) {
  std::vector<std::string> parts;
  std::size_t pos = 0;
  while (pos <= target.size()) {
    std::size_t bar = target.find('|', pos);
    parts.push_back(target.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
    if (bar == std::string::npos) break;
    pos = bar + 1;
  }
  if (parts.size() != 3) {
    if (err) *err = "invalid target";
    return false;
  }
  const Repo* rp = find_repo(s.cfg, parts[0]);
  if (!rp) {
    if (err) *err = tr_lang("web.repo_not_found", lang) + ": " + parts[0];
    return false;
  }
  *repo = *rp;
  *conf = parse_repo_conf(repo_conf_path(*repo));
  if (!conf->ok) {
    if (err) *err = conf->error;
    return false;
  }
  const Distribution* d = find_dist(*conf, parts[1]);
  if (!d) {
    if (err) *err = tr_lang("web.target_invalid", lang) + ": " + parts[1];
    return false;
  }
  *dist = d;
  repo->codename = d->codename;
  repo->component =
      parts[2].empty() ? (d->components.empty() ? "main" : d->components.front()) : parts[2];
  if (!d->components.empty() &&
      std::find(d->components.begin(), d->components.end(), repo->component) == d->components.end()) {
    if (err) *err = tr_lang("web.target_invalid", lang) + ": " + repo->component;
    return false;
  }
  *archs = target_archs_for(*repo, d);
  return true;
}

std::shared_ptr<Preview> lookup_preview(Server& s, const std::string& id) {
  fs::path expired_dir;
  std::shared_ptr<Preview> out;
  {
    std::lock_guard<std::mutex> lg(s.preview_mu);
    auto it = s.previews.find(id);
    if (it == s.previews.end()) return nullptr;
    if (std::time(nullptr) - it->second->created > 3600) {
      expired_dir = it->second->stage.dir;
      s.previews.erase(it);
    } else {
      out = it->second;
    }
  }
  if (!expired_dir.empty()) cleanup_stage(expired_dir);
  return out;
}

std::vector<std::string> set_archs(const Artifacts& art, const PackageSet& set) {
  std::vector<std::string> out;
  std::set<std::string> seen;
  for (std::size_t i : set.debs) {
    if (i < art.debs.size() && !art.debs[i].arch.empty()) seen.insert(art.debs[i].arch);
  }
  for (const auto& a : seen) out.push_back(a);
  return out;
}

web::UploadView build_upload_view(Server& s, const web::UploadMeta& meta) {
  web::UploadView v;
  v.meta = meta;
  if (!upload_is_ready(s, meta)) return v;
  fs::path content = meta.content_dir();
  std::error_code ec;
  if (!fs::is_directory(content, ec)) return v;

  Artifacts art = scan_dir(content, s.cfg.scan_depth);
  v.have_artifacts = !art.debs.empty() || !art.dscs.empty();
  v.dscs = static_cast<int>(art.dscs.size());
  v.debs = static_cast<int>(art.debs.size());
  v.changes = static_cast<int>(art.changes.size());

  UiState state = load_state(default_state_path());
  TargetInference inf = infer_targets(s.cfg, art, &state);
  v.infer_ok = inf.error.empty();
  v.infer_error = inf.error;
  v.best = inf.best;
  v.ambiguous = inf.ambiguous;
  for (const auto& c : inf.candidates) {
    web::TargetOption o;
    o.repo = c.repo;
    o.codename = c.codename;
    o.component = c.component;
    o.archs = c.archs;
    o.score = c.score;
    v.targets.push_back(std::move(o));
  }

  // A selective sync pins the destination explicitly: its .dsc/.changes still
  // carry the upstream suite, which must not override the local target.
  int best = inf.best;
  if (!meta.target.empty()) {
    int found = -1;
    for (std::size_t i = 0; i < v.targets.size(); ++i) {
      const auto& o = v.targets[i];
      if (o.repo + "|" + o.codename + "|" + o.component == meta.target) {
        found = static_cast<int>(i);
        break;
      }
    }
    if (found < 0) {
      Repo pr;
      RepoConf pc;
      const Distribution* pd = nullptr;
      std::vector<std::string> pa;
      std::string perr;
      if (resolve_target(s, meta.target, &pr, &pc, &pd, &pa, &perr, s.default_lang)) {
        web::TargetOption o;
        o.repo = pr.name;
        o.codename = pr.codename;
        o.component = pr.component;
        o.archs = pa;
        o.score = v.targets.empty() ? 1000 : v.targets.front().score + 1;
        v.targets.insert(v.targets.begin(), std::move(o));
        found = 0;
      }
    }
    if (found >= 0) {
      best = found;
      v.ambiguous = false;
      v.infer_ok = true;
    }
  }
  v.best = best;

  std::vector<PackageSet> sets = group_artifacts(art);
  Repo repo;
  RepoConf conf;
  const Distribution* dist = nullptr;
  std::vector<std::string> archs;
  RepoState st;
  if (best >= 0 && best < static_cast<int>(v.targets.size())) {
    const auto& b = v.targets[static_cast<std::size_t>(best)];
    std::string target = b.repo + "|" + b.codename + "|" + b.component;
    std::string err;
    if (resolve_target(s, target, &repo, &conf, &dist, &archs, &err, s.default_lang)) {
      st = load_repo_state(effective_base(repo, conf), repo.codename, repo.component, archs);
      std::string oe;
      Overrides ov = load_overrides(effective_base(repo, conf), &oe);
      v.fixes = suggest_fixes(art, ov, content);
    }
  }
  for (std::size_t i = 0; i < sets.size(); ++i) {
    web::SetRow row;
    row.index = i;
    row.dscs = static_cast<int>(sets[i].dscs.size());
    row.debs = static_cast<int>(sets[i].debs.size());
    row.archs = set_archs(art, sets[i]);
    if (!sets[i].dscs.empty() && sets[i].dscs.front() < art.dscs.size()) {
      row.source = dsc_source_name(art.dscs[sets[i].dscs.front()]);
      row.version = art.dscs[sets[i].dscs.front()].field("Version");
    } else if (!sets[i].debs.empty() && sets[i].debs.front() < art.debs.size()) {
      row.source = deb_source_name(art.debs[sets[i].debs.front()]);
      row.version = art.debs[sets[i].debs.front()].version;
    }
    std::string repo_ver;
    row.status = classify_set(st, art, sets[i], archs, &repo_ver);
    row.repo_version = repo_ver;
    v.sets.push_back(std::move(row));
  }
  std::vector<SetStatus> statuses;
  statuses.reserve(v.sets.size());
  for (const auto& row : v.sets) statuses.push_back(row.status);
  std::vector<bool> selected = default_set_selection(sets, statuses);
  for (std::size_t i = 0; i < v.sets.size(); ++i) {
    v.sets[i].selected = selected[i];
    if (selected[i]) continue;
    if (v.sets[i].status != SetStatus::Upgrade && v.sets[i].status != SetStatus::New) continue;
    // Newer version of the same source is in the default selection: show the
    // old set as superseded instead of silently hiding it.
    for (std::size_t j = 0; j < v.sets.size(); ++j) {
      if (selected[j] && v.sets[j].source == v.sets[i].source) {
        v.sets[i].superseded = true;
        break;
      }
    }
  }
  return v;
}

std::vector<std::string> preview_warnings(const std::vector<Issue>& issues, const Config& cfg) {
  std::vector<std::string> out;
  for (const auto& i : issues) {
    if (i.sev != Severity::Warn) continue;
    if (i.code == "arch.missing") out.push_back(i.msg);
    else if ((i.code == "scene.binary" || i.code == "scene.source") && cfg.policy.require_both)
      out.push_back(i.msg);
  }
  return out;
}

std::string issues_log(const std::vector<Issue>& issues) {
  std::ostringstream os;
  for (const auto& i : issues) {
    os << (i.sev == Severity::Block ? "[x] " : (i.sev == Severity::Warn ? "[!] " : "[+] ")) << i.msg;
    if (!i.file.empty()) os << "  (" << i.file.string() << ")";
    os << "\n";
  }
  return os.str();
}

std::vector<std::string> missing_overrides(const Artifacts& art, const Overrides& ov) {
  std::vector<std::string> out;
  std::set<std::string> seen;
  for (const auto& d : art.debs) {
    if (!d.priority.empty()) continue;
    if (ov.count(d.package)) continue;
    if (seen.insert(d.package).second) out.push_back(d.package);
  }
  return out;
}

std::string target_url(const Repo& repo) {
  return "/repo/" + url_encode(repo.name) + "/" + url_encode(repo.codename) + "/" +
         url_encode(repo.component);
}

std::string job_log_json(const web::Job& job) {
  std::string log = job.snapshot_log();
  if (log.size() > kMaxJobLogJson) {
    std::size_t start = log.size() - kMaxJobLogJson;
    while (start < log.size() && (static_cast<unsigned char>(log[start]) & 0xc0) == 0x80) ++start;
    log = "…\n" + log.substr(start);
  }
  return json_escape(log);
}

// Return the directory entries of `base` (canonical) below `rel`, or false when
// the relative path escapes the base.
bool list_dir(const fs::path& base, const std::string& rel_s, web::BrowseView* v,
              std::string* error) {
  std::error_code ec;
  fs::path target = rel_s.empty() ? base : fs::weakly_canonical(base / rel_s, ec);
  if (ec || !path_within(base, target)) {
    if (error) *error = "path is outside the allowed directory";
    return false;
  }
  if (!fs::is_directory(target, ec)) {
    if (error) *error = "not a directory";
    return false;
  }
  v->rel = target.lexically_relative(base);
  if (v->rel == ".") v->rel.clear();
  v->has_parent = !v->rel.empty();
  for (auto it = fs::directory_iterator(target, fs::directory_options::skip_permission_denied, ec);
       !ec && it != fs::directory_iterator(); it.increment(ec)) {
    auto st = it->symlink_status(ec);
    if (ec) continue;
    std::string name = it->path().filename().string();
    if (name == "." || name == "..") continue;
    if (fs::is_symlink(st)) continue;
    web::BrowseEntry e;
    e.name = name;
    e.dir = fs::is_directory(st);
    if (!e.dir && fs::is_regular_file(st)) e.size = fs::file_size(it->path(), ec);
    if (!e.dir && !fs::is_regular_file(st)) continue;
    v->entries.push_back(std::move(e));
  }
  if (ec) {
    if (error) *error = ec.message();
    return false;
  }
  std::sort(v->entries.begin(), v->entries.end(),
            [](const web::BrowseEntry& a, const web::BrowseEntry& b) {
              if (a.dir != b.dir) return a.dir > b.dir;
              return a.name < b.name;
            });
  return true;
}

bool make_download(const fs::path& base, const std::string& rel_s, Resp* r, std::string* error) {
  if (rel_s.empty()) {
    if (error) *error = "empty path";
    return false;
  }
  std::error_code ec;
  fs::path target = fs::weakly_canonical(base / rel_s, ec);
  if (ec || !path_within(base, target) || target == base) {
    if (error) *error = "path is outside the allowed directory";
    return false;
  }
  int fd = ::open(target.c_str(), O_RDONLY | O_CLOEXEC);
  if (fd < 0) {
    if (error) *error = "cannot open file";
    return false;
  }
  struct stat st{};
  if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
    ::close(fd);
    if (error) *error = "not a regular file";
    return false;
  }
  r->status = MHD_HTTP_OK;
  r->type = "application/octet-stream";
  r->fd = fd;
  r->fd_size = static_cast<std::uint64_t>(st.st_size);
  r->headers.emplace_back("Content-Disposition",
                          "attachment; filename=\"" + sanitize_filename(target.filename().string()) +
                              "\"");
  return true;
}

// ---- GET handlers ---------------------------------------------------------

Resp handle_get(Server& s, Req& req, Lang lang, MHD_Connection* c) {
  const std::string& url = req.url;
  if (url == "/healthz") return make_json(MHD_HTTP_OK, "{\"ok\":true}");
  if (url == "/assets/app.css") {
    Resp r = make_html(MHD_HTTP_OK, web::asset_css());
    r.type = "text/css; charset=utf-8";
    return r;
  }
  if (url == "/assets/app.js") {
    Resp r = make_html(MHD_HTTP_OK, web::asset_js());
    r.type = "application/javascript; charset=utf-8";
    return r;
  }
  if (url == "/") {
    return make_html(MHD_HTTP_OK, web::render_home(lang, s.cfg, upload_rows(s), s.csrf, flash(req)));
  }
  if (url == "/uploads") {
    return make_html(MHD_HTTP_OK, web::render_uploads(lang, upload_rows(s), s.csrf, flash(req)));
  }
  if (url == "/sync") {
    std::lock_guard<std::mutex> lg(s.cfg_mu);
    return make_html(MHD_HTTP_OK, web::render_sync(lang, s.cfg, s.csrf, flash(req)));
  }

  if (url == "/repo/browse") {
    auto it = req.query.find("repo");
    std::string repo_name = it == req.query.end() ? "" : it->second;
    const Repo* rp = find_repo(s.cfg, repo_name);
    if (!rp) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.repo_not_found", lang));
    RepoConf conf = parse_repo_conf(repo_conf_path(*rp));
    if (!conf.ok) return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", conf.error);
    fs::path base = effective_base(*rp, conf);
    std::error_code ec;
    fs::path base_c = fs::weakly_canonical(base, ec);
    if (ec) return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", tr_lang("web.repo.error", lang));
    auto pit = req.query.find("path");
    web::BrowseView v;
    v.repo = repo_name;
    v.browse_href = "/repo/browse?repo=" + url_encode(repo_name);
    v.download_href = "/repo/download?repo=" + url_encode(repo_name);
    std::string err;
    if (!list_dir(base_c, pit == req.query.end() ? "" : pit->second, &v, &err)) {
      return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", err);
    }
    return make_html(MHD_HTTP_OK, web::render_browse(lang, v, s.csrf, flash(req)));
  }

  if (url == "/repo/download") {
    auto rit = req.query.find("repo");
    auto pit = req.query.find("path");
    std::string repo_name = rit == req.query.end() ? "" : rit->second;
    const Repo* rp = find_repo(s.cfg, repo_name);
    if (!rp || pit == req.query.end()) {
      return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.not_found", lang));
    }
    RepoConf conf = parse_repo_conf(repo_conf_path(*rp));
    if (!conf.ok) return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", conf.error);
    std::error_code ec;
    fs::path base_c = fs::weakly_canonical(effective_base(*rp, conf), ec);
    Resp r;
    std::string err;
    if (ec || !make_download(base_c, pit->second, &r, &err)) {
      return error_page(lang, MHD_HTTP_NOT_FOUND, "404", err.empty() ? "not found" : err);
    }
    return r;
  }

  static const std::string kUploads = "/uploads/";
  if (web::starts_with(url, kUploads)) {
    std::string rest = url.substr(kUploads.size());
    std::size_t slash = rest.find('/');
    std::string id = slash == std::string::npos ? rest : rest.substr(0, slash);
    std::string action = slash == std::string::npos ? "" : rest.substr(slash + 1);
    fs::path dir = upload_dir_for(s, id);
    if (dir.empty()) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.not_found", lang));
    web::UploadMeta meta = web::read_meta(dir);
    std::error_code ec;
    fs::path content_c = fs::weakly_canonical(meta.content_dir(), ec);
    if (!ec && (action == "browse" || action == "download")) {
      if (!upload_is_ready(s, meta)) {
        return error_page(lang, MHD_HTTP_CONFLICT, "409", tr_lang("web.upload.not_ready", lang));
      }
      if (!fs::is_directory(content_c, ec)) {
        return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", tr_lang("web.upload.empty", lang));
      }
      auto pit = req.query.find("path");
      std::string rel = pit == req.query.end() ? "" : pit->second;
      if (action == "download") {
        Resp r;
        std::string err;
        if (!make_download(content_c, rel, &r, &err)) {
          return error_page(lang, MHD_HTTP_NOT_FOUND, "404", err.empty() ? "not found" : err);
        }
        return r;
      }
      web::BrowseView v;
      v.repo = "upload " + meta.id;
      v.browse_href = "/uploads/" + url_encode(meta.id) + "/browse";
      v.download_href = "/uploads/" + url_encode(meta.id) + "/download";
      std::string err;
      if (!list_dir(content_c, rel, &v, &err)) {
        return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", err);
      }
      return make_html(MHD_HTTP_OK, web::render_browse(lang, v, s.csrf, flash(req)));
    }
    if (action.empty()) {
      web::UploadView view = build_upload_view(s, meta);
      return make_html(MHD_HTTP_OK, web::render_upload(lang, view, s.csrf, flash(req)));
    }
    return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.not_found", lang));
  }

  static const std::string kPreview = "/preview/";
  if (web::starts_with(url, kPreview)) {
    std::string id = url.substr(kPreview.size());
    std::shared_ptr<Preview> pv = lookup_preview(s, id);
    if (!pv) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.preview_expired", lang));
    web::PreviewView v;
    v.id = pv->id;
    v.upload_id = pv->upload_id;
    v.repo = pv->repo;
    for (const auto& i : pv->issues) {
      v.issues.push_back({i.sev, i.code, i.msg, i.detail, i.file.string()});
    }
    v.diff = pv->diff;
    v.cmds = pv->cmds;
    v.blocked = pv->blocked;
    v.needs_ack = pv->needs_ack;
    v.replace = pv->replace;
    v.allow_replace = pv->allow_replace;
    v.warnings = preview_warnings(pv->issues, s.cfg);
    std::string oe;
    Overrides ov = load_overrides(effective_base(pv->repo, pv->conf), &oe);
    v.override_packages = missing_overrides(pv->art, ov);
    return make_html(MHD_HTTP_OK, web::render_preview(lang, v, s.csrf, flash(req)));
  }

  static const std::string kJobs = "/jobs/";
  if (web::starts_with(url, kJobs)) {
    std::string id = url.substr(kJobs.size());
    auto job = s.jobs.get(id);
    if (!job) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.job_not_found", lang));
    auto q = req.query.find("next");
    std::string next = q == req.query.end() ? "" : q->second;
    if (!next.empty()) {
      bool unsafe = next.front() != '/' || next.rfind("//", 0) == 0 ||
                    next.find('\\') != std::string::npos;
      for (unsigned char ch : next) {
        if (ch < 0x20 || ch == 0x7f) {
          unsafe = true;
          break;
        }
      }
      if (unsafe) next.clear();
    }
    return make_html(MHD_HTTP_OK, web::render_job(lang, id, job->kind, next, s.csrf));
  }

  static const std::string kApiJobs = "/api/jobs/";
  if (web::starts_with(url, kApiJobs)) {
    std::string id = url.substr(kApiJobs.size());
    auto job = s.jobs.get(id);
    if (!job) return make_json(MHD_HTTP_NOT_FOUND, "{\"error\":\"not found\"}");
    std::ostringstream os;
    os << "{\"state\":\"" << json_escape(job->snapshot_state()) << "\",\"progress\":"
       << job->snapshot_progress() << ",\"log\":\"" << job_log_json(*job) << "\",\"error\":\""
       << json_escape(job->snapshot_error()) << "\",\"result\":\""
       << json_escape(job->snapshot_result()) << "\"}";
    return make_json(MHD_HTTP_OK, os.str());
  }

  static const std::string kRepo = "/repo/";
  if (web::starts_with(url, kRepo)) {
    std::string tail = url.substr(kRepo.size());
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos <= tail.size()) {
      std::size_t slash = tail.find('/', pos);
      parts.push_back(tail.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos));
      if (slash == std::string::npos) break;
      pos = slash + 1;
    }
    if (parts.size() == 3) {
      const Repo* rp = find_repo(s.cfg, parts[0]);
      if (!rp) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.repo_not_found", lang));
      Repo repo = *rp;
      RepoConf conf = parse_repo_conf(repo_conf_path(repo));
      if (!conf.ok) return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", conf.error);
      const Distribution* d = find_dist(conf, parts[1]);
      if (!d) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.target_invalid", lang));
      repo.codename = d->codename;
      repo.component = parts[2].empty() ? (d->components.empty() ? "main" : d->components.front())
                                        : parts[2];
      if (!d->components.empty() &&
          std::find(d->components.begin(), d->components.end(), repo.component) ==
              d->components.end()) {
        return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.target_invalid", lang));
      }
      std::vector<std::string> archs = target_archs_for(repo, d);
      RepoState st = load_repo_state(effective_base(repo, conf), repo.codename, repo.component, archs);
      web::PackagesView v;
      v.repo = repo;
      v.codename = repo.codename;
      v.component = repo.component;
      if (!st.ok) {
        v.error = st.error;
      } else {
        std::map<std::string, std::string> sources;
        std::map<std::pair<std::string, std::string>, std::set<std::string>> binaries;
        for (const auto& [key, ver] : st.index) {
          auto bar = key.rfind('|');
          std::string pkg = bar == std::string::npos ? key : key.substr(0, bar);
          std::string arch = bar == std::string::npos ? "" : key.substr(bar + 1);
          if (arch == "source") sources[pkg] = ver;
          else binaries[{pkg, ver}].insert(arch);
        }
        for (const auto& [name, ver] : sources) {
          web::PackageRow row;
          row.source = true;
          row.name = name;
          row.version = ver;
          v.items.push_back(std::move(row));
        }
        for (const auto& [pv, arches] : binaries) {
          web::PackageRow row;
          row.source = false;
          row.name = pv.first;
          row.version = pv.second;
          row.archs.assign(arches.begin(), arches.end());
          v.items.push_back(std::move(row));
        }
        for (const auto& [name, pf] : st.pool) {
          (void)name;
          v.pool.push_back(pf);
        }
        std::sort(v.pool.begin(), v.pool.end(),
                  [](const PoolFile& a, const PoolFile& b) { return a.name < b.name; });
      }
      return make_html(MHD_HTTP_OK, web::render_packages(lang, v, s.csrf, flash(req)));
    }
  }

  return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.not_found", lang));
}

// ---- POST handlers --------------------------------------------------------

UploadStartOutcome start_upload(Server& s, std::vector<fs::path> files,
                                const std::string& target_pin) {
  UploadStartOutcome out;
  std::string err;
  if (!web::ensure_upload_root(s.cfg.web, &err)) {
    out.status = 500;
    out.code = "upload_dir_error";
    out.message = err;
    return out;
  }
  std::string id = web::make_upload_dir(s.cfg.web, &err);
  if (id.empty()) {
    out.status = 500;
    out.code = "upload_dir_error";
    out.message = err;
    return out;
  }
  fs::path root = web::upload_root(s.cfg.web);
  fs::path dir = root / id;

  web::UploadMeta meta;
  meta.id = id;
  meta.root = root;
  meta.created = std::time(nullptr);
  meta.status = "uploaded";
  if (!target_pin.empty()) meta.target = target_pin;

  std::error_code ec;
  std::set<std::string> used;
  for (const auto& src : files) {
    std::string name = sanitize_filename(src.filename().string());
    std::string base = name;
    int n = 1;
    while (!used.insert(name).second) {
      fs::path p(base);
      name = p.stem().string() + "-" + std::to_string(n++) + p.extension().string();
    }
    fs::path dst = dir / name;
    fs::rename(src, dst, ec);
    if (ec) {
      ec.clear();
      fs::copy_file(src, dst, fs::copy_options::overwrite_existing, ec);
    }
    if (ec) {
      std::error_code rm;
      fs::remove_all(dir, rm);
      out.status = 500;
      out.code = "upload_store_failed";
      out.message = std::string("cannot store uploaded file: ") + ec.message();
      return out;
    }
    std::error_code size_ec;
    meta.archives.push_back({name, fs::file_size(dst, size_ec)});
  }
  if (!web::write_meta(meta)) {
    fs::remove_all(dir, ec);
    out.status = 500;
    out.code = "upload_meta_failed";
    out.message = "cannot write meta.toml";
    return out;
  }

  auto srv = s.shared_from_this();
  std::string job = s.jobs.start("extract", [srv, meta, lang = current_lang()](web::Job& j) mutable {
    set_lang(lang);
    web::UploadMeta m = meta;
    m.root = web::upload_root(srv->cfg.web);
    web::extract_upload(m, srv->cfg.web, j);
  });
  out.ok = true;
  out.status = 202;
  out.upload_id = id;
  out.job_id = job;
  return out;
}

Resp handle_upload(Server& s, Req& req, Lang lang) {
  if (req.too_large) {
    return error_page(lang, MHD_HTTP_CONTENT_TOO_LARGE, "413", tr_lang("web.too_large", lang));
  }
  if (!req.error.empty()) return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", req.error);
  if (req.files.empty()) return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", tr_lang("web.no_files", lang));
  if (req.files.size() > kMaxRequestFiles) {
    return error_page(lang, MHD_HTTP_BAD_REQUEST, "400", tr_lang("web.too_many_files", lang));
  }

  UploadStartOutcome res = start_upload(s, req.files, "");
  if (!res.ok) return error_page(lang, MHD_HTTP_INTERNAL_SERVER_ERROR, "500", res.message);
  std::string loc = "/jobs/" + res.job_id + "?next=/uploads/" + res.upload_id;
  if (req.xhr) return make_json(MHD_HTTP_OK, "{\"redirect\":\"" + json_escape(loc) + "\"}");
  return redirect(loc);
}

std::vector<std::string> split_form_list(const std::string& raw) {
  std::vector<std::string> out;
  std::istringstream is(raw);
  std::string w;
  while (is >> w) out.push_back(w);
  return out;
}

SyncSaveOutcome save_sync_packages(Server& s, const std::string& name,
                                   const std::vector<std::string>& packages, Lang lang) {
  SyncSaveOutcome out;
  std::lock_guard<std::mutex> lg(s.cfg_mu);
  if (!find_sync(s.cfg, name)) {
    out.status = 404;
    out.code = "sync_job_not_found";
    out.message = tr_lang("web.sync.no_job", lang);
    return out;
  }
  if (packages.empty()) {
    out.status = 422;
    out.code = "empty_packages";
    out.message = tr_lang("web.sync.empty_packages", lang);
    return out;
  }
  for (const auto& p : packages) {
    if (p.empty()) {
      out.status = 400;
      out.code = "invalid_argument";
      out.message = "package names must not be empty";
      return out;
    }
    if (p.front() == '-') {
      out.status = 400;
      out.code = "invalid_argument";
      out.message = "package names must not start with '-': " + p;
      return out;
    }
    for (unsigned char c : p) {
      if (std::isspace(c) || c < 0x20 || c == 0x7f) {
        out.status = 400;
        out.code = "invalid_argument";
        out.message = "package names must not contain whitespace: " + p;
        return out;
      }
    }
  }
  Config updated = s.cfg;
  SyncJob* updated_job = find_sync(updated, name);
  if (!updated_job) {
    out.status = 404;
    out.code = "sync_job_not_found";
    out.message = tr_lang("web.sync.no_job", lang);
    return out;
  }
  updated_job->packages = packages;
  std::string err;
  if (!save_config(updated, s.cfg_path, &err)) {
    out.status = 500;
    out.code = "config_save_failed";
    out.message = tr_lang("web.sync.save_failed", lang) + ": " + err;
    return out;
  }
  s.cfg.syncs = std::move(updated.syncs);
  out.ok = true;
  out.status = 200;
  return out;
}

// Save an edited package list back to config.toml.  The source itself stays
// under version control/config management: the browser only touches the list
// of packages a configured job should fetch.
Resp handle_sync_save(Server& s, Req& req, Lang lang) {
  std::string name = req.form.count("job") ? req.form["job"] : "";
  auto packages = split_form_list(req.form.count("packages") ? req.form["packages"] : "");
  SyncSaveOutcome res = save_sync_packages(s, name, packages, lang);
  if (!res.ok) {
    int status = res.status == 404 ? MHD_HTTP_NOT_FOUND
                                   : (res.status >= 500 ? MHD_HTTP_INTERNAL_SERVER_ERROR
                                                        : MHD_HTTP_BAD_REQUEST);
    return error_page(lang, status, std::to_string(status), res.message);
  }
  return redirect("/sync?msg=" + url_encode(tr_lang("web.sync.saved", lang)));
}

SyncRunOutcome start_sync_run(Server& s, const std::string& name, Lang lang) {
  SyncRunOutcome out;
  std::lock_guard<std::mutex> cfg_lg(s.cfg_mu);
  const SyncJob* found = find_sync(s.cfg, name);
  if (!found) {
    out.status = 404;
    out.code = "sync_job_not_found";
    out.message = tr_lang("web.sync.no_job", lang);
    return out;
  }
  if (!has_command("apt-get")) {
    out.status = 400;
    out.code = "apt_unavailable";
    out.message = tr_lang("web.sync.no_apt", lang);
    return out;
  }
  if (found->packages.empty()) {
    out.status = 422;
    out.code = "empty_packages";
    out.message = tr_lang("web.sync.empty_packages", lang);
    return out;
  }

  SyncJob job = *found;
  SyncPlan plan = sync_plan(s.cfg, job);

  std::string err;
  std::string id = web::make_upload_dir(s.cfg.web, &err);
  if (id.empty()) {
    out.status = 500;
    out.code = "upload_dir_error";
    out.message = err;
    return out;
  }
  fs::path root = web::upload_root(s.cfg.web);
  fs::path dir = root / id;

  web::UploadMeta meta;
  meta.id = id;
  meta.root = root;
  meta.created = std::time(nullptr);
  meta.status = "syncing";
  meta.sync = job.name;
  if (!job.target_repo.empty()) {
    // Fill the codename/component defaults from reprepro's config so the
    // upload view can pin the exact target instead of trusting the upstream
    // suite recorded in the downloaded control files.
    std::string target_codename = job.target_codename;
    std::string target_component = job.target_component;
    if (const Repo* tr = find_repo(s.cfg, job.target_repo)) {
      RepoConf tc = parse_repo_conf(repo_conf_path(*tr));
      const Distribution* td = nullptr;
      if (!target_codename.empty()) {
        td = find_dist(tc, target_codename);
      } else if (!tc.distributions.empty()) {
        td = &tc.distributions.front();
      }
      if (td) {
        if (target_codename.empty()) target_codename = td->codename;
        if (target_component.empty())
          target_component = td->components.empty() ? "main" : td->components.front();
      }
    }
    if (!target_codename.empty())
      meta.target = job.target_repo + "|" + target_codename + "|" + target_component;
  }
  if (!web::write_meta(meta)) {
    std::error_code ec;
    fs::remove_all(dir, ec);
    out.status = 500;
    out.code = "upload_meta_failed";
    out.message = "cannot write meta.toml";
    return out;
  }

  auto srv = s.shared_from_this();
  std::string job_id = s.jobs.start("sync", [srv, meta, job, plan, lang](web::Job& j) mutable {
    set_lang(lang);
    j.set_result_url("/uploads/" + meta.id);
    j.set_progress(5);
    j.append_log(trf_lang("web.sync.started", lang, job.name) + "\n");
    SyncRequest sr;
    sr.job = job;
    sr.plan = plan;
    sr.dest = meta.content_dir();
    SyncResult r = sync_packages(sr, [&](std::string_view text) {
      j.append_log(text);
    });

    web::UploadMeta m = web::read_meta(web::upload_root(srv->cfg.web) / meta.id);
    if (m.id.empty()) return;
    std::error_code ec;
    m.files = 0;
    m.bytes = 0;
    m.archives.clear();
    for (auto& e : fs::directory_iterator(m.content_dir(),
                                          fs::directory_options::skip_permission_denied, ec)) {
      if (!e.is_regular_file(ec)) continue;
      ++m.files;
      std::error_code se;
      auto sz = e.file_size(se);
      if (!se) m.bytes += sz;
      m.archives.push_back({e.path().filename().string(), se ? 0 : sz});
    }
    if (r.ok) {
      m.status = "ready";
      m.error.clear();
      web::write_meta(m);
      j.append_log("\n" + trf_lang("web.sync.done", lang, m.files) + "\n");
      j.finish("/uploads/" + m.id);
    } else {
      m.status = "failed";
      m.error = r.error.empty() ? "sync failed" : r.error;
      web::write_meta(m);
      j.finish({}, m.error);
    }
  });
  out.ok = true;
  out.status = 202;
  out.job_id = job_id;
  out.upload_id = id;
  out.target = meta.target;
  return out;
}

Resp handle_sync_run(Server& s, Req& req, Lang lang) {
  std::string name = req.form.count("job") ? req.form["job"] : "";
  SyncRunOutcome res = start_sync_run(s, name, lang);
  if (!res.ok) {
    int status = res.status == 404 ? MHD_HTTP_NOT_FOUND
                                   : (res.status >= 500 ? MHD_HTTP_INTERNAL_SERVER_ERROR
                                                        : MHD_HTTP_BAD_REQUEST);
    return error_page(lang, status, std::to_string(status), res.message);
  }
  return redirect("/jobs/" + res.job_id + "?next=" + url_encode("/uploads/" + res.upload_id));
}

FixApplyOutcome apply_upload_fixes(Server& s, const web::UploadMeta& meta,
                                   const std::vector<std::string>& fix_ids) {
  FixApplyOutcome out;
  Artifacts art = scan_dir(meta.content_dir(), s.cfg.scan_depth);
  auto all = suggest_fixes(art, Overrides{}, meta.content_dir());
  std::set<std::string> chosen(fix_ids.begin(), fix_ids.end());
  std::vector<FixSuggestion> apply;
  for (const auto& f : all) {
    if (chosen.count(f.id)) apply.push_back(f);
  }
  out.log = apply_fixes(apply, meta.content_dir());
  for (const auto& f : apply) out.applied.push_back(f.id);
  return out;
}

Resp handle_fix(Server& s, Req& req, Lang lang, const std::string& id) {
  fs::path dir = upload_dir_for(s, id);
  if (dir.empty()) return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.not_found", lang));
  web::UploadMeta meta = web::read_meta(dir);
  if (!upload_is_ready(s, meta)) {
    return error_page(lang, MHD_HTTP_CONFLICT, "409", tr_lang("web.upload.not_ready", lang));
  }
  std::vector<std::string> ids;
  for (const auto& [k, v] : req.pairs) {
    if (k == "fix") ids.push_back(v);
  }
  FixApplyOutcome res = apply_upload_fixes(s, meta, ids);
  web::UploadView view = build_upload_view(s, meta);
  view.fix_log = res.log;
  return make_html(MHD_HTTP_OK, web::render_upload(lang, view, s.csrf, tr_lang("web.fix_done", lang)));
}

PreviewOutcome create_preview(Server& s, const std::string& upload_id, const std::string& target_in,
                              std::vector<std::size_t> selected_indices, bool use_default,
                              Lang lang) {
  PreviewOutcome out;
  fs::path dir = upload_dir_for(s, upload_id);
  if (dir.empty()) {
    out.status = 404;
    out.code = "upload_not_found";
    out.message = tr_lang("web.not_found", lang);
    return out;
  }
  web::UploadMeta meta = web::read_meta(dir);
  if (!upload_is_ready(s, meta)) {
    out.status = 409;
    out.code = "upload_not_ready";
    out.message = tr_lang("web.upload.not_ready", lang);
    return out;
  }
  fs::path content = meta.content_dir();
  std::error_code ec;
  if (!fs::is_directory(content, ec)) {
    out.status = 400;
    out.code = "upload_empty";
    out.message = tr_lang("web.upload.empty", lang);
    return out;
  }

  Artifacts art = scan_dir(content, s.cfg.scan_depth);
  std::vector<PackageSet> sets = group_artifacts(art);
  if (sets.empty()) {
    out.status = 400;
    out.code = "no_artifacts";
    out.message = tr_lang("web.no_artifacts", lang);
    return out;
  }

  std::string target = target_in;
  // An upload produced by a selective sync pins its publish target.  Honour
  // that pin when the caller lets the server infer the target.
  if (target.empty() && !meta.target.empty()) target = meta.target;
  if (target.empty()) {
    UiState state = load_state(default_state_path());
    TargetInference inf = infer_targets(s.cfg, art, &state);
    if (inf.best < 0) {
      out.status = 400;
      out.code = "target_invalid";
      out.message = inf.error.empty() ? tr_lang("web.target_invalid", lang) : inf.error;
      return out;
    }
    if (inf.ambiguous) {
      out.status = 409;
      out.code = "target_ambiguous";
      out.message = tr_lang("web.target.ambiguous", lang);
      return out;
    }
    const auto& b = inf.candidates[static_cast<std::size_t>(inf.best)];
    target = b.repo + "|" + b.codename + "|" + b.component;
  }

  Repo repo;
  RepoConf conf;
  const Distribution* dist = nullptr;
  std::vector<std::string> archs;
  std::string err;
  if (!resolve_target(s, target, &repo, &conf, &dist, &archs, &err, lang)) {
    out.status = 400;
    out.code = "target_invalid";
    out.message = err;
    return out;
  }

  std::vector<bool> selected(sets.size(), false);
  bool any_selected = false;
  for (std::size_t idx : selected_indices) {
    if (idx >= selected.size()) {
      out.status = 400;
      out.code = "invalid_set_index";
      out.message = "set index out of range: " + std::to_string(idx);
      return out;
    }
    selected[idx] = true;
    any_selected = true;
  }
  RepoState st = load_repo_state(effective_base(repo, conf), repo.codename, repo.component, archs);
  if (use_default || (!any_selected && selected_indices.empty())) {
    std::vector<SetStatus> statuses;
    statuses.reserve(sets.size());
    for (const auto& set : sets) {
      std::string rv;
      statuses.push_back(classify_set(st, art, set, archs, &rv));
    }
    selected = default_set_selection(sets, statuses);
    any_selected = false;
    for (bool s : selected) any_selected = any_selected || s;
  }
  if (!any_selected) {
    out.status = 422;
    out.code = "no_sets_selected";
    out.message = tr_lang("web.no_sets_selected", lang);
    return out;
  }

  Artifacts sel = select_artifacts(art, sets, selected);
  StageResult staged = stage_artifacts(sel);
  if (!staged.ok) {
    out.status = 500;
    out.code = "stage_failed";
    out.message = staged.error;
    return out;
  }

  std::string oe;
  Overrides ov = load_overrides(effective_base(repo, conf), &oe);
  CheckInput ci;
  ci.art = &staged.art;
  ci.policy = &s.cfg.policy;
  ci.overrides = &ov;
  ci.target_archs = archs;
  std::vector<Issue> issues = run_checks(ci);
  if (!oe.empty()) {
    issues.push_back(
        {Severity::Warn, "overrides.malformed", oe, {}, overrides_path(effective_base(repo, conf))});
  }
  PreflightInput pi;
  pi.repo = repo;
  pi.conf = conf;
  pi.art = &staged.art;
  pi.policy = &s.cfg.policy;
  pi.target_archs = archs;
  auto pf = run_preflight(pi);
  issues.insert(issues.end(), pf.begin(), pf.end());

  DiffInput di;
  di.art = &staged.art;
  di.state = &st;
  di.codename = repo.codename;
  di.component = repo.component;
  di.archs = archs;
  DiffTree diff = build_diff(di);

  bool blocked = has_blocking(issues) || (diff.modified > 0 && !s.cfg.policy.allow_replace);
  bool needs_ack = !preview_warnings(issues, s.cfg).empty();
  bool replace = diff.modified > 0;
  bool ignore_wrong = dist != nullptr && !distribution_mismatches(*dist, staged.art).empty();
  auto cmds = build_commands(repo, effective_base(repo, conf), repo.codename, repo.component,
                             staged.art, diff, s.cfg.policy.allow_replace, ignore_wrong);

  auto pv = std::make_shared<Preview>();
  pv->id = random_id(8);
  pv->upload_id = upload_id;
  pv->repo = repo;
  pv->conf = conf;
  pv->stage = staged;
  pv->art = staged.art;
  pv->issues = std::move(issues);
  pv->diff = std::move(diff);
  pv->cmds = std::move(cmds);
  pv->blocked = blocked;
  pv->needs_ack = needs_ack;
  pv->replace = replace;
  pv->allow_replace = s.cfg.policy.allow_replace;
  pv->created = std::time(nullptr);
  {
    std::lock_guard<std::mutex> lg(s.preview_mu);
    // Expire old previews, otherwise they would leak stage directories.
    const std::time_t now = std::time(nullptr);
    for (auto it = s.previews.begin(); it != s.previews.end();) {
      if (now - it->second->created > 3600) {
        cleanup_stage(it->second->stage.dir);
        it = s.previews.erase(it);
      } else {
        ++it;
      }
    }
    s.previews[pv->id] = pv;
  }
  out.ok = true;
  out.status = 201;
  out.preview = pv;
  return out;
}

Resp handle_preview(Server& s, Req& req, Lang lang, const std::string& id) {
  std::vector<std::size_t> selected;
  for (const auto& [k, v] : req.pairs) {
    if (k != "set") continue;
    try {
      selected.push_back(static_cast<std::size_t>(std::stoul(v)));
    } catch (...) {
    }
  }
  std::string target = req.form.count("target") ? req.form["target"] : "";
  const bool quick = !req.form.count("action") || req.form["action"] == "quick";
  const bool use_default = quick || selected.empty();
  PreviewOutcome res = create_preview(s, id, target, selected, use_default, lang);
  if (!res.ok) {
    int status = res.status == 404 ? MHD_HTTP_NOT_FOUND
                                   : (res.status >= 500 ? MHD_HTTP_INTERNAL_SERVER_ERROR
                                                        : MHD_HTTP_BAD_REQUEST);
    return error_page(lang, status, std::to_string(status), res.message);
  }
  return redirect("/preview/" + res.preview->id);
}

PublishOutcome start_publish(Server& s, const std::string& preview_id, bool ack,
                             const std::string& typed, Lang lang) {
  PublishOutcome out;
  std::shared_ptr<Preview> pv;
  std::shared_ptr<Preview> expired;
  {
    std::lock_guard<std::mutex> lg(s.preview_mu);
    auto it = s.previews.find(preview_id);
    if (it == s.previews.end()) {
      out.status = 404;
      out.code = "preview_not_found";
      out.message = tr_lang("web.preview_expired", lang);
      return out;
    }
    if (std::time(nullptr) - it->second->created > 3600) {
      expired = it->second;
      s.previews.erase(it);
    } else {
      pv = it->second;
      // Validate before consuming the preview: a forgotten confirmation
      // checkbox must not force the user to rebuild the whole preview.
      if (pv->blocked) {
        out.status = 409;
        out.code = "preview_blocked";
        out.message = tr_lang("web.blocked", lang);
        return out;
      }
      if (pv->needs_ack && !ack) {
        out.status = 422;
        out.code = "ack_required";
        out.message = tr_lang("web.confirm_required", lang);
        return out;
      }
      if (pv->replace && typed != pv->repo.codename) {
        out.status = 422;
        out.code = "confirmation_required";
        out.message = tr_lang("web.confirm_required", lang);
        return out;
      }
      s.previews.erase(it);  // single use
    }
  }
  if (!pv) {
    if (expired) cleanup_stage(expired->stage.dir);
    out.status = 404;
    out.code = "preview_not_found";
    out.message = tr_lang("web.preview_expired", lang);
    return out;
  }

  auto srv = s.shared_from_this();
  auto copy = *pv;
  std::string job = s.jobs.start("publish", [srv, copy, lang](web::Job& j) mutable {
    set_lang(lang);
    j.set_result_url("/uploads/" + copy.upload_id);
    std::lock_guard<std::mutex> lg(srv->publish_mu);
    j.append_log("publishing " + copy.repo.name + "/" + copy.repo.codename + "/" +
                 copy.repo.component + "\n");
    ExecResult er = execute_commands(copy.cmds, copy.art.dir,
                                     [&](std::string_view text) { j.append_log(text); });
    for (const auto& r : er.results) {
      if (r.skipped) j.append_log("(skipped) " + display_argv(r.argv) + "\n");
    }
    bool ok = er.all_ok;
    if (ok) {
      j.set_progress(70);
      auto vissues = verify_publish(
          effective_base(copy.repo, copy.conf), copy.repo.codename, copy.repo.component, copy.art,
          target_archs_for(copy.repo, find_dist(copy.conf, copy.repo.codename)));
      j.append_log("\n" + issues_log(vissues));
      if (has_blocking(vissues)) {
        ok = false;
        j.append_log(tr_lang("web.publish_failed", lang) + ": verification failed\n");
      }
    }
    cleanup_stage(copy.stage.dir);
    if (ok) {
      web::UploadMeta m = web::read_meta(web::upload_root(srv->cfg.web) / copy.upload_id);
      if (!m.id.empty()) {
        m.status = "published";
        web::write_meta(m);
      }
      j.append_log("\n" + tr_lang("web.publish_ok", lang) + "\n");
      j.finish("/uploads/" + copy.upload_id);
    } else {
      j.finish({}, tr_lang("web.publish_failed", lang));
    }
  });
  out.ok = true;
  out.status = 202;
  out.job_id = job;
  out.upload_id = copy.upload_id;
  return out;
}

Resp handle_publish(Server& s, Req& req, Lang lang, const std::string& id) {
  bool ack = req.form.count("ack") != 0;
  std::string typed = req.form.count("typed") ? req.form["typed"] : "";
  PublishOutcome res = start_publish(s, id, ack, typed, lang);
  if (!res.ok) {
    int status = res.status == 404 ? MHD_HTTP_NOT_FOUND : MHD_HTTP_BAD_REQUEST;
    return error_page(lang, status, std::to_string(status), res.message);
  }
  return redirect("/jobs/" + res.job_id + "?next=" + url_encode("/uploads/" + res.upload_id));
}

bool valid_package_name(const std::string& name) {
  if (name.empty() || name.size() > 200) return false;
  auto alnum = [](unsigned char c) {
    return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
  };
  if (!alnum(static_cast<unsigned char>(name.front()))) return false;
  for (char c : name) {
    if (!alnum(static_cast<unsigned char>(c)) && c != '+' && c != '-' && c != '.' && c != '_') {
      return false;
    }
  }
  return true;
}

namespace {
bool valid_manage_version(const std::string& v) {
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

ManageOutcome start_manage(Server& s, const std::string& repo_name, const std::string& codename,
                           const std::string& component, const std::string& action,
                           const std::vector<ManageItem>& items, const std::string& confirm,
                           Lang lang) {
  ManageOutcome out;
  const Repo* rp = find_repo(s.cfg, repo_name);
  if (!rp) {
    out.status = 404;
    out.code = "repo_not_found";
    out.message = tr_lang("web.repo_not_found", lang);
    return out;
  }
  RepoConf conf = parse_repo_conf(repo_conf_path(*rp));
  if (!conf.ok) {
    out.status = 400;
    out.code = "repo_config_error";
    out.message = conf.error;
    return out;
  }
  const Distribution* d = find_dist(conf, codename);
  if (!d) {
    out.status = 404;
    out.code = "target_invalid";
    out.message = tr_lang("web.target_invalid", lang);
    return out;
  }
  std::string comp = component.empty() ? (d->components.empty() ? "main" : d->components.front())
                                      : component;
  if (!d->components.empty() &&
      std::find(d->components.begin(), d->components.end(), comp) == d->components.end()) {
    out.status = 404;
    out.code = "target_invalid";
    out.message = tr_lang("web.target_invalid", lang);
    return out;
  }
  if (action != "delete" && action != "export" && action != "clean") {
    out.status = 400;
    out.code = "invalid_action";
    out.message = tr_lang("web.bad_request", lang);
    return out;
  }
  for (const auto& item : items) {
    if (item.type != "deb" && item.type != "source") {
      out.status = 400;
      out.code = "invalid_argument";
      out.message = "item type must be 'deb' or 'source'";
      return out;
    }
    if (!valid_package_name(item.name)) {
      out.status = 400;
      out.code = "invalid_argument";
      out.message = "invalid package name: " + item.name;
      return out;
    }
    if (!item.version.empty() && !valid_manage_version(item.version)) {
      out.status = 400;
      out.code = "invalid_argument";
      out.message = "invalid package version: " + item.version;
      return out;
    }
  }
  if (action != "export" && confirm != codename) {
    out.status = 422;
    out.code = "confirmation_required";
    out.message = tr_lang("web.confirm_required", lang);
    return out;
  }
  fs::path base = effective_base(*rp, conf);
  Repo repo = *rp;
  repo.codename = d->codename;
  repo.component = comp;

  std::vector<Command> cmds;
  auto add = [&](std::vector<std::string> argv, bool destructive) {
    Command c;
    c.argv = std::move(argv);
    c.display = display_argv(c.argv);
    c.destructive = destructive;
    cmds.push_back(std::move(c));
  };
  if (action == "delete") {
    for (const auto& item : items) {
      if (item.name.empty()) continue;
      if (item.type == "source") {
        std::vector<std::string> argv = {"reprepro", "-b", base.string(), "removesrc",
                                         d->codename, item.name};
        if (!item.version.empty()) argv.push_back(item.version);
        add(std::move(argv), true);
      } else if (item.type == "deb") {
        std::vector<std::string> argv = {"reprepro", "-b",         base.string(), "-C",
                                         comp,      "-T",         "deb",         "remove",
                                         d->codename, item.name};
        if (!item.version.empty()) argv.push_back(item.version);
        add(std::move(argv), true);
      }
    }
    if (cmds.empty()) {
      out.status = 422;
      out.code = "no_items";
      out.message = tr_lang("web.no_sets_selected", lang);
      return out;
    }
    add({"reprepro", "-b", base.string(), "export", d->codename}, false);
  } else if (action == "export") {
    add({"reprepro", "-b", base.string(), "export", d->codename}, false);
  } else {
    add({"reprepro", "-b", base.string(), "deleteunreferenced"}, true);
  }

  std::string result = target_url(repo);
  auto srv = s.shared_from_this();
  std::string job = s.jobs.start("maintenance", [srv, cmds, base, result, lang](web::Job& j) mutable {
    set_lang(lang);
    j.set_result_url(result);
    std::lock_guard<std::mutex> lg(srv->publish_mu);
    ExecResult er = execute_commands(cmds, base, [&](std::string_view text) { j.append_log(text); });
    for (const auto& r : er.results) {
      if (r.skipped) j.append_log("(skipped) " + display_argv(r.argv) + "\n");
    }
    j.finish(result, er.all_ok ? "" : tr_lang("web.publish_failed", lang));
  });
  out.ok = true;
  out.status = 202;
  out.job_id = job;
  out.result_url = result;
  return out;
}

Resp handle_manage(Server& s, Req& req, Lang lang, const std::string& repo_name,
                   const std::string& codename, const std::string& component) {
  std::string action = req.form.count("action") ? req.form["action"] : "";
  std::string typed = req.form.count("typed") ? req.form["typed"] : "";
  std::vector<ManageItem> items;
  for (const auto& [k, v] : req.pairs) {
    if (k != "item") continue;
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos <= v.size()) {
      std::size_t bar = v.find('|', pos);
      parts.push_back(v.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
      if (bar == std::string::npos) break;
      pos = bar + 1;
    }
    if (parts.size() < 2 || parts[1].empty()) continue;
    ManageItem item;
    item.type = parts[0];
    item.name = parts[1];
    if (parts.size() > 2) item.version = parts[2];
    items.push_back(std::move(item));
  }
  ManageOutcome res =
      start_manage(s, repo_name, codename, component, action, items, typed, lang);
  if (!res.ok) {
    int status = res.status == 404 ? MHD_HTTP_NOT_FOUND
                                   : (res.status >= 500 ? MHD_HTTP_INTERNAL_SERVER_ERROR
                                                        : MHD_HTTP_BAD_REQUEST);
    return error_page(lang, status, std::to_string(status), res.message);
  }
  return redirect("/jobs/" + res.job_id + "?next=" + url_encode(res.result_url));
}

OverrideOutcome add_overrides(Server& s, const std::string& repo_name,
                              const std::vector<std::string>& packages) {
  OverrideOutcome out;
  std::lock_guard<std::mutex> lg(s.publish_mu);
  const Repo* rp = find_repo(s.cfg, repo_name);
  if (!rp) {
    out.status = 404;
    out.code = "repo_not_found";
    out.message = tr_lang("web.repo_not_found", s.default_lang);
    return out;
  }
  RepoConf conf = parse_repo_conf(repo_conf_path(*rp));
  if (!conf.ok) {
    out.status = 400;
    out.code = "repo_config_error";
    out.message = conf.error;
    return out;
  }
  if (packages.empty()) {
    out.status = 400;
    out.code = "bad_request";
    out.message = tr_lang("web.bad_request", s.default_lang);
    return out;
  }
  for (const auto& p : packages) {
    if (!valid_package_name(p)) {
      out.status = 400;
      out.code = "invalid_package_name";
      out.message = tr_lang("web.bad_request", s.default_lang);
      return out;
    }
  }
  fs::path base = effective_base(*rp, conf);
  fs::path file = overrides_path(base);
  std::error_code ec;
  fs::create_directories(file.parent_path(), ec);
  if (ec) {
    out.status = 500;
    out.code = "override_write_failed";
    out.message = ec.message();
    return out;
  }
  Overrides ov = load_overrides(base);
  std::ofstream out_file(file, std::ios::app);
  if (!out_file) {
    out.status = 500;
    out.code = "override_write_failed";
    out.message = tr_lang("web.overrides_bad", s.default_lang);
    return out;
  }
  for (const auto& p : packages) {
    if (ov.count(p)) {
      out.skipped.push_back(p);
      continue;
    }
    out_file << p << " optional misc\n";
    ov[p] = OverrideEntry{};
    out.added.push_back(p);
  }
  out_file.flush();
  if (!out_file) {
    out.status = 500;
    out.code = "override_write_failed";
    out.message = tr_lang("web.overrides_bad", s.default_lang);
    return out;
  }
  out.ok = true;
  out.status = 200;
  return out;
}

Resp handle_overrides(Server& s, Req& req, Lang lang) {
  std::string repo_name = req.form.count("repo") ? req.form["repo"] : "";
  std::vector<std::string> packages;
  for (const auto& [k, v] : req.pairs) {
    if (k == "package") packages.push_back(v);
  }
  OverrideOutcome res = add_overrides(s, repo_name, packages);
  if (!res.ok) {
    int status = res.status == 404 ? MHD_HTTP_NOT_FOUND
                                   : (res.status >= 500 ? MHD_HTTP_INTERNAL_SERVER_ERROR
                                                        : MHD_HTTP_BAD_REQUEST);
    return error_page(lang, status, std::to_string(status), res.message);
  }
  return redirect("/?msg=" + url_encode(tr_lang("web.overrides_ok", lang)));
}

Resp handle_post(Server& s, Req& req, Lang lang) {
  if (!s.csrf.empty()) {
    auto it = req.form.find("csrf");
    if (it == req.form.end() || it->second != s.csrf) {
      return error_page(lang, MHD_HTTP_FORBIDDEN, "403", tr_lang("web.csrf", lang));
    }
  }
  const std::string& url = req.url;
  if (url == "/upload") return handle_upload(s, req, lang);
  if (url == "/sync/run") return handle_sync_run(s, req, lang);
  if (url == "/sync/save") return handle_sync_save(s, req, lang);

  static const std::string kUploads = "/uploads/";
  if (web::starts_with(url, kUploads)) {
    std::string rest = url.substr(kUploads.size());
    std::size_t slash = rest.find('/');
    if (slash != std::string::npos) {
      std::string id = rest.substr(0, slash);
      std::string action = rest.substr(slash + 1);
      if (action == "preview") return handle_preview(s, req, lang, id);
      if (action == "fix") return handle_fix(s, req, lang, id);
    }
  }

  static const std::string kPreview = "/preview/";
  if (web::starts_with(url, kPreview)) {
    std::string rest = url.substr(kPreview.size());
    std::size_t slash = rest.find('/');
    if (slash != std::string::npos && rest.substr(slash + 1) == "publish") {
      return handle_publish(s, req, lang, rest.substr(0, slash));
    }
  }
  if (url == "/repo/overrides") return handle_overrides(s, req, lang);

  static const std::string kRepo = "/repo/";
  if (web::starts_with(url, kRepo)) {
    std::string tail = url.substr(kRepo.size());
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (pos <= tail.size()) {
      std::size_t slash = tail.find('/', pos);
      parts.push_back(tail.substr(pos, slash == std::string::npos ? std::string::npos : slash - pos));
      if (slash == std::string::npos) break;
      pos = slash + 1;
    }
    if (parts.size() == 4 && parts[3] == "manage") {
      return handle_manage(s, req, lang, parts[0], parts[1], parts[2]);
    }
  }
  return error_page(lang, MHD_HTTP_NOT_FOUND, "404", tr_lang("web.not_found", lang));
}

// ---- MHD glue -------------------------------------------------------------

void finish_file(Conn* c) {
  if (!c->current) return;
  c->current->close();
  if (*c->current && !c->too_large && !c->current_name.empty()) {
    c->files.push_back(c->tmpdir / c->current_name);
  }
  c->current.reset();
  c->current_name.clear();
}

MHD_Result post_iterator(void* cls, enum MHD_ValueKind, const char* key, const char* filename,
                         const char*, const char*, const char* data, uint64_t off, size_t size) {
  Conn* c = static_cast<Conn*>(cls);
  if (!key) return MHD_YES;

  if (filename && *filename) {
    if (std::string(key) != "files") {
      if (size && c->error.empty()) c->error = "unexpected file field: " + std::string(key);
      return MHD_YES;
    }
    if (off == 0) {
      finish_file(c);
      if (c->files.size() >= kMaxRequestFiles) {
        c->error = "too many files in one upload";
        return MHD_YES;
      }
      std::string name = sanitize_filename(filename);
      std::string base = name;
      int n = 1;
      while (fs::exists(c->tmpdir / name)) {
        fs::path p(base);
        name = p.stem().string() + "-" + std::to_string(n++) + p.extension().string();
      }
      c->current_name = name;
      c->current =
          std::make_unique<std::ofstream>(c->tmpdir / name, std::ios::binary | std::ios::trunc);
      if (!*c->current) {
        c->error = "cannot create incoming file";
        c->current.reset();
      }
    }
    if (!c->current) return MHD_YES;
    if (!c->too_large) {
      if (size > 0) {
        c->current->write(data, static_cast<std::streamsize>(size));
        c->bytes += size;
        if (!*c->current) c->error = "cannot write incoming file";
        if (c->limit > 0 && c->bytes > c->limit) c->too_large = true;
      } else {
        finish_file(c);
      }
    }
    return MHD_YES;
  }

  // Ordinary form field.  `off` restarts at 0 for each field, which lets us
  // finalize the previous field even when MHD does not send a size == 0 call.
  if (size > 0) {
    if (off == 0 || (!c->field_key.empty() && c->field_key != key)) {
      if (!c->field_key.empty()) c->fields.emplace_back(c->field_key, c->field_val);
      c->field_key = key;
      c->field_val.clear();
    }
    if (c->field_val.size() < kMaxFormField) c->field_val.append(data, size);
  } else if (!c->field_key.empty()) {
    c->fields.emplace_back(c->field_key, c->field_val);
    c->field_key.clear();
    c->field_val.clear();
  }
  return MHD_YES;
}

void request_completed(void*, MHD_Connection*, void** con_cls, enum MHD_RequestTerminationCode) {
  if (!con_cls) return;
  Conn* c = static_cast<Conn*>(*con_cls);
  delete c;
  *con_cls = nullptr;
}

void fill_request(Req& req, Conn& con, MHD_Connection* connection, const char* url,
                  const char* method) {
  req.method = method;
  req.url = url;
  fill_query(req, connection);
  req.xhr = get_header(connection, "X-Requested-With") == "XMLHttpRequest";
  req.too_large = con.too_large;
  req.error = con.error;
  req.files = con.files;
  req.body = con.body;
  req.content_type = get_header(connection, "Content-Type");
  if (con.multipart) {
    req.pairs = con.fields;
    if (req.pairs.empty()) {
      MHD_get_connection_values(connection, MHD_POSTDATA_KIND, &collect_pair, &req.pairs);
    }
    for (const auto& [k, v] : req.pairs) req.form[k] = v;
  } else {
    // libmicrohttpd parses application/x-www-form-urlencoded bodies for
    // MHD_POSTDATA_KIND only in some versions; read the raw body as a fallback
    // and merge both views.
    MHD_get_connection_values(connection, MHD_POSTDATA_KIND, &collect_pair, &req.pairs);
    if (!con.body.empty()) {
      auto body_pairs = web::parse_pairs(con.body);
      if (!body_pairs.empty()) req.pairs = std::move(body_pairs);
    }
    for (const auto& [k, v] : req.pairs) req.form[k] = v;
  }
}

MHD_Result answer(void* cls, MHD_Connection* connection, const char* url, const char* method,
                  const char*, const char* upload_data, size_t* upload_data_size, void** con_cls) {
  Server* s = static_cast<Server*>(cls);
  Conn* c = static_cast<Conn*>(*con_cls);

  if (!c) {
    c = new Conn();
    *con_cls = c;
    c->post = std::strcmp(method, "POST") == 0;
    c->limit = static_cast<std::uint64_t>(std::max(1, s->cfg.web.max_upload_mb)) * 1024ull * 1024ull;
    if (c->post) {
      std::string cl = get_header(connection, "Content-Length");
      if (!cl.empty()) {
        try {
          if (std::stoull(cl) > c->limit) c->too_large = true;
        } catch (...) {
        }
      }
      std::string ct = get_header(connection, "Content-Type");
      if (ct.rfind("multipart/form-data", 0) == 0) {
        c->multipart = true;
        if (!c->too_large) {
          std::error_code ec;
          c->tmpdir = web::upload_root(s->cfg.web) / ".incoming" / random_id(8);
          fs::create_directories(c->tmpdir, ec);
          if (ec) {
            c->error = "cannot create incoming directory";
          } else {
            c->pp = MHD_create_post_processor(connection, 64 * 1024, post_iterator, c);
            if (!c->pp) c->error = "cannot create multipart parser";
          }
        }
      }
    }
    return MHD_YES;
  }

  if (c->done) {
    if (upload_data_size && *upload_data_size) *upload_data_size = 0;
    return MHD_YES;
  }

  if (upload_data_size && *upload_data_size > 0) {
    if (c->post && c->multipart) {
      if (c->pp && !c->too_large && c->error.empty()) {
        MHD_post_process(c->pp, upload_data, *upload_data_size);
      }
    } else if (c->post) {
      if (c->body.size() + *upload_data_size <= kMaxFormField * 64) {
        c->body.append(upload_data, *upload_data_size);
      } else {
        c->too_large = true;
      }
    }
    *upload_data_size = 0;
    return MHD_YES;
  }

  // Full request is available now.
  c->done = true;
  if (c->pp) {
    MHD_destroy_post_processor(c->pp);
    c->pp = nullptr;
  }
  finish_file(c);
  if (!c->field_key.empty()) {
    c->fields.emplace_back(c->field_key, c->field_val);
    c->field_key.clear();
    c->field_val.clear();
  }

  Req req;
  fill_request(req, *c, connection, url, method);
  Lang lang = request_lang(*s, req, connection);
  // Checks, preflight and job logs call tr(); keep the request language
  // thread-local so concurrent requests and the server default do not mix.
  set_lang(lang);
  Resp r;
  if (web::starts_with(url, "/api/v1")) {
    r = handle_api(*s, req, lang);
  } else {
    r = c->post ? handle_post(*s, req, lang) : handle_get(*s, req, lang, connection);
  }
  send_response(connection, r, lang);
  return MHD_YES;
}

std::string default_listen(const Config& cfg) {
  return cfg.web.listen.empty() ? "127.0.0.1:8787" : cfg.web.listen;
}

struct BoundAddr {
  sockaddr_storage storage{};
  socklen_t len = 0;
};

bool make_bound_addr(const std::string& listen, BoundAddr* out, std::string* error) {
  std::string host = "127.0.0.1";
  std::string port = "8787";
  if (!listen.empty()) {
    std::size_t colon = listen.rfind(':');
    if (colon == std::string::npos) {
      port = listen;
    } else {
      host = listen.substr(0, colon);
      port = listen.substr(colon + 1);
      if (host == "*") host = "0.0.0.0";
      if (host.size() >= 2 && host.front() == '[' && host.back() == ']') {
        host = host.substr(1, host.size() - 2);
      }
    }
  }
  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_flags = AI_PASSIVE;
  addrinfo* res = nullptr;
  if (getaddrinfo(host.empty() ? nullptr : host.c_str(), port.c_str(), &hints, &res) != 0 || !res) {
    if (error) *error = "cannot resolve listen address: " + listen;
    return false;
  }
  std::memcpy(&out->storage, res->ai_addr, res->ai_addrlen);
  out->len = static_cast<socklen_t>(res->ai_addrlen);
  freeaddrinfo(res);
  return true;
}

int socket_activation_fd() {
  const char* pid = std::getenv("LISTEN_PID");
  const char* fds = std::getenv("LISTEN_FDS");
  if (!pid || !fds) return -1;
  try {
    if (std::stol(pid) != static_cast<long>(getpid())) return -1;
    if (std::stoi(fds) <= 0) return -1;
  } catch (...) {
    return -1;
  }
  unsetenv("LISTEN_PID");
  unsetenv("LISTEN_FDS");
  unsetenv("LISTEN_FDNAMES");
  return 3;  // SD_LISTEN_FDS_START
}

// Older libmicrohttpd releases have no MHD_OPTION_UNIX_SOCKET, so create the
// listening socket ourselves and pass it via MHD_OPTION_LISTEN_SOCKET.
int make_unix_listener(const std::string& path, std::string* error) {
  if (path.size() >= sizeof(sockaddr_un::sun_path)) {
    if (error) *error = "unix socket path too long: " + path;
    return -1;
  }
  int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (fd < 0) {
    if (error) *error = std::string("cannot create unix socket: ") + std::strerror(errno);
    return -1;
  }
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, path.data(), path.size());
  std::error_code ec;
  fs::remove(path, ec);
  if (::bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
    if (error) *error = "cannot bind " + path + ": " + std::strerror(errno);
    ::close(fd);
    return -1;
  }
  if (::listen(fd, 64) != 0) {
    if (error) *error = "cannot listen on " + path + ": " + std::strerror(errno);
    ::close(fd);
    return -1;
  }
  ::chmod(path.c_str(), 0660);
  return fd;
}

void cleanup_previews(Server& s, bool all) {
  std::lock_guard<std::mutex> lg(s.preview_mu);
  const std::time_t now = std::time(nullptr);
  for (auto it = s.previews.begin(); it != s.previews.end();) {
    if (all || now - it->second->created > 3600) {
      cleanup_stage(it->second->stage.dir);
      it = s.previews.erase(it);
    } else {
      ++it;
    }
  }
}

int run_web(const Config& cfg, const fs::path& cfg_path, const std::string& listen_override) {
  auto s = std::make_shared<Server>();
  s->cfg = cfg;
  s->cfg_path = cfg_path;
  s->csrf = random_id(24);
  s->default_lang = detect_lang();
  if (!cfg.ui.language.empty() && cfg.ui.language != "auto") {
    bool ok = false;
    Lang l = parse_lang(cfg.ui.language, &ok);
    if (ok) s->default_lang = l;
  }

  std::string err;
  if (!web::ensure_upload_root(s->cfg.web, &err)) {
    std::cerr << err << "\n";
    return 3;
  }
  web::cleanup_uploads(s->cfg.web, s->jobs);

  const std::string listen = listen_override.empty() ? default_listen(cfg) : listen_override;
  s->listen_desc = listen;
  int activated = socket_activation_fd();

  unsigned int flags = MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_ERROR_LOG;

  BoundAddr addr;
  bool unix_socket = web::starts_with(listen, "unix:");
  std::string unix_path = unix_socket ? listen.substr(5) : "";
  int listen_fd = activated;
  bool own_unix = false;
  if (unix_socket && activated < 0) {
    if (unix_path.empty()) {
      std::cerr << "empty unix socket path\n";
      return 4;
    }
    std::error_code ec;
    fs::create_directories(fs::path(unix_path).parent_path(), ec);
    listen_fd = make_unix_listener(unix_path, &err);
    if (listen_fd < 0) {
      std::cerr << err << "\n";
      return 4;
    }
    own_unix = true;
  } else if (!unix_socket && activated < 0) {
    if (!make_bound_addr(listen, &addr, &err)) {
      std::cerr << err << "\n";
      return 4;
    }
    if (addr.storage.ss_family == AF_INET6) flags |= MHD_USE_IPv6;
  }

  const unsigned int kTimeout = 600;
  const unsigned int kPerIp = 64;
  const unsigned int kThreads = 8;
  const size_t kConnMem = 1024 * 1024;

  MHD_Daemon* daemon = nullptr;
  if (listen_fd >= 0) {
    daemon = MHD_start_daemon(
        flags, 0, nullptr, nullptr, &answer, static_cast<void*>(s.get()),
        MHD_OPTION_LISTEN_SOCKET, static_cast<MHD_socket>(listen_fd),
        MHD_OPTION_NOTIFY_COMPLETED, &request_completed, nullptr,
        MHD_OPTION_CONNECTION_TIMEOUT, kTimeout, MHD_OPTION_PER_IP_CONNECTION_LIMIT, kPerIp,
        MHD_OPTION_CONNECTION_MEMORY_LIMIT, kConnMem, MHD_OPTION_THREAD_POOL_SIZE, kThreads,
        MHD_OPTION_END);
  } else {
    daemon = MHD_start_daemon(
        flags, 0, nullptr, nullptr, &answer, static_cast<void*>(s.get()), MHD_OPTION_SOCK_ADDR,
        reinterpret_cast<struct sockaddr*>(&addr.storage), MHD_OPTION_NOTIFY_COMPLETED,
        &request_completed, nullptr, MHD_OPTION_CONNECTION_TIMEOUT, kTimeout,
        MHD_OPTION_PER_IP_CONNECTION_LIMIT, kPerIp, MHD_OPTION_CONNECTION_MEMORY_LIMIT, kConnMem,
        MHD_OPTION_THREAD_POOL_SIZE, kThreads, MHD_OPTION_END);
  }
  if (!daemon) {
    std::cerr << "cannot start web server on " << listen << "\n";
    if (own_unix) ::close(listen_fd);
    return 5;
  }

  std::cout << "rpp-release-tool web UI listening on "
            << (activated >= 0 ? "systemd socket activation"
                               : (unix_socket ? "unix:" + unix_path : "http://" + listen))
            << "\n";
  std::cout << "warning: no authentication is enabled; publish/delete access is unrestricted\n";
  std::cout.flush();

  std::atomic<bool> stop{false};
  auto on_signal = [](int) {
    // A global pointer keeps the signal handler async-signal-safe.
    if (g_stop) g_stop->store(true);
  };
  g_stop = &stop;
  std::signal(SIGINT, on_signal);
  std::signal(SIGTERM, on_signal);

  std::thread maintenance([s, &stop]() {
    int ticks = 0;
    while (!stop.load()) {
      std::this_thread::sleep_for(std::chrono::seconds(1));
      if (stop.load()) break;
      if (++ticks < 600) continue;
      ticks = 0;
      web::cleanup_uploads(s->cfg.web, s->jobs);
      cleanup_previews(*s, false);
    }
  });

  while (!stop.load()) std::this_thread::sleep_for(std::chrono::milliseconds(200));
  g_stop = nullptr;

  maintenance.join();
  MHD_stop_daemon(daemon);
  // Let a publish/maintenance job finish instead of leaving reprepro half-way.
  s->jobs.wait_all(30);
  cleanup_previews(*s, true);
  if (own_unix) {
    std::error_code ec;
    fs::remove(unix_path, ec);
  }
  return 0;
}

void print_systemd(std::ostream& os, const Config& cfg, const fs::path& cfg_path_arg) {
  const std::string cfg_path =
      (cfg_path_arg.empty() ? default_config_path() : cfg_path_arg).string();
  const std::string upload_dir =
      cfg.web.upload_dir.empty() ? default_upload_dir().string() : cfg.web.upload_dir.string();
  os << "# systemd units for the optional rpp-release-tool browser UI.\n"
     << "# Install as /etc/systemd/system/rpp-release-tool-web.service plus ONE of\n"
     << "# the two socket units below, then: systemctl enable --now rpp-release-tool-web.socket\n"
     << "#\n"
     << "# Run as the owner of the reprepro repository and its GPG key.  There is no\n"
     << "# authentication: keep the socket on localhost, a Unix socket, or a trusted\n"
     << "# network, optionally behind an authenticating reverse proxy.\n\n";
  os << "# /etc/systemd/system/rpp-release-tool-web.service\n"
     << "[Unit]\n"
     << "Description=rpp release gate web UI\n"
     << "After=network.target\n"
     << "Requires=rpp-release-tool-web.socket\n\n"
     << "[Service]\n"
     << "Type=simple\n"
     << "ExecStart=/usr/bin/rpp-release-tool --web --config " << cfg_path << "\n"
     << "User=rpp\n"
     << "Group=rpp\n"
     << "Restart=on-failure\n"
     << "NoNewPrivileges=true\n"
     << "PrivateTmp=true\n"
     << "ProtectSystem=full\n"
     << "# GPG may need to write ~/.gnupg, so the home directory is not made\n"
     << "# read-only.  For stronger isolation use ProtectSystem=strict plus a\n"
     << "# ReadWritePaths= line for the upload directory and each repository;\n"
     << "# create the upload directory before starting the service.\n"
     << "RuntimeDirectory=rpp-release-tool\n"
     << "RuntimeDirectoryMode=0750\n\n"
     << "[Install]\n"
     << "WantedBy=multi-user.target\n\n";

  os << "# /etc/systemd/system/rpp-release-tool-web.socket  (TCP, localhost only)\n"
     << "[Unit]\n"
     << "Description=rpp release gate web socket (TCP)\n\n"
     << "[Socket]\n"
     << "ListenStream=127.0.0.1:8787\n"
     << "# Use 0.0.0.0:8787 only on a trusted network: there is no authentication.\n"
     << "NoDelay=true\n\n"
     << "[Install]\n"
     << "WantedBy=sockets.target\n\n";

  os << "# /etc/systemd/system/rpp-release-tool-web.socket  (Unix socket)\n"
     << "# ListenStream=/run/rpp-release-tool/web.sock\n"
     << "# SocketMode=0660\n"
     << "# DirectoryMode=0750\n"
     << "#\n"
     << "# With the Unix socket variant point nginx at\n"
     << "# proxy_pass http://unix:/run/rpp-release-tool/web.sock:;\n";
}

void print_nginx(std::ostream& os, const Config& cfg) {
  const int max_mb = cfg.web.max_upload_mb > 0 ? cfg.web.max_upload_mb : 2048;
  os << "# Optional nginx reverse proxy.  Only the upload body size is\n"
     << "# application-specific; do not use this without its own authentication if the\n"
     << "# service listens on a public interface.\n"
     << "server {\n"
     << "    listen 443 ssl http2;\n"
     << "    server_name repo.example.com;\n"
     << "    client_max_body_size " << max_mb << "m;\n"
     << "    location / {\n"
     << "        proxy_pass http://unix:/run/rpp-release-tool/web.sock:;\n"
     << "        proxy_http_version 1.1;\n"
     << "        proxy_request_buffering off;\n"
     << "        proxy_set_header Host $host;\n"
     << "        proxy_set_header X-Forwarded-For $proxy_add_x_forwarded_for;\n"
     << "    }\n"
     << "}\n";
}

}  // namespace rpp
