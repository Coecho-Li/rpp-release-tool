#pragma once

#include <cstdint>
#include <ctime>
#include <filesystem>
#include <string>
#include <vector>

#include "diff.hpp"
#include "i18n.hpp"
#include "model.hpp"
#include "repo_state.hpp"
#include "smart.hpp"
#include "web/uploads.hpp"

namespace rpp::web {

struct UploadRow {
  std::string id;
  std::time_t created = 0;
  std::string status;
  std::uint64_t bytes = 0;
  std::size_t files = 0;
  std::size_t archives = 0;
};

struct SetRow {
  std::size_t index = 0;
  std::string source;
  std::string version;
  std::vector<std::string> archs;
  int dscs = 0;
  int debs = 0;
  SetStatus status = SetStatus::Same;
  std::string repo_version;
  bool selected = false;
  bool superseded = false;
};

struct TargetOption {
  std::string repo;
  std::string codename;
  std::string component;
  std::vector<std::string> archs;
  int score = 0;
};

struct UploadView {
  UploadMeta meta;
  bool have_artifacts = false;
  int dscs = 0;
  int debs = 0;
  int changes = 0;
  std::vector<SetRow> sets;
  std::vector<TargetOption> targets;
  int best = -1;
  bool ambiguous = false;
  bool infer_ok = true;
  std::string infer_error;
  std::vector<FixSuggestion> fixes;
  std::string fix_log;
};

struct PreviewIssue {
  Severity sev = Severity::Ok;
  std::string code;
  std::string msg;
  std::string detail;
  std::string file;
};

struct PreviewView {
  std::string id;
  std::string upload_id;
  Repo repo;
  std::vector<PreviewIssue> issues;
  DiffTree diff;
  std::vector<Command> cmds;
  bool blocked = false;
  bool needs_ack = false;
  bool replace = false;
  bool allow_replace = false;
  std::vector<std::string> warnings;
  std::vector<std::string> override_packages;
};

struct PackageRow {
  bool source = false;
  std::string name;
  std::string version;
  std::vector<std::string> archs;
};

struct PackagesView {
  Repo repo;
  std::string codename;
  std::string component;
  std::vector<PackageRow> items;
  std::vector<PoolFile> pool;
  std::string error;
};

struct BrowseEntry {
  std::string name;
  bool dir = false;
  std::uint64_t size = 0;
};

struct BrowseView {
  std::string repo;      // display label: repository name or "upload <id>"
  std::string browse_href;    // e.g. /repo/browse?repo=NAME (path is appended)
  std::string download_href;  // e.g. /repo/download?repo=NAME (path is appended)
  fs::path rel;
  std::vector<BrowseEntry> entries;
  bool has_parent = false;
};

std::string render_home(Lang lang, const Config& cfg, const std::vector<UploadRow>& uploads,
                        const std::string& csrf, const std::string& flash);
std::string render_uploads(Lang lang, const std::vector<UploadRow>& uploads,
                           const std::string& csrf, const std::string& flash);
std::string render_sync(Lang lang, const Config& cfg, const std::string& csrf,
                        const std::string& flash);
std::string render_upload(Lang lang, const UploadView& view, const std::string& csrf,
                          const std::string& flash);
std::string render_preview(Lang lang, const PreviewView& view, const std::string& csrf,
                           const std::string& flash);
std::string render_job(Lang lang, const std::string& job_id, const std::string& kind,
                       const std::string& next, const std::string& csrf);
std::string render_packages(Lang lang, const PackagesView& view, const std::string& csrf,
                            const std::string& flash);
std::string render_browse(Lang lang, const BrowseView& view, const std::string& csrf,
                          const std::string& flash);
std::string render_error(Lang lang, const std::string& title, const std::string& message);
std::string asset_css();
std::string asset_js();

}  // namespace rpp::web
