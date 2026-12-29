#include "pages.hpp"

#include <algorithm>
#include <cstdio>
#include <sstream>

#include "reprepro_conf.hpp"

namespace rpp::web {
namespace {

std::string h(const std::string& s) { return html_escape(s); }

std::string T(Lang l, std::string_view key) { return tr_lang(key, l); }

std::string url(const std::string& path) { return url_encode(path); }

std::string status_class(const std::string& status) {
  if (status == "ready") return "ok";
  if (status == "failed") return "bad";
  if (status == "extracting" || status == "uploaded" || status == "syncing") return "warn";
  if (status == "published") return "info";
  return "muted";
}

std::string sev_class(Severity s) {
  if (s == Severity::Block) return "bad";
  if (s == Severity::Warn) return "warn";
  return "ok";
}

std::string status_key(SetStatus s) {
  switch (s) {
    case SetStatus::Upgrade: return "web.status.upgrade";
    case SetStatus::New: return "web.status.new";
    case SetStatus::Downgrade: return "web.status.downgrade";
    default: return "web.status.same";
  }
}

std::string status_badge(Lang l, SetStatus s) {
  std::string cls = s == SetStatus::Same ? "muted" : (s == SetStatus::Downgrade ? "warn" : "info");
  return "<span class=\"badge " + cls + "\">" + h(T(l, status_key(s))) + "</span>";
}

std::string maybe_T(Lang l, const std::string& key, const std::string& fallback) {
  std::string value = T(l, key);
  return value == key ? fallback : value;
}

std::string status_label(Lang l, const std::string& status) {
  return maybe_T(l, "web.status." + status, status);
}

std::string job_state_label(Lang l, const std::string& state) {
  return maybe_T(l, "web.job.state." + state, state);
}

std::string job_kind_label(Lang l, const std::string& kind) {
  return maybe_T(l, "web.job.kind." + kind, kind);
}

std::string fix_kind_label(Lang l, const std::string& kind) {
  return maybe_T(l, "web.fix.kind." + kind, kind);
}

std::string layout(Lang lang, const std::string& title, const std::string& nav,
                   const std::string& body, const std::string& flash) {
  const std::string current_code = lang_code(lang);
  std::ostringstream os;
  os << "<!doctype html><html lang=\"" << h(current_code) << "\"><head><meta charset=\"utf-8\">"
     << "<meta name=\"viewport\" content=\"width=device-width,initial-scale=1\">"
     << "<title>" << h(title) << " · rpp release gate</title>"
     << "<link rel=\"stylesheet\" href=\"/assets/app.css\"></head><body>";
  os << "<header class=\"top\"><div class=\"brand\"><a href=\"/\">rpp <span>release gate</span></a></div>"
     << "<nav>";
  auto navlink = [&](const char* id, const std::string& href, const std::string& label) {
    os << "<a class=\"" << (nav == id ? "active" : "") << "\" href=\"" << href << "\">"
       << h(label) << "</a>";
  };
  navlink("home", "/", T(lang, "web.nav.home"));
  navlink("uploads", "/uploads", T(lang, "web.nav.uploads"));
  navlink("sync", "/sync", T(lang, "web.nav.sync"));
  navlink("repos", "/#repos", T(lang, "web.nav.repos"));
  os << "</nav><div class=\"lang\">";
  for (const std::string& code : supported_language_codes()) {
    if (code == "auto") continue;
    const std::string label = code == "zh-CN" ? "中文" : (code == "en-US" ? "EN" : code);
    os << "<a href=\"?lang=" << h(url(code)) << "\">" << h(label) << "</a>";
  }
  os << "</div></header>";
  if (!flash.empty()) {
    os << "<div class=\"flash\">" << h(flash) << "</div>";
  }
  os << "<main>" << body << "</main>";
  os << "<footer><span>" << h(T(lang, "web.no_auth")) << "</span></footer>";
  os << "<script src=\"/assets/app.js\"></script></body></html>";
  return os.str();
}

std::string upload_table(Lang lang, const std::vector<UploadRow>& uploads) {
  std::ostringstream os;
  if (uploads.empty()) {
    os << "<p class=\"muted\">" << h(T(lang, "web.no_uploads")) << "</p>";
    return os.str();
  }
  os << "<table><thead><tr><th>" << h(T(lang, "web.created")) << "</th><th>"
     << h(T(lang, "web.status")) << "</th><th>" << h(T(lang, "web.archives")) << "</th><th>"
     << h(T(lang, "web.files")) << "</th><th></th></tr></thead><tbody>";
  for (const auto& u : uploads) {
    os << "<tr><td class=\"mono\">" << h(format_time(u.created)) << "</td><td><span class=\"badge "
       << status_class(u.status) << "\">" << h(status_label(lang, u.status)) << "</span></td><td>"
       << u.archives << "</td><td>" << u.files << " <span class=\"muted\">("
       << h(human_bytes(u.bytes)) << ")</span></td><td class=\"right\"><a class=\"button small\" href=\"/uploads/"
       << h(u.id) << "\">" << h(T(lang, "web.open")) << "</a></td></tr>";
  }
  os << "</tbody></table>";
  return os.str();
}

std::string packages_link(const std::string& repo, const std::string& codename,
                          const std::string& component) {
  return "/repo/" + url_encode(repo) + "/" + url_encode(codename) + "/" + url_encode(component);
}

}  // namespace

std::string render_home(Lang lang, const Config& cfg, const std::vector<UploadRow>& uploads,
                        const std::string& csrf, const std::string& flash) {
  const int max_upload = cfg.web.max_upload_mb;
  std::ostringstream os;
  os << "<section class=\"hero\"><div><h1>" << h(T(lang, "web.home.title")) << "</h1><p>"
     << h(T(lang, "web.home.sub")) << "</p></div><div class=\"stats\">"
     << "<div><b>" << cfg.repos.size() << "</b><span>" << h(T(lang, "web.nav.repos")) << "</span></div>"
     << "<div><b>" << uploads.size() << "</b><span>" << h(T(lang, "web.nav.uploads")) << "</span></div>"
     << "<div><b>" << max_upload << "</b><span>MiB</span></div></div></section>";

  os << "<section class=\"card\" id=\"upload\"><h2>" << h(T(lang, "web.upload.title")) << "</h2>"
     << "<p class=\"muted\">" << h(tr_lang("web.upload.hint", lang)) << "</p>"
     << "<form id=\"upload-form\" method=\"post\" action=\"/upload\" enctype=\"multipart/form-data\" data-max=\""
     << max_upload << "\" data-over-limit=\"" << h(T(lang, "web.upload.over_limit"))
     << "\" data-upload-failed=\"" << h(T(lang, "web.upload.failed"))
     << "\" data-network-error=\"" << h(T(lang, "web.net_error")) << "\">"
     << "<label class=\"drop\" id=\"drop\"><input id=\"files\" type=\"file\" name=\"files\" multiple required>"
     << "<span class=\"drop-title\">" << h(T(lang, "web.choose_files")) << "</span>"
     << "<span class=\"muted\">" << h(T(lang, "web.upload.formats")) << "</span>"
     << "<span id=\"file-list\" class=\"file-list\"></span></label>"
     << "<input type=\"hidden\" name=\"csrf\" value=\"" << h(csrf) << "\">"
     << "<div class=\"row\"><button class=\"button primary\" type=\"submit\">"
     << h(T(lang, "web.upload.btn")) << "</button><span id=\"progress-text\" class=\"muted\"></span></div>"
     << "<div class=\"progress\"><div id=\"progress-bar\"></div></div>"
     << "</form></section>";

  os << "<section class=\"card\"><div class=\"card-head\"><h2>" << h(T(lang, "web.recent"))
     << "</h2><a href=\"/uploads\">" << h(T(lang, "web.all")) << "</a></div>"
     << upload_table(lang, uploads) << "</section>";

  os << "<section class=\"card\" id=\"repos\"><h2>" << h(T(lang, "web.nav.repos")) << "</h2>";
  if (cfg.repos.empty()) {
    os << "<p class=\"bad\">" << h(T(lang, "web.no_repo")) << "</p>";
  }
  for (const auto& r : cfg.repos) {
    RepoConf rc = parse_repo_conf(repo_conf_path(r));
    os << "<div class=\"repo\"><div class=\"repo-head\"><b>" << h(r.name) << "</b><span class=\"mono muted\">"
       << h(r.base.string()) << "</span></div>";
    if (!rc.ok) {
      os << "<p class=\"bad\">" << h(rc.error) << "</p></div>";
      continue;
    }
    os << "<div class=\"chips\">";
    for (const auto& d : rc.distributions) {
      std::vector<std::string> comps = d.components;
      if (comps.empty()) comps.push_back(r.component.empty() ? "main" : r.component);
      for (const auto& c : comps) {
        os << "<a class=\"chip\" href=\"" << packages_link(r.name, d.codename, c) << "\">"
           << h(d.codename) << "/" << h(c) << "</a>";
      }
    }
    os << "</div><div class=\"row\"><a class=\"button small\" href=\"/repo/browse?repo="
       << url_encode(r.name) << "\">" << h(T(lang, "web.browse")) << "</a>";
    Repo tmp = r;
    if (!rc.distributions.empty()) tmp.codename = rc.distributions.front().codename;
    const Distribution* d = find_dist_for_repo(rc, tmp);
    if (d && !d->components.empty()) tmp.component = d->components.front();
    if (tmp.component.empty()) tmp.component = "main";
    os << "<a class=\"button small\" href=\"" << packages_link(r.name, tmp.codename, tmp.component)
       << "\">" << h(T(lang, "web.published_packages")) << "</a></div></div>";
  }
  os << "</section>";
  return layout(lang, T(lang, "web.home.title"), "home", os.str(), flash);
}

std::string render_uploads(Lang lang, const std::vector<UploadRow>& uploads,
                           const std::string& csrf, const std::string& flash) {
  (void)csrf;
  std::ostringstream os;
  os << "<section class=\"card\"><div class=\"card-head\"><h1>" << h(T(lang, "web.nav.uploads"))
     << "</h1><a class=\"button primary\" href=\"/#upload\">" << h(T(lang, "web.upload.btn"))
     << "</a></div>" << upload_table(lang, uploads) << "</section>";
  return layout(lang, T(lang, "web.nav.uploads"), "uploads", os.str(), flash);
}

std::string render_sync(Lang lang, const Config& cfg, const std::string& csrf,
                        const std::string& flash) {
  std::ostringstream os;
  os << "<section class=\"card\"><div class=\"card-head\"><div><h1>"
     << h(T(lang, "web.sync.title")) << "</h1><p class=\"muted\">"
     << h(T(lang, "web.sync.hint")) << "</p></div></div>";
  if (cfg.syncs.empty()) {
    os << "<p class=\"muted\">" << h(T(lang, "web.sync.empty")) << "</p>"
       << "<pre class=\"log\">[[sync]]\n"
       << "name = \"sid-extra\"\n"
       << "uri = \"https://deb.debian.org/debian\"\n"
       << "suite = \"sid\"\n"
       << "components = [\"main\"]\n"
       << "architectures = [\"amd64\", \"arm64\"]\n"
       << "packages = [\"hello\"]\n"
       << "target_repo = \"myrepo\"\n"
       << "target_codename = \"sid\"\n"
       << "target_component = \"main\"\n</pre>";
    os << "</section>";
    return layout(lang, T(lang, "web.sync.title"), "sync", os.str(), flash);
  }
  os << "</section>";

  for (const auto& job : cfg.syncs) {
    std::string comps;
    for (const auto& c : job.components) {
      if (!comps.empty()) comps += " ";
      comps += c;
    }
    if (comps.empty()) comps = "main";
    std::string archs;
    for (const auto& a : job.architectures) {
      if (!archs.empty()) archs += " ";
      archs += a;
    }
    std::string target = job.target_repo;
    if (!job.target_codename.empty()) target += " / " + job.target_codename;
    if (!job.target_component.empty()) target += " / " + job.target_component;
    std::string packages;
    for (const auto& p : job.packages) {
      if (!packages.empty()) packages += '\n';
      packages += p;
    }

    os << "<section class=\"card\"><div class=\"card-head\"><div><h2>" << h(job.name)
       << "</h2><p class=\"mono muted\">" << h(job.uri) << " " << h(job.suite) << " "
       << h(comps) << (archs.empty() ? "" : "  [" + h(archs) + "]") << "</p></div>"
       << "<form method=\"post\" action=\"/sync/run\"><input type=\"hidden\" name=\"csrf\" value=\""
       << h(csrf) << "\"><input type=\"hidden\" name=\"job\" value=\"" << h(job.name)
       << "\"><button class=\"button primary\" type=\"submit\">" << h(T(lang, "web.sync.run"))
       << "</button></form></div>";
    os << "<div class=\"stats small\"><div><b>" << job.packages.size() << "</b><span>"
       << h(T(lang, "web.sync.packages")) << "</span></div><div><b>"
       << (job.include_source ? h(T(lang, "web.sync.source")) : h(T(lang, "web.sync.binaries")))
       << "</b><span>" << h(T(lang, "web.sync.content")) << "</span></div><div><b>"
       << h(target.empty() ? T(lang, "common.auto") : target) << "</b><span>"
       << h(T(lang, "web.sync.target")) << "</span></div></div>";
    os << "<details><summary>" << h(T(lang, "web.sync.packages")) << "</summary>"
       << "<form method=\"post\" action=\"/sync/save\"><input type=\"hidden\" name=\"csrf\" value=\""
       << h(csrf) << "\"><input type=\"hidden\" name=\"job\" value=\"" << h(job.name)
       << "\"><label class=\"field\"><span>" << h(T(lang, "web.sync.packages_hint"))
       << "</span><textarea name=\"packages\" rows=\"6\" class=\"mono\">" << h(packages)
       << "</textarea></label><div class=\"actions\"><button class=\"button\" type=\"submit\">"
       << h(T(lang, "web.sync.save")) << "</button></div></form></details></section>";
  }
  return layout(lang, T(lang, "web.sync.title"), "sync", os.str(), flash);
}

std::string render_upload(Lang lang, const UploadView& view, const std::string& csrf,
                          const std::string& flash) {
  std::ostringstream os;
  os << "<p class=\"crumbs\"><a href=\"/uploads\">" << h(T(lang, "web.nav.uploads")) << "</a> / "
     << h(view.meta.id) << "</p>";
  os << "<section class=\"card\"><div class=\"card-head\"><div><h1>" << h(T(lang, "web.upload.detail"))
     << "</h1><p class=\"muted mono\">" << h(view.meta.id) << " · " << h(format_time(view.meta.created))
     << "</p></div><div class=\"row\"><span class=\"badge " << status_class(view.meta.status) << "\">"
     << h(status_label(lang, view.meta.status)) << "</span><a class=\"button small\" href=\"/uploads/" << h(view.meta.id)
     << "/browse\">" << h(T(lang, "web.browse")) << "</a></div></div>";
  if (!view.meta.error.empty()) {
    os << "<p class=\"alert bad\">" << h(view.meta.error) << "</p>";
  }
  if (!view.meta.sync.empty()) {
    os << "<p class=\"muted\">" << h(T(lang, "web.sync.job")) << ": <span class=\"mono\">"
       << h(view.meta.sync) << "</span>";
    if (!view.meta.target.empty()) {
      os << " · " << h(T(lang, "web.sync.target")) << ": <span class=\"mono\">"
         << h(view.meta.target) << "</span>";
    }
    os << "</p>";
  }
  os << "<div class=\"stats small\"><div><b>" << view.meta.archives.size() << "</b><span>"
     << h(T(lang, "web.archives")) << "</span></div><div><b>" << view.meta.files << "</b><span>"
     << h(T(lang, "web.files")) << "</span></div><div><b>" << h(human_bytes(view.meta.bytes))
     << "</b><span>" << h(T(lang, "web.size")) << "</span></div></div>";
  if (!view.meta.archives.empty()) {
    os << "<details><summary>" << h(T(lang, "web.upload.archives")) << "</summary><ul class=\"files\">";
    for (const auto& a : view.meta.archives) {
      os << "<li><span class=\"mono\">" << h(a.name) << "</span><span class=\"muted\">"
         << h(human_bytes(a.size)) << "</span></li>";
    }
    os << "</ul></details>";
  }
  os << "</section>";

  if (!view.fix_log.empty()) {
    os << "<section class=\"card\"><h2>" << h(T(lang, "web.fix.title")) << "</h2><pre class=\"log\">"
       << h(view.fix_log) << "</pre></section>";
  }

  os << "<section class=\"card\"><h2>" << h(T(lang, "web.scan")) << "</h2>";
  if (!view.infer_ok) {
    os << "<p class=\"alert bad\">" << h(view.infer_error) << "</p>";
  } else if (!view.have_artifacts || (view.dscs == 0 && view.debs == 0)) {
    os << "<p class=\"muted\">" << h(T(lang, "web.no_artifacts")) << "</p>";
  } else {
    os << "<p class=\"muted\">" << view.debs << " .deb / " << view.dscs << " .dsc / " << view.changes
       << " .changes</p>";
  }

  if (!view.infer_ok || view.targets.empty()) {
    os << "</section>";
    return layout(lang, T(lang, "web.upload.detail"), "uploads", os.str(), flash);
  }

  if (view.ambiguous) {
    os << "<p class=\"alert warn\">" << h(T(lang, "web.target.ambiguous")) << "</p>";
  }

  os << "<form method=\"post\" action=\"/uploads/" << h(view.meta.id) << "/preview\">"
     << "<input type=\"hidden\" name=\"csrf\" value=\"" << h(csrf) << "\">"
     << "<label class=\"field\"><span>" << h(T(lang, "web.target")) << "</span><select name=\"target\">";
  for (std::size_t i = 0; i < view.targets.size(); ++i) {
    const auto& t = view.targets[i];
    std::string label = t.repo + " / " + t.codename + " / " + t.component;
    if (!t.archs.empty()) label += "  [" + [&] {
      std::string s;
      for (const auto& a : t.archs) {
        if (!s.empty()) s += " ";
        s += a;
      }
      return s;
    }() + "]";
    os << "<option value=\"" << h(t.repo + "|" + t.codename + "|" + t.component) << "\""
       << (static_cast<int>(i) == view.best ? " selected" : "") << ">" << h(label) << "</option>";
  }
  os << "</select></label>";

  if (view.sets.empty()) {
    os << "<p class=\"muted\">" << h(T(lang, "web.no_sets")) << "</p>";
  } else {
    os << "<table><thead><tr><th></th><th>" << h(T(lang, "web.package")) << "</th><th>"
       << h(T(lang, "web.version")) << "</th><th>" << h(T(lang, "web.arch")) << "</th><th>"
       << h(T(lang, "web.state")) << "</th><th></th></tr></thead><tbody>";
    for (const auto& s : view.sets) {
      os << "<tr><td><input type=\"checkbox\" name=\"set\" value=\"" << s.index << "\""
         << (s.selected ? " checked" : "") << "></td><td class=\"mono\">" << h(s.source) << "</td><td class=\"mono\">"
         << h(s.version) << "</td><td class=\"mono\">";
      for (std::size_t i = 0; i < s.archs.size(); ++i) {
        if (i) os << " ";
        os << h(s.archs[i]);
      }
      os << "</td><td>" << status_badge(lang, s.status);
      if (!s.repo_version.empty() && s.repo_version != s.version) {
        os << " <span class=\"muted mono\">" << h(s.repo_version) << "</span>";
      }
      if (s.superseded) {
        os << " <span class=\"badge muted\">" << h(T(lang, "web.superseded")) << "</span>";
      }
      os << "</td><td class=\"muted\">" << s.dscs << "/" << s.debs << "</td></tr>";
    }
    os << "</tbody></table>";
  }
  os << "<div class=\"actions\"><button class=\"button primary\" type=\"submit\" name=\"action\" value=\"quick\">"
     << h(T(lang, "web.quick_btn")) << "</button>"
     << "<button class=\"button\" type=\"submit\" name=\"action\" value=\"preview\">"
     << h(T(lang, "web.preview_btn")) << "</button></div></form></section>";

  if (!view.fixes.empty()) {
    os << "<section class=\"card\"><h2>" << h(T(lang, "web.fix.title")) << "</h2><p class=\"muted\">"
       << h(T(lang, "web.fix.hint")) << "</p><form method=\"post\" action=\"/uploads/"
       << h(view.meta.id) << "/fix\"><input type=\"hidden\" name=\"csrf\" value=\"" << h(csrf) << "\">";
    for (const auto& f : view.fixes) {
      os << "<label class=\"check\"><input type=\"checkbox\" name=\"fix\" value=\"" << h(f.id)
         << "\"" << (f.selected ? " checked" : "") << "><span><b>" << h(fix_kind_label(lang, f.kind)) << "</b> "
         << h(f.detail) << "</span></label>";
    }
    os << "<div class=\"actions\"><button class=\"button\" type=\"submit\">" << h(T(lang, "web.fix.btn"))
       << "</button></div></form></section>";
  }

  return layout(lang, T(lang, "web.upload.detail"), "uploads", os.str(), flash);
}

std::string render_preview(Lang lang, const PreviewView& view, const std::string& csrf,
                           const std::string& flash) {
  std::ostringstream os;
  os << "<p class=\"crumbs\"><a href=\"/uploads\">" << h(T(lang, "web.nav.uploads")) << "</a> / <a href=\"/uploads/"
     << h(view.upload_id) << "\">" << h(view.upload_id) << "</a> / " << h(T(lang, "web.preview"))
     << "</p>";
  os << "<section class=\"card\"><div class=\"card-head\"><div><h1>" << h(T(lang, "web.preview"))
     << "</h1><p class=\"mono\">" << h(view.repo.name) << " / " << h(view.repo.codename) << " / "
     << h(view.repo.component) << "</p></div><div class=\"chips\">"
     << "<span class=\"badge " << (view.blocked ? "bad" : "ok") << "\">"
     << (view.blocked ? h(T(lang, "web.blocked")) : h(T(lang, "web.passed"))) << "</span>"
     << "<span class=\"badge info\">" << view.diff.added << " +</span>"
     << "<span class=\"badge warn\">" << view.diff.modified << " *</span>"
     << "<span class=\"badge muted\">" << view.diff.unchanged << " =</span></div></div>";

  if (!view.warnings.empty()) {
    os << "<div class=\"alert warn\"><b>" << h(T(lang, "web.warnings")) << "</b><ul>";
    for (const auto& w : view.warnings) os << "<li>" << h(w) << "</li>";
    os << "</ul></div>";
  }
  if (view.replace && !view.allow_replace) {
    os << "<p class=\"alert bad\">" << h(T(lang, "web.replace_blocked")) << "</p>";
  }

  os << "<h2>" << h(T(lang, "web.checks")) << "</h2><div class=\"issues\">";
  int shown_ok = 0;
  for (const auto& i : view.issues) {
    if (i.sev == Severity::Ok) {
      ++shown_ok;
      continue;
    }
    os << "<div class=\"issue " << sev_class(i.sev) << "\"><div>" << h(i.msg) << "</div>";
    if (!i.file.empty()) os << "<div class=\"mono muted\">" << h(i.file) << "</div>";
    if (!i.detail.empty()) os << "<details><summary>" << h(T(lang, "web.detail"))
                              << "</summary><pre class=\"log\">" << h(i.detail) << "</pre></details>";
    os << "</div>";
  }
  if (shown_ok > 0) {
    os << "<details><summary class=\"muted\">" << shown_ok << " " << h(T(lang, "web.passed"))
       << "</summary><ul class=\"files\">";
    for (const auto& i : view.issues) {
      if (i.sev != Severity::Ok) continue;
      os << "<li><span>" << h(i.msg) << "</span></li>";
    }
    os << "</ul></details>";
  }
  os << "</div>";

  os << "<h2>" << h(T(lang, "web.diff")) << "</h2>";
  if (!view.diff.has_changes()) {
    os << "<p class=\"muted\">" << h(T(lang, "web.no_changes")) << "</p>";
  } else {
    FoldPolicy fp;
    fp.unchanged_fold = 15;
    fp.show_unchanged = false;
    fp.detail = "normal";
    auto rows = flatten_diff(view.diff, fp);
    os << "<div class=\"diff\">";
    for (const auto& row : rows) {
      const ChangeNode* n = row.node;
      if (!n) continue;
      if (row.fold) {
        os << "<div class=\"diff-row muted\" style=\"padding-left:" << (row.depth * 18) << "px\">… "
           << row.fold_count << " " << h(T(lang, "web.unchanged")) << "</div>";
        continue;
      }
      std::string sym = n->kind == ChangeNode::Kind::File || n->kind == ChangeNode::Kind::Index
                            ? std::string(change_symbol(n->change))
                            : std::string(" ");
      std::string cls = n->change == Change::Added ? "add" : (n->change == Change::Modified ? "mod" : "muted");
      os << "<div class=\"diff-row\" style=\"padding-left:" << (row.depth * 18) << "px\"><span class=\"sym "
         << cls << "\">" << h(sym) << "</span><span class=\"name\">" << h(n->name) << "</span>";
      if (!n->meta.empty()) os << "<span class=\"meta\">" << h(n->meta) << "</span>";
      os << "</div>";
    }
    os << "</div>";
  }

  if (!view.cmds.empty()) {
    os << "<details><summary>" << h(T(lang, "web.commands")) << "</summary><pre class=\"log\">";
    for (const auto& c : view.cmds) os << "$ " << h(c.display) << "\n";
    os << "</pre></details>";
  }

  if (!view.override_packages.empty()) {
    os << "<div class=\"alert info\"><b>" << h(T(lang, "web.overrides.title")) << "</b><p class=\"muted\">"
       << h(T(lang, "web.overrides.hint")) << "</p><form method=\"post\" action=\"/repo/overrides\">"
       << "<input type=\"hidden\" name=\"csrf\" value=\"" << h(csrf) << "\">"
       << "<input type=\"hidden\" name=\"repo\" value=\"" << h(view.repo.name) << "\">";
    for (const auto& p : view.override_packages) {
      os << "<label class=\"check\"><input type=\"checkbox\" name=\"package\" value=\"" << h(p)
         << "\" checked><span class=\"mono\">" << h(p) << "</span></label>";
    }
    os << "<button class=\"button\" type=\"submit\">" << h(T(lang, "web.overrides.btn"))
       << "</button></form></div>";
  }

  os << "<form method=\"post\" action=\"/preview/" << h(view.id) << "/publish\" class=\"publish\"";
  if (view.replace) os << " data-typed=\"" << h(view.repo.codename) << "\"";
  os << "><input type=\"hidden\" name=\"csrf\" value=\"" << h(csrf) << "\">";
  if (view.needs_ack) {
    os << "<label class=\"check\"><input type=\"checkbox\" name=\"ack\" value=\"1\" required><span>"
       << h(T(lang, "web.ack_warnings")) << "</span></label>";
  }
  if (view.replace) {
    os << "<label class=\"field\"><span>" << h(T(lang, "web.typed_codename")) << "</span>"
       << "<input type=\"text\" name=\"typed\" autocomplete=\"off\" placeholder=\"" << h(view.repo.codename)
       << "\"></label>";
  }
  os << "<div class=\"actions\"><button class=\"button primary\" type=\"submit\""
     << (view.blocked ? " disabled data-blocked=\"1\"" : "") << ">"
     << h(T(lang, "web.publish_btn")) << "</button>"
     << "<a class=\"button\" href=\"/uploads/" << h(view.upload_id) << "\">" << h(T(lang, "web.back"))
     << "</a></div></form></section>";
  return layout(lang, T(lang, "web.preview"), "uploads", os.str(), flash);
}

std::string render_job(Lang lang, const std::string& job_id, const std::string& kind,
                       const std::string& next, const std::string& csrf) {
  (void)csrf;
  std::ostringstream os;
  os << "<section class=\"card\"><div class=\"card-head\"><div><h1>" << h(T(lang, "web.job"))
     << "</h1><p class=\"muted mono\">" << h(job_id) << " · " << h(job_kind_label(lang, kind))
     << "</p></div>"
     << "<span id=\"job-state\" class=\"badge info\">" << h(T(lang, "web.job.state.running"))
     << "</span></div>"
     << "<div class=\"progress\"><div id=\"job-progress\"></div></div>"
     << "<pre id=\"job-log\" class=\"log tall\"></pre>"
     << "<div id=\"job-error\" class=\"alert bad\" hidden></div>"
     << "<div class=\"actions\"><a id=\"job-next\" class=\"button\" href=\"" << h(next.empty() ? "/uploads" : next)
     << "\"" << (next.empty() ? " hidden" : "") << ">" << h(T(lang, "web.continue")) << "</a>"
     << "<a class=\"button\" href=\"/\">" << h(T(lang, "web.nav.home")) << "</a></div></section>";
  os << "<div id=\"job-page\" data-job=\"" << h(job_id) << "\" data-next=\"" << h(next)
     << "\" data-state-queued=\"" << h(T(lang, "web.job.state.queued"))
     << "\" data-state-running=\"" << h(T(lang, "web.job.state.running"))
     << "\" data-state-done=\"" << h(T(lang, "web.job.state.done"))
     << "\" data-state-failed=\"" << h(T(lang, "web.job.state.failed")) << "\"></div>";
  return layout(lang, T(lang, "web.job"), "uploads", os.str(), {});
}

std::string render_packages(Lang lang, const PackagesView& view, const std::string& csrf,
                            const std::string& flash) {
  std::ostringstream os;
  os << "<p class=\"crumbs\"><a href=\"/#repos\">" << h(T(lang, "web.nav.repos")) << "</a> / "
     << h(view.repo.name) << " / " << h(view.codename) << " / " << h(view.component) << "</p>";
  os << "<section class=\"card\"><div class=\"card-head\"><div><h1>" << h(T(lang, "web.published_packages"))
     << "</h1><p class=\"mono\">" << h(view.repo.name) << " / " << h(view.codename) << " / "
     << h(view.component) << "</p></div><div class=\"row\"><a class=\"button small\" href=\"/repo/browse?repo="
     << url_encode(view.repo.name) << "\">" << h(T(lang, "web.browse")) << "</a></div></div>";
  if (!view.error.empty()) {
    os << "<p class=\"alert bad\">" << h(view.error) << "</p></section>";
    return layout(lang, T(lang, "web.published_packages"), "repos", os.str(), flash);
  }
  if (view.items.empty()) {
    os << "<p class=\"muted\">" << h(T(lang, "web.pool_empty")) << "</p>";
  } else {
    os << "<form method=\"post\" action=\"" << packages_link(view.repo.name, view.codename, view.component)
       << "/manage\" data-typed=\"" << h(view.codename) << "\">"
       << "<input type=\"hidden\" name=\"csrf\" value=\"" << h(csrf) << "\">"
       << "<table><thead><tr><th></th><th>" << h(T(lang, "web.package")) << "</th><th>"
       << h(T(lang, "web.version")) << "</th><th>" << h(T(lang, "web.arch")) << "</th><th>"
       << h(T(lang, "web.type")) << "</th></tr></thead><tbody>";
    for (const auto& it : view.items) {
      std::string value = (it.source ? "source|" : "deb|") + it.name + "|" + it.version;
      os << "<tr><td><input type=\"checkbox\" name=\"item\" value=\"" << h(value) << "\"></td><td class=\"mono\">"
         << h(it.name) << "</td><td class=\"mono\">" << h(it.version) << "</td><td class=\"mono\">";
      for (std::size_t i = 0; i < it.archs.size(); ++i) {
        if (i) os << " ";
        os << h(it.archs[i]);
      }
      os << "</td><td>"
         << h(T(lang, it.source ? "web.type.source" : "web.type.binary")) << "</td></tr>";
    }
    os << "</tbody></table>";
    os << "<label class=\"field\"><span>" << h(T(lang, "web.type_to_confirm")) << "</span>"
       << "<input type=\"text\" name=\"typed\" autocomplete=\"off\" placeholder=\"" << h(view.codename)
       << "\"></label>";
    os << "<div class=\"actions\"><button class=\"button danger\" type=\"submit\" name=\"action\" value=\"delete\">"
       << h(T(lang, "web.delete_btn")) << "</button>"
       << "<button class=\"button\" type=\"submit\" name=\"action\" value=\"export\">"
       << h(T(lang, "web.export_btn")) << "</button>"
       << "<button class=\"button danger\" type=\"submit\" name=\"action\" value=\"clean\">"
       << h(T(lang, "web.clean_btn")) << "</button></div></form>";
  }

  if (!view.pool.empty()) {
    os << "<details><summary>" << h(T(lang, "web.pool_files")) << " (" << view.pool.size()
       << ")</summary><table><thead><tr><th>" << h(T(lang, "web.name")) << "</th><th>"
       << h(T(lang, "web.size")) << "</th><th></th></tr></thead><tbody>";
    for (const auto& p : view.pool) {
      os << "<tr><td class=\"mono\">" << h(p.name) << "</td><td>" << h(human_bytes(p.size))
         << "</td><td class=\"right\"><a class=\"button small\" href=\"/repo/download?repo="
         << url_encode(view.repo.name) << "&path=" << url_encode(p.pool_path) << "\">"
         << h(T(lang, "web.download")) << "</a></td></tr>";
    }
    os << "</tbody></table></details>";
  }
  os << "</section>";
  return layout(lang, T(lang, "web.published_packages"), "repos", os.str(), flash);
}

std::string render_browse(Lang lang, const BrowseView& view, const std::string& csrf,
                          const std::string& flash) {
  (void)csrf;
  std::ostringstream os;
  os << "<section class=\"card\"><div class=\"card-head\"><div><h1>" << h(T(lang, "web.browse"))
     << "</h1><p class=\"mono\">" << h(view.repo) << " / " << h(view.rel.generic_string())
     << "</p></div><a class=\"button small\" href=\"" << h(view.browse_href) << "\">"
     << h(T(lang, "web.root")) << "</a></div>";
  os << "<table><tbody>";
  if (view.has_parent) {
    fs::path parent = view.rel.parent_path();
    os << "<tr><td><a href=\"" << h(view.browse_href) << "&path="
       << h(url_encode(parent.generic_string())) << "\">../</a></td><td></td></tr>";
  }
  for (const auto& e : view.entries) {
    fs::path child = view.rel / e.name;
    if (e.dir) {
      os << "<tr><td><a href=\"" << h(view.browse_href) << "&path="
         << h(url_encode(child.generic_string())) << "\">" << h(e.name) << "/</a></td><td class=\"muted\">"
         << h(T(lang, "web.dir")) << "</td></tr>";
    } else {
      os << "<tr><td><a href=\"" << h(view.download_href) << "&path="
         << h(url_encode(child.generic_string())) << "\">" << h(e.name) << "</a></td><td class=\"muted right\">"
         << h(human_bytes(e.size)) << "</td></tr>";
    }
  }
  os << "</tbody></table></section>";
  return layout(lang, T(lang, "web.browse"), "repos", os.str(), flash);
}

std::string render_error(Lang lang, const std::string& title, const std::string& message) {
  std::ostringstream os;
  os << "<section class=\"card\"><h1>" << h(title) << "</h1><p class=\"alert bad\">" << h(message)
     << "</p><a class=\"button\" href=\"/\">" << h(T(lang, "web.nav.home")) << "</a></section>";
  return layout(lang, title, "home", os.str(), {});
}

}  // namespace rpp::web
