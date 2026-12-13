#pragma once

#include <string>
#include <vector>

#include "config.hpp"
#include "model.hpp"
#include "overrides.hpp"
#include "repo_state.hpp"
#include "scan.hpp"

namespace rpp {

// Status of a local package set relative to the target repository.
enum class SetStatus { Upgrade = 0, New = 1, Downgrade = 2, Same = 3 };

std::string set_status_key(SetStatus s);

// Compare one local package set with the already published repository state.
// `repo_version` receives the version found in the repository (if any).
SetStatus classify_set(const RepoState& st, const Artifacts& art, const PackageSet& set,
                       const std::vector<std::string>& archs,
                       std::string* repo_version = nullptr);

std::vector<std::string> target_archs_for(const Repo& repo, const Distribution* dist);

// Default checkbox state for the upload page and "smart publish".  Upgrades
// and new packages are selected, but when one upload carries several versions
// of the same source only the newest is checked: repositories should receive
// the latest build, not a stale upload that happened to sit in the same
// directory.  The older sets stay visible and can still be selected manually.
std::vector<bool> default_set_selection(const std::vector<PackageSet>& sets,
                                        const std::vector<SetStatus>& status);

// A possible publish target.  The browser UI shows candidates when the choice
// is genuinely ambiguous; otherwise `best` is selected automatically.
struct TargetCandidate {
  std::string repo;
  std::string codename;
  std::string component;
  std::vector<std::string> archs;
  int score = 0;
  std::vector<std::string> reasons;
};

struct TargetInference {
  std::vector<TargetCandidate> candidates;  // sorted, best first
  int best = -1;
  bool ambiguous = false;
  std::string error;
};

// Infer the target repository/codename/component from .changes Distribution,
// package architectures and the previous UI selection.  Never guesses between
// equally plausible distributions: those are reported as ambiguous.
TargetInference infer_targets(const Config& cfg, const Artifacts& art,
                              const UiState* previous = nullptr);

// Safe, upload-directory-only repair suggestions.  Nothing outside `root` is
// ever touched by apply_fixes().
struct FixSuggestion {
  std::string id;  // dedup:<path>
  std::string kind;  // dedup_dsc | override_priority
  std::string title;
  std::string detail;
  fs::path path;       // file to move (dedup) or overrides file (override)
  std::string package;
  std::string priority = "optional";
  std::string section;
  bool selected = true;
};

std::vector<FixSuggestion> suggest_fixes(const Artifacts& art, const Overrides& overrides,
                                         const fs::path& root);

// Moves duplicate .dsc files below <root>/rejected/.  Source tarballs are left
// in place because the kept .dsc still references them.  Returns a log.
std::string apply_fixes(const std::vector<FixSuggestion>& fixes, const fs::path& root);

}  // namespace rpp
