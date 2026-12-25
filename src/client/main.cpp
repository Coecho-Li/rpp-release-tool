#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "client/api.hpp"
#include "client/config.hpp"
#include "client/http.hpp"
#include "client/json_util.hpp"
#include "client/notify.hpp"
#include "client/render.hpp"

#ifndef RPP_VERSION
#define RPP_VERSION "unknown"
#endif

namespace rpp::client {
namespace {

enum ExitCode {
  kOk = 0,
  kBlocked = 1,
  kConfirm = 2,
  kConfig = 3,
  kUsage = 4,
  kApi = 5,
  kNetwork = 6,
};

struct Global {
  std::string server;
  std::string config_path;
  bool json = false;
  bool notify = true;
  bool no_notify = false;
  bool quiet = false;
  bool non_interactive = false;
  bool show_unchanged = false;
  bool show_unchanged_set = false;
  bool version = false;
  std::string error;
};

struct Parsed {
  std::vector<std::string> pos;
  std::map<std::string, std::vector<std::string>> opts;
  std::string error;

  bool has(const std::string& name) const { return opts.find(name) != opts.end(); }
  std::string get(const std::string& name, const std::string& fallback = {}) const {
    auto it = opts.find(name);
    if (it == opts.end() || it->second.empty()) return fallback;
    return it->second.back();
  }
  std::vector<std::string> all(const std::string& name) const {
    auto it = opts.find(name);
    return it == opts.end() ? std::vector<std::string>{} : it->second;
  }
};

struct TargetSpec {
  bool specified = false;
  std::string repo;
  std::string codename;
  std::string component;
};

struct PublishOptions {
  bool yes = false;
  bool ack = false;
  bool dry_run = false;
  bool has_typed = false;
  std::string typed;
};

const char* kMainUsage = R"USAGE(Usage: rpp-client [global options] <command> [options]

Command-line client for rpp-release-tool's /api/v1 server.

Global options:
  -s, --server <url>     Server address (default: RPP_SERVER or client config,
                         otherwise http://127.0.0.1:8787).  Supports
                         http://host[:port][/prefix] and unix:/path/to/socket.
  -c, --config <path>    Client config file
                         (default: ~/.config/rpp-release-tool/client.toml)
      --json             Print a single JSON document on stdout
      --no-notify        Disable Linux desktop notifications (notify-send)
  -q, --quiet            Suppress progress and streamed job logs
      --non-interactive  Script mode: never read stdin or prompt; every
                         confirmation must be passed explicitly (alias: --script)
      --show-unchanged   Show unchanged entries in preview trees
  -V, --version          Show client version
  -h, --help             Show this help

Commands:
  info                   Show server version, API version and limits
  repos                  List repositories and their distributions
  packages <repo> <codename> [component]
                         List published packages and pool files
  upload [target options] <file>...
                         Upload files, wait for extraction and show the scan
  uploads                List uploads
  upload-show <id>       Show upload details, targets, package sets and fixes
  upload-fix <id> [fix-id...] [--all]
                         Apply smart fixes inside an upload
  preview <upload-id> [target/set options]
                         Create and show a publish preview
  preview show <preview-id>
                         Show an existing preview
  publish [options] [<file>...]
                         Upload/preview/confirm/publish, or publish an existing
                         upload (--upload) or preview (--preview)
  job <job-id> [--follow]
                         Show a job, optionally polling until it finishes
  sync list | show <name> | run <name> | packages <name> <pkg>...
                         Manage and run selective sync jobs
  repo export <repo> <codename> [--component C]
  repo clean  <repo> <codename> [--component C] [--confirm C]
  repo delete <repo> <codename> [--component C] [--confirm C] <item>...
  repo override <repo> [--yes] <package>...
                         Repository maintenance and conf/overrides

Target options (upload, preview, publish):
  --target <repo|codename[|component]>
  --repo <name> --codename <name> [--component <name>]

Publish options:
  --upload <id>          Preview/publish an existing upload
  --preview <id>         Publish an existing preview
  --sets <i,j,...>       Explicit package-set indices (default: smart selection)
  --dry-run              Create/show the preview but do not publish
  --ack                  Acknowledge warnings (required for non-interactive)
  --typed <codename>     Confirm same-version replacement (required for
                         non-interactive replacement)
  --yes                  Skip the final publish confirmation prompt
  --target/--repo/--codename/--component  Explicit target when previewing

Exit codes:
  0 ok, 1 preview blocked, 2 confirmation required/canceled, 3 config/usage
  config, 4 usage, 5 API or job failed, 6 network/protocol error

Examples:
  rpp-client upload hello_1.0-1_amd64.deb
  rpp-client preview <upload-id> --repo spark --codename trixie
  rpp-client publish --upload <upload-id>
  rpp-client publish hello_1.0-1_amd64.deb --repo spark --codename trixie
  rpp-client publish --upload <upload-id> --yes --ack --typed trixie
  rpp-client sync run sid-extra
  rpp-client repo delete spark trixie --confirm trixie hello=1.0-1
)USAGE";

const char* kUploadHelp = R"HELP(Usage: rpp-client upload [target options] <file>...

Uploads one or more files (up to 64) as multipart to /api/v1/uploads, waits for
extraction and prints the scan result.

Target options:
  --target <repo|codename[|component]>
  --repo <name> --codename <name> [--component <name>]
)HELP";

const char* kUploadsHelp = R"HELP(Usage: rpp-client uploads

Lists uploads known to the server.
)HELP";

const char* kUploadShowHelp = R"HELP(Usage: rpp-client upload-show <upload-id>

Shows upload metadata, candidate targets, package sets and smart fixes.
)HELP";

const char* kUploadFixHelp = R"HELP(Usage: rpp-client upload-fix <upload-id> [fix-id...] [--all]

Applies smart fixes inside the upload directory.  Without fix IDs, all fixes
marked selected by the server are applied; --all applies every suggested fix.
)HELP";

const char* kPreviewHelp = R"HELP(Usage:
  rpp-client preview <upload-id> [target options] [--sets i,j,...]
  rpp-client preview show <preview-id>

Creates a preview for an upload or shows an existing preview.

Target options:
  --target <repo|codename[|component]>
  --repo <name> --codename <name> [--component <name>]
  --sets <i,j,...>       Explicit package-set indices (default: smart default)
)HELP";

const char* kPublishHelp = R"HELP(Usage:
  rpp-client publish [upload/target/set options] <file>...
  rpp-client publish --upload <upload-id> [target/set options] [options]
  rpp-client publish --preview <preview-id> [options]

Combined flow: upload -> preview -> confirmation -> publish -> wait.
Without --yes, an interactive terminal is prompted for warnings, replacement
confirmation (typing the codename), and the final publish confirmation.
Non-interactive publishing requires --yes, plus --ack when warnings need
acknowledgement and --typed <codename> for same-version replacement.

Options:
  --upload <id>          Use an existing upload instead of uploading files
  --preview <id>         Publish an existing preview
  --target <repo|codename[|component]>
  --repo <name> --codename <name> [--component <name>]
  --sets <i,j,...>       Explicit package-set indices
  --dry-run              Upload and create/show the preview, then stop
  --ack                  Acknowledge warnings
  --typed <codename>     Confirm same-version replacement
  --yes                  Skip the final confirmation prompt
  --non-interactive      Never prompt on stdin (alias: --script); requires
                         --ack/--typed/--yes where applicable
)HELP";

const char* kJobHelp = R"HELP(Usage: rpp-client job <job-id> [--follow]

Shows a job.  With --follow, polls until state is done or failed and streams
new log output to stderr.
)HELP";

const char* kSyncHelp = R"HELP(Usage:
  rpp-client sync list
  rpp-client sync show <name>
  rpp-client sync packages <name> <package>...
  rpp-client sync run <name>

Selective sync jobs are configured as [[sync]] in the server's config.toml.
`sync packages` replaces the package list (use name=version to pin a version).
`sync run` starts the job, waits for completion and shows the resulting upload.
)HELP";

const char* kReposHelp = R"HELP(Usage: rpp-client repos

Lists configured repositories and distributions.
)HELP";

const char* kPackagesHelp = R"HELP(Usage: rpp-client packages <repo> <codename> [component]

Lists published packages and pool files for a repository component.  If
component is omitted, the distribution's first component is used.
)HELP";

const char* kRepoHelp = R"HELP(Usage:
  rpp-client repo export <repo> <codename> [--component C]
  rpp-client repo clean <repo> <codename> [--component C] [--confirm C]
  rpp-client repo delete <repo> <codename> [--component C] [--confirm C] <item>...
  rpp-client repo override <repo> [--yes] <package>...

Maintenance operations run asynchronously on the server.
`export` needs no confirmation.  `clean` and `delete` require typing the
codename; interactive terminals prompt for it, non-interactive use requires
--confirm <codename>.  `repo override` appends missing conf/overrides entries
and prompts for confirmation unless --yes is given.

Delete item syntax: [deb:|src:|source:]NAME[=VERSION]
  hello=1.0-1          delete binary package hello version 1.0-1
  hello                delete all versions of binary package hello
  src:hello=1.0-1      delete source package hello version 1.0-1
)HELP";

const char* kInfoHelp = R"HELP(Usage: rpp-client info

Shows server version, API version, features and limits.
)HELP";

bool wants_help(const std::vector<std::string>& args) {
  bool literal = false;
  for (const auto& a : args) {
    if (literal) continue;
    if (a == "--") {
      literal = true;
    } else if (a == "-h" || a == "--help") {
      return true;
    }
  }
  return false;
}

std::string trim_ws(std::string s) {
  std::size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  std::size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string lower_ascii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool is_yes(const std::string& s) {
  std::string v = lower_ascii(trim_ws(s));
  return v == "y" || v == "yes";
}

bool read_line(const std::string& prompt, std::string* line) {
  std::cerr << prompt;
  std::cerr.flush();
  if (!std::getline(std::cin, *line)) return false;
  if (!line->empty() && line->back() == '\r') line->pop_back();
  return true;
}

Global prescan(const std::vector<std::string>& argv, std::vector<std::string>* rest) {
  Global g;
  bool literal = false;
  for (std::size_t i = 0; i < argv.size(); ++i) {
    const std::string& a = argv[i];
    if (literal) {
      rest->push_back(a);
      continue;
    }
    if (a == "--") {
      literal = true;
      rest->push_back(a);
      continue;
    }
    auto take_value = [&](const std::string& opt, std::string* out) -> bool {
      if (i + 1 >= argv.size()) {
        g.error = opt + " needs a value";
        return false;
      }
      *out = argv[++i];
      return true;
    };
    if (a == "--server") {
      if (!take_value("--server", &g.server)) break;
    } else if (a.rfind("--server=", 0) == 0) {
      g.server = a.substr(9);
    } else if (a == "--config") {
      if (!take_value("--config", &g.config_path)) break;
    } else if (a.rfind("--config=", 0) == 0) {
      g.config_path = a.substr(9);
    } else if (a == "--json") {
      g.json = true;
    } else if (a == "--no-notify") {
      g.no_notify = true;
      g.notify = false;
    } else if (a == "--quiet" || a == "-q") {
      g.quiet = true;
    } else if (a == "--non-interactive" || a == "--script") {
      g.non_interactive = true;
    } else if (a == "--show-unchanged") {
      g.show_unchanged = true;
      g.show_unchanged_set = true;
    } else if (a == "--version" || a == "-V") {
      g.version = true;
    } else {
      rest->push_back(a);
    }
  }
  return g;
}

Parsed parse_args(const std::vector<std::string>& args,
                  const std::map<std::string, bool>& spec) {
  Parsed out;
  bool literal = false;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& a = args[i];
    if (literal) {
      out.pos.push_back(a);
      continue;
    }
    if (a == "--") {
      literal = true;
      continue;
    }
    if (a.size() > 2 && a[0] == '-' && a[1] == '-') {
      std::string name = a;
      bool has_value = false;
      std::string value;
      std::size_t eq = a.find('=');
      if (eq != std::string::npos) {
        name = a.substr(0, eq);
        value = a.substr(eq + 1);
        has_value = true;
      }
      auto it = spec.find(name);
      if (it == spec.end()) {
        out.error = "unknown option: " + name;
        return out;
      }
      if (it->second) {
        if (!has_value) {
          if (i + 1 >= args.size()) {
            out.error = name + " needs a value";
            return out;
          }
          value = args[++i];
        }
        out.opts[name].push_back(value);
      } else {
        if (has_value) {
          out.error = "option does not take a value: " + name;
          return out;
        }
        out.opts[name].push_back("");
      }
    } else if (a.size() > 1 && a[0] == '-') {
      out.error = "unknown option: " + a;
      return out;
    } else {
      out.pos.push_back(a);
    }
  }
  return out;
}

std::string encode_path_segment(const std::string& s) { return url_encode(s); }

void emit_error_json(const ApiError& e, std::ostream& os) {
  web::Json err = web::Json::object();
  err["code"] = web::Json::string(e.code.empty() ? "error" : e.code);
  err["message"] = web::Json::string(e.message.empty() ? "request failed" : e.message);
  if (e.status > 0) err["status"] = web::Json::integer(e.status);
  web::Json root = web::Json::object();
  root["error"] = std::move(err);
  os << root.dump() << "\n";
}

int report_error(const Global& g, const ApiError& e) {
  if (g.json) {
    emit_error_json(e, std::cerr);
  } else {
    std::cerr << "error";
    if (!e.code.empty()) std::cerr << " [" << e.code << "]";
    std::cerr << ": " << e.message << "\n";
  }
  if (e.transport) return kNetwork;
  if (e.code == "ack_required" || e.code == "confirmation_required") {
    return kConfirm;
  }
  if (e.code == "preview_blocked") return kBlocked;
  return kApi;
}

int usage_error(const std::string& msg) {
  std::cerr << "error: " << msg << "\n";
  std::cerr << "Run 'rpp-client --help' for usage.\n";
  return kUsage;
}

void emit_json(const web::Json& value, std::ostream& out) {
  out << value.dump() << "\n";
}

JobWaitOptions wait_options(const Global& g) {
  JobWaitOptions o;
  o.quiet = g.quiet || g.json;
  o.progress_on_tty = !o.quiet;
  o.stream_log = !o.quiet;
  o.log = &std::cerr;
  return o;
}

bool parse_target(const Parsed& args, TargetSpec* out, std::string* err) {
  bool has_target = args.has("--target");
  bool has_repo = args.has("--repo");
  bool has_codename = args.has("--codename");
  bool has_component = args.has("--component");
  *out = TargetSpec{};
  if (has_target) {
    if (has_repo || has_codename || has_component) {
      *err = "use either --target or --repo/--codename/--component";
      return false;
    }
    std::string raw = args.get("--target");
    std::vector<std::string> parts;
    std::size_t pos = 0;
    while (true) {
      std::size_t bar = raw.find('|', pos);
      parts.push_back(raw.substr(pos, bar == std::string::npos ? std::string::npos : bar - pos));
      if (bar == std::string::npos) break;
      pos = bar + 1;
    }
    if ((parts.size() != 2 && parts.size() != 3) || parts[0].empty() || parts[1].empty()) {
      *err = "--target must be repo|codename or repo|codename|component";
      return false;
    }
    out->specified = true;
    out->repo = parts[0];
    out->codename = parts[1];
    out->component = parts.size() == 3 ? parts[2] : "";
    return true;
  }
  if (!has_repo && !has_codename && !has_component) return true;
  if (!has_repo || !has_codename) {
    *err = "--repo and --codename are required together (or use --target)";
    return false;
  }
  out->specified = true;
  out->repo = args.get("--repo");
  out->codename = args.get("--codename");
  out->component = args.get("--component");
  if (out->repo.empty() || out->codename.empty()) {
    *err = "--repo and --codename must not be empty";
    return false;
  }
  return true;
}

web::Json target_json(const TargetSpec& t) {
  web::Json o = web::Json::object();
  o["repo"] = web::Json::string(t.repo);
  o["codename"] = web::Json::string(t.codename);
  o["component"] = web::Json::string(t.component);
  return o;
}

std::string target_pipe(const TargetSpec& t) {
  return t.repo + "|" + t.codename + "|" + t.component;
}

bool parse_sets(const std::string& raw, std::vector<std::size_t>* out, std::string* err) {
  out->clear();
  if (raw.empty()) {
    *err = "--sets needs at least one index";
    return false;
  }
  std::size_t pos = 0;
  while (pos <= raw.size()) {
    std::size_t comma = raw.find(',', pos);
    std::string part = trim_ws(raw.substr(pos, comma == std::string::npos ? std::string::npos
                                                                          : comma - pos));
    if (part.empty() || part.find_first_not_of("0123456789") != std::string::npos) {
      *err = "--sets must be comma-separated non-negative integers";
      return false;
    }
    try {
      std::size_t value = std::stoull(part);
      out->push_back(value);
    } catch (...) {
      *err = "--sets index is out of range";
      return false;
    }
    if (comma == std::string::npos) break;
    pos = comma + 1;
  }
  return true;
}

bool prepare_upload_files(const std::vector<std::string>& paths, std::vector<UploadFile>* out,
                          std::string* err) {
  if (paths.empty()) {
    *err = "no files specified";
    return false;
  }
  if (paths.size() > 64) {
    *err = "too many files: the server accepts at most 64 per upload";
    return false;
  }
  for (const auto& raw : paths) {
    std::filesystem::path p(raw);
    std::error_code ec;
    if (!std::filesystem::exists(p, ec)) {
      *err = "file not found: " + raw;
      return false;
    }
    if (std::filesystem::is_directory(p, ec)) {
      *err = "directories are not supported; pass individual files or an archive: " + raw;
      return false;
    }
    if (!std::filesystem::is_regular_file(p, ec)) {
      *err = "not a regular file: " + raw;
      return false;
    }
    std::uint64_t size = std::filesystem::file_size(p, ec);
    if (ec) {
      *err = "cannot read file size for " + raw + ": " + ec.message();
      return false;
    }
    UploadFile f;
    f.path = p.string();
    f.filename = p.filename().string();
    f.size = size;
    if (f.filename.empty()) {
      *err = "invalid file name: " + raw;
      return false;
    }
    out->push_back(std::move(f));
  }
  return true;
}

bool upload_files(const Api& api, const Global& g, const std::vector<UploadFile>& files,
                  const TargetSpec& target, web::Json* response, ApiError* err) {
  std::vector<std::pair<std::string, std::string>> fields;
  if (target.specified) fields.emplace_back("target", target_pipe(target));
  std::uint64_t total_bytes = 0;
  for (const auto& f : files) total_bytes += f.size;
  if (!g.json && !g.quiet) {
    std::cerr << "Uploading " << files.size() << " file(s), "
              << human_bytes(total_bytes) << "...\n";
  }
  bool show_progress = !g.quiet && !g.json && ::isatty(STDERR_FILENO);
  int last_pct = -1;
  auto progress = [&](std::uint64_t sent, std::uint64_t total) {
    if (!show_progress || total == 0) return;
    int pct = static_cast<int>((sent * 100) / total);
    if (pct == last_pct) return;
    last_pct = pct;
    std::cerr << "\rUploading " << pct << "%";
    std::cerr.flush();
  };
  bool ok = api.post_multipart("/api/v1/uploads", fields, files, response, err, progress);
  if (show_progress && last_pct >= 0) std::cerr << "\r\033[K";
  return ok;
}

bool do_upload_and_wait(const Api& api, const Global& g, const std::vector<UploadFile>& files,
                        const TargetSpec& target, web::Json* upload_id_out, web::Json* target_out,
                        web::Json* job_out, web::Json* detail_out, ApiError* err) {
  web::Json response;
  if (!upload_files(api, g, files, target, &response, err)) return false;
  std::string upload_id = jstr(response, "upload_id");
  std::string job_id = jstr(response, "job_id");
  if (upload_id.empty() || job_id.empty()) {
    err->code = "invalid_response";
    err->message = "upload response is missing upload_id or job_id";
    return false;
  }
  *upload_id_out = web::Json::string(upload_id);
  if (const web::Json* t = response.find("target")) *target_out = *t;
  else *target_out = web::Json();
  if (!g.json && !g.quiet) {
    std::cerr << "Upload " << upload_id << " started; waiting for extraction...\n";
  }
  JobWaitOptions wo = wait_options(g);
  if (!wait_job(api, job_id, wo, job_out, err)) return false;
  if (!api.get("/api/v1/uploads/" + encode_path_segment(upload_id), detail_out, err)) {
    return false;
  }
  return true;
}

bool create_preview(const Api& api, const std::string& upload_id, const TargetSpec& target,
                    const std::vector<std::size_t>& sets, bool use_sets, web::Json* out,
                    ApiError* err) {
  web::Json body = web::Json::object();
  if (target.specified) body["target"] = target_json(target);
  if (use_sets) {
    web::Json arr = web::Json::array();
    for (std::size_t idx : sets) arr.push_back(web::Json::uinteger(idx));
    body["sets"] = std::move(arr);
  }
  return api.post("/api/v1/uploads/" + encode_path_segment(upload_id) + "/previews", body, out,
                  err);
}

int stop_preview_gate(const Global& g, const web::Json& preview, int exit_code,
                      const std::string& code, const std::string& message) {
  if (g.json) {
    emit_json(preview, std::cout);
    ApiError e;
    e.code = code;
    e.message = message;
    emit_error_json(e, std::cerr);
  } else {
    std::cerr << "error: " << message << "\n";
  }
  return exit_code;
}

int run_publish_flow(const Api& api, const Global& g, const web::Json& preview,
                     const PublishOptions& opts) {
  const bool blocked = jbool(preview, "blocked");
  if (g.json) {
    if (blocked) {
      return stop_preview_gate(g, preview, kBlocked, "preview_blocked",
                               "preview is blocked; fix blocking issues before publishing");
    }
    if (opts.dry_run) {
      emit_json(preview, std::cout);
      return kOk;
    }
  } else {
    print_preview(preview, g.show_unchanged, std::cout);
    if (blocked) {
      std::cerr << "error: preview is blocked; fix blocking issues before publishing\n";
      return kBlocked;
    }
    if (opts.dry_run) return kOk;
  }

  const web::Json* target_ptr = preview.find("target");
  const std::string codename = target_ptr && target_ptr->is_object()
                                   ? jstr(*target_ptr, "codename")
                                   : std::string{};
  const std::string target_text =
      target_ptr && target_ptr->is_object() ? target_string(*target_ptr) : "(unknown)";
  const bool interactive = !g.non_interactive && ::isatty(STDIN_FILENO) != 0;

  bool ack = opts.ack;
  if (jbool(preview, "needs_ack") && !ack) {
    if (interactive) {
      std::string answer;
      if (!read_line("Warnings require acknowledgement. Acknowledge and continue? [y/N] ",
                     &answer) ||
          !is_yes(answer)) {
        return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                  "publish canceled; warnings were not acknowledged");
      }
      ack = true;
    } else {
      return stop_preview_gate(g, preview, kConfirm, "ack_required",
                                "warnings need acknowledgement; pass --ack");
    }
  }

  std::string typed = opts.has_typed ? opts.typed : "";
  if (jbool(preview, "replace")) {
    if (!opts.has_typed && interactive) {
      std::string answer;
      if (!read_line("Type the codename \"" + codename +
                         "\" to confirm replacing the existing version: ",
                     &answer)) {
        return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                  "publish canceled; replacement not confirmed");
      }
      typed = trim_ws(answer);
    }
    if (typed != codename) {
      std::string msg = typed.empty()
                            ? "same-version replacement requires typing the codename; pass --typed " +
                                  codename
                            : "typed codename does not match \"" + codename + "\"";
      return stop_preview_gate(g, preview, kConfirm, "confirmation_required", msg);
    }
  }

  if (!opts.yes) {
    if (interactive) {
      std::string answer;
      if (!read_line("Publish to " + target_text + "? [y/N] ", &answer) || !is_yes(answer)) {
        return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                  "publish canceled");
      }
    } else {
      return stop_preview_gate(g, preview, kConfirm, "confirmation_required",
                                "confirmation required; pass --yes to publish");
    }
  }

  web::Json body = web::Json::object();
  body["ack"] = web::Json::boolean(ack);
  if (opts.has_typed || !typed.empty()) body["typed"] = web::Json::string(typed);
  const std::string preview_id = jstr(preview, "id");
  web::Json pub;
  ApiError err;
  if (!api.post("/api/v1/previews/" + encode_path_segment(preview_id) + "/publish", body, &pub,
                &err)) {
    return report_error(g, err);
  }
  const std::string job_id = jstr(pub, "job_id");
  if (job_id.empty()) {
    ApiError e;
    e.code = "invalid_response";
    e.message = "publish response is missing job_id";
    return report_error(g, e);
  }
  if (!g.json && !g.quiet) std::cerr << "Publishing...\n";
  web::Json job;
  JobWaitOptions wo = wait_options(g);
  if (!wait_job(api, job_id, wo, &job, &err)) {
    if (g.notify) {
      desktop_notify("rpp-client: publish failed", target_text + ": " + err.message, true);
    }
    return report_error(g, err);
  }
  if (g.notify) {
    desktop_notify("rpp-client: publish complete",
                   "Upload " + jstr(pub, "upload_id", jstr(preview, "upload_id")) + " -> " +
                       target_text,
                   false);
  }
  web::Json result = web::Json::object();
  result["preview_id"] = web::Json::string(preview_id);
  result["upload_id"] = web::Json::string(jstr(pub, "upload_id", jstr(preview, "upload_id")));
  if (target_ptr && target_ptr->is_object()) result["target"] = *target_ptr;
  else result["target"] = web::Json();
  result["job"] = job;
  if (g.json) {
    emit_json(result, std::cout);
  } else {
    std::cout << "Published " << target_text << "\n";
    print_job(job, false, std::cout);
  }
  return kOk;
}

int cmd_info(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kInfoHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (!pa.pos.empty()) return usage_error("info takes no arguments");
  web::Json info;
  ApiError err;
  if (!api.get("/api/v1/info", &info, &err)) return report_error(g, err);
  if (g.json) emit_json(info, std::cout);
  else print_info(info, std::cout);
  return kOk;
}

int cmd_repos(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kReposHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (!pa.pos.empty()) return usage_error("repos takes no arguments");
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/repos", &root, &err)) return report_error(g, err);
  if (g.json) emit_json(root, std::cout);
  else print_repos(root, std::cout);
  return kOk;
}

int cmd_packages(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kPackagesHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (pa.pos.size() < 2 || pa.pos.size() > 3) {
    return usage_error("packages needs <repo> <codename> [component]");
  }
  std::string path = "/api/v1/repos/" + encode_path_segment(pa.pos[0]) + "/" +
                     encode_path_segment(pa.pos[1]);
  if (pa.pos.size() == 3 && !pa.pos[2].empty()) {
    path += "/" + encode_path_segment(pa.pos[2]);
  }
  path += "/packages";
  web::Json packages;
  ApiError err;
  if (!api.get(path, &packages, &err)) return report_error(g, err);
  if (g.json) emit_json(packages, std::cout);
  else print_packages(packages, std::cout);
  return kOk;
}

int cmd_upload(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kUploadHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--target", true},
                                {"--repo", true},
                                {"--codename", true},
                                {"--component", true}});
  if (!pa.error.empty()) return usage_error(pa.error);
  TargetSpec target;
  std::string errmsg;
  if (!parse_target(pa, &target, &errmsg)) return usage_error(errmsg);
  if (pa.pos.empty()) return usage_error("upload needs at least one file");
  std::vector<UploadFile> files;
  if (!prepare_upload_files(pa.pos, &files, &errmsg)) return usage_error(errmsg);

  web::Json upload_id, target_out, job, detail;
  ApiError err;
  if (!do_upload_and_wait(api, g, files, target, &upload_id, &target_out, &job, &detail, &err)) {
    return report_error(g, err);
  }
  if (g.json) {
    web::Json out = web::Json::object();
    out["upload_id"] = upload_id;
    out["target"] = target_out;
    out["job"] = job;
    out["upload"] = detail;
    emit_json(out, std::cout);
  } else {
    print_upload_detail(detail, std::cout);
  }
  return kOk;
}

int cmd_uploads(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kUploadsHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (!pa.pos.empty()) return usage_error("uploads takes no arguments");
  web::Json root;
  ApiError err;
  if (!api.get("/api/v1/uploads", &root, &err)) return report_error(g, err);
  if (g.json) emit_json(root, std::cout);
  else print_uploads(root, std::cout);
  return kOk;
}

int cmd_upload_show(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kUploadShowHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (pa.pos.size() != 1) return usage_error("upload-show needs an upload id");
  web::Json detail;
  ApiError err;
  if (!api.get("/api/v1/uploads/" + encode_path_segment(pa.pos[0]), &detail, &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(detail, std::cout);
  else print_upload_detail(detail, std::cout);
  return kOk;
}

int cmd_upload_fix(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kUploadFixHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--all", false}});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (pa.pos.empty()) return usage_error("upload-fix needs an upload id");
  if (pa.pos.size() > 1 && pa.has("--all")) {
    return usage_error("do not combine explicit fix IDs with --all");
  }
  const std::string upload_id = pa.pos[0];
  std::vector<std::string> ids(pa.pos.begin() + 1, pa.pos.end());

  if (ids.empty()) {
    web::Json detail;
    ApiError err;
    if (!api.get("/api/v1/uploads/" + encode_path_segment(upload_id), &detail, &err)) {
      return report_error(g, err);
    }
    const bool all = pa.has("--all");
    const web::Json* fixes = detail.find("fixes");
    if (fixes && fixes->is_array()) {
      for (const auto& f : fixes->as_array()) {
        if (all || jbool(f, "selected")) {
          std::string id = jstr(f, "id");
          if (!id.empty()) ids.push_back(id);
        }
      }
    }
  }
  if (ids.empty()) {
    if (g.json) {
      web::Json empty = web::Json::object();
      empty["applied"] = web::Json::array();
      empty["log"] = web::Json::string("");
      emit_json(empty, std::cout);
    } else {
      std::cout << "No fixes to apply.\n";
    }
    return kOk;
  }
  web::Json body = web::Json::object();
  web::Json arr = web::Json::array();
  for (const auto& id : ids) arr.push_back(web::Json::string(id));
  body["fix_ids"] = std::move(arr);
  web::Json result;
  ApiError err;
  if (!api.post("/api/v1/uploads/" + encode_path_segment(upload_id) + "/fixes", body, &result,
                &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(result, std::cout);
  else print_upload_fix(result, std::cout);
  return kOk;
}

int cmd_preview(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kPreviewHelp;
    return kOk;
  }
  if (!args.empty() && args[0] == "show") {
    std::vector<std::string> rest(args.begin() + 1, args.end());
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(pa.error);
    if (pa.pos.size() != 1) return usage_error("preview show needs a preview id");
    web::Json preview;
    ApiError err;
    if (!api.get("/api/v1/previews/" + encode_path_segment(pa.pos[0]), &preview, &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(preview, std::cout);
    else print_preview(preview, g.show_unchanged, std::cout);
    return kOk;
  }

  Parsed pa = parse_args(args, {{"--target", true},
                                {"--repo", true},
                                {"--codename", true},
                                {"--component", true},
                                {"--sets", true}});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (pa.pos.size() != 1) return usage_error("preview needs an upload id (or 'show <id>')");
  TargetSpec target;
  std::string errmsg;
  if (!parse_target(pa, &target, &errmsg)) return usage_error(errmsg);
  std::vector<std::size_t> sets;
  bool use_sets = pa.has("--sets");
  if (use_sets && !parse_sets(pa.get("--sets"), &sets, &errmsg)) return usage_error(errmsg);

  web::Json preview;
  ApiError err;
  if (!create_preview(api, pa.pos[0], target, sets, use_sets, &preview, &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(preview, std::cout);
  else print_preview(preview, g.show_unchanged, std::cout);
  return kOk;
}

int cmd_publish(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kPublishHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--upload", true},
                                {"--preview", true},
                                {"--target", true},
                                {"--repo", true},
                                {"--codename", true},
                                {"--component", true},
                                {"--sets", true},
                                {"--yes", false},
                                {"--ack", false},
                                {"--dry-run", false},
                                {"--typed", true}});
  if (!pa.error.empty()) return usage_error(pa.error);
  const bool has_upload = pa.has("--upload");
  const bool has_preview = pa.has("--preview");
  if (has_upload && has_preview) return usage_error("--upload and --preview are mutually exclusive");
  if (has_preview && !pa.pos.empty()) return usage_error("--preview cannot be combined with files");
  if (has_upload && !pa.pos.empty()) return usage_error("--upload cannot be combined with files");
  if (!has_upload && !has_preview && pa.pos.empty()) {
    return usage_error("publish needs files, --upload <id> or --preview <id>");
  }
  if (has_preview && (pa.has("--target") || pa.has("--repo") || pa.has("--codename") ||
                      pa.has("--component") || pa.has("--sets"))) {
    return usage_error("--target/--repo/--sets only apply when creating a new preview");
  }
  TargetSpec target;
  std::string errmsg;
  if (!has_preview && !parse_target(pa, &target, &errmsg)) return usage_error(errmsg);
  std::vector<std::size_t> sets;
  bool use_sets = pa.has("--sets");
  if (use_sets && !parse_sets(pa.get("--sets"), &sets, &errmsg)) return usage_error(errmsg);

  PublishOptions opts;
  opts.yes = pa.has("--yes");
  opts.ack = pa.has("--ack");
  opts.dry_run = pa.has("--dry-run");
  opts.has_typed = pa.has("--typed");
  opts.typed = pa.get("--typed");

  web::Json preview;
  ApiError err;
  if (has_preview) {
    const std::string preview_id = pa.get("--preview");
    if (preview_id.empty()) return usage_error("--preview needs an id");
    if (!api.get("/api/v1/previews/" + encode_path_segment(preview_id), &preview, &err)) {
      return report_error(g, err);
    }
    return run_publish_flow(api, g, preview, opts);
  }

  std::string upload_id;
  if (has_upload) {
    upload_id = pa.get("--upload");
    if (upload_id.empty()) return usage_error("--upload needs an id");
  } else {
    std::vector<UploadFile> files;
    if (!prepare_upload_files(pa.pos, &files, &errmsg)) return usage_error(errmsg);
    web::Json upload_id_json, target_out, job, detail;
    if (!do_upload_and_wait(api, g, files, target, &upload_id_json, &target_out, &job, &detail,
                            &err)) {
      return report_error(g, err);
    }
    upload_id = jstr(upload_id_json, "upload_id");
  }

  if (!create_preview(api, upload_id, target, sets, use_sets, &preview, &err)) {
    return report_error(g, err);
  }
  return run_publish_flow(api, g, preview, opts);
}

int cmd_job(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kJobHelp;
    return kOk;
  }
  Parsed pa = parse_args(args, {{"--follow", false}});
  if (!pa.error.empty()) return usage_error(pa.error);
  if (pa.pos.size() != 1) return usage_error("job needs a job id");
  const std::string job_id = pa.pos[0];
  web::Json job;
  ApiError err;
  if (pa.has("--follow")) {
    JobWaitOptions wo = wait_options(g);
    if (!wait_job(api, job_id, wo, &job, &err)) return report_error(g, err);
    if (g.json) emit_json(job, std::cout);
    else print_job(job, false, std::cout);
    return kOk;
  }
  if (!api.get("/api/v1/jobs/" + encode_path_segment(job_id), &job, &err)) {
    return report_error(g, err);
  }
  if (g.json) emit_json(job, std::cout);
  else print_job(job, true, std::cout);
  return kOk;
}

int cmd_sync(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kSyncHelp;
    return kOk;
  }
  if (args.empty() || args[0] == "list") {
    if (args.size() > 1) return usage_error("sync list takes no arguments");
    web::Json root;
    ApiError err;
    if (!api.get("/api/v1/sync", &root, &err)) return report_error(g, err);
    if (g.json) emit_json(root, std::cout);
    else print_sync_jobs(root, std::cout);
    return kOk;
  }
  const std::string sub = args[0];
  std::vector<std::string> rest(args.begin() + 1, args.end());
  if (wants_help(rest)) {
    std::cout << kSyncHelp;
    return kOk;
  }
  if (sub == "show") {
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(pa.error);
    if (pa.pos.size() != 1) return usage_error("sync show needs a job name");
    web::Json job;
    ApiError err;
    if (!api.get("/api/v1/sync/" + encode_path_segment(pa.pos[0]), &job, &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(job, std::cout);
    else print_sync_job(job, std::cout);
    return kOk;
  }
  if (sub == "packages") {
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(pa.error);
    if (pa.pos.size() < 2) {
      return usage_error("sync packages needs <name> <package>... (the list is replaced)");
    }
    const std::string name = pa.pos[0];
    web::Json body = web::Json::object();
    web::Json packages = web::Json::array();
    for (std::size_t i = 1; i < pa.pos.size(); ++i) packages.push_back(web::Json::string(pa.pos[i]));
    body["packages"] = std::move(packages);
    web::Json job;
    ApiError err;
    if (!api.post("/api/v1/sync/" + encode_path_segment(name) + "/packages", body, &job, &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(job, std::cout);
    else print_sync_job(job, std::cout);
    return kOk;
  }
  if (sub == "run") {
    Parsed pa = parse_args(rest, {});
    if (!pa.error.empty()) return usage_error(pa.error);
    if (pa.pos.size() != 1) return usage_error("sync run needs a job name");
    const std::string name = pa.pos[0];
    web::Json started;
    ApiError err;
    if (!api.post("/api/v1/sync/" + encode_path_segment(name) + "/run", web::Json::object(),
                  &started, &err)) {
      return report_error(g, err);
    }
    const std::string job_id = jstr(started, "job_id");
    const std::string upload_id = jstr(started, "upload_id");
    if (job_id.empty()) {
      ApiError e;
      e.code = "invalid_response";
      e.message = "sync response is missing job_id";
      return report_error(g, e);
    }
    if (!g.json && !g.quiet) std::cerr << "Sync " << name << " started; waiting...\n";
    web::Json job;
    JobWaitOptions wo = wait_options(g);
    if (!wait_job(api, job_id, wo, &job, &err)) {
      if (g.notify) desktop_notify("rpp-client: sync failed", name + ": " + err.message, true);
      return report_error(g, err);
    }
    if (g.notify) {
      desktop_notify("rpp-client: sync complete",
                     name + " -> upload " + jstr(started, "upload_id", "?"), false);
    }
    web::Json upload_detail;
    if (!upload_id.empty()) {
      if (!api.get("/api/v1/uploads/" + encode_path_segment(upload_id), &upload_detail, &err)) {
        return report_error(g, err);
      }
    }
    web::Json target = web::Json();
    if (const web::Json* t = started.find("target")) target = *t;
    if (g.json) {
      web::Json out = web::Json::object();
      out["job_id"] = web::Json::string(job_id);
      out["upload_id"] = web::Json::string(upload_id);
      out["target"] = target;
      out["job"] = job;
      if (!upload_detail.is_null()) out["upload"] = upload_detail;
      emit_json(out, std::cout);
    } else {
      print_job(job, false, std::cout);
      if (!upload_detail.is_null()) {
        std::cout << "\n";
        print_upload_detail(upload_detail, std::cout);
      }
      if (!upload_id.empty()) {
        std::cout << "\nNext: rpp-client publish --upload " << upload_id << "\n";
      }
    }
    return kOk;
  }
  return usage_error("unknown sync command: " + sub);
}

bool resolve_component(const Api& api, const std::string& repo, const std::string& codename,
                       std::string* component, ApiError* err) {
  web::Json root;
  if (!api.get("/api/v1/repos", &root, err)) return false;
  const web::Json* repos = root.find("repos");
  if (repos && repos->is_array()) {
    for (const auto& r : repos->as_array()) {
      if (jstr(r, "name") != repo) continue;
      if (!jstr(r, "error").empty()) {
        err->code = "repo_config_error";
        err->message = jstr(r, "error");
        return false;
      }
      const web::Json* dists = r.find("distributions");
      if (dists && dists->is_array()) {
        for (const auto& d : dists->as_array()) {
          if (jstr(d, "codename") != codename) continue;
          const auto comps = jstrs(d, "components");
          *component = comps.empty() ? "main" : comps.front();
          return true;
        }
      }
      err->code = "target_invalid";
      err->message = "distribution not found: " + codename;
      return false;
    }
  }
  err->code = "repo_not_found";
  err->message = "repository not found: " + repo;
  return false;
}

struct ManageItem {
  std::string type;
  std::string name;
  std::string version;
};

bool parse_manage_item(const std::string& raw, ManageItem* item, std::string* err) {
  std::string text = raw;
  item->type = "deb";
  if (text.rfind("deb:", 0) == 0) {
    item->type = "deb";
    text = text.substr(4);
  } else if (text.rfind("src:", 0) == 0) {
    item->type = "source";
    text = text.substr(4);
  } else if (text.rfind("source:", 0) == 0) {
    item->type = "source";
    text = text.substr(7);
  }
  std::size_t eq = text.find('=');
  item->name = text.substr(0, eq == std::string::npos ? std::string::npos : eq);
  item->version = eq == std::string::npos ? "" : text.substr(eq + 1);
  if (item->name.empty()) {
    *err = "invalid package item (empty name): " + raw;
    return false;
  }
  if (eq != std::string::npos && item->version.empty()) {
    *err = "invalid package item (empty version after '='): " + raw;
    return false;
  }
  return true;
}

int run_manage(const Api& api, const Global& g, const std::string& action,
               const std::string& repo, const std::string& codename, std::string component,
               const std::vector<ManageItem>& items, const std::string& confirm_arg,
               bool has_confirm) {
  ApiError err;
  if (component.empty()) {
    if (!resolve_component(api, repo, codename, &component, &err)) return report_error(g, err);
  }
  std::string confirm;
  if (action != "export") {
    if (has_confirm) {
      confirm = confirm_arg;
    } else if (!g.non_interactive && ::isatty(STDIN_FILENO)) {
      std::string answer;
      if (!read_line("Type the codename \"" + codename + "\" to confirm " + action + ": ",
                     &answer)) {
        ApiError e;
        e.code = "confirmation_required";
        e.message = "operation canceled";
        return report_error(g, e);
      }
      confirm = trim_ws(answer);
    }
    if (confirm != codename) {
      ApiError e;
      e.status = 422;
      e.code = "confirmation_required";
      e.message = "typing the codename is required; pass --confirm " + codename;
      return report_error(g, e);
    }
  }

  web::Json body = web::Json::object();
  body["action"] = web::Json::string(action);
  if (!confirm.empty()) body["confirm"] = web::Json::string(confirm);
  if (action == "delete") {
    web::Json arr = web::Json::array();
    for (const auto& item : items) {
      web::Json ij = web::Json::object();
      ij["type"] = web::Json::string(item.type);
      ij["name"] = web::Json::string(item.name);
      if (!item.version.empty()) ij["version"] = web::Json::string(item.version);
      arr.push_back(std::move(ij));
    }
    body["items"] = std::move(arr);
  }
  std::string path = "/api/v1/repos/" + encode_path_segment(repo) + "/" +
                     encode_path_segment(codename) + "/" + encode_path_segment(component) +
                     "/manage";
  web::Json started;
  if (!api.post(path, body, &started, &err)) return report_error(g, err);
  const std::string job_id = jstr(started, "job_id");
  if (job_id.empty()) {
    ApiError e;
    e.code = "invalid_response";
    e.message = "manage response is missing job_id";
    return report_error(g, e);
  }
  if (!g.json && !g.quiet) {
    std::cerr << "Starting " << action << " on " << repo << "/" << codename << "/" << component
              << "...\n";
  }
  web::Json job;
  JobWaitOptions wo = wait_options(g);
  if (!wait_job(api, job_id, wo, &job, &err)) {
    if (g.notify) {
      desktop_notify("rpp-client: repository " + action + " failed",
                     repo + "/" + codename + ": " + err.message, true);
    }
    return report_error(g, err);
  }
  const std::string target = repo + "/" + codename + "/" + component;
  if (g.notify) {
    desktop_notify("rpp-client: repository " + action + " complete", target, false);
  }
  if (g.json) {
    web::Json out = web::Json::object();
    out["job_id"] = web::Json::string(job_id);
    out["result_url"] = web::Json::string(jstr(started, "result_url"));
    out["action"] = web::Json::string(action);
    out["target"] = web::Json::string(target);
    out["job"] = job;
    emit_json(out, std::cout);
  } else {
    std::cout << "Maintenance " << action << " complete: " << target << "\n";
    print_job(job, false, std::cout);
  }
  return kOk;
}

int cmd_repo(const Api& api, const Global& g, const std::vector<std::string>& args) {
  if (wants_help(args)) {
    std::cout << kRepoHelp;
    return kOk;
  }
  if (args.empty()) return usage_error("repo needs a subcommand: export, clean, delete, override");
  const std::string sub = args[0];
  std::vector<std::string> rest(args.begin() + 1, args.end());
  if (wants_help(rest)) {
    std::cout << kRepoHelp;
    return kOk;
  }
  if (sub == "override") {
    if (wants_help(rest)) {
      std::cout << kRepoHelp;
      return kOk;
    }
    Parsed pa = parse_args(rest, {{"--yes", false}});
    if (!pa.error.empty()) return usage_error(pa.error);
    if (pa.pos.size() < 2) {
      return usage_error("repo override needs <repo> <package>...");
    }
    const std::string repo = pa.pos[0];
    std::vector<std::string> packages(pa.pos.begin() + 1, pa.pos.end());
    if (!pa.has("--yes")) {
      if (!g.non_interactive && ::isatty(STDIN_FILENO)) {
        std::string answer;
        if (!read_line("Append " + std::to_string(packages.size()) +
                           " override(s) to " + repo + "'s conf/overrides? [y/N] ",
                       &answer) ||
            !is_yes(answer)) {
          if (!g.json) std::cout << "Canceled.\n";
          return kConfirm;
        }
      } else {
        ApiError e;
        e.status = 422;
        e.code = "confirmation_required";
        e.message = "confirmation required; pass --yes to append conf/overrides entries";
        return report_error(g, e);
      }
    }
    web::Json body = web::Json::object();
    web::Json arr = web::Json::array();
    for (const auto& p : packages) arr.push_back(web::Json::string(p));
    body["packages"] = std::move(arr);
    web::Json result;
    ApiError err;
    if (!api.post("/api/v1/repos/" + encode_path_segment(repo) + "/overrides", body, &result,
                  &err)) {
      return report_error(g, err);
    }
    if (g.json) emit_json(result, std::cout);
    else print_override_result(result, std::cout);
    return kOk;
  }

  if (sub != "export" && sub != "clean" && sub != "delete") {
    return usage_error("unknown repo command: " + sub);
  }
  std::map<std::string, bool> spec = {{"--component", true}};
  if (sub != "export") spec["--confirm"] = true;
  Parsed pa = parse_args(rest, spec);
  if (!pa.error.empty()) return usage_error(pa.error);
  const std::size_t min_pos = sub == "delete" ? 3 : 2;
  if (pa.pos.size() < min_pos) {
    if (sub == "delete") {
      return usage_error("repo delete needs <repo> <codename> <item>...");
    }
    return usage_error("repo " + sub + " needs <repo> <codename>");
  }
  if (sub != "delete" && pa.pos.size() != 2) {
    return usage_error("repo " + sub + " takes only <repo> <codename>");
  }
  const std::string repo = pa.pos[0];
  const std::string codename = pa.pos[1];
  const std::string component = pa.get("--component");
  std::vector<ManageItem> items;
  std::string errmsg;
  if (sub == "delete") {
    for (std::size_t i = 2; i < pa.pos.size(); ++i) {
      ManageItem item;
      if (!parse_manage_item(pa.pos[i], &item, &errmsg)) return usage_error(errmsg);
      items.push_back(std::move(item));
    }
  }
  return run_manage(api, g, sub, repo, codename, component, items, pa.get("--confirm"),
                    pa.has("--confirm"));
}

void print_usage_for(const std::string& command, const std::string& sub) {
  if (command == "info") std::cout << kInfoHelp;
  else if (command == "repos") std::cout << kReposHelp;
  else if (command == "packages") std::cout << kPackagesHelp;
  else if (command == "upload") std::cout << kUploadHelp;
  else if (command == "uploads") std::cout << kUploadsHelp;
  else if (command == "upload-show") std::cout << kUploadShowHelp;
  else if (command == "upload-fix") std::cout << kUploadFixHelp;
  else if (command == "preview") std::cout << kPreviewHelp;
  else if (command == "publish") std::cout << kPublishHelp;
  else if (command == "job") std::cout << kJobHelp;
  else if (command == "sync") std::cout << kSyncHelp;
  else if (command == "repo") std::cout << kRepoHelp;
  else std::cout << kMainUsage;
  (void)sub;
}

}  // namespace
}  // namespace rpp::client

int main(int argc, char** argv) {
  using namespace rpp::client;

  std::vector<std::string> raw;
  for (int i = 1; i < argc; ++i) raw.emplace_back(argv[i]);
  std::vector<std::string> remaining;
  Global g = prescan(raw, &remaining);
  if (!g.error.empty()) {
    std::cerr << "error: " << g.error << "\n";
    return kUsage;
  }
  if (g.version) {
    std::cout << "rpp-client " RPP_VERSION "\n";
    return kOk;
  }
  if (remaining.empty()) {
    std::cerr << kMainUsage;
    return kUsage;
  }
  if (remaining[0] == "-h" || remaining[0] == "--help") {
    std::cout << kMainUsage;
    return kOk;
  }
  if (remaining[0] == "help") {
    if (remaining.size() == 1) std::cout << kMainUsage;
    else print_usage_for(remaining[1], remaining.size() > 2 ? remaining[2] : "");
    return kOk;
  }

  ClientConfig cfg;
  if (!load_client_config(g.config_path, &cfg)) {
    std::cerr << "error: " << cfg.error << "\n";
    return kConfig;
  }
  if (g.server.empty()) {
    if (const char* env = std::getenv("RPP_SERVER"); env && *env) g.server = env;
    else if (const char* env2 = std::getenv("RPP_RELEASE_SERVER"); env2 && *env2) g.server = env2;
    else g.server = cfg.server;
  }
  if (!g.show_unchanged_set) g.show_unchanged = cfg.show_unchanged;
  g.notify = g.no_notify ? false : cfg.notify;

  Endpoint ep;
  std::string ep_err;
  if (!parse_endpoint(g.server, &ep, &ep_err)) {
    std::cerr << "error: invalid server address '" << g.server << "': " << ep_err << "\n";
    return kConfig;
  }
  Api api(ep);

  std::vector<std::string> args(remaining.begin() + 1, remaining.end());
  const std::string command = remaining[0];
  if (command == "info") return cmd_info(api, g, args);
  if (command == "repos") return cmd_repos(api, g, args);
  if (command == "packages") return cmd_packages(api, g, args);
  if (command == "upload") return cmd_upload(api, g, args);
  if (command == "uploads") return cmd_uploads(api, g, args);
  if (command == "upload-show") return cmd_upload_show(api, g, args);
  if (command == "upload-fix") return cmd_upload_fix(api, g, args);
  if (command == "preview") return cmd_preview(api, g, args);
  if (command == "publish") return cmd_publish(api, g, args);
  if (command == "job") return cmd_job(api, g, args);
  if (command == "sync") return cmd_sync(api, g, args);
  if (command == "repo") return cmd_repo(api, g, args);
  std::cerr << "error: unknown command: " << command << "\n";
  std::cerr << "Run 'rpp-client --help' for usage.\n";
  return kUsage;
}
