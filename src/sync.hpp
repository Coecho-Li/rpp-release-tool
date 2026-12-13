#pragma once

#include <functional>
#include <string>
#include <vector>

#include "model.hpp"

namespace rpp {

// Resolved download plan for a sync job: only binary architectures that the
// target repository actually accepts, plus whether a source package is wanted.
struct SyncPlan {
  std::vector<std::string> archs;  // concrete binary architectures, never source/all
  bool include_source = false;
};

// Uses the job's explicit architectures, otherwise the target distribution's
// Architectures from reprepro's live config, otherwise the native architecture.
// `include_source` is only kept when the target distribution publishes source
// (or when no target/architecture list is configured at all).
SyncPlan sync_plan(const Config& cfg, const SyncJob& job);

struct SyncRequest {
  SyncJob job;
  SyncPlan plan;
  fs::path dest;  // upload content directory; only regular files are written here
};

struct SyncResult {
  bool ok = false;
  std::string error;
  std::string log;
  std::vector<fs::path> files;
};

using SyncSink = std::function<void(std::string_view)>;

// Downloads the named packages (and optionally their source) with a private apt
// configuration rooted in a temporary cache directory.  The system apt state and
// sources are never touched.  Network access is required.
SyncResult sync_packages(const SyncRequest& req, const SyncSink& sink = {});

// Exposed for tests: the temporary sources.list content for a job.
std::vector<std::string> sync_source_lines(const SyncJob& job, bool include_source);

std::string native_arch();

}  // namespace rpp
