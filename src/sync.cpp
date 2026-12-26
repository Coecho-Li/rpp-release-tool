#include "sync.hpp"

#include <pwd.h>
#include <sys/types.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <set>
#include <sstream>

#include "config.hpp"
#include "exec.hpp"
#include "i18n.hpp"
#include "reprepro_conf.hpp"
#include "stage.hpp"

namespace rpp {
namespace {

bool contains(const std::vector<std::string>& v, const std::string& x) {
  return std::find(v.begin(), v.end(), x) != v.end();
}

// apt config/list files are whitespace separated, so a stray newline would
// inject a new source.  Package specs are passed as argv (no shell), but still
// reject leading '-' so apt cannot mistake one for an option.
bool safe_token(const std::string& s) {
  if (s.empty() || s.front() == '-') return false;
  for (char c : s) {
    if (std::isspace(static_cast<unsigned char>(c))) return false;
  }
  return true;
}

std::string user_name() {
  if (const char* u = std::getenv("USER"); u && *u) return u;
  struct passwd* pw = ::getpwuid(::getuid());
  return pw && pw->pw_name ? std::string(pw->pw_name) : std::string{};
}

std::string trim(std::string s) {
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
  while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();
  return s;
}

std::string attr(const SyncJob& job) {
  if (!job.keyring.empty()) return "[signed-by=" + job.keyring + "]";
  if (job.trusted) return "[trusted=yes]";
  return {};
}

// apt reads many directory locations from its config; pin every one of them to
// the private work directory so the host's lists/cache/status are untouched.
std::vector<std::string> apt_base(const fs::path& work) {
  std::vector<std::string> v;
  auto add = [&](const std::string& opt) {
    v.push_back("-o");
    v.push_back(opt);
  };
  add("Dir::Etc::sourcelist=" + (work / "sources.list").string());
  add("Dir::Etc::sourceparts=-");
  add("Dir::State::lists=" + (work / "lists").string());
  add("Dir::State::status=/dev/null");
  add("Dir::Cache=" + (work / "cache").string());
  add("APT::Get::List-Cleanup=0");
  add("Acquire::Languages=none");
  add("Acquire::Retries=0");
  add("Acquire::http::Timeout=30");
  add("Acquire::https::Timeout=30");
  add("Acquire::ftp::Timeout=30");
  std::string u = user_name();
  if (!u.empty()) add("APT::Sandbox::User=" + u);
  return v;
}

bool write_sources(const fs::path& path, const std::vector<std::string>& lines) {
  std::ofstream out(path, std::ios::trunc);
  if (!out) return false;
  for (const auto& l : lines) out << l << "\n";
  out.flush();
  return static_cast<bool>(out);
}

struct DebSource {
  std::string name;
  std::string version;
};

DebSource source_of_deb(const fs::path& deb, const std::string& fallback) {
  auto r = run_capture({"dpkg-deb", "-f", deb.string(), "Source", "Package", "Version"});
  DebSource out;
  if (r.exit_code != 0) return out;
  std::istringstream is(r.out);
  std::string line;
  std::string version;
  std::string package;
  while (std::getline(is, line)) {
    line = trim(line);
    if (line.rfind("Source:", 0) == 0) {
      std::string v = trim(line.substr(7));
      auto lp = v.find('(');
      if (lp != std::string::npos) {
        out.name = trim(v.substr(0, lp));
        auto rp = v.find(')', lp);
        if (rp != std::string::npos) out.version = v.substr(lp + 1, rp - lp - 1);
      } else if (!v.empty()) {
        out.name = v;
      }
    } else if (line.rfind("Package:", 0) == 0) {
      package = trim(line.substr(8));
    } else if (line.rfind("Version:", 0) == 0) {
      version = trim(line.substr(8));
    }
  }
  if (out.name.empty()) out.name = package.empty() ? fallback : package;
  if (out.version.empty()) {
    out.version = version;
    // Binary-only uploads (binNMU) append a trailing +bN to the source version.
    // Only strip that suffix (1.0-1+b1 -> 1.0-1), not an earlier "+b" such as
    // 1.0+beta1-1.
    std::size_t plus = out.version.rfind('+');
    if (plus != std::string::npos && plus + 2 < out.version.size() && out.version[plus + 1] == 'b') {
      bool digits = true;
      for (std::size_t i = plus + 2; i < out.version.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(out.version[i]))) {
          digits = false;
          break;
        }
      }
      if (digits) out.version.erase(plus);
    }
  }
  return out;
}

}  // namespace

std::string native_arch() {
  auto r = run_capture({"dpkg", "--print-architecture"});
  if (r.exit_code == 0) {
    std::string a = trim(r.out);
    if (!a.empty()) return a;
  }
  auto u = run_capture({"uname", "-m"});
  std::string m = trim(u.out);
  if (m == "x86_64") return "amd64";
  if (m == "aarch64") return "arm64";
  if (m == "i686" || m == "i386") return "i386";
  if (m == "armv7l") return "armhf";
  return m.empty() ? "amd64" : m;
}

std::vector<std::string> sync_source_lines(const SyncJob& job, bool include_source) {
  std::vector<std::string> out;
  if (job.uri.empty() || job.suite.empty()) return out;
  std::vector<std::string> comps = job.components;
  if (comps.empty()) comps.push_back("main");
  std::string comp_list;
  for (const auto& c : comps) {
    if (!comp_list.empty()) comp_list += ' ';
    comp_list += c;
  }
  std::string uri = job.uri;
  while (!uri.empty() && uri.back() == '/') uri.pop_back();
  std::string prefix = attr(job);
  if (!prefix.empty()) prefix += ' ';
  prefix += uri + " " + job.suite + " " + comp_list;
  out.push_back("deb " + prefix);
  if (include_source) out.push_back("deb-src " + prefix);
  return out;
}

SyncPlan sync_plan(const Config& cfg, const SyncJob& job) {
  SyncPlan plan;
  std::vector<std::string> repo_archs;
  if (!job.target_repo.empty()) {
    if (const Repo* r = find_repo(cfg, job.target_repo)) {
      RepoConf conf = parse_repo_conf(repo_conf_path(*r));
      const Distribution* d = nullptr;
      if (!job.target_codename.empty()) {
        d = find_dist(conf, job.target_codename);
      } else if (!conf.distributions.empty()) {
        d = &conf.distributions.front();
      }
      if (d != nullptr) repo_archs = d->architectures;
      if (repo_archs.empty()) repo_archs = r->architectures;
      if (repo_archs.empty() && !conf.distributions.empty())
        repo_archs = conf.distributions.front().architectures;
    }
  }

  std::vector<std::string> archs = job.architectures.empty() ? repo_archs : job.architectures;
  bool source_listed = false;
  for (const auto& a : archs) {
    if (a == "source") {
      source_listed = true;
      continue;
    }
    if (a.empty() || a == "all") continue;
    if (!contains(plan.archs, a)) plan.archs.push_back(a);
  }
  if (plan.archs.empty()) plan.archs.push_back(native_arch());
  // Source is "needed" only when the target repository publishes source (or
  // when no target architecture list is known at all).  An explicit sync
  // architecture list selects binaries; it does not by itself disable source.
  plan.include_source = job.include_source && (repo_archs.empty() || source_listed);
  return plan;
}

SyncResult sync_packages(const SyncRequest& req, const SyncSink& sink) {
  SyncResult res;
  const SyncJob& job = req.job;
  std::ostringstream log;
  auto emit = [&](const std::string& s) {
    log << s;
    if (!s.empty() && s.back() != '\n') log << '\n';
    if (sink) sink(s);
  };
  auto finish = [&](bool ok, const std::string& error) {
    res.ok = ok;
    res.error = error;
    res.log = log.str();
    if (sink && !error.empty() && log.str().find(error) == std::string::npos) sink(error);
    return res;
  };

  if (!has_command("apt-get")) return finish(false, tr("sync.no_apt"));
  if (job.uri.empty() || job.suite.empty() || job.packages.empty())
    return finish(false, tr("sync.bad_job"));
  for (const auto& p : job.packages) {
    if (!safe_token(p)) return finish(false, trf("sync.bad_token", p));
  }
  if (!safe_token(job.uri) || !safe_token(job.suite))
    return finish(false, tr("sync.bad_job"));
  for (const auto& c : job.components) {
    if (!safe_token(c)) return finish(false, trf("sync.bad_token", c));
  }
  if (!job.keyring.empty() && !safe_token(job.keyring))
    return finish(false, trf("sync.bad_token", job.keyring));

  std::error_code ec;
  fs::create_directories(req.dest, ec);
  if (ec) return finish(false, trf("sync.prepare_failed", req.dest.string(), ec.message()));

  auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  fs::path work = default_cache_root() / "sync" /
                  ("run-" + std::to_string(::getpid()) + "-" + std::to_string(stamp));
  fs::create_directories(work / "lists", ec);
  fs::create_directories(work / "cache", ec);
  if (ec) return finish(false, trf("sync.prepare_failed", work.string(), ec.message()));

  struct Cleanup {
    fs::path dir;
    ~Cleanup() {
      std::error_code ec;
      fs::remove_all(dir, ec);
    }
  } cleanup{work};

  std::set<fs::path> before;
  for (auto& e : fs::directory_iterator(req.dest, fs::directory_options::skip_permission_denied,
                                        ec)) {
    if (e.is_regular_file(ec)) before.insert(e.path());
  }

  // Download binaries once per accepted architecture.  arch:all packages are
  // returned by every architecture; apt overwrites the identical file, so no
  // special case is needed beyond de-duplicating the result below.
  std::vector<fs::path> debs;
  bool any_download = false;
  if (!req.plan.archs.empty()) {
    for (std::size_t ai = 0; ai < req.plan.archs.size(); ++ai) {
      const std::string& arch = req.plan.archs[ai];
      auto lines = sync_source_lines(job, req.plan.include_source && ai == 0);
      if (!write_sources(work / "sources.list", lines))
        return finish(false, trf("sync.prepare_failed", (work / "sources.list").string(), "write"));
      auto opts = apt_base(work);
      opts.push_back("-o");
      opts.push_back("APT::Architecture=" + arch);
      opts.push_back("-o");
      opts.push_back("APT::Architectures=" + arch);

      emit(trf("sync.update", job.uri, job.suite, arch) + "\n");
      std::vector<std::string> argv = {"apt-get"};
      argv.insert(argv.end(), opts.begin(), opts.end());
      argv.push_back("update");
      auto ur = run_stream(argv, work, sink);
      if (ur.exit_code != 0)
        return finish(false, trf("sync.update_failed", arch, ur.exit_code));

      for (const auto& pkg : job.packages) {
        emit(trf("sync.download", pkg, arch) + "\n");
        std::vector<std::string> dl = {"apt-get"};
        dl.insert(dl.end(), opts.begin(), opts.end());
        dl.push_back("download");
        dl.push_back(pkg);
        auto r = run_stream(dl, req.dest, sink);
        if (r.exit_code != 0) {
          emit(trf("sync.package_failed", pkg, arch) + "\n");
          continue;
        }
        any_download = true;
        for (auto& e : fs::directory_iterator(req.dest,
                                              fs::directory_options::skip_permission_denied, ec)) {
          if (!e.is_regular_file(ec)) continue;
          if (e.path().extension() == ".deb" && !before.count(e.path())) debs.push_back(e.path());
        }
      }
    }
  }

  // Source packages: derive the exact source version from the downloaded .deb
  // when possible (binNMU builds carry a +bN binary revision), and also try
  // package names that are source-only.
  if (req.plan.include_source) {
    auto lines = sync_source_lines(job, true);
    if (!write_sources(work / "sources.list", lines))
      return finish(false, trf("sync.prepare_failed", (work / "sources.list").string(), "write"));
    auto opts = apt_base(work);
    emit(trf("sync.source", job.suite) + "\n");
    std::vector<std::string> argv = {"apt-get"};
    argv.insert(argv.end(), opts.begin(), opts.end());
    argv.push_back("update");
    auto ur = run_stream(argv, work, sink);
    if (ur.exit_code != 0) {
      emit(trf("sync.source_update_failed", ur.exit_code) + "\n");
    } else {
      std::set<std::string> specs;
      for (const auto& deb : debs) {
        auto s = source_of_deb(deb, "");
        if (!s.name.empty() && !s.version.empty()) specs.insert(s.name + "=" + s.version);
      }
      for (const auto& p : job.packages) specs.insert(p);
      for (const auto& spec : specs) {
        std::vector<std::string> src = {"apt-get"};
        src.insert(src.end(), opts.begin(), opts.end());
        src.push_back("source");
        src.push_back("--download-only");
        src.push_back(spec);
        auto r = run_stream(src, req.dest, sink);
        if (r.exit_code == 0) any_download = true;
      }
    }
  }

  // Refresh the file list: apt writes everything to req.dest itself.
  std::set<fs::path> after;
  for (auto& e : fs::directory_iterator(req.dest, fs::directory_options::skip_permission_denied,
                                        ec)) {
    if (e.is_regular_file(ec) && !before.count(e.path())) after.insert(e.path());
  }
  for (const auto& p : after) res.files.push_back(p);

  if (res.files.empty())
    return finish(false, any_download ? tr("sync.nothing_downloaded") : tr("sync.download_failed"));
  emit(trf("sync.done", res.files.size()) + "\n");
  return finish(true, {});
}

}  // namespace rpp
