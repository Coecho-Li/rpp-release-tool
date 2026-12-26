#pragma once

#include <ctime>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "config.hpp"
#include "i18n.hpp"
#include "model.hpp"
#include "reprepro_conf.hpp"
#include "stage.hpp"
#include "web/pages.hpp"
#include "web/uploads.hpp"
#include "web/util.hpp"

namespace rpp {

struct Resp {
  int status = 200;
  std::string body;
  std::string type = "text/html; charset=utf-8";
  std::vector<std::pair<std::string, std::string>> headers;
  int fd = -1;
  std::uint64_t fd_size = 0;
};

struct Req {
  std::string method;
  std::string url;
  std::map<std::string, std::string> query;
  std::map<std::string, std::string> form;
  std::vector<std::pair<std::string, std::string>> pairs;
  std::vector<fs::path> files;
  std::string body;          // raw non-multipart body (JSON API)
  std::string content_type;  // request Content-Type header
  bool too_large = false;
  bool xhr = false;
  std::string error;
};

struct Preview {
  std::string id;
  std::string upload_id;
  Repo repo;
  RepoConf conf;
  StageResult stage;
  Artifacts art;
  std::vector<Issue> issues;
  DiffTree diff;
  std::vector<Command> cmds;
  bool blocked = false;
  bool needs_ack = false;
  bool replace = false;
  bool allow_replace = false;
  std::time_t created = 0;
};

struct Server : std::enable_shared_from_this<Server> {
  Config cfg;
  fs::path cfg_path;
  std::string csrf;
  Lang default_lang = Lang::EnUS;
  web::JobManager jobs;
  std::mutex preview_mu;
  std::map<std::string, std::shared_ptr<Preview>> previews;
  std::mutex publish_mu;
  std::mutex cfg_mu;  // guards mutable sync package lists in cfg
  std::string listen_desc;
};

// ---- shared helpers (server.cpp) -----------------------------------------

Resp make_json(int status, std::string body);

std::string safe_id(const std::string& id);
fs::path upload_dir_for(Server& s, const std::string& id);
bool upload_is_ready(const Server& s, const web::UploadMeta& meta);
bool resolve_target(Server& s, const std::string& target, Repo* repo, RepoConf* conf,
                    const Distribution** dist, std::vector<std::string>* archs, std::string* err,
                    Lang lang);
std::shared_ptr<Preview> lookup_preview(Server& s, const std::string& id);
web::UploadView build_upload_view(Server& s, const web::UploadMeta& meta);
std::vector<std::string> preview_warnings(const std::vector<Issue>& issues, const Config& cfg);
std::vector<std::string> missing_overrides(const Artifacts& art, const Overrides& ov);
bool valid_package_name(const std::string& name);
std::string target_url(const Repo& repo);

// ---- service operations shared by the HTML UI and /api/v1 -----------------

struct UploadStartOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
  std::string upload_id;
  std::string job_id;
};

struct FixApplyOutcome {
  std::string log;
  std::vector<std::string> applied;
};

struct PreviewOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
  std::shared_ptr<Preview> preview;
};

struct PublishOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
  std::string job_id;
  std::string upload_id;
};

struct SyncSaveOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
};

struct SyncRunOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
  std::string job_id;
  std::string upload_id;
  std::string target;  // repo|codename|component or empty
};

struct ManageItem {
  std::string type;  // "deb" or "source"
  std::string name;
  std::string version;
};

struct ManageOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
  std::string job_id;
  std::string result_url;
};

struct OverrideOutcome {
  bool ok = false;
  int status = 500;
  std::string code;
  std::string message;
  std::vector<std::string> added;
  std::vector<std::string> skipped;
};

UploadStartOutcome start_upload(Server& s, std::vector<fs::path> files,
                                const std::string& target_pin);
FixApplyOutcome apply_upload_fixes(Server& s, const web::UploadMeta& meta,
                                   const std::vector<std::string>& fix_ids);
PreviewOutcome create_preview(Server& s, const std::string& upload_id, const std::string& target,
                              std::vector<std::size_t> selected_indices, bool use_default,
                              Lang lang);
PublishOutcome start_publish(Server& s, const std::string& preview_id, bool ack,
                             const std::string& typed, Lang lang);
SyncSaveOutcome save_sync_packages(Server& s, const std::string& name,
                                   const std::vector<std::string>& packages, Lang lang);
SyncRunOutcome start_sync_run(Server& s, const std::string& name, Lang lang);
ManageOutcome start_manage(Server& s, const std::string& repo_name, const std::string& codename,
                           const std::string& component, const std::string& action,
                           const std::vector<ManageItem>& items, const std::string& confirm,
                           Lang lang);
OverrideOutcome add_overrides(Server& s, const std::string& repo_name,
                              const std::vector<std::string>& packages);

}  // namespace rpp
