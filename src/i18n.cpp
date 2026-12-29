#include "i18n.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#ifdef __linux__
#include <climits>
#include <unistd.h>
#endif

#ifndef RPP_PO_DIR
#define RPP_PO_DIR ""
#endif

#ifndef RPP_INSTALL_PO_DIR
#define RPP_INSTALL_PO_DIR ""
#endif

namespace rpp {
namespace {

struct Ent {
  const char* key;
  const char* en;
};

// Source string table: stable message key -> English source text (msgid).
// Translations live in po/<lang>.po and are maintained through Weblate.
// After changing this table run: python3 scripts/i18n_extract.py --write-pot
const Ent kTable[] = {
    {"app.title", "rpp release gate"},
    {"app.subtitle", "preflight checks and publishing for reprepro"},
    {"nav.quit", "[q] quit"},
    {"nav.back", "[esc] back"},
    {"nav.next", "[enter] next"},
    {"nav.rescan", "[r] rescan"},
    {"nav.settings", "[s] settings"},
    {"nav.repo", "[t] change repo"},
    {"nav.copy", "[p] copy commands"},
    {"nav.run", "[y] execute"},
    {"nav.help", "[?] help"},
    {"nav.publish", "[y] publish"},
    {"nav.lang", "[l] switch language"},
    {"nav.expand", "[space] collapse/expand"},
    {"nav.unchanged", "[u] show/hide unchanged"},
    {"nav.updown", "[up/down] move"},
    {"nav.leftright", "[left/right] switch"},
    {"nav.add", "[a] add"},
    {"nav.del", "[d] delete"},
    {"nav.save", "[ctrl+s] save"},
    {"nav.discard", "[esc] discard"},
    {"hint.esc", "Esc back"},
    {"hint.move", "↑/↓ move"},
    {"hint.enter_open", "Enter open"},
    {"hint.enter_select", "Enter select"},
    {"hint.enter_next", "Enter next"},
    {"hint.enter_confirm", "Enter confirm"},
    {"hint.scroll_log", "↑/↓ scroll log"},
    {"hint.enter_done", "Enter done"},
    {"hint.save", "Ctrl+S save"},
    {"hint.tab", "Tab switch"},
    {"hint.help", "? help"},
    {"hint.quit", "q quit"},
    {"hint.details", "v details"},
    {"nav.tabs", "[tab] switch tab"},
    {"nav.choice", "[space] cycle option"},
    {"nav.settings.repo", "[ctrl+a] add repo  [ctrl+d] delete repo"},
    {"nav.settings.prevnext", "[/] switch repo"},
    {"common.yes", "yes"},
    {"common.no", "no"},
    {"common.ok", "ok"},
    {"common.warn", "warning"},
    {"common.error", "error"},
    {"common.none", "none"},
    {"common.auto", "auto"},
    {"common.unknown", "unknown"},
    {"common.enabled", "enabled"},
    {"common.disabled", "disabled"},
    {"common.na", "—"},
    {"common.line", "line {}"},
    {"common.bytes", "{} B"},
    {"common.mb", "{} MB"},
    {"field.name", "name"},
    {"field.base", "repository base (reprepro -b)"},
    {"field.conf", "reprepro config (conf/distributions)"},
    {"field.codename", "codename"},
    {"field.component", "component"},
    {"field.architectures", "target architectures (space separated)"},
    {"field.incoming", "incoming directory (optional)"},
    {"field.artifacts", "artifacts directory"},
    {"field.scan_depth", "scan depth (0 unlimited, 1 top level only)"},
    {"field.detail", "detail level"},
    {"field.unchanged_fold", "unchanged fold threshold (-1 never, 0 hide)"},
    {"field.show_unchanged", "show unchanged entries by default"},
    {"field.language", "language"},
    {"field.require_both", "confirm when .deb/.dsc is missing"},
    {"field.missing_arch", "when an architecture is missing"},
    {"field.buildinfo", "when .buildinfo is missing"},
    {"field.sha256", "when sha256 mismatches"},
    {"field.distribution", "when Distribution does not match"},
    {"field.allow_replace", "allow replacing existing versions"},
    {"config.title", "Configure reprepro repository"},
    {"config.missing", "No config file yet. Fill in the repository first."},
    {"config.invalid", "The config file cannot be read. Fix it here."},
    {"config.first_hint", "Saved to {}"},
    {"config.save_hint", "[ctrl+s] save and continue"},
    {"config.saved", "Config saved to {}"},
    {"config.save_failed", "Save failed: {}"},
    {"config.need_repo", "At least one repository is required"},
    {"config.need_field", "{} must not be empty"},
    {"config.sync_need_field", "sync job field {} must not be empty"},
    {"config.sync_duplicate", "duplicate sync job name: {}"},
    {"config.sync_need_packages", "sync job {} has no packages"},
    {"config.sync_unknown_repo", "sync job {} targets an unknown repository: {}"},
    {"config.repo_conf_error", "cannot read repository config {}: {}"},
    {"config.repo_conf_empty", "no Codename in repository config {}"},
    {"config.auto_hint", "codename / component / architectures are read from conf/distributions on every run and never stored; name defaults to the repository directory name"},
    {"config.policy_hint", "warn = warn (missing arch is confirmed); error = block; ignore = skip"},
    {"config.base_missing", "Repository base does not exist: {}"},
    {"config.conf_missing", "reprepro config not found: {}"},
    {"config.conf_ok", "Config parsed: {} codename(s)"},
    {"config.conf_bad", "Config parse failed: {}"},
    {"config.arch_hint", "actual values come from distributions"},
    {"home.title", "Home"},
    {"home.upload", "Upload / update packages"},
    {"home.upload.desc", "pick target and local packages, preview, then publish"},
    {"home.manage", "Manage published packages"},
    {"home.manage.desc", "delete packages, re-export indices, clean unreferenced files"},
    {"home.repo_settings", "Repository settings"},
    {"home.repo_settings.desc", "repositories, paths, publish policy"},
    {"home.settings", "Settings"},
    {"home.settings.desc", "repositories, paths, publish policy, interface"},
    {"home.sync", "Sync external source"},
    {"home.sync.desc", "fetch only a few named packages from a configured external apt source"},
    {"home.config", "config"},
    {"home.artifacts", "artifacts"},
    {"home.no_config", "no config yet; fill in the repository settings first"},
    {"repo.purpose.upload", "upload / update"},
    {"repo.purpose.maint", "manage published packages"},
    {"repo.title", "Select publish target"},
    {"repo.hint", "Select a component and press enter"},
    {"repo.empty", "No repository configured. Press s for settings."},
    {"repo.conf_error", "Cannot read {}: {}"},
    {"repo.count", "{} repository(ies)"},
    {"repo.target", "target"},
    {"repo.archs", "architectures"},
    {"sources.title", "Select local package sets"},
    {"sources.dir", "artifact directory"},
    {"sources.hint", "[space] toggle a set, [a] all [i] none, [enter] preview"},
    {"sources.hint_group", "[enter] expand/collapse group, [space] select/deselect group, [a] all [i] none"},
    {"sources.select_any", "select at least one package set"},
    {"sources.count", "{}/{} package set(s) selected"},
    {"sources.files", "{} .dsc / {} .deb"},
    {"sources.empty", "no publishable .deb / .dsc in this directory"},
    {"sources.scan_failed", "cannot scan {}: {}"},
    {"sources.changes_set", "whole upload (.changes)"},
    {"sources.changes_note", "directory contains .changes; publish as a whole"},
    {"sources.missing_dir", "artifact directory does not exist"},
    {"sources.source_tag", "source {}"},
    {"sources.binary_tag", "binary {}"},
    {"sources.only_source", "source only"},
    {"sources.only_binary", "binary only"},
    {"sources.browse", "[d] choose directory"},
    {"sources.archs", "architectures"},
    {"sources.invert", "[i] invert"},
    {"sources.group.update", "upgradable"},
    {"sources.group.new", "new"},
    {"sources.group.downgrade", "downgrade"},
    {"sources.group.same", "already present"},
    {"sources.status.update", "update {} → {}"},
    {"sources.status.new", "new"},
    {"sources.status.downgrade", "newer in repository: {}"},
    {"sources.status.same", "present {}"},
    {"sources.pending", "{} package set(s) marked"},
    {"sources.mark_hint", "[+/-] mark/unmark, [enter] expand or mark, [g] preview and continue"},
    {"browse.title", "Choose artifact directory"},
    {"browse.dir", "directory"},
    {"browse.parent", ".. (parent)"},
    {"browse.empty", "no subdirectories"},
    {"browse.current", "[space] use this directory"},
    {"browse.artifacts", "{} artifact(s)"},
    {"browse.filter", "filter: {}"},
    {"browse.filter_hint", "type letters to jump, backspace deletes, esc clears"},
    {"browse.no_match", "no matching directory"},
    {"detail.repo_title", "Repository details: {}"},
    {"detail.set_title", "Package set: {} {}"},
    {"detail.repo", "repository"},
    {"detail.base", "base"},
    {"detail.conf", "distributions"},
    {"detail.codename", "codename"},
    {"detail.component", "component"},
    {"detail.archs", "architectures"},
    {"detail.components", "components"},
    {"detail.suite", "Suite"},
    {"detail.sign", "SignWith"},
    {"detail.label", "Label"},
    {"detail.origin", "Origin"},
    {"detail.conf_error", "cannot parse distributions"},
    {"detail.dists", "dists directory"},
    {"detail.inrelease", "InRelease"},
    {"detail.dist_dir", "index directory"},
    {"detail.present", "present"},
    {"detail.absent", "missing"},
    {"detail.contents", "current repository contents ({} entries)"},
    {"detail.empty", "repository is empty"},
    {"detail.state_error", "cannot read repository state: {}"},
    {"detail.source", "source package"},
    {"detail.version", "version"},
    {"detail.dir", "artifact directory"},
    {"detail.scene", "kind"},
    {"detail.set_files", "files ({})"},
    {"maint.title", "Repository maintenance"},
    {"maint.hint", "[-] mark for deletion   [+] unmark   [enter] expand/mark   [g] preview and run"},
    {"maint.target", "target"},
    {"maint.count", "{}/{} selected"},
    {"maint.empty", "repository is empty"},
    {"maint.source_label", "source"},
    {"maint.binary_label", "binary"},
    {"maint.source_group", "source packages"},
    {"maint.binary_group", "binary packages"},
    {"maint.pending", "{} marked for deletion"},
    {"maint.mark_hint", "[-] mark for deletion, [+] unmark, [enter] expand/mark, [g] preview and run"},
    {"maint.no_selection", "no package selected"},
    {"maint.delete", "delete packages"},
    {"maint.export", "re-export"},
    {"maint.clean", "clean unreferenced files"},
    {"maint.delete_hint", "type codename \"{}\" and press enter to delete"},
    {"maint.clean_hint", "type codename \"{}\" and press enter to clean"},
    {"maint.export_hint", "press y or enter to regenerate indices and sign, esc cancels"},
    {"maint.result_title", "maintenance result: {}"},
    {"maint.done", "maintenance finished"},
    {"maint.failed", "maintenance reported errors; see the output above"},
    {"maint.will_run", "the following commands will run"},
    {"maint.wrong_codename", "codename does not match; type it again"},
    {"maint.source_note", "note: removing a source also removes its binaries, and removesrc cannot be restricted to a component"},
    {"browse.error", "cannot read {}: {}"},
    {"browse.chosen", "directory changed (ctrl+s saves it)"},
    {"stage.nothing", "nothing selected"},
    {"stage.copy_failed", "staging failed {} -> {}: {}"},
    {"stage.duplicate", "duplicate file name in the stage: {} ({} and {})"},
    {"stage.mkdir_failed", "cannot create staging directory {}: {}"},
    {"stage.missing", "source file disappeared before staging: {}"},
    {"stage.size_mismatch", "staged copy size mismatch: {}"},
    {"scan.title", "Artifact scan"},
    {"scan.files", "{} .deb / {} .dsc"},
    {"scan.scene.both", "both .deb and .dsc present"},
    {"scan.scene.binary", "only .deb, no .dsc"},
    {"scan.scene.source", "only .dsc, no .deb"},
    {"scan.scene.empty", "no .deb / .dsc in the directory"},
    {"scan.source_version", "source version {}"},
    {"scan.no_source_version", "source has no Version field"},
    {"check.deb.declared_missing", "{} is listed in the .dsc Binary field but no matching .deb is present"},
    {"check.deb.no_priority", "{} has no Priority -> reprepro prints 'No priority given, skipping'"},
    {"check.deb.priority_override", "{} takes its Priority from conf/overrides ({})"},
    {"override.malformed", "{} line {} is not <package> <priority> <section>; skipped"},
    {"check.dsc.no_priority", ".dsc has no Priority (normal for native source packages; reprepro handles it)"},
    {"check.dsc.no_version", ".dsc has no Version field"},
    {"check.dsc.no_source", ".dsc has no Source field"},
    {"check.dsc.no_files", ".dsc has no Files field"},
    {"check.dsc.duplicate", "source {} {} has two .dsc files ({} and {}); reprepro can only import one"},
    {"check.file.missing", "missing file: {}"},
    {"check.file.size", "{} size mismatch: declared {}, actual {}"},
    {"check.file.md5", "{} md5 mismatch"},
    {"check.file.sha256", "{} sha256 mismatch"},
    {"check.file.ok", "{} checksum ok"},
    {"check.file.unlisted", "{} exists but is not listed in .dsc; reprepro cannot see it"},
    {"check.asc.missing", "{} is listed in .dsc but its .asc signature is missing"},
    {"check.deb.version", "{} version {} != source version {}"},
    {"check.deb.source", "{} Source is {}, which is not among the shipped source packages ({})"},
    {"check.deb.binary", "dsc Binary list does not include {}"},
    {"check.deb.arch", "{} architecture {} is not in the target set"},
    {"check.deb.all", "{} is Architecture: all, written to every architecture index"},
    {"check.arch.missing", "missing a .deb for architecture {}"},
    {"check.arch.missing_source", "source {} has no .deb for architecture {}"},
    {"check.arch.extra", "unexpected architecture {} (not in target list)"},
    {"check.arch.extra_source", "source {} has an unexpected architecture {} (not in target list)"},
    {"check.buildinfo.missing", "{} has no per-architecture .buildinfo (not required by reprepro)"},
    {"check.binary.version_drift", "binary-only release but {} and {} have different versions"},
    {"check.binary.source_drift", "binary-only release but {} has Source {}"},
    {"check.exists", "{} {} ({}) already exists in the repository"},
    {"check.orphan", "{} is not referenced by any .dsc/.deb"},
    {"pf.conf_missing", "reprepro config not found: {}"},
    {"pf.conf_bad", "cannot parse reprepro config: {}"},
    {"pf.codename_ok", "codename {} exists"},
    {"pf.codename_missing", "codename {} is not in {}"},
    {"pf.component_ok", "component {} is available"},
    {"pf.component_missing", "component {} is not in Components of {} (available: {})"},
    {"pf.source_arch_missing", "{} does not list 'source' in Architectures; .dsc will be silently skipped"},
    {"pf.arch_missing", "{} does not enable architecture {}"},
    {"pf.arch_ok", "architecture {} is enabled"},
    {"pf.sign_missing", "no secret key for {}"},
    {"pf.sign_none", "no SignWith in conf; InRelease will not be signed"},
    {"pf.arch_none", "conf/distributions declares no Architectures; architecture checks skipped"},
    {"pf.sign_ok", "signing key {} is available"},
    {"pf.not_writable", "{} is not writable by the current user"},
    {"pf.locked", "repository database is locked: {}"},
    {"pf.lock_ok", "repository lock is free"},
    {"pf.space_low", "free space {} MB, about to write {} MB"},
    {"pf.options_missing", "no conf/options; assuming the default layout"},
    {"pf.options_mismatch", "conf/options {} = {}, differs from base"},
    {"pf.dist_mismatch", "{} has Distribution \"{}\" which does not match target {} (the codename is required; unstable / experimental are the only suite-name exceptions)"},
    {"pf.dist_ok", "Distribution matches target {}"},
    {"pf.warn_only", "warning only"},
    {"diff.title", "Publish preview"},
    {"diff.added", "added"},
    {"diff.modified", "modified"},
    {"diff.deleted", "deleted"},
    {"diff.unchanged", "unchanged"},
    {"diff.fold", "... {} unchanged   [u] expand"},
    {"diff.no_changes", "Already in the repository; this publish changes nothing"},
    {"diff.summary", "{} version {} · {} changed / {} total"},
    {"diff.pkg_stats", "{} changed / {} total"},
    {"diff.index.new", "[index] {} {} new"},
    {"diff.index.same", "[index] {} {} exists"},
    {"diff.legend", "+ added   * modified   · unchanged"},
    {"diff.target", "target: {}/{}/{}"},
    {"preview.all_ok", "all checks passed"},
    {"preview.warnings", "{} warning(s)"},
    {"preview.checks", "{} ok · {} warning(s) · {} blocking"},
    {"preview.no_issues", "no issues to resolve"},
    {"preview.issue_window", "issues {}-{} of {} (PgUp/PgDn scroll, i shows all)"},
    {"confirm.ready", "press y or Enter to run {} reprepro command(s)"},
    {"help.show_checks", "show/hide all checks"},
    {"help.scroll_checks", "scroll the check list"},
    {"diff.counts", "+{}  *{}  ·{}"},
    {"diff.collapsed", "({} folded)"},
    {"confirm.title", "Confirm publish"},
    {"confirm.binary_only", "Binary-only: source will not be published; apt source cannot fetch this version."},
    {"confirm.source_only", "Source-only: apt install will still get the old version."},
    {"confirm.replace", "{} file(s) will be overwritten (remove, then include)."},
    {"confirm.type_codename", "type codename \"{}\" and press enter"},
    {"confirm.publish_hint", "press y or enter to publish, esc to cancel"},
    {"confirm.ack_hint", "press y or enter to acknowledge, esc to cancel"},
    {"confirm.binary_label", "binary-only"},
    {"confirm.source_label", "source-only"},
    {"confirm.acked", "acknowledged: {} release"},
    {"confirm.blocked", "blocking issues, cannot publish"},
    {"exec.title", "Run reprepro"},
    {"exec.running", "running {}/{}"},
    {"exec.done", "finished with exit code {}"},
    {"exec.failed", "command failed: {}"},
    {"exec.skipped", "skipped: {}"},
    {"exec.noop", "nothing to run"},
    {"exec.confirm", "press y to run, esc to go back"},
    {"exec.log", "output"},
    {"exec.hint", "[enter] verification, [r] rescan"},
    {"verify.title", "Post-publish verification"},
    {"verify.present", "{} {} ({}) is in the repository"},
    {"verify.missing", "{} {} ({}) is missing from the repository"},
    {"verify.inrelease_missing", "dists/{}/InRelease is missing"},
    {"verify.inrelease_ok", "InRelease signature is valid"},
    {"verify.inrelease_bad", "InRelease signature failed: {}"},
    {"verify.log_window", "log {}-{} of {} (↑/↓ or PgUp/PgDn)"},
    {"help.scroll_log", "scroll the reprepro output"},
    {"verify.all_ok", "published successfully"},
    {"verify.failed", "post-publish verification failed"},
    {"verify.skip", "nothing was published; verification skipped"},
    {"settings.title", "Settings"},
    {"settings.tab.repo", "repositories"},
    {"settings.tab.paths", "paths"},
    {"settings.tab.policy", "policy"},
    {"settings.tab.ui", "interface"},
    {"settings.need_name", "repository needs a name"},
    {"settings.last_repo", "keep at least one repository"},
    {"settings.deleted", "removed repository {}"},
    {"settings.added", "repository added"},
    {"settings.saved", "saved"},
    {"settings.tabs_hint", "[tab] group  [ctrl+s] save  [a] add repo  [d] delete repo  [esc] back"},
    {"help.title", "Keyboard shortcuts"},
    {"help.current", "This screen"},
    {"help.global", "Global"},
    {"help.hint", "[up/down] scroll   [esc/?] close"},
    {"help.scroll_pos", "position {}/{}"},
    {"quit.title", "Before quitting"},
    {"quit.yes", "Yes, quit"},
    {"quit.no", "No, stay"},
    {"quit.save", "Save state cache and quit"},
    {"quit.hint", "[left/right] choose   [enter] confirm   [y/n/s] act immediately   [esc] cancel"},
    {"quit.saved", "State saved to {}"},
    {"quit.save_failed", "Failed to save state: {}"},
    {"err.state_path", "cannot determine the state cache path"},
    {"help.move", "move / select"},
    {"help.scroll", "scroll"},
    {"help.focus", "move focus"},
    {"help.enter", "next / confirm"},
    {"help.back", "back / cancel"},
    {"help.fold", "collapse / expand"},
    {"help.unchanged", "show/hide unchanged entries"},
    {"help.copy", "copy reprepro commands"},
    {"help.rescan", "rescan"},
    {"help.settings", "open settings"},
    {"help.repo", "change repository"},
    {"help.lang", "toggle language"},
    {"help.quit", "quit (with confirmation)"},
    {"help.save", "save configuration"},
    {"help.tab", "switch tab"},
    {"help.addrepo", "add repository"},
    {"help.delrepo", "delete repository"},
    {"help.prevrepo", "previous/next repository"},
    {"help.option", "cycle option / toggle"},
    {"help.publish", "publish"},
    {"help.ack", "acknowledge the warning"},
    {"help.type", "type the codename, then Enter"},
    {"help.help", "open/close help"},
    {"help.selectall", "select all / invert"},
    {"help.pickdir", "choose artifact directory"},
    {"help.usecur", "use this directory"},
    {"help.parent", "parent directory"},
    {"help.open", "open directory"},
    {"help.stage", "stage snapshot and continue"},
    {"help.reselect", "re-select local package sets"},
    {"help.details", "show details"},
    {"help.typing", "type a name prefix to jump"},
    {"help.delete", "delete selected packages"},
    {"help.export", "re-export indices and sign"},
    {"help.clean", "clean unreferenced files"},
    {"help.home", "back to home"},
    {"help.open_menu", "open the selected entry"},
    {"help.mark", "mark / unmark"},
    {"help.expand", "expand / collapse"},
    {"help.go", "preview and continue"},
    {"help.preview_set", "preview selected sets"},
    {"help.run", "preview and execute"},
    {"help.done", "done, back to home"},
    {"sync.no_apt", "apt-get is not available; cannot sync from an external source"},
    {"sync.bad_job", "sync job is missing uri, suite or packages"},
    {"sync.bad_token", "sync job contains an invalid token: {}"},
    {"sync.prepare_failed", "cannot prepare sync directory {}: {}"},
    {"sync.update", "updating external index {} {} ({})"},
    {"sync.update_failed", "index update for {} failed (exit code {})"},
    {"sync.download", "downloading {} ({})"},
    {"sync.package_failed", "failed to download {} ({})"},
    {"sync.source", "downloading source index ({})"},
    {"sync.source_update_failed", "source index update failed (exit code {})"},
    {"sync.nothing_downloaded", "no files were downloaded"},
    {"sync.download_failed", "download failed"},
    {"sync.done", "sync finished: {} files"},
    {"sync.no_job", "no such [[sync]] job in the config: {}"},
    {"sync.title", "Sync selected packages"},
    {"sync.hint", "Only the packages listed in a job (and their source) are downloaded; configure sources and package lists as [[sync]] in config.toml"},
    {"sync.empty", "No [[sync]] job configured. Add an external source and package list to config.toml first."},
    {"sync.running", "syncing from {}; please wait…"},
    {"sync.failed", "sync failed: {}"},
    {"sync.ok", "sync finished: {} files; switched to the download directory"},
    {"sync.count", "{} packages"},
    {"sync.job", "job"},
    {"sync.name", "job name"},
    {"sync.uri", "source URI"},
    {"sync.suite", "suite"},
    {"sync.packages", "packages"},
    {"sync.target", "target"},
    {"sync.archs", "archs"},
    {"web.nav.home", "home"},
    {"web.nav.uploads", "uploads"},
    {"web.nav.sync", "sync"},
    {"web.nav.repos", "repositories"},
    {"web.sync.title", "sync selected packages from an external source"},
    {"web.sync.hint", "Only the packages listed in a job (and their source) are downloaded, never the whole archive. The result enters the normal upload, scan, preview and publish flow. Jobs are defined as [[sync]] in config.toml."},
    {"web.sync.empty", "No sync jobs configured yet. Add a [[sync]] section to config.toml:"},
    {"web.sync.run", "sync now"},
    {"web.sync.packages", "packages"},
    {"web.sync.packages_hint", "One package per line; use name=version to pin a version."},
    {"web.sync.save", "save to config.toml"},
    {"web.sync.saved", "package list saved to config.toml"},
    {"web.sync.save_failed", "failed to write config.toml"},
    {"web.sync.no_job", "sync job not found"},
    {"web.sync.empty_packages", "package list is empty"},
    {"web.sync.no_apt", "apt-get is not available; cannot sync"},
    {"web.sync.source", "source"},
    {"web.sync.binaries", "binaries"},
    {"web.sync.content", "content"},
    {"web.sync.target", "target"},
    {"web.sync.job", "sync job"},
    {"web.sync.started", "starting sync job {}"},
    {"web.sync.done", "sync finished: {} files"},
    {"web.no_auth", "No authentication: listen on localhost or a trusted network only. Anyone who can reach this page can publish and delete packages."},
    {"web.home.title", "release workbench"},
    {"web.home.sub", "Upload an archive, unpack and scan it, infer the target repository, preview checks and the diff, then publish."},
    {"web.upload.title", "upload an archive"},
    {"web.upload.hint", "Supports tar / tar.gz / tgz / tar.xz / tar.zst / zip. Archives are unpacked into a private directory; originals are kept. Loose .deb / .udeb / .dsc / .changes / .buildinfo files (and .orig.tar.* tarballs) are copied as-is and scanned together."},
    {"web.upload.formats", "tar, tar.gz, tgz, tar.xz, tar.zst, zip, deb, dsc, changes"},
    {"web.upload.over_limit", "exceeds the upload size limit"},
    {"web.upload.failed", "upload failed"},
    {"web.net_error", "network error"},
    {"web.upload.btn", "upload and unpack"},
    {"web.choose_files", "drop files here, or click to choose"},
    {"web.recent", "recent uploads"},
    {"web.all", "all"},
    {"web.no_uploads", "No uploads yet."},
    {"web.created", "created"},
    {"web.status", "status"},
    {"web.archives", "uploaded files"},
    {"web.files", "files"},
    {"web.open", "open"},
    {"web.no_repo", "No repository is configured."},
    {"web.browse", "browse repository"},
    {"web.published_packages", "published packages"},
    {"web.upload.detail", "upload detail"},
    {"web.upload.archives", "original uploads"},
    {"web.fix.title", "smart fixes"},
    {"web.fix.hint", "Only rearranges files inside the upload directory. Repository pool/conf is never touched."},
    {"web.fix.btn", "apply selected fixes"},
    {"web.scan", "scan result"},
    {"web.no_artifacts", "No publishable .deb / .dsc found."},
    {"web.target", "target repository"},
    {"web.target.ambiguous", "Several targets are equally plausible; please confirm."},
    {"web.no_sets", "No publishable package set."},
    {"web.package", "package"},
    {"web.version", "version"},
    {"web.arch", "arch"},
    {"web.state", "state"},
    {"web.quick_btn", "smart publish"},
    {"web.preview_btn", "preview only"},
    {"web.preview", "preview and confirm"},
    {"web.blocked", "blocked"},
    {"web.passed", "passed"},
    {"web.warnings", "warnings that need confirmation"},
    {"web.replace_blocked", "The same version exists, but replacement is disabled (policy.allow_replace = false)."},
    {"web.checks", "checks"},
    {"web.detail", "details"},
    {"web.diff", "change tree"},
    {"web.no_changes", "No changes."},
    {"web.unchanged", "unchanged"},
    {"web.commands", "reprepro commands"},
    {"web.overrides.title", "Missing Priority; conf/overrides can supply it"},
    {"web.overrides.hint", "reprepro will fill in Priority after this is written. This modifies the repository's conf/overrides."},
    {"web.overrides.btn", "write conf/overrides"},
    {"web.ack_warnings", "I have reviewed these warnings"},
    {"web.typed_codename", "type the codename to confirm replacement"},
    {"web.publish_btn", "publish"},
    {"web.back", "back"},
    {"web.job", "job"},
    {"web.continue", "continue"},
    {"web.type_to_confirm", "type the codename before deleting/cleaning"},
    {"web.delete_btn", "delete selected"},
    {"web.export_btn", "re-export indexes"},
    {"web.clean_btn", "delete unreferenced"},
    {"web.pool_files", "pool files"},
    {"web.pool_empty", "No published packages in this repository/component yet."},
    {"web.name", "name"},
    {"web.size", "size"},
    {"web.download", "download"},
    {"web.root", "root"},
    {"web.dir", "directory"},
    {"web.type", "type"},
    {"web.status.upgrade", "upgrade"},
    {"web.status.new", "new"},
    {"web.status.downgrade", "downgrade"},
    {"web.status.same", "exists"},
    {"web.superseded", "superseded by newer version"},
    {"web.upload_failed", "upload failed"},
    {"web.upload_ok", "upload received; unpacking"},
    {"web.too_large", "upload exceeds the size limit"},
    {"web.no_files", "no file selected"},
    {"web.too_many_files", "too many files in one upload"},
    {"web.bad_request", "bad request"},
    {"web.not_found", "not found"},
    {"web.csrf", "form expired; reload the page"},
    {"web.fix_done", "fixes applied"},
    {"web.preview_expired", "preview expired; generate it again"},
    {"web.publish_ok", "published and verified"},
    {"web.publish_failed", "publish failed"},
    {"web.job_not_found", "job not found or expired"},
    {"web.repo_not_found", "repository not found"},
    {"web.target_invalid", "invalid target"},
    {"web.no_sets_selected", "no package set selected"},
    {"web.overrides_ok", "conf/overrides updated"},
    {"web.overrides_bad", "failed to update conf/overrides"},
    {"web.confirm_required", "confirmation required"},
    {"web.stage_failed", "failed to stage files"},
    {"web.upload.empty", "upload directory is empty"},
    {"web.upload.not_ready", "upload is not ready yet"},
    {"web.repo.error", "failed to read repository"},
    {"web.job.log", "log"},
    {"web.status.extracting", "extracting"},
    {"web.status.uploaded", "uploaded"},
    {"web.status.ready", "ready"},
    {"web.status.failed", "failed"},
    {"web.status.published", "published"},
    {"web.status.syncing", "syncing"},
    {"web.type.source", "source"},
    {"web.type.binary", "binary"},
    {"web.job.kind.extract", "extract"},
    {"web.job.kind.publish", "publish"},
    {"web.job.kind.sync", "sync"},
    {"web.job.kind.maintenance", "maintenance"},
    {"web.job.state.queued", "queued"},
    {"web.job.state.running", "running"},
    {"web.job.state.done", "done"},
    {"web.job.state.failed", "failed"},
    {"web.fix.kind.dedup_dsc", "duplicate source"},
    {"web.fix.kind.dedup_deb", "duplicate binary"},
    {"fix.dedup.detail", "keep {}, move {} to rejected/"},
    {"fix.dedup.differ", " (contents differ: review which build to keep)"},
    {"fix.cannot_root", "cannot resolve upload root: {}"},
    {"fix.outside", "{}: outside upload directory, skipped"},
    {"fix.moved", "moved {} -> rejected/{}"},
    {"cli.usage", "usage"},
    {"cli.help.1", "  rpp-release-tool [options] [artifacts-dir]"},
    {"cli.help.2", "  --config <path>      use this TOML config"},
    {"cli.help.3", "  --repo <name>        preselect repository"},
    {"cli.help.4", "  --codename <name>    preselect codename"},
    {"cli.help.5", "  --component <name>   preselect component"},
    {"cli.help.6", "  --no-tui             plain text, CI friendly"},
    {"cli.help.7", "  --check-only         check only, do not publish"},
    {"cli.help.8", "  --detail <level>     summary|normal|full"},
    {"cli.help.9", "  --lang <code>        auto or installed language"},
    {"cli.help.10", "  --show-config        print effective config and exit"},
    {"cli.help.11", "  --print-cmd          print reprepro commands and exit"},
    {"cli.help.12", "  --ack                acknowledge warnings non-interactively"},
    {"cli.help.13", "  --version            version"},
    {"cli.help.14", "exit: 0 ok, 1 blocked, 2 needs ack, 3 config, 4 usage, 5 exec, 6 verify"},
    {"cli.help.15", "  --replace            allow replacing an existing version (remove + include)"},
    {"cli.help.16", "  --depth <n>          subdirectory scan depth (0 unlimited, default from config: 3)"},
    {"cli.help.17", "  --no-cache           ignore the .deb metadata cache (kept under XDG_CACHE_HOME)"},
    {"cli.help.18", "  --web                start the browser UI (needs libmicrohttpd/libarchive)"},
    {"cli.help.19", "  --listen <addr>      override [web].listen; host:port or unix:/path"},
    {"cli.help.20", "  --print-systemd      print systemd service/socket samples and exit"},
    {"cli.help.21", "  --print-nginx        print an nginx reverse-proxy sample and exit"},
    {"cli.help.22", "  --sync <job>         download the packages of a [[sync]] job (optionally with --sync-dir)"},
    {"cli.replace_hint", "The same version already exists; non-interactive publishing requires --replace (with --ack)."},
    {"err.bad_value", "invalid value for {}: {}"},
    {"err.cannot_read", "cannot read {}: {}"},
    {"err.cannot_write", "cannot write {}: {}"},
    {"err.no_config", "no usable config and not an interactive terminal"},
    {"c.yes", "yes"},
    {"c.no", "no"},
    {"c.unknown", "unknown"},
    {"c.none", "none"},
    {"c.none.paren", "(none)"},
    {"c.inferred", "inferred"},
    {"c.target", "Target"},
    {"c.source", "source"},
    {"c.binary", "binary"},
    {"c.ready", "ready"},
    {"c.blocked", "BLOCKED"},
    {"c.default", "default"},
    {"c.error", "Error"},
    {"c.cfg.not_found", "client config not found: {}"},
    {"c.cfg.parse", "cannot parse client config {}: {}"},
    {"c.cfg.read", "cannot read client config {}: {}"},
    {"c.cfg.bad_lang", "invalid language in client config: {}"},
    {"c.http.network", "network error"},
    {"c.http.empty_address", "server address is empty"},
    {"c.http.unix_path", "unix: server needs a socket path"},
    {"c.http.https", "https:// is not supported; use http://127.0.0.1:<port> or unix:/path"},
    {"c.http.scheme", "server address must start with http:// or unix:"},
    {"c.http.no_host", "server address has no host"},
    {"c.http.bad_chars", "server address contains invalid characters"},
    {"c.http.query", "server address must not contain a query or fragment"},
    {"c.http.ipv6_unterminated", "unterminated IPv6 address in server address"},
    {"c.http.ipv6_chars", "invalid characters after IPv6 address"},
    {"c.http.ipv6_brackets", "put IPv6 addresses in brackets, e.g. http://[::1]:8787"},
    {"c.http.bad_port", "invalid port: {}"},
    {"c.http.bad_json", "invalid JSON response: {}"},
    {"c.http.request_failed", "request failed"},
    {"c.http.socket_too_long", "unix socket path is too long"},
    {"c.http.connect_failed", "cannot connect to {}"},
    {"c.http.resolve_failed", "cannot resolve {}: {}"},
    {"c.http.bad_response", "malformed HTTP response: {}"},
    {"c.http.response_too_large", "server response is too large"},
    {"c.http.job_timeout", "job {} timed out"},
    {"c.http.no_files", "no files selected"},
    {"c.http.job_failed", "job {} failed"},
    {"c.http.open_failed", "cannot open {}"},
    {"c.http.job.kind.state", "[{}] {}"},
    {"c.err.value", "{} needs a value"},
    {"c.err.unknown_opt", "unknown option: {}"},
    {"c.err.opt_no_value", "option does not take a value: {}"},
    {"c.err.bad_lang", "invalid language: {} (use auto or an installed PO language)"},
    {"c.err.request_failed", "request failed"},
    {"c.err.distribution_not_found", "distribution not found: {}"},
    {"c.err.repo_not_found", "repository not found: {}"},
    {"c.err.no_command", "no command specified"},
    {"c.err.server_address", "invalid server address '{}': {}"},
    {"c.err.unknown_command", "unknown command: {}"},
    {"c.progress.canceled", "Canceled."},
    {"c.prompt.sync.title", "Sync action"},
    {"c.prompt.sync.list", "List sync jobs"},
    {"c.prompt.sync.show", "Show sync job details"},
    {"c.prompt.sync.run", "Run a sync job"},
    {"c.prompt.sync.packages", "Edit sync package list"},
    {"c.err.usage", "error: {}"},
    {"c.err.run_help", "Run 'rpp-client --help' for usage."},
    {"c.err.api_code", "error [{}]: {}"},
    {"c.err.api", "error: {}"},
    {"c.err.target_both", "use either --target or --repo/--codename/--component"},
    {"c.err.target_format", "--target must be repo|codename or repo|codename|component"},
    {"c.err.repo_pair", "--repo and --codename are required together (or use --target)"},
    {"c.err.repo_empty", "--repo and --codename must not be empty"},
    {"c.err.sets_empty", "--sets needs at least one index"},
    {"c.err.sets_format", "--sets must be comma-separated non-negative integers"},
    {"c.err.sets_range", "--sets index is out of range"},
    {"c.err.no_files", "no files specified"},
    {"c.err.too_many_files", "too many files: the server accepts at most 64 per upload"},
    {"c.err.file_not_found", "file not found: {}"},
    {"c.err.file_directory", "directories are not supported; pass individual files or an archive: {}"},
    {"c.err.file_regular", "not a regular file: {}"},
    {"c.err.file_size", "cannot read file size for {}: {}"},
    {"c.err.file_name", "invalid file name: {}"},
    {"c.err.invalid_upload_response", "upload response is missing upload_id or job_id"},
    {"c.err.invalid_publish_response", "publish response is missing job_id"},
    {"c.err.invalid_sync_response", "sync response is missing job_id"},
    {"c.err.invalid_manage_response", "manage response is missing job_id"},
    {"c.err.preview_blocked", "preview is blocked; fix blocking issues before publishing"},
    {"c.err.publish_canceled_ack", "publish canceled; warnings were not acknowledged"},
    {"c.err.ack_required", "warnings need acknowledgement; pass --ack"},
    {"c.err.replace_canceled", "publish canceled; replacement not confirmed"},
    {"c.err.replace_hint", "same-version replacement requires typing the codename; pass --typed {}"},
    {"c.err.replace_mismatch", "typed codename does not match \"{}\""},
    {"c.err.publish_canceled", "publish canceled"},
    {"c.err.yes_required", "confirmation required; pass --yes to publish"},
    {"c.err.info_args", "info takes no arguments"},
    {"c.err.repos_args", "repos takes no arguments"},
    {"c.err.packages_args", "packages needs <repo> <codename> [component]"},
    {"c.err.upload_no_files", "upload needs at least one file"},
    {"c.err.uploads_args", "uploads takes no arguments"},
    {"c.err.upload_show_id", "upload-show needs an upload id"},
    {"c.err.upload_fix_id", "upload-fix needs an upload id"},
    {"c.err.upload_fix_mix", "do not combine explicit fix IDs with --all"},
    {"c.err.preview_show_id", "preview show needs a preview id"},
    {"c.err.preview_id", "preview needs an upload id (or 'show <id>')"},
    {"c.err.publish_mutual", "--upload and --preview are mutually exclusive"},
    {"c.err.publish_preview_files", "--preview cannot be combined with files"},
    {"c.err.publish_upload_files", "--upload cannot be combined with files"},
    {"c.err.publish_input", "publish needs files, --upload <id> or --preview <id>"},
    {"c.err.publish_target_scope", "--target/--repo/--sets only apply when creating a new preview"},
    {"c.err.preview_id_empty", "--preview needs an id"},
    {"c.err.upload_id_empty", "--upload needs an id"},
    {"c.err.job_id", "job needs a job id"},
    {"c.err.sync_list_args", "sync list takes no arguments"},
    {"c.err.sync_show_name", "sync show needs a job name"},
    {"c.err.sync_packages_name", "sync packages needs <name> <package>... (the list is replaced)"},
    {"c.err.sync_run_name", "sync run needs a job name"},
    {"c.err.sync_unknown", "unknown sync command: {}"},
    {"c.err.repo_need_sub", "repo needs a subcommand: export, clean, delete, override"},
    {"c.err.repo_override_args", "repo override needs <repo> <package>..."},
    {"c.err.repo_delete_args", "repo delete needs <repo> <codename> <item>..."},
    {"c.err.repo_clean_args", "repo clean needs <repo> <codename>"},
    {"c.err.repo_export_args", "repo export needs <repo> <codename>"},
    {"c.err.repo_extra_args", "repo {} takes only <repo> <codename>"},
    {"c.err.repo_unknown", "unknown repo command: {}"},
    {"c.err.manage_item", "invalid package item (empty name): {}"},
    {"c.err.manage_version", "invalid package item (empty version after '='): {}"},
    {"c.err.override_required", "confirmation required; pass --yes to append conf/overrides"},
    {"c.err.operation_canceled", "operation canceled"},
    {"c.err.manage_confirm", "typing the codename is required; pass --confirm {}"},
    {"c.prompt.select", "Select"},
    {"c.prompt.hint_single", "↑/↓ select · Enter confirm · type to filter · number+Enter (fallback) · Esc cancel"},
    {"c.prompt.hint_multi", "↑/↓ move · Space toggle · Enter confirm · type to filter · numbers+Enter (fallback) · Esc cancel"},
    {"c.prompt.query_filter", "Filter: {}"},
    {"c.prompt.query_number", "Number: {}"},
    {"c.prompt.selected", "Selected: {}"},
    {"c.prompt.window", "items {}-{} of {}"},
    {"c.prompt.no_match", "No matches"},
    {"c.prompt.total_count", "{} items"},
    {"c.prompt.selected_count", "{} / {} selected"},
    {"c.prompt.invalid", "Invalid selection, try again."},
    {"c.prompt.multi", "Select numbers (comma or space separated, 'all', blank to cancel)"},
    {"c.prompt.blank_cancel", "blank to cancel"},
    {"c.prompt.files", "File paths (space separated)"},
    {"c.prompt.packages", "Package names (space or comma separated)"},
    {"c.prompt.target", "Select publish target"},
    {"c.prompt.upload", "Select upload"},
    {"c.prompt.preview", "Select preview"},
    {"c.prompt.job", "Select job"},
    {"c.prompt.sync", "Select sync job"},
    {"c.prompt.repo", "Select repository"},
    {"c.prompt.packages_item", "Select packages to delete (one entry per version)"},
    {"c.prompt.package_name", "Package name(s) (comma/space separated; exact, prefix or substring; blank to browse all)"},
    {"c.prompt.package_no_match", "No package name matching: {} (try again, or leave blank to browse all)"},
    {"c.prompt.publish_mode_title", "Publish mode"},
    {"c.prompt.publish_mode_upload", "Publish an existing upload"},
    {"c.prompt.publish_mode_preview", "Publish an existing preview"},
    {"c.prompt.publish_mode_files", "Upload and publish new files"},
    {"c.prompt.repo_title", "Repository maintenance action"},
    {"c.prompt.repo.export", "Re-export and sign indices"},
    {"c.prompt.repo.clean", "Clean unreferenced pool files"},
    {"c.prompt.repo.delete", "Delete published packages (single version supported)"},
    {"c.prompt.repo.override", "Append conf/overrides entries"},
    {"c.prompt.cancel", "Cancel"},
    {"c.prompt.no_choices", "No choices available."},
    {"c.prompt.use_auto", "Auto (inferred, recommended)"},
    {"c.prompt.codename", "codename"},
    {"c.prompt.component", "component"},
    {"c.prompt.newline", "\n"},
    {"c.menu.title", "rpp-client interactive menu"},
    {"c.menu.upload", "Upload files"},
    {"c.menu.preview", "Preview an upload"},
    {"c.menu.publish", "Publish"},
    {"c.menu.uploads", "List uploads"},
    {"c.menu.upload_show", "Show upload details and fixes"},
    {"c.menu.upload_fix", "Apply smart fixes"},
    {"c.menu.packages", "List published packages"},
    {"c.menu.jobs", "Show jobs"},
    {"c.menu.sync", "Sync from external source"},
    {"c.menu.repo", "Repository maintenance"},
    {"c.menu.repos", "List repositories"},
    {"c.menu.info", "Show server info"},
    {"c.menu.quit", "Quit"},
    {"c.progress.uploading_files", "Uploading {} file(s), {}..."},
    {"c.progress.uploading", "Uploading {}"},
    {"c.progress.upload_started", "Upload {} started; waiting for extraction..."},
    {"c.progress.publishing", "Publishing..."},
    {"c.progress.published", "Published {}"},
    {"c.progress.next_publish", "Next: rpp-client publish --upload {}"},
    {"c.progress.no_fixes", "No fixes to apply."},
    {"c.progress.sync_started", "Sync {} started; waiting..."},
    {"c.progress.maintenance_started", "Starting {} on {}/{}/{}..."},
    {"c.progress.maintenance_done", "Maintenance {} complete: {}"},
    {"c.progress.sync_upload", "{} -> upload {}"},
    {"c.notify.publish_failed", "rpp-client: publish failed"},
    {"c.notify.publish_complete", "rpp-client: publish complete"},
    {"c.notify.publish_complete_body", "Upload {} -> {}"},
    {"c.notify.sync_failed", "rpp-client: sync failed"},
    {"c.notify.sync_complete", "rpp-client: sync complete"},
    {"c.notify.repo_failed", "rpp-client: repository {} failed"},
    {"c.notify.repo_complete", "rpp-client: repository {} complete"},
    {"c.confirm.ack_prompt", "Warnings require acknowledgement. Acknowledge and continue? [y/N] "},
    {"c.confirm.replace_prompt", "Type the codename \"{}\" to confirm replacing the existing version: "},
    {"c.confirm.publish_prompt", "Publish to {}? [y/N] "},
    {"c.confirm.repo_override_prompt", "Append override(s) to {}'s conf/overrides ({} entries)? [y/N] "},
    {"c.confirm.repo_confirm_prompt", "Type the codename \"{}\" to confirm {}: "},
    {"c.manage.delete_action", "delete"},
    {"c.manage.clean_action", "clean"},
    {"c.manage.export_action", "export"},
    {"c.info.api_version", "API version: {}"},
    {"c.info.features", "Features: {}"},
    {"c.info.max_upload", "Max upload: {}"},
    {"c.info.max_extract", "Max extract: {}"},
    {"c.info.max_files", "Max files: {}"},
    {"c.repos.none", "No repositories configured."},
    {"c.repos.title", "Repositories:"},
    {"c.repos.error", "error: {}"},
    {"c.repos.no_dist", "(no distributions)"},
    {"c.repos.suite", "suite={}"},
    {"c.repos.components", "components={}"},
    {"c.repos.archs", "archs={}"},
    {"c.packages.target", "Target: {}/{}/{}"},
    {"c.packages.archs", "Architectures: {}"},
    {"c.packages.error", "Error: {}"},
    {"c.packages.none", "No published packages."},
    {"c.packages.title", "Packages:"},
    {"c.packages.pool_title", "Pool files ({}):"},
    {"c.uploads.none", "No uploads."},
    {"c.uploads.id", "ID"},
    {"c.uploads.created", "CREATED"},
    {"c.uploads.status", "STATUS"},
    {"c.uploads.files", "FILES"},
    {"c.uploads.size", "SIZE"},
    {"c.uploads.target", "TARGET"},
    {"c.uploads.sync", "SYNC"},
    {"c.uploads.error_line", "  error: {}"},
    {"c.upload.title", "Upload {}"},
    {"c.upload.created", "Created: {}"},
    {"c.upload.status", "Status: {}"},
    {"c.upload.error", "Error: {}"},
    {"c.upload.bytes", "Bytes: {} ({})"},
    {"c.upload.files", "Files: {}"},
    {"c.upload.target_pinned", "Target pinned: {}"},
    {"c.upload.target_none", "Target pinned: (none)"},
    {"c.upload.sync_job", "Sync job: {}"},
    {"c.upload.artifacts", "Artifacts: {} deb, {} dsc, {} changes"},
    {"c.upload.have_artifacts", "Have artifacts: {}"},
    {"c.upload.uploaded_files", "Uploaded files:"},
    {"c.upload.candidates", "Candidate targets{}:"},
    {"c.upload.candidate_ambiguous", " (ambiguous)"},
    {"c.upload.best_target", "Best target: {}"},
    {"c.upload.infer_error", "Target inference error: {}"},
    {"c.upload.sets", "Package sets:"},
    {"c.upload.set_header", "IDX"},
    {"c.upload.set_sel", "SEL"},
    {"c.upload.set_source", "SOURCE"},
    {"c.upload.set_version", "VERSION"},
    {"c.upload.set_status", "STATUS"},
    {"c.upload.set_repo_version", "REPO VERSION"},
    {"c.upload.set_archs", "ARCHS"},
    {"c.upload.fixes", "Smart fixes:"},
    {"c.upload.no_fixes", "No fixes to apply."},
    {"c.upload.applied_fixes", "Applied fixes: {}"},
    {"c.preview.title", "Preview {}"},
    {"c.preview.upload", "Upload: {}"},
    {"c.preview.target", "Target: {}"},
    {"c.preview.created", "Created: {}"},
    {"c.preview.expires", "Expires: {}"},
    {"c.preview.status", "Status: {}"},
    {"c.preview.status_ready", "ready"},
    {"c.preview.status_blocked", "BLOCKED"},
    {"c.preview.needs_ack", "  (warnings need acknowledgement)"},
    {"c.preview.replace", "  (same-version replacement)"},
    {"c.preview.replace_disabled", "  Replacement: disabled by policy (allow_replace=false)"},
    {"c.preview.warnings", "Warnings requiring confirmation:"},
    {"c.preview.checks", "  Checks: {} ok, {} warnings, {} blocking"},
    {"c.preview.diff", "  Diff: +{} ~{} -{} ={}"},
    {"c.preview.no_visible_changes", "    (no visible changes)"},
    {"c.preview.commands", "  Commands:"},
    {"c.preview.missing_priority", "  Missing Priority (can be added with `repo override`): {}"},
    {"c.tree.files_changed", "{} / {} files changed"},
    {"c.tree.index", "[index] {}"},
    {"c.job.title", "Job {}"},
    {"c.job.kind", "Kind: {}"},
    {"c.job.state", "State: {}"},
    {"c.job.progress", "Progress: {}%"},
    {"c.job.created", "Created: {}"},
    {"c.job.error", "Error: {}"},
    {"c.job.result", "Result: {}"},
    {"c.job.upload", "Upload: {}"},
    {"c.job.log", "Log:"},
    {"c.sync.title", "Sync job {}"},
    {"c.sync.uri", "URI: {}"},
    {"c.sync.suite", "Suite: {}"},
    {"c.sync.components", "Components: {}"},
    {"c.sync.archs", "Architectures: {}"},
    {"c.sync.include_source", "Include source: {}"},
    {"c.sync.trusted", "Trusted: {}"},
    {"c.sync.target", "Target: {}"},
    {"c.sync.target_inferred", "Target: (inferred)"},
    {"c.sync.packages_none", "  Packages: (none)"},
    {"c.sync.packages", "  Packages:"},
    {"c.sync.none", "No sync jobs configured."},
    {"c.override.added", "Added: {}"},
    {"c.override.skipped", "Skipped: {}"},
    {"c.label.extracting", "extracting"},
    {"c.label.uploaded", "uploaded"},
    {"c.label.ready", "ready"},
    {"c.label.failed", "failed"},
    {"c.label.published", "published"},
    {"c.label.syncing", "syncing"},
    {"c.label.new", "new"},
    {"c.label.upgrade", "upgrade"},
    {"c.label.downgrade", "downgrade"},
    {"c.label.same", "same"},
    {"c.label.queued", "queued"},
    {"c.label.running", "running"},
    {"c.label.done", "done"},
    {"c.label.extract", "extract"},
    {"c.label.publish", "publish"},
    {"c.label.sync", "sync"},
    {"c.label.maintenance", "maintenance"},
    {"c.label.old", "old"},
    {"c.help.main", "Usage: rpp-client [global options] <command> [options]\n\nCommand-line client for rpp-release-tool's /api/v1 server.\n\nGlobal options:\n  -s, --server <url>     Server address (default: RPP_SERVER or client config,\n                         otherwise http://127.0.0.1:8787).  Supports\n                         http://host[:port][/prefix] and unix:/path/to/socket.\n  -c, --config <path>    Client config file\n                         (default: ~/.config/rpp-release-tool/client.toml)\n      --lang <code>      Output language: auto or an installed PO language\n      --json             Print a single JSON document on stdout\n      --no-notify        Disable Linux desktop notifications (notify-send)\n  -q, --quiet            Suppress progress and streamed job logs\n      --non-interactive  Script mode (alias: --script): enables JSON, never\n                         reads stdin or prompts; confirmations must be explicit\n      --show-unchanged   Show unchanged entries in preview trees\n  -V, --version          Show client version\n  -h, --help             Show this help\n\nCommands:\n  info                   Show server version, API version and limits\n  repos                  List repositories and distributions\n  packages <repo> <codename> [component]\n                         List published packages and pool files\n  upload [target options] <file>...\n                         Upload files, wait for extraction and show the scan\n  uploads                List uploads\n  upload-show <id>       Show upload details, targets, package sets and fixes\n  upload-fix <id> [fix-id...] [--all]\n                         Apply smart fixes inside an upload\n  preview <upload-id> [target/set options]\n                         Create and show a publish preview\n  preview show <preview-id>\n                         Show an existing preview\n  publish [options] [<file>...]\n                         Upload/preview/confirm/publish, or publish an existing\n                         upload (--upload) or preview (--preview)\n  job <job-id> [--follow]\n                         Show a job, optionally polling until it finishes\n  sync list | show <name> | run <name> | packages <name> <pkg>...\n                         Manage and run selective sync jobs\n  repo export <repo> <codename> [--component C]\n  repo clean  <repo> <codename> [--component C] [--confirm C]\n  repo delete <repo> <codename> [--component C] [--confirm C] <item>...\n  repo override <repo> [--yes] <package>...\n                         Repository maintenance and conf/overrides\n  menu                   Open the interactive menu\n\nTarget options (upload, preview, publish):\n  --target <repo|codename[|component]>\n  --repo <name> --codename <name> [--component <name>]\n\nPublish options:\n  --upload <id>          Preview/publish an existing upload\n  --preview <id>         Publish an existing preview\n  --sets <i,j,...>       Explicit package-set indices (default: smart selection)\n  --dry-run              Create/show the preview but do not publish\n  --ack                  Acknowledge warnings (required for non-interactive)\n  --typed <codename>     Confirm same-version replacement (required for\n                         non-interactive replacement)\n  --yes                  Skip the final publish confirmation prompt\n  --target/--repo/--codename/--component  Explicit target when previewing\n\nInteractive use:\n  On a terminal, omitted IDs and arguments use an inline selector: u2191/u2193 to move,\n  Enter to confirm, type to filter, Space to multi-select, or type a number + Enter\n  as a fallback. No full-screen TUI is used. Package selection such as repo delete\n  accepts package names (exact, prefix or substring match) before choosing a version.\n  Running rpp-client without a command opens a menu.\n\nExit codes:\n  0 ok, 1 preview blocked, 2 confirmation required/canceled, 3 config/usage\n  config, 4 usage, 5 API or job failed, 6 network/protocol error\n\nExamples:\n  rpp-client upload hello_1.0-1_amd64.deb\n  rpp-client preview <upload-id> --repo spark --codename trixie\n  rpp-client publish --upload <upload-id>\n  rpp-client publish --preview <preview-id>\n  rpp-client repo delete spark trixie --confirm trixie hello=1.0-1\n"},
    {"c.help.upload", "Usage: rpp-client upload [target options] <file>...\n\nUploads one or more files (up to 64) as multipart to /api/v1/uploads, waits for\nextraction and prints the scan result.\n\nTarget options:\n  --target <repo|codename[|component]>\n  --repo <name> --codename <name> [--component <name>]\n"},
    {"c.help.uploads", "Usage: rpp-client uploads\n\nLists uploads known to the server.\n"},
    {"c.help.upload_show", "Usage: rpp-client upload-show <upload-id>\n\nShows upload metadata, candidate targets, package sets and smart fixes.\n"},
    {"c.help.upload_fix", "Usage: rpp-client upload-fix <upload-id> [fix-id...] [--all]\n\nApplies smart fixes inside the upload directory.  Without fix IDs, all fixes\nmarked selected by the server are applied; --all applies every suggested fix.\n"},
    {"c.help.preview", "Usage:\n  rpp-client preview <upload-id> [target options] [--sets i,j,...]\n  rpp-client preview show <preview-id>\n\nCreates a preview for an upload or shows an existing preview.\n\nTarget options:\n  --target <repo|codename[|component]>\n  --repo <name> --codename <name> [--component <name>]\n  --sets <i,j,...>       Explicit package-set indices (default: smart default)\n"},
    {"c.help.publish", "Usage:\n  rpp-client publish [upload/target/set options] <file>...\n  rpp-client publish --upload <upload-id> [target/set options] [options]\n  rpp-client publish --preview <preview-id> [options]\n\nCombined flow: upload -> preview -> confirmation -> publish -> wait.\nWithout --yes, an interactive terminal is prompted for warnings, replacement\nconfirmation (typing the codename), and the final publish confirmation.\nNon-interactive publishing requires --yes, plus --ack when warnings need\nacknowledgement and --typed <codename> for same-version replacement.\n\nOptions:\n  --upload <id>          Use an existing upload instead of uploading files\n  --preview <id>         Publish an existing preview\n  --target <repo|codename[|component]>\n  --repo <name> --codename <name> [--component <name>]\n  --sets <i,j,...>       Explicit package-set indices\n  --dry-run              Upload and create/show the preview, then stop\n  --ack                  Acknowledge warnings\n  --typed <codename>     Confirm same-version replacement\n  --yes                  Skip the final confirmation prompt\n  --non-interactive      Never prompt on stdin (alias: --script); requires\n                         --ack/--typed/--yes where applicable\n"},
    {"c.help.job", "Usage: rpp-client job <job-id> [--follow]\n\nShows a job.  With --follow, polls until state is done or failed and streams\nnew log output to stderr.\n"},
    {"c.help.sync", "Usage:\n  rpp-client sync list\n  rpp-client sync show <name>\n  rpp-client sync packages <name> <package>...\n  rpp-client sync run <name>\n\nSelective sync jobs are configured as [[sync]] in the server's config.toml.\n`sync packages` replaces the package list (use name=version to pin a version).\n`sync run` starts the job, waits for completion and shows the resulting upload.\n"},
    {"c.help.repos", "Usage: rpp-client repos\n\nLists configured repositories and distributions.\n"},
    {"c.help.packages", "Usage: rpp-client packages <repo> <codename> [component]\n\nLists published packages and pool files for a repository component.  If\ncomponent is omitted, the distribution's first component is used.\n"},
    {"c.help.repo", "Usage:\n  rpp-client repo export <repo> <codename> [--component C]\n  rpp-client repo clean  <repo> <codename> [--component C] [--confirm C]\n  rpp-client repo delete <repo> <codename> [--component C] [--confirm C] <item>...\n  rpp-client repo override <repo> [--yes] <package>...\n\nMaintenance operations run asynchronously on the server.\n`export` needs no confirmation.  `clean` and `delete` require typing the\ncodename; interactive terminals prompt for it, non-interactive use requires\n--confirm <codename>.  `repo override` appends missing conf/overrides entries\nand prompts for confirmation unless --yes is given.\n\nDelete item syntax: [deb:|src:|source:]NAME[=VERSION]\n  hello=1.0-1          delete binary package hello version 1.0-1\n  hello                delete all versions of binary package hello\n  src:hello=1.0-1      delete source package hello version 1.0-1\n"},
    {"c.help.info", "Usage: rpp-client info\n\nShows server version, API version, features and limits.\n"},
};

const std::unordered_map<std::string, const Ent*>& table() {
  static const std::unordered_map<std::string, const Ent*> t = [] {
    std::unordered_map<std::string, const Ent*> m;
    for (const auto& e : kTable) m.emplace(e.key, &e);
    return m;
  }();
  return t;
}

const Ent* find_ent(std::string_view key) {
  const auto& t = table();
  auto it = t.find(std::string(key));
  return it == t.end() ? nullptr : it->second;
}

Lang& global_lang() {
  static thread_local Lang value = Lang::ZhCN;
  return value;
}

std::string TrimAscii(const std::string& value) {
  std::size_t begin = 0;
  while (begin < value.size() &&
         (value[begin] == ' ' || value[begin] == '\t' ||
          value[begin] == '\r' || value[begin] == '\n')) {
    ++begin;
  }
  std::size_t end = value.size();
  while (end > begin && (value[end - 1] == ' ' || value[end - 1] == '\t' ||
                         value[end - 1] == '\r' || value[end - 1] == '\n')) {
    --end;
  }
  return value.substr(begin, end - begin);
}

std::string LowerAscii(std::string value) {
  for (char& c : value) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return value;
}

std::string NormalizeTag(const std::string& raw) {
  std::string value = TrimAscii(raw);
  const std::size_t dot = value.find('.');
  if (dot != std::string::npos) value.resize(dot);
  const std::size_t at = value.find('@');
  if (at != std::string::npos) value.resize(at);
  const std::size_t colon = value.find(':');
  if (colon != std::string::npos) value.resize(colon);
  value = LowerAscii(value);
  std::string out;
  bool last_dash = true;
  for (char c : value) {
    if (c == '_') c = '-';
    if (c == '-') {
      if (last_dash) continue;
      last_dash = true;
      out.push_back(c);
    } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
      last_dash = false;
      out.push_back(c);
    } else {
      return {};
    }
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  if (out == "c" || out == "posix") return {};
  if (out == "zh") return "zh-cn";
  if (out == "en") return "en-us";
  return out;
}

std::string CanonicalTag(const std::string& normalized) {
  if (normalized == "zh-cn") return "zh-CN";
  if (normalized == "en-us") return "en-US";
  std::string out;
  std::size_t start = 0;
  bool first = true;
  while (start <= normalized.size()) {
    std::size_t dash = normalized.find('-', start);
    std::string part = normalized.substr(
        start, dash == std::string::npos ? std::string::npos : dash - start);
    if (!first && part.size() == 2 &&
        std::all_of(part.begin(), part.end(),
                    [](unsigned char c) { return std::isalpha(c); })) {
      part[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(part[0])));
      part[1] = static_cast<char>(std::toupper(static_cast<unsigned char>(part[1])));
    } else if (!first && part.size() == 4 &&
               std::all_of(part.begin(), part.end(),
                           [](unsigned char c) { return std::isalpha(c); })) {
      part[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(part[0])));
    }
    if (!out.empty()) out.push_back('-');
    out += part;
    first = false;
    if (dash == std::string::npos) break;
    start = dash + 1;
  }
  return out;
}

std::string EnvValue(const char* name) {
  const char* value = std::getenv(name);
  return value == nullptr ? std::string{} : std::string(value);
}

std::string ExecutableDir() {
#ifdef __linux__
  char buffer[PATH_MAX];
  const ssize_t length = readlink("/proc/self/exe", buffer, sizeof(buffer) - 1);
  if (length > 0) {
    buffer[length] = '\0';
    return std::filesystem::path(buffer).parent_path().string();
  }
#endif
  return {};
}

std::vector<std::string> BuildLocaleDirs() {
  std::vector<std::string> dirs;
  auto add = [&dirs](const std::filesystem::path& path) {
    if (path.empty()) return;
    const std::string value = path.lexically_normal().string();
    if (value.empty()) return;
    if (std::find(dirs.begin(), dirs.end(), value) == dirs.end()) {
      dirs.push_back(value);
    }
  };

  const std::string override_dir = TrimAscii(EnvValue("RPP_LOCALE_DIR"));
  if (!override_dir.empty()) add(override_dir);
  const std::string po_override = TrimAscii(EnvValue("RPP_PO_DIR"));
  if (!po_override.empty()) add(po_override);

  const std::string exe_dir = ExecutableDir();
  if (!exe_dir.empty()) {
    const std::filesystem::path base(exe_dir);
    add(base / "po");
    add(base / "locale");
    add(base.parent_path() / "po");
    add(base.parent_path() / "share" / "rpp-release-tool" / "po");
    add(base.parent_path() / "share" / "rpp-client" / "po");
  }
  add("/usr/local/share/rpp-release-tool/po");
  add("/usr/share/rpp-release-tool/po");
  add("/usr/local/share/rpp-client/po");
  add("/usr/share/rpp-client/po");
  if (RPP_INSTALL_PO_DIR[0] != '\0') add(std::filesystem::path(RPP_INSTALL_PO_DIR));
  if (RPP_PO_DIR[0] != '\0') add(std::filesystem::path(RPP_PO_DIR));
  return dirs;
}

const std::vector<std::string>& LocaleDirs() {
  static const std::vector<std::string> dirs = BuildLocaleDirs();
  return dirs;
}

std::string NormalizeLocaleKey(const std::string& tag) {
  std::string key = LowerAscii(TrimAscii(tag));
  for (char& c : key) {
    if (c == '-') c = '_';
  }
  return key;
}

std::vector<std::string> CandidateLocaleKeys(const std::string& normalized) {
  std::vector<std::string> keys;
  auto add = [&keys](const std::string& key) {
    if (key.empty()) return;
    if (std::find(keys.begin(), keys.end(), key) == keys.end()) keys.push_back(key);
  };
  const std::string key = NormalizeLocaleKey(normalized);
  add(key);
  const std::size_t underscore = key.find('_');
  const std::string base = underscore == std::string::npos ? key : key.substr(0, underscore);
  if (base == "zh") {
    const bool traditional = key.find("hant") != std::string::npos ||
                             key.find("tw") != std::string::npos ||
                             key.find("hk") != std::string::npos ||
                             key.find("mo") != std::string::npos;
    if (traditional) {
      add("zh_hant");
      add("zh_tw");
      add("zh_hk");
      add("zh_cn");
    } else {
      add("zh_hans");
      add("zh_cn");
      add("zh_sg");
    }
    add("zh");
    return keys;
  }
  add(base);
  return keys;
}

struct CatalogMatch {
  std::string path;
  std::string key;
  bool found() const { return !path.empty(); }
};

CatalogMatch FindCatalogMatch(const std::string& normalized) {
  namespace fs = std::filesystem;
  const std::vector<std::string> keys = CandidateLocaleKeys(normalized);
  for (const std::string& dir : LocaleDirs()) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) continue;
    std::unordered_map<std::string, std::string> index;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
      if (!it->is_regular_file(ec)) continue;
      const fs::path& path = it->path();
      if (LowerAscii(path.extension().string()) != ".po") continue;
      index.emplace(NormalizeLocaleKey(path.stem().string()), path.string());
    }
    for (const std::string& key : keys) {
      const auto found = index.find(key);
      if (found != index.end()) return {found->second, key};
    }
  }
  return {};
}

// Resolve a user supplied tag to a lower-case hyphenated catalog code, or an
// empty string when no catalog exists.
std::string ResolveCode(const std::string& raw) {
  const std::string normalized = NormalizeTag(raw);
  if (normalized.empty()) return {};
  if (normalized == "en-us") return "en-us";
  const CatalogMatch match = FindCatalogMatch(normalized);
  if (!match.found()) return {};
  std::string code = match.key;
  for (char& c : code) {
    if (c == '_') c = '-';
  }
  return code;
}

bool LanguageExists(const std::string& normalized) {
  if (normalized.empty()) return false;
  if (normalized == "en-us") return true;
  return FindCatalogMatch(normalized).found();
}

// ---------------------------------------------------------------------------
// Minimal gettext .po reader (msgctxt = message key)
// ---------------------------------------------------------------------------

std::string DecodePoString(const std::string& input, bool& ok) {
  ok = true;
  if (input.size() < 2 || input.front() != '"' || input.back() != '"') {
    ok = false;
    return {};
  }
  std::string out;
  for (std::size_t i = 1; i + 1 < input.size(); ++i) {
    const char c = input[i];
    if (c != '\\') {
      out.push_back(c);
      continue;
    }
    if (i + 2 > input.size()) {
      ok = false;
      break;
    }
    const char escape = input[++i];
    switch (escape) {
      case 'n': out.push_back('\n'); break;
      case 't': out.push_back('\t'); break;
      case 'r': out.push_back('\r'); break;
      case 'a': out.push_back('\a'); break;
      case 'b': out.push_back('\b'); break;
      case 'f': out.push_back('\f'); break;
      case 'v': out.push_back('\v'); break;
      case '"': out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case 'x': {
        unsigned value = 0;
        int digits = 0;
        while (i + 1 < input.size() - 1 && digits < 2) {
          const char h = input[i + 1];
          unsigned digit = 0;
          if (h >= '0' && h <= '9') digit = static_cast<unsigned>(h - '0');
          else if (h >= 'a' && h <= 'f') digit = static_cast<unsigned>(h - 'a' + 10);
          else if (h >= 'A' && h <= 'F') digit = static_cast<unsigned>(h - 'A' + 10);
          else break;
          value = value * 16 + digit;
          ++i;
          ++digits;
        }
        if (digits > 0) out.push_back(static_cast<char>(value));
        break;
      }
      default:
        if (escape >= '0' && escape <= '7') {
          unsigned value = static_cast<unsigned>(escape - '0');
          for (int n = 0; n < 2 && i + 1 < input.size() - 1; ++n) {
            const char o = input[i + 1];
            if (o < '0' || o > '7') break;
            value = value * 8 + static_cast<unsigned>(o - '0');
            ++i;
          }
          out.push_back(static_cast<char>(value));
        } else {
          out.push_back(escape);
        }
        break;
    }
  }
  return out;
}

struct Catalog {
  std::unordered_map<std::string, std::string> entries;  // msgctxt -> msgstr
};

std::shared_ptr<Catalog> ParsePoFile(const std::string& path) {
  std::ifstream in(path, std::ios::binary);
  if (!in) return nullptr;
  auto catalog = std::make_shared<Catalog>();
  std::string raw;
  bool first_line = true;
  std::string msgctxt;
  std::string msgid;
  std::string msgstr;
  std::string current_field;
  bool fuzzy = false;
  bool obsolete = false;
  bool seen_msgid = false;
  bool seen_msgstr = false;

  auto reset = [&]() {
    msgctxt.clear();
    msgid.clear();
    msgstr.clear();
    current_field.clear();
    fuzzy = false;
    obsolete = false;
    seen_msgid = false;
    seen_msgstr = false;
  };
  auto finish = [&]() {
    if (seen_msgid && seen_msgstr && !fuzzy && !obsolete && !msgctxt.empty() &&
        !msgstr.empty()) {
      catalog->entries[msgctxt] = msgstr;
    }
    reset();
  };

  while (std::getline(in, raw)) {
    if (first_line) {
      first_line = false;
      if (raw.size() >= 3 && static_cast<unsigned char>(raw[0]) == 0xEF &&
          static_cast<unsigned char>(raw[1]) == 0xBB &&
          static_cast<unsigned char>(raw[2]) == 0xBF) {
        raw.erase(0, 3);
      }
    }
    if (!raw.empty() && raw.back() == '\r') raw.pop_back();
    const std::string line = TrimAscii(raw);
    if (line.empty()) {
      finish();
      continue;
    }
    if (line.rfind("#~", 0) == 0) {
      if (seen_msgid || seen_msgstr || !msgctxt.empty()) finish();
      continue;
    }
    if (line.rfind("#,", 0) == 0) {
      if (line.find("fuzzy") != std::string::npos) fuzzy = true;
      continue;
    }
    if (line[0] == '#') continue;
    if (line.rfind("msgctxt", 0) == 0) {
      current_field = "msgctxt";
      const std::size_t quote = line.find('"');
      if (quote != std::string::npos) {
        bool ok = false;
        msgctxt += DecodePoString(line.substr(quote), ok);
      }
      continue;
    }
    if (line.rfind("msgid_plural", 0) == 0) {
      current_field = "msgid_plural";
      continue;
    }
    if (line.rfind("msgid", 0) == 0) {
      if (seen_msgid) finish();
      current_field = "msgid";
      seen_msgid = true;
      const std::size_t quote = line.find('"');
      if (quote != std::string::npos) {
        bool ok = false;
        msgid += DecodePoString(line.substr(quote), ok);
      }
      continue;
    }
    if (line.rfind("msgstr", 0) == 0) {
      const std::size_t quote = line.find('"');
      const std::string prefix = quote == std::string::npos
                                     ? line
                                     : line.substr(0, quote);
      const bool plural = prefix.find('[') != std::string::npos;
      const bool first_plural = !plural || line.rfind("msgstr[0]", 0) == 0;
      current_field = first_plural ? "msgstr" : "ignored";
      if (first_plural) {
        seen_msgstr = true;
        if (quote != std::string::npos) {
          bool ok = false;
          msgstr += DecodePoString(line.substr(quote), ok);
        }
      }
      continue;
    }
    if (line[0] == '"') {
      bool ok = false;
      const std::string value = DecodePoString(line, ok);
      if (!ok) continue;
      if (current_field == "msgctxt") msgctxt += value;
      else if (current_field == "msgid") msgid += value;
      else if (current_field == "msgstr") msgstr += value;
      continue;
    }
  }
  finish();
  return catalog;
}

std::shared_ptr<Catalog> CatalogForCode(const std::string& normalized) {
  if (normalized.empty() || normalized == "en-us") return nullptr;
  static std::mutex mu;
  static std::unordered_map<std::string, std::shared_ptr<Catalog>> cache;
  std::lock_guard<std::mutex> lock(mu);
  const auto found = cache.find(normalized);
  if (found != cache.end()) return found->second;
  const CatalogMatch match = FindCatalogMatch(normalized);
  std::shared_ptr<Catalog> catalog =
      match.found() ? ParsePoFile(match.path) : nullptr;
  cache.emplace(normalized, catalog);
  return catalog;
}

}  // namespace

const Lang Lang::ZhCN = Lang("zh-cn");
const Lang Lang::EnUS = Lang("en-us");

Lang detect_lang() {
  for (const char* var : {"LANGUAGE", "LC_ALL", "LC_MESSAGES", "LANG"}) {
    const std::string raw = EnvValue(var);
    if (raw.empty()) continue;
    const std::string code = ResolveCode(raw);
    if (!code.empty()) return Lang(code);
  }
  return Lang::EnUS;
}

Lang parse_lang(const std::string& s, bool* ok) {
  const std::string v = LowerAscii(TrimAscii(s));
  bool good = true;
  Lang l = detect_lang();
  if (v == "zh" || v == "zh-cn" || v == "zh_cn" || v == "cn" || v == "chinese") {
    l = Lang::ZhCN;
  } else if (v == "en" || v == "en-us" || v == "en_us" || v == "english") {
    l = Lang::EnUS;
  } else if (v == "auto") {
    l = detect_lang();
  } else {
    const std::string code = ResolveCode(v);
    if (!code.empty()) {
      l = Lang(code);
    } else {
      good = false;
      l = detect_lang();
    }
  }
  if (ok) *ok = good;
  return l;
}

std::string lang_code(Lang l) {
  std::string normalized = NormalizeTag(l.code);
  if (normalized.empty()) normalized = "en-us";
  return CanonicalTag(normalized);
}

std::string lang_label(Lang l) {
  const std::string code = lang_code(l);
  if (code == "zh-CN") return "中文 (zh-CN)";
  if (code == "en-US") return "English (en-US)";
  return code;
}

void set_lang(Lang l) { global_lang() = l; }
Lang current_lang() { return global_lang(); }

std::vector<std::string> supported_language_codes() {
  static const std::vector<std::string> codes = [] {
    std::vector<std::string> out = {"auto", "zh-CN", "en-US"};
    std::vector<std::string> discovered;
    namespace fs = std::filesystem;
    for (const std::string& dir : LocaleDirs()) {
      std::error_code ec;
      if (!fs::is_directory(dir, ec)) continue;
      for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        const fs::path& path = it->path();
        if (LowerAscii(path.extension().string()) != ".po") continue;
        const std::string normalized = NormalizeTag(path.stem().string());
        if (normalized.empty()) continue;
        const std::string tag = CanonicalTag(normalized);
        if (tag == "en-US" || tag == "zh-CN") continue;
        if (std::find(discovered.begin(), discovered.end(), tag) == discovered.end()) {
          discovered.push_back(tag);
        }
      }
    }
    std::sort(discovered.begin(), discovered.end());
    for (const auto& tag : discovered) out.push_back(tag);
    return out;
  }();
  return codes;
}

const char* trc(std::string_view key) {
  if (!find_ent(key)) return nullptr;
  thread_local std::string buffer;
  buffer = tr_lang(key, current_lang());
  return buffer.c_str();
}

std::string tr_lang(std::string_view key, Lang l) {
  const Ent* e = find_ent(key);
  if (!e) return std::string(key);
  const std::string normalized = NormalizeTag(l.code);
  if (normalized.empty() || normalized == "en-us") return e->en;
  if (auto catalog = CatalogForCode(normalized)) {
    const auto found = catalog->entries.find(std::string(key));
    if (found != catalog->entries.end() && !found->second.empty()) {
      return found->second;
    }
  }
  return e->en;
}

std::string tr(std::string_view key) { return tr_lang(key, current_lang()); }

}  // namespace rpp
