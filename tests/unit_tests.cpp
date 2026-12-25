#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>

#include "checks.hpp"
#include "config.hpp"
#include "diff.hpp"
#include "exec.hpp"
#include "i18n.hpp"
#include "overrides.hpp"
#include "reprepro_conf.hpp"
#include "scan.hpp"
#include "smart.hpp"
#include "stage.hpp"
#include "sync.hpp"
#include "version.hpp"

#if RPP_HAS_WEB
#include <archive.h>
#include <archive_entry.h>

#include "archive_util.hpp"
#include "web/json.hpp"
#endif

namespace fs = std::filesystem;

static int g_fail = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    if (!(cond)) {                                                           \
      std::cerr << "FAIL " << __FILE__ << ":" << __LINE__ << "  " << #cond   \
                << "\n";                                                     \
      ++g_fail;                                                              \
    }                                                                        \
  } while (0)

static fs::path make_tmp() {
  std::string tmpl = "/tmp/rpp-test-XXXXXX";
  char* p = mkdtemp(tmpl.data());
  return p ? fs::path(p) : fs::path("/tmp");
}

static void write_file(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream out(p);
  out << text;
}

static void test_dsc_parse() {
  fs::path dir = make_tmp();
  std::string content =
      "-----BEGIN PGP SIGNED MESSAGE-----\n"
      "Hash: SHA256\n"
      "\n"
      "Format: 3.0 (quilt)\n"
      "Source: ccid\n"
      "Binary: libccid, ccid\n"
      "Architecture: any\n"
      "Version: 1.8.4-1\n"
      "Distribution: trixie\n"
      "Priority: optional\n"
      "Maintainer: Test <t@example.com>\n"
      "Files:\n"
      " 0123456789abcdef0123456789abcdef 1234 ccid_1.8.4.orig.tar.xz\n"
      " fedcba9876543210fedcba9876543210 5678 ccid_1.8.4-1.debian.tar.xz\n"
      "Checksums-Sha256:\n"
      " aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa 1234 ccid_1.8.4.orig.tar.xz\n"
      " bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb 5678 ccid_1.8.4-1.debian.tar.xz\n"
      "-----BEGIN PGP SIGNATURE-----\n"
      "iQIzBAEBCgAdFiEE\n"
      "-----END PGP SIGNATURE-----\n";
  auto p = dir / "ccid_1.8.4-1.dsc";
  write_file(p, content);
  auto d = rpp::parse_dsc(p);
  CHECK(d.field("Source") == "ccid");
  CHECK(d.field("Priority") == "optional");
  CHECK(d.field("Version") == "1.8.4-1");
  CHECK(!d.has("Hash") || d.field("Hash") != "SHA256");
  CHECK(d.files.size() == 2);
  CHECK(d.files[0].name == "ccid_1.8.4.orig.tar.xz");
  CHECK(d.files[0].size == 1234);
  CHECK(d.files[0].md5 == "0123456789abcdef0123456789abcdef");
  CHECK(d.files[0].sha256 == "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
  CHECK(rpp::dsc_source_name(d) == "ccid");
  fs::remove_all(dir);
}

static void test_reprepro_conf() {
  fs::path dir = make_tmp();
  auto p = dir / "conf" / "distributions";
  write_file(p,
             "Codename: trixie\n"
             "Suite: stable\n"
             "Components: main contrib\n"
             "Architectures: amd64 arm64 source\n"
             "SignWith: ABCD1234\n"
             "\n"
             "Codename: bookworm\n"
             "Components: main\n"
             "Architectures: amd64\n");
  auto conf = rpp::parse_repo_conf(p);
  CHECK(conf.ok);
  CHECK(conf.distributions.size() == 2);
  CHECK(conf.distributions[0].codename == "trixie");
  CHECK(conf.distributions[0].components.size() == 2);
  CHECK(conf.distributions[0].architectures.size() == 3);
  CHECK(conf.distributions[0].sign_with == "ABCD1234");
  CHECK(rpp::distribution_accepts(conf.distributions[0], "trixie"));
  CHECK(!rpp::distribution_accepts(conf.distributions[0], "stable"));
  CHECK(!rpp::distribution_accepts(conf.distributions[0], "unstable"));
  CHECK(!rpp::distribution_accepts(conf.distributions[0], "bookworm"));
  CHECK(!rpp::distribution_accepts(conf.distributions[0], ""));

  // Debian unstable / experimental are addressed by suite name.
  rpp::Distribution sid;
  sid.codename = "sid";
  sid.suite = "unstable";
  CHECK(rpp::distribution_accepts(sid, "sid"));
  CHECK(rpp::distribution_accepts(sid, "unstable"));
  CHECK(!rpp::distribution_accepts(sid, "experimental"));
  CHECK(rpp::find_dist(conf, "trixie") != nullptr);
  CHECK(rpp::find_dist(conf, "nope") == nullptr);

  // Distribution matching follows the Debian Developer's Reference 5.5.
  // Distribution only exists in .changes files (not in .dsc).
  auto changes = dir / "ccid_1.8.4-1_amd64.changes";
  write_file(changes,
             "Format: 1.8\n"
             "Source: ccid\n"
             "Distribution: trixie\n");
  rpp::Artifacts art;
  art.changes.push_back(changes);
  CHECK(rpp::control_distribution(changes) == "trixie");
  CHECK(rpp::control_distribution(dir / "missing.changes").empty());
  CHECK(rpp::distribution_mismatches(conf.distributions[0], art).empty());

  auto bad = dir / "bad_amd64.changes";
  write_file(bad,
             "Format: 1.8\n"
             "Source: ccid\n"
             "Distribution: sid\n");
  rpp::Artifacts other;
  other.changes.push_back(bad);
  CHECK(rpp::distribution_mismatches(conf.distributions[0], other).size() == 1);

  fs::remove_all(dir);
}

static void test_policy_defaults() {
  rpp::Policy p;
  CHECK(p.require_both);
  CHECK(p.missing_arch == "warn");
  CHECK(p.buildinfo == "warn");
  CHECK(p.sha256 == "error");
  CHECK(p.distribution == "warn");
  CHECK(!p.allow_replace);
  rpp::Config c = rpp::default_config();
  CHECK(c.policy.require_both);
  CHECK(c.policy.missing_arch == "warn");
}

static void test_config_roundtrip() {
  fs::path dir = make_tmp();
  auto path = dir / "config.toml";
  rpp::Config c;
  c.default_repo = "spark";
  c.artifacts = "/tmp/pub";
  c.ui.detail = "full";
  c.ui.unchanged_fold = 5;
  c.ui.language = "en-US";
  c.policy.allow_replace = true;
  rpp::Repo r;
  r.name = "spark";
  r.base = "/srv/reprepro";
  r.conf = "/srv/reprepro/conf/distributions";
  r.codename = "trixie";
  r.component = "main";
  r.architectures = {"amd64", "arm64"};
  c.repos.push_back(r);

  std::string err;
  CHECK(rpp::save_config(c, path, &err));
  auto load = rpp::load_config(path);
  CHECK(load.ok);
  CHECK(load.exists);
  CHECK(load.cfg.repos.size() == 1);
  CHECK(load.cfg.repos[0].name == "spark");
  // Derived fields are not stored in the app config anymore.
  CHECK(load.cfg.repos[0].architectures.empty());
  CHECK(load.cfg.repos[0].codename.empty());
  CHECK(load.cfg.repos[0].component.empty());
  CHECK(load.cfg.ui.detail == "full");
  CHECK(load.cfg.ui.unchanged_fold == 5);
  CHECK(load.cfg.ui.language == "en-US");
  CHECK(load.cfg.policy.allow_replace);
  fs::remove_all(dir);
}

static void test_minimal_repo_config() {
  fs::path dir = make_tmp();
  write_file(dir / "conf" / "distributions",
             "Origin: Test\n"
             "Codename: bookworm\n"
             "Suite: bookworm\n"
             "Architectures: amd64 arm64 source\n"
             "Components: main\n"
             "Description: test\n"
             "\n"
             "Origin: Test\n"
             "Codename: trixie\n"
             "Suite: trixie\n"
             "Architectures: amd64 armhf source\n"
             "Components: main test\n"
             "Description: test\n");

  auto path = dir / "config.toml";
  write_file(path,
             "version = 1\n"
             "[paths]\n"
             "artifacts = \"/tmp/pub\"\n"
             "[[repo]]\n"
             "base = \"" + dir.string() + "\"\n");

  auto load = rpp::load_config(path);
  CHECK(load.ok);
  CHECK(load.cfg.repos.size() == 1);
  const auto& r = load.cfg.repos[0];
  CHECK(r.name == dir.filename().string());
  CHECK(r.conf == dir / "conf" / "distributions");
  CHECK(r.codename.empty());
  CHECK(r.component.empty());
  CHECK(r.architectures.empty());
  CHECK(rpp::repo_conf_path(r) == dir / "conf" / "distributions");

  std::vector<std::string> errs;
  CHECK(rpp::validate_config(load.cfg, &errs));
  CHECK(errs.empty());

  // A relative conf is resolved against base, not the current directory.
  auto path2 = dir / "config2.toml";
  write_file(path2,
             "version = 1\n"
             "[[repo]]\n"
             "base = \"" + dir.string() + "\"\n"
             "conf = \"conf/distributions\"\n");
  auto load2 = rpp::load_config(path2);
  CHECK(load2.ok);
  CHECK(load2.cfg.repos[0].conf == "conf/distributions");
  CHECK(rpp::repo_conf_path(load2.cfg.repos[0]) == dir / "conf" / "distributions");
  errs.clear();
  CHECK(rpp::validate_config(load2.cfg, &errs));

  // Legacy derived fields are ignored on load and not written back.
  auto path4 = dir / "config4.toml";
  write_file(path4,
             "version = 1\n"
             "[[repo]]\n"
             "base = \"" + dir.string() + "\"\n"
             "codename = \"trixie\"\n"
             "component = \"main\"\n"
             "architectures = [\"amd64\", \"armhf\"]\n");
  auto load4 = rpp::load_config(path4);
  CHECK(load4.ok);
  CHECK(load4.cfg.repos[0].codename.empty());
  CHECK(load4.cfg.repos[0].component.empty());
  CHECK(load4.cfg.repos[0].architectures.empty());
  auto serialized = rpp::config_to_string(load4.cfg);
  CHECK(serialized.find("codename") == std::string::npos);
  CHECK(serialized.find("architectures") == std::string::npos);

  // Missing config file is reported by validation instead of being accepted.
  auto bad = dir / "bad.toml";
  write_file(bad, "version = 1\n[[repo]]\nbase = \"" + dir.string() + "\"\nconf = \"missing/distributions\"\n");
  auto load3 = rpp::load_config(bad);
  CHECK(load3.ok);
  errs.clear();
  CHECK(!rpp::validate_config(load3.cfg, &errs));
  CHECK(!errs.empty());
  fs::remove_all(dir);
}

static rpp::Artifacts make_artifacts(const fs::path& dir) {
  rpp::Artifacts a;
  a.dir = dir;
  auto dsc_path = dir / "ccid_1.0-1.dsc";
  auto deb_path = dir / "libccid_1.0-1_amd64.deb";
  write_file(dsc_path, "");
  write_file(deb_path, "");
  rpp::DscInfo d;
  d.path = dsc_path;
  d.fields["Source"] = "ccid";
  d.fields["Version"] = "1.0-1";
  d.fields["Binary"] = "libccid";
  d.fields["Priority"] = "optional";
  d.files.push_back({"ccid_1.0.orig.tar.xz", 10, "md5", ""});
  d.has_files_block = true;
  a.dscs.push_back(d);
  rpp::DebInfo b;
  b.path = deb_path;
  b.package = "libccid";
  b.version = "1.0-1";
  b.arch = "amd64";
  b.source = "ccid";
  b.priority = "optional";
  a.debs.push_back(b);
  a.scene = rpp::Scene::Both;
  return a;
}

static void test_diff() {
  fs::path dir = make_tmp();
  auto art = make_artifacts(dir);
  write_file(dir / "ccid_1.0.orig.tar.xz", "0123456789");

  rpp::RepoState empty;
  rpp::DiffInput in;
  in.art = &art;
  in.state = &empty;
  in.codename = "trixie";
  in.component = "main";
  in.archs = {"amd64", "source"};
  auto tree = rpp::build_diff(in);
  CHECK(tree.roots.size() == 1);
  CHECK(tree.added == 3);  // dsc + orig tar + deb
  CHECK(tree.modified == 0);

  rpp::RepoState st;
  st.ok = true;
  st.index["ccid|source"] = "1.0-1";
  st.index["libccid|amd64"] = "1.0-1";
  st.pool["ccid_1.0-1.dsc"] = {"ccid_1.0-1.dsc", "", rpp::sha256_file(dir / "ccid_1.0-1.dsc"), 0};
  st.pool["ccid_1.0.orig.tar.xz"] = {"ccid_1.0.orig.tar.xz", "",
                                     rpp::sha256_file(dir / "ccid_1.0.orig.tar.xz"), 10};
  st.pool["libccid_1.0-1_amd64.deb"] = {"libccid_1.0-1_amd64.deb", "",
                                        rpp::sha256_file(dir / "libccid_1.0-1_amd64.deb"), 0};
  in.state = &st;
  auto same = rpp::build_diff(in);
  CHECK(same.added == 0);
  CHECK(same.unchanged == 3);

  st.pool["ccid_1.0.orig.tar.xz"].sha256 = "other";
  auto mod = rpp::build_diff(in);
  CHECK(mod.modified == 1);

  fs::remove_all(dir);
}

static rpp::ChangeNode leaf(const std::string& name, rpp::Change c) {
  rpp::ChangeNode n;
  n.kind = rpp::ChangeNode::Kind::File;
  n.name = name;
  n.change = c;
  return n;
}

static void test_folding() {
  rpp::DiffTree tree;
  rpp::ChangeNode root;
  root.kind = rpp::ChangeNode::Kind::Codename;
  root.name = "trixie";
  root.change = rpp::Change::Added;
  rpp::ChangeNode comp;
  comp.kind = rpp::ChangeNode::Kind::Component;
  comp.name = "main";
  comp.change = rpp::Change::Added;
  rpp::ChangeNode arch;
  arch.kind = rpp::ChangeNode::Kind::Arch;
  arch.name = "amd64";
  arch.change = rpp::Change::Added;
  rpp::ChangeNode pkg;
  pkg.kind = rpp::ChangeNode::Kind::Package;
  pkg.name = "ccid";
  pkg.change = rpp::Change::Added;
  pkg.meta = "1.0";
  for (int i = 0; i < 20; ++i) {
    pkg.children.push_back(leaf("f" + std::to_string(i), i == 0 ? rpp::Change::Added : rpp::Change::Unchanged));
  }
  arch.children.push_back(pkg);
  comp.children.push_back(arch);
  root.children.push_back(comp);
  tree.roots.push_back(root);

  rpp::FoldPolicy pol;
  pol.unchanged_fold = 15;
  pol.detail = "normal";
  auto rows = rpp::flatten_diff(tree, pol);
  bool has_fold = false;
  int file_rows = 0;
  for (const auto& r : rows) {
    if (r.fold) has_fold = true;
    else if (r.node && r.node->kind == rpp::ChangeNode::Kind::File) ++file_rows;
  }
  CHECK(has_fold);
  CHECK(file_rows == 1);

  pol.unchanged_fold = -1;
  rows = rpp::flatten_diff(tree, pol);
  file_rows = 0;
  for (const auto& r : rows) {
    if (!r.fold && r.node && r.node->kind == rpp::ChangeNode::Kind::File) ++file_rows;
  }
  CHECK(file_rows == 20);

  pol.unchanged_fold = 0;
  rows = rpp::flatten_diff(tree, pol);
  file_rows = 0;
  for (const auto& r : rows) {
    if (!r.fold && r.node && r.node->kind == rpp::ChangeNode::Kind::File) ++file_rows;
  }
  CHECK(file_rows == 1);

  pol.unchanged_fold = 15;
  pol.detail = "summary";
  rows = rpp::flatten_diff(tree, pol);
  file_rows = 0;
  for (const auto& r : rows) {
    if (!r.fold && r.node && r.node->kind == rpp::ChangeNode::Kind::File) ++file_rows;
  }
  CHECK(file_rows == 0);
}

static void test_checks() {
  fs::path dir = make_tmp();
  auto art = make_artifacts(dir);
  // real artifact files so size checks are meaningful
  write_file(dir / "ccid_1.0.orig.tar.xz", "0123456789");
  write_file(dir / "ccid_1.0-1.dsc", "x");
  write_file(dir / "libccid_1.0-1_amd64.deb", "x");

  rpp::Policy pol;
  pol.buildinfo = "ignore";
  rpp::CheckInput ci;
  ci.art = &art;
  ci.policy = &pol;
  ci.target_archs = {"amd64"};
  auto issues = rpp::run_checks(ci);
  CHECK(rpp::has_blocking(issues));  // missing md5 source file entry with wrong md5

  // Fix the dsc entry: md5 of "0123456789" is 781e5e245d69b566979b86e28d23f2c7
  art.dscs[0].files[0].md5 = "781e5e245d69b566979b86e28d23f2c7";
  art.dscs[0].files[0].size = 10;
  issues = rpp::run_checks(ci);
  CHECK(!rpp::has_blocking(issues));

  // Missing .dsc Priority is only a warning (native source packages omit it).
  art.dscs[0].fields.erase("Priority");
  issues = rpp::run_checks(ci);
  CHECK(!rpp::has_blocking(issues));
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "dsc.no_priority" && i.sev == rpp::Severity::Warn;
  }));

  // A .deb without Priority is fine when the repository's conf/overrides
  // supplies it: reprepro reads that file before it skips the package.
  art.debs[0].priority.clear();
  issues = rpp::run_checks(ci);
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "deb.no_priority" && i.sev == rpp::Severity::Block;
  }));
  rpp::Overrides ov;
  ov["libccid"].priority = "optional";
  ov["libccid"].section = "libs";
  ci.overrides = &ov;
  issues = rpp::run_checks(ci);
  CHECK(std::none_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "deb.no_priority";
  }));
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "deb.priority_override" && i.sev == rpp::Severity::Ok &&
           i.msg.find("optional") != std::string::npos;
  }));
  // An override for another package does not help.
  rpp::Overrides other;
  other["zlib"].priority = "optional";
  ci.overrides = &other;
  issues = rpp::run_checks(ci);
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "deb.no_priority";
  }));
  ci.overrides = nullptr;
  art.debs[0].priority = "optional";

  // Missing per-architecture .buildinfo is a warning, never a block.
  pol.buildinfo = "warn";
  issues = rpp::run_checks(ci);
  CHECK(!rpp::has_blocking(issues));
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "buildinfo.missing" && i.sev == rpp::Severity::Warn;
  }));

  // Two independent packages in one directory: every .deb is matched to its
  // own .dsc and a second .dsc is no longer a scene-level error.
  art.dscs[0].fields["Version"] = "1.0-1";
  write_file(dir / "zlib_2.0.orig.tar.xz", "0123456789");
  write_file(dir / "zlib_2.0-1.dsc", "");
  write_file(dir / "libzlib_2.0-1_amd64.deb", "");
  rpp::DscInfo zd;
  zd.path = dir / "zlib_2.0-1.dsc";
  zd.fields["Source"] = "zlib";
  zd.fields["Version"] = "2.0-1";
  zd.fields["Binary"] = "libzlib";
  zd.fields["Priority"] = "optional";
  zd.files.push_back({"zlib_2.0.orig.tar.xz", 10, "781e5e245d69b566979b86e28d23f2c7", ""});
  zd.has_files_block = true;
  art.dscs.push_back(zd);
  rpp::DebInfo zb;
  zb.path = dir / "libzlib_2.0-1_amd64.deb";
  zb.package = "libzlib";
  zb.version = "2.0-1";
  zb.arch = "amd64";
  zb.source = "zlib";
  zb.priority = "optional";
  art.debs.push_back(zb);

  pol.buildinfo = "ignore";
  issues = rpp::run_checks(ci);
  CHECK(!rpp::has_blocking(issues));
  CHECK(std::none_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "scene.multi_dsc";
  }));
  CHECK(std::count_if(issues.begin(), issues.end(), [](const rpp::Issue& i) {
          return i.code == "arch.missing";
        }) == 0);

  // Two .dsc files for the same source version cannot both be imported.
  auto dup = zd;
  dup.path = dir / "zlib_2.0-1_copy.dsc";
  write_file(dup.path, "");
  art.dscs.push_back(dup);
  issues = rpp::run_checks(ci);
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "dsc.duplicate" && i.sev == rpp::Severity::Block;
  }));
  art.dscs.pop_back();
  art.debs.pop_back();
  art.dscs.pop_back();

  // An unlisted native source tar is flagged, a binary runtime bundle is not.
  art.dscs[0].fields["Version"] = "1:2.0";
  write_file(dir / "ccid_2.0.tar.xz", "x");
  write_file(dir / "ccid_2.0_linux_amd64.tar.gz", "x");
  issues = rpp::run_checks(ci);
  CHECK(std::any_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "file.unlisted" && i.msg.find("ccid_2.0.tar.xz") != std::string::npos;
  }));
  CHECK(std::none_of(issues.begin(), issues.end(), [](const rpp::Issue& i) {
    return i.code == "file.unlisted" && i.msg.find("_linux_amd64") != std::string::npos;
  }));

  fs::remove_all(dir);
}

static void test_overrides() {
  fs::path dir = make_tmp();
  CHECK(rpp::load_overrides(dir).empty());

  fs::create_directories(dir / "conf");
  write_file(dir / "conf/overrides",
             "# priority and section may be filled in here\n"
             "libccid optional libs\n"
             "zlib important\n"
             "\n"
             "malformed\n");
  std::string error;
  const rpp::Overrides ov = rpp::load_overrides(dir, &error);
  CHECK(ov.size() == 2);
  CHECK(ov.count("libccid") == 1 && ov.at("libccid").priority == "optional");
  CHECK(ov.at("libccid").section == "libs");
  CHECK(ov.count("zlib") == 1 && ov.at("zlib").section.empty());
  CHECK(!error.empty());
  CHECK(error.find("overrides") != std::string::npos);
  CHECK(error.find("5") != std::string::npos);  // the malformed line number

  // A clean file reports no error.
  write_file(dir / "conf/overrides", "libccid optional libs\n");
  error.clear();
  const rpp::Overrides strict = rpp::load_overrides(dir, &error);
  CHECK(strict.size() == 1);
  CHECK(error.empty());
  fs::remove_all(dir);
}

static void test_state_roundtrip() {
  fs::path dir = make_tmp();
  auto path = dir / "state.toml";
  rpp::UiState st;
  st.repo = "spark";
  st.codename = "trixie";
  st.component = "main";
  st.tab = 2;
  st.show_unchanged = true;
  std::string err;
  CHECK(rpp::save_state(st, path, &err));
  CHECK(fs::exists(path));
  auto load = rpp::load_state(path);
  CHECK(load.repo == "spark");
  CHECK(load.codename == "trixie");
  CHECK(load.component == "main");
  CHECK(load.tab == 2);
  CHECK(load.show_unchanged);
  // missing file is not an error
  auto none = rpp::load_state(dir / "absent.toml");
  CHECK(none.repo.empty());
  fs::remove_all(dir);
}

static void test_package_sets() {
  rpp::Artifacts a;
  a.dir = "/tmp/sets";
  rpp::DscInfo d1;
  d1.path = "/tmp/sets/foo_1.0-1.dsc";
  d1.fields["Source"] = "foo";
  d1.fields["Version"] = "1.0-1";
  rpp::DscInfo d2;
  d2.path = "/tmp/sets/bar_2.0-1.dsc";
  d2.fields["Source"] = "bar";
  d2.fields["Version"] = "2.0-1";
  a.dscs = {d1, d2};

  rpp::DebInfo b1;
  b1.path = "/tmp/sets/foo_1.0-1_amd64.deb";
  b1.package = "foo";
  b1.version = "1.0-1";
  b1.arch = "amd64";
  b1.source = "foo";
  rpp::DebInfo b2;
  b2.path = "/tmp/sets/foo_1.0-1_arm64.deb";
  b2.package = "foo";
  b2.version = "1.0-1";
  b2.arch = "arm64";
  b2.source = "foo";
  rpp::DebInfo b3;
  b3.path = "/tmp/sets/foo_2.0-1_amd64.deb";
  b3.package = "foo";
  b3.version = "2.0-1";
  b3.arch = "amd64";
  b3.source = "foo";
  a.debs = {b1, b2, b3};
  a.scene = rpp::Scene::Both;

  auto sets = rpp::group_artifacts(a);
  CHECK(sets.size() == 3);  // bar 2.0, foo 1.0, foo 2.0
  // Select only the first set (sorted by source, then version -> bar first).
  std::vector<bool> sel(sets.size(), false);
  sel[0] = true;
  auto only = rpp::select_artifacts(a, sets, sel);
  CHECK(only.dscs.size() == 1);
  CHECK(rpp::dsc_source_name(only.dscs[0]) == "bar");
  CHECK(only.debs.empty());
  CHECK(only.scene == rpp::Scene::SourceOnly);

  // Select foo 1.0: two binaries, no source.  Metadata is dropped because the
  // selection is a subset.
  a.buildinfos.push_back("/tmp/sets/foo_1.0-1_amd64.buildinfo");
  sel.assign(sets.size(), false);
  for (std::size_t i = 0; i < sets.size(); ++i) {
    if (sets[i].source == "foo" && sets[i].version == "1.0-1") sel[i] = true;
  }
  auto foo10 = rpp::select_artifacts(a, sets, sel);
  CHECK(foo10.debs.size() == 2);
  CHECK(foo10.dscs.size() == 1);
  CHECK(foo10.buildinfos.empty());
  CHECK(foo10.scene == rpp::Scene::Both);

  // Everything selected keeps the metadata.
  sel.assign(sets.size(), true);
  auto everything = rpp::select_artifacts(a, sets, sel);
  CHECK(everything.buildinfos.size() == 1);
  CHECK(everything.dscs.size() == 2);
  CHECK(everything.debs.size() == 3);
}

static void test_nested_scan() {
  fs::path dir = make_tmp();
  fs::create_directories(dir / "extensions" / "forum");
  fs::create_directories(dir / "source");
  write_file(dir / "source" / "foo_1.0-1.dsc", "Source: foo\nVersion: 1.0-1\n");
  write_file(dir / "source" / "foo_1.0-1_source.changes", "Format: 1.8\n");
  write_file(dir / "extensions" / "forum" / "foo_1.0-1_amd64.deb", "not really a deb");
  write_file(dir / "extensions" / "forum" / "foo_1.0-1_arm64.deb", "not really a deb");

  // Depth 3 reaches source/ and extensions/<id>/.
  auto deep = rpp::scan_dir(dir, 3);
  CHECK(deep.dscs.size() == 1);
  CHECK(deep.debs.size() == 2);
  CHECK(deep.changes.size() == 1);

  // Depth 1 only looks at the top level.
  auto flat = rpp::scan_dir(dir, 1);
  CHECK(flat.dscs.empty());
  CHECK(flat.debs.empty());

  // With a .changes the snapshot is flattened: .dsc, .changes and every .deb
  // end up next to each other so `reprepro include` can resolve them.
  auto st = rpp::stage_artifacts(deep, dir / "stage");
  CHECK(st.ok);
  CHECK(fs::exists(st.dir / "foo_1.0-1.dsc"));
  CHECK(fs::exists(st.dir / "foo_1.0-1_source.changes"));
  CHECK(fs::exists(st.dir / "foo_1.0-1_amd64.deb"));
  CHECK(fs::exists(st.dir / "foo_1.0-1_arm64.deb"));
  rpp::cleanup_stage(st.dir);

  fs::remove_all(dir);
}

static void test_scan_skips_rejected() {
  fs::path dir = make_tmp();
  write_file(dir / "hello_1.0-1.dsc", "Source: hello\nVersion: 1.0-1\n");
  fs::create_directories(dir / "rejected");
  write_file(dir / "rejected" / "hello_1.0-1.dsc", "Source: hello\nVersion: 1.0-1\n");

  // The quarantine directory created by apply_fixes() must not be rescanned.
  auto art = rpp::scan_dir(dir, 3);
  CHECK(art.dscs.size() == 1);
  CHECK(art.dscs.front().path.parent_path() == dir);

  // A directory that merely happens to be called rejected deeper down is a
  // normal package directory and must still be scanned.
  fs::create_directories(dir / "nested" / "rejected");
  write_file(dir / "nested" / "rejected" / "hello_2.0-1.dsc", "Source: hello\nVersion: 2.0-1\n");
  art = rpp::scan_dir(dir, 3);
  CHECK(art.dscs.size() == 2);

  fs::remove_all(dir);
}

static void test_stage_snapshot() {
  fs::path dir = make_tmp();
  write_file(dir / "foo_1.0-1.dsc", "Source: foo\nVersion: 1.0-1\n");
  write_file(dir / "foo_1.0.orig.tar.xz", "tarball");
  write_file(dir / "foo_1.0-1_amd64.deb", "not really a deb");

  rpp::Artifacts a;
  a.dir = dir;
  rpp::DscInfo d;
  d.path = dir / "foo_1.0-1.dsc";
  d.fields["Source"] = "foo";
  d.fields["Version"] = "1.0-1";
  d.files.push_back(rpp::FileEntry{"foo_1.0.orig.tar.xz", 7, {}, {}});
  a.dscs = {d};
  rpp::DebInfo b;
  b.path = dir / "foo_1.0-1_amd64.deb";
  b.package = "foo";
  b.version = "1.0-1";
  b.arch = "amd64";
  a.debs = {b};
  a.scene = rpp::Scene::Both;

  auto st = rpp::stage_artifacts(a, dir / "stage");
  CHECK(st.ok);
  CHECK(fs::exists(st.dir / "foo_1.0-1.dsc"));
  CHECK(fs::exists(st.dir / "foo_1.0.orig.tar.xz"));
  CHECK(fs::exists(st.dir / "foo_1.0-1_amd64.deb"));
  CHECK(st.art.dir == st.dir);
  CHECK(st.art.dscs.size() == 1 && st.art.dscs[0].path.parent_path() == st.dir);
  CHECK(st.art.debs.size() == 1 && st.art.debs[0].path.parent_path() == st.dir);

  // Mutating the staging copy must not affect the source.
  write_file(st.dir / "foo_1.0-1.dsc", "changed");
  std::ifstream in(dir / "foo_1.0-1.dsc");
  std::string line;
  std::getline(in, line);
  CHECK(line == "Source: foo");

  rpp::cleanup_stage(st.dir);
  CHECK(!fs::exists(st.dir));
  fs::remove_all(dir);
}

static void test_stage_changes_ignores_unrelated_names() {
  fs::path dir = make_tmp();
  fs::create_directories(dir / "archive-1" / "sq_1.5.1-1_amd64");
  fs::create_directories(dir / "archive-2" / "sq_1.5.1-1_arm64");
  // Release bundles may carry one helper file per package directory.  These
  // are not referenced by the .changes and must not be flattened into the
  // staging directory (they used to trigger a bogus name conflict).
  write_file(dir / "archive-1" / "sq_1.5.1-1_amd64" / "changelog", "log\n");
  write_file(dir / "archive-2" / "sq_1.5.1-1_arm64" / "changelog", "log\n");
  auto deb1 = dir / "archive-1" / "sq_1.5.1-1_amd64" / "sq_1.5.1-1_amd64.deb";
  auto deb2 = dir / "archive-2" / "sq_1.5.1-1_arm64" / "sq_1.5.1-1_arm64.deb";
  write_file(deb1, "deb1");
  write_file(deb2, "deb2");
  auto changes = dir / "sq_1.5.1-1_multi.changes";
  write_file(changes,
             "Format: 1.8\n"
             "Source: sq\n"
             "Version: 1.5.1-1\n"
             "Distribution: unstable\n"
             "Files:\n"
             " 0123456789abcdef 4 misc optional sq_1.5.1-1_amd64.deb\n"
             " 0123456789abcdef 4 misc optional sq_1.5.1-1_arm64.deb\n");

  rpp::Artifacts a;
  a.dir = dir;
  a.changes = {changes};
  // .changes Files lines carry section/priority before the filename; both
  // formats must resolve to the real basename.
  auto parsed = rpp::parse_dsc(changes);
  CHECK(parsed.files.size() == 2);
  CHECK(parsed.files[0].name == "sq_1.5.1-1_amd64.deb");
  CHECK(parsed.files[1].name == "sq_1.5.1-1_arm64.deb");
  rpp::DebInfo one;
  one.path = deb1;
  one.package = "sq";
  one.version = "1.5.1-1";
  one.arch = "amd64";
  rpp::DebInfo two = one;
  two.path = deb2;
  two.arch = "arm64";
  a.debs = {one, two};

  auto st = rpp::stage_artifacts(a, dir / "stage");
  CHECK(st.ok);
  CHECK(fs::exists(st.dir / "sq_1.5.1-1_multi.changes"));
  CHECK(fs::exists(st.dir / "sq_1.5.1-1_amd64.deb"));
  CHECK(fs::exists(st.dir / "sq_1.5.1-1_arm64.deb"));
  CHECK(!fs::exists(st.dir / "changelog"));

  rpp::cleanup_stage(st.dir);
  fs::remove_all(dir);
}

static void test_version_compare() {
  using rpp::deb_version_compare;
  CHECK(deb_version_compare("1.0", "1.1") < 0);
  CHECK(deb_version_compare("1.1", "1.0") > 0);
  CHECK(deb_version_compare("1.0", "1.0") == 0);
  CHECK(deb_version_compare("1.0~rc1", "1.0") < 0);
  CHECK(deb_version_compare("1.0~~", "1.0~") < 0);
  CHECK(deb_version_compare("1:1.0", "2.0") > 0);
  CHECK(deb_version_compare("1.0-1", "1.0-2") < 0);
  CHECK(deb_version_compare("1.0-1~bpo1", "1.0-1") < 0);
  CHECK(deb_version_compare("1.8.10-1", "1.8.9-1") > 0);
  CHECK(deb_version_compare("2.0", "2.0-0") == 0);
}

static void test_i18n() {
  rpp::set_lang(rpp::Lang::ZhCN);
  CHECK(rpp::tr("scan.scene.both").find(".deb") != std::string::npos);
  rpp::set_lang(rpp::Lang::EnUS);
  CHECK(rpp::tr("scan.scene.both").find(".deb") != std::string::npos);
  bool ok = false;
  CHECK(rpp::parse_lang("zh-CN", &ok) == rpp::Lang::ZhCN && ok);
  CHECK(rpp::parse_lang("en-US", &ok) == rpp::Lang::EnUS && ok);
  rpp::parse_lang("xx", &ok);
  CHECK(!ok);
  rpp::set_lang(rpp::Lang::ZhCN);
  CHECK(rpp::human_size(1024) == "1.0 KiB");
  CHECK(rpp::strip_source_version("ccid (1.0-1)") == "ccid");
}

static void test_smart_status() {
  rpp::Artifacts art;
  rpp::DebInfo deb;
  deb.package = "hello";
  deb.version = "1.1-1";
  deb.arch = "amd64";
  art.debs.push_back(deb);
  rpp::PackageSet set;
  set.source = "hello";
  set.version = "1.1-1";
  set.debs = {0};

  rpp::RepoState st;
  st.ok = true;
  st.index["hello|amd64"] = "1.0-1";
  std::string repo_version;
  CHECK(rpp::classify_set(st, art, set, {"amd64"}, &repo_version) ==
        rpp::SetStatus::Upgrade);
  CHECK(repo_version == "1.0-1");
  st.index["hello|amd64"] = "1.1-1";
  CHECK(rpp::classify_set(st, art, set, {"amd64"}) == rpp::SetStatus::Same);
  st.index["hello|amd64"] = "1.2-1";
  CHECK(rpp::classify_set(st, art, set, {"amd64"}) == rpp::SetStatus::Downgrade);
  st.index.clear();
  CHECK(rpp::classify_set(st, art, set, {"amd64"}) == rpp::SetStatus::New);
  st.ok = false;
  CHECK(rpp::classify_set(st, art, set, {"amd64"}) == rpp::SetStatus::New);

  // Architecture-independent packages match any enabled binary architecture.
  art.debs[0].arch = "all";
  st.ok = true;
  st.index["hello|arm64"] = "1.0-1";
  CHECK(rpp::classify_set(st, art, set, {"amd64", "arm64"}) == rpp::SetStatus::Upgrade);

  CHECK(rpp::set_status_key(rpp::SetStatus::Upgrade) == "upgrade");
  CHECK(rpp::set_status_key(rpp::SetStatus::New) == "new");

  rpp::Repo repo;
  repo.architectures = {"amd64"};
  rpp::Distribution dist;
  CHECK(rpp::target_archs_for(repo, nullptr) == std::vector<std::string>{"amd64"});
  dist.architectures = {"arm64", "source"};
  CHECK(rpp::target_archs_for(repo, &dist) ==
        (std::vector<std::string>{"arm64", "source"}));
}

static void test_target_inference() {
  fs::path dir = make_tmp();
  write_file(dir / "repo" / "conf" / "distributions",
             "Codename: trixie\n"
             "Suite: stable\n"
             "Components: main\n"
             "Architectures: amd64 source\n"
             "\n"
             "Codename: bookworm\n"
             "Components: main\n"
             "Architectures: amd64 source\n");

  rpp::Config cfg;
  rpp::Repo repo;
  repo.name = "r";
  repo.base = dir / "repo";
  repo.component = "main";
  cfg.repos.push_back(repo);
  cfg.default_repo = "r";
  rpp::Artifacts art;

  // Two equally plausible codenames: do not silently pick one.
  auto inf = rpp::infer_targets(cfg, art);
  CHECK(inf.candidates.size() == 2);
  CHECK(inf.best == 0);
  CHECK(inf.ambiguous);

  // The previous selection breaks the tie.
  rpp::UiState prev;
  prev.repo = "r";
  prev.codename = "bookworm";
  prev.component = "main";
  inf = rpp::infer_targets(cfg, art, &prev);
  CHECK(!inf.ambiguous);
  CHECK(inf.candidates.front().codename == "bookworm");

  // Distribution: in .changes overrides the previous selection.
  auto changes = dir / "hello_1.0-1_amd64.changes";
  write_file(changes,
             "Format: 1.8\n"
             "Source: hello\n"
             "Distribution: trixie\n");
  art.changes.push_back(changes);
  inf = rpp::infer_targets(cfg, art, &prev);
  CHECK(!inf.ambiguous);
  CHECK(inf.candidates.front().codename == "trixie");

  fs::remove_all(dir);
}

static void test_default_set_selection() {
  auto set = [](const std::string& src, const std::string& ver) {
    rpp::PackageSet s;
    s.source = src;
    s.version = ver;
    return s;
  };
  std::vector<rpp::PackageSet> sets = {
      set("alpha", "1.0-1"),
      set("alpha", "2.0-1"),
      set("beta", "1.0-1"),
      set("alpha", "1:0.9-1"),
  };
  std::vector<rpp::SetStatus> status = {
      rpp::SetStatus::New, rpp::SetStatus::New, rpp::SetStatus::Upgrade, rpp::SetStatus::New};
  auto sel = rpp::default_set_selection(sets, status);
  CHECK(sel.size() == 4);
  CHECK(!sel[0]);  // superseded by alpha 1:0.9-1 (epoch wins)
  CHECK(!sel[1]);  // superseded by alpha 1:0.9-1
  CHECK(sel[2]);
  CHECK(sel[3]);  // epoch 1: sorts after 2.0-1

  // Existing/downgrade sets are never selected by default.
  status = {rpp::SetStatus::Same, rpp::SetStatus::Downgrade, rpp::SetStatus::Downgrade,
            rpp::SetStatus::Same};
  sel = rpp::default_set_selection(sets, status);
  for (bool s : sel) CHECK(!s);

  // A single new version is selected without touching unrelated sources.
  sets = {set("alpha", "1.0-1"), set("beta", "1.0-1")};
  status = {rpp::SetStatus::New, rpp::SetStatus::Same};
  sel = rpp::default_set_selection(sets, status);
  CHECK(sel[0]);
  CHECK(!sel[1]);
}

static void test_smart_fixes() {
  // Assertions below check the move/refusal log messages, which follow the
  // active interface language.
  rpp::set_lang(rpp::Lang::EnUS);
  fs::path dir = make_tmp();
  fs::create_directories(dir / "a");
  fs::create_directories(dir / "b");
  write_file(dir / "a" / "hello_1.0-1.dsc", "Source: hello\nVersion: 1.0-1\n");
  write_file(dir / "b" / "hello_1.0-1.dsc", "Source: hello\nVersion: 1.0-1\n");

  rpp::Artifacts art;
  rpp::DscInfo d1;
  d1.path = dir / "a" / "hello_1.0-1.dsc";
  d1.fields["Source"] = "hello";
  d1.fields["Version"] = "1.0-1";
  rpp::DscInfo d2 = d1;
  d2.path = dir / "b" / "hello_1.0-1.dsc";
  art.dscs = {d1, d2};

  rpp::Overrides overrides;
  auto fixes = rpp::suggest_fixes(art, overrides, dir);
  CHECK(fixes.size() == 1);
  CHECK(fixes.front().kind == "dedup_dsc");
  CHECK(fixes.front().path == d1.path || fixes.front().path == d2.path);

  std::string log = rpp::apply_fixes(fixes, dir);
  CHECK(log.find("moved") != std::string::npos);
  CHECK(!fs::exists(fixes.front().path));
  CHECK(fs::exists(dir / "rejected" / "hello_1.0-1.dsc"));

  // A suggestion pointing outside the upload root is refused.
  fs::path outside = dir.parent_path() / (dir.filename().string() + "-outside.dsc");
  write_file(outside, "Source: hello\nVersion: 2.0-1\n");
  rpp::FixSuggestion bad;
  bad.kind = "dedup_dsc";
  bad.path = outside;
  log = rpp::apply_fixes({bad}, dir);
  CHECK(log.find("outside upload directory") != std::string::npos);
  CHECK(fs::exists(outside));
  fs::remove(outside);

  // Duplicate binaries are only offered when no .changes drives the upload.
  fs::create_directories(dir / "x");
  fs::create_directories(dir / "y");
  auto deb1 = dir / "x" / "hello_1.0-1_amd64.deb";
  auto deb2 = dir / "y" / "hello_1.0-1_amd64.deb";
  write_file(deb1, "different build");
  write_file(deb2, "another build");
  rpp::DebInfo i1;
  i1.path = deb1;
  i1.package = "hello";
  i1.version = "1.0-1";
  i1.arch = "amd64";
  rpp::DebInfo i2 = i1;
  i2.path = deb2;
  art = rpp::Artifacts{};
  art.debs = {i1, i2};
  art.dir = dir;
  fixes = rpp::suggest_fixes(art, overrides, dir);
  std::size_t dedup_bin = 0;
  for (const auto& f : fixes) {
    if (f.kind != "dedup_deb") continue;
    ++dedup_bin;
    // Different contents: the operator must choose, so leave it unchecked.
    CHECK(!f.selected);
  }
  CHECK(dedup_bin == 1);

  // Identical copies are unambiguously safe and pre-checked.
  write_file(deb2, "different build");
  fixes = rpp::suggest_fixes(art, overrides, dir);
  dedup_bin = 0;
  for (const auto& f : fixes) {
    if (f.kind != "dedup_deb") continue;
    ++dedup_bin;
    CHECK(f.selected);
  }
  CHECK(dedup_bin == 1);
  log = rpp::apply_fixes(fixes, dir);
  CHECK(log.find("moved") != std::string::npos);

  // A .changes upload must never be split by binary de-duplication.
  write_file(dir / "hello_1.0-1_amd64.changes", "Format: 1.8\n");
  art.changes.push_back(dir / "hello_1.0-1_amd64.changes");
  fixes = rpp::suggest_fixes(art, overrides, dir);
  for (const auto& f : fixes) CHECK(f.kind != "dedup_deb");

  fs::remove_all(dir);
  rpp::set_lang(rpp::Lang::ZhCN);
}

static void test_sync_source_lines() {
  rpp::SyncJob job;
  job.uri = "http://mirror.example/debian/";
  job.suite = "sid";
  job.components = {"main", "contrib"};

  auto lines = rpp::sync_source_lines(job, false);
  CHECK(lines.size() == 1);
  CHECK(lines[0] == "deb http://mirror.example/debian sid main contrib");

  lines = rpp::sync_source_lines(job, true);
  CHECK(lines.size() == 2);
  CHECK(lines[1] == "deb-src http://mirror.example/debian sid main contrib");

  // A keyring restricts the source to that key.
  job.keyring = "/etc/apt/keyrings/extra.gpg";
  lines = rpp::sync_source_lines(job, false);
  CHECK(lines.size() == 1);
  CHECK(lines[0] ==
        "deb [signed-by=/etc/apt/keyrings/extra.gpg] http://mirror.example/debian sid main contrib");

  // trusted = true opts out of signature checking by explicit request.
  job.keyring.clear();
  job.trusted = true;
  lines = rpp::sync_source_lines(job, false);
  CHECK(lines.size() == 1);
  CHECK(lines[0] == "deb [trusted=yes] http://mirror.example/debian sid main contrib");

  // No trust attribute at all leaves apt's normal signature rules in place.
  job.trusted = false;
  lines = rpp::sync_source_lines(job, false);
  CHECK(lines.size() == 1);
  CHECK(lines[0].find('[') == std::string::npos);
}

#if RPP_HAS_WEB
static void make_tar(const fs::path& path, const std::string& name,
                     const std::string& content, mode_t type = AE_IFREG,
                     const std::string& link = "") {
  struct archive* a = archive_write_new();
  archive_write_set_format_pax_restricted(a);
  archive_write_open_filename(a, path.c_str());
  struct archive_entry* e = archive_entry_new();
  archive_entry_set_pathname(e, name.c_str());
  archive_entry_set_filetype(e, type);
  archive_entry_set_perm(e, 0644);
  if (!link.empty()) archive_entry_set_symlink(e, link.c_str());
  if (type == AE_IFREG) {
    archive_entry_set_size(e, static_cast<la_int64_t>(content.size()));
    archive_write_header(a, e);
    archive_write_data(a, content.data(), content.size());
  } else {
    archive_write_header(a, e);
  }
  archive_entry_free(e);
  archive_write_close(a);
  archive_write_free(a);
}

static std::string read_all(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

static void test_archive_extract() {
  fs::path dir = make_tmp();
  rpp::ExtractLimits limits;

  // Nested archives are expanded one level when requested, and left alone when
  // nested_depth is zero.
  auto inner = dir / "inner.tar";
  make_tar(inner, "nested.txt", "nested\n");
  auto outer = dir / "outer.tar";
  make_tar(outer, "inner.tar", read_all(inner));
  auto u = rpp::unpack_archives({outer}, dir / "unpack", limits, 1);
  CHECK(u.ok);
  CHECK(fs::exists(dir / "unpack" / "archive-1" / "inner.tar.d" / "nested.txt"));
  auto u0 = rpp::unpack_archives({outer}, dir / "unpack0", limits, 0);
  CHECK(u0.ok);
  CHECK(fs::exists(dir / "unpack0" / "archive-1" / "inner.tar"));
  CHECK(!fs::exists(dir / "unpack0" / "archive-1" / "inner.tar.d"));

  auto good = dir / "good.tar";
  make_tar(good, "pkg-1.0/README", "hello\n");
  CHECK(rpp::is_supported_archive(good));
  auto dest = dir / "out";
  auto r = rpp::extract_archive(good, dest, limits);
  CHECK(r.ok);
  CHECK(r.files == 1);
  CHECK(fs::exists(dest / "pkg-1.0" / "README"));

  // Path traversal is rejected and nothing is written outside `dest`.
  auto evil = dir / "evil.tar";
  make_tar(evil, "../evil.txt", "x");
  auto out2 = dir / "out2";
  r = rpp::extract_archive(evil, out2, limits);
  CHECK(!r.ok);
  CHECK(!fs::exists(dir / "evil.txt"));

  // Absolute paths are rejected too.
  auto abs = dir / "abs.tar";
  std::string abs_target = (dir / "absolute-target").string();
  make_tar(abs, abs_target, "x");
  r = rpp::extract_archive(abs, dir / "out3", limits);
  CHECK(!r.ok);
  CHECK(!fs::exists(abs_target));

  // Symlinks are never materialized (they could point outside the sandbox).
  auto link = dir / "link.tar";
  make_tar(link, "passwd", "", AE_IFLNK, "/etc/passwd");
  r = rpp::extract_archive(link, dir / "out4", limits);
  CHECK(!r.ok);
  CHECK(!fs::exists(dir / "out4" / "passwd"));

  // Size limit is enforced.
  auto big = dir / "big.tar";
  make_tar(big, "big.bin", std::string(4096, 'x'));
  rpp::ExtractLimits tiny;
  tiny.max_bytes = 100;
  r = rpp::extract_archive(big, dir / "out5", tiny);
  CHECK(!r.ok);

  // Loose Debian artifacts are copied as-is instead of being unpacked, and an
  // unknown non-archive file is still rejected.
  auto bundle = dir / "bundle";
  fs::create_directories(bundle);
  write_file(bundle / "hello_1.0-1.dsc", "dsc\n");
  write_file(bundle / "hello_1.0.orig.tar.xz", "not really an archive\n");
  auto lu = rpp::unpack_archives({bundle / "hello_1.0-1.dsc", bundle / "hello_1.0.orig.tar.xz"},
                                 dir / "loose", limits, 0);
  CHECK(lu.ok);
  CHECK(read_all(dir / "loose" / "hello_1.0-1.dsc") == "dsc\n");
  CHECK(fs::exists(dir / "loose" / "hello_1.0.orig.tar.xz"));
  auto bad = bundle / "not-an-archive.bin";
  write_file(bad, "x");
  auto bu = rpp::unpack_archives({bad}, dir / "bad", limits, 0);
  CHECK(!bu.ok);

  // Debian source tarballs are not treated as upload containers.
  CHECK(rpp::is_debian_source_tarball("hello_1.0.orig.tar.xz"));
  CHECK(rpp::is_debian_source_tarball("hello_1.0-1.debian.tar.xz"));
  CHECK(!rpp::is_debian_source_tarball("upload.tar.gz"));

  fs::remove_all(dir);
}

static void test_json() {
  using rpp::web::Json;
  Json v;
  std::string err;
  CHECK(Json::parse(R"({"a":1,"b":[true,false,null,"x\n\u4f60\u597d"],"c":1.5})", &v, &err));
  CHECK(v.is_object());
  CHECK(v.find("a") && v.find("a")->as_int() == 1);
  CHECK(v.find("b") && v.find("b")->is_array() && v.find("b")->size() == 4);
  CHECK(v.find("b")->as_array()[0].as_bool());
  CHECK(!v.find("b")->as_array()[1].as_bool());
  CHECK(v.find("b")->as_array()[2].is_null());
  CHECK(v.find("b")->as_array()[3].as_string() == "x\n你好");
  CHECK(v.find("c") && v.find("c")->is_number());

  // Round trip escapes and nested containers.
  Json o = Json::object();
  o["text"] = Json::string("quote \" slash \\ line\n");
  o["n"] = Json::integer(-42);
  o["arr"] = Json::array();
  o["arr"].push_back(Json::boolean(true));
  std::string dumped = o.dump();
  Json back;
  CHECK(Json::parse(dumped, &back, &err));
  CHECK(back.find("text") && back.find("text")->as_string() == "quote \" slash \\ line\n");
  CHECK(back.find("n") && back.find("n")->as_int() == -42);
  CHECK(back.find("arr") && back.find("arr")->as_array()[0].as_bool());

  // Malformed inputs are rejected rather than silently truncated.
  CHECK(!Json::parse("", &v, &err));
  CHECK(!Json::parse("{", &v, &err));
  CHECK(!Json::parse("{\"a\":1,}", &v, &err));
  CHECK(!Json::parse("{\"a\":1,\"a\":2}", &v, &err));
  CHECK(!Json::parse("[1,2] trailing", &v, &err));
  CHECK(!Json::parse("01", &v, &err));
  CHECK(!Json::parse("\"unterminated", &v, &err));
  CHECK(!Json::parse("[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[[1]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]]", &v, &err));
}
#endif

int main() {
  // Keep the metadata cache out of the user's real cache directory.
  std::string cache = std::string("/tmp/rpp-test-cache-") + std::to_string(::getpid());
  setenv("RPP_RELEASE_CACHE", cache.c_str(), 1);
  test_dsc_parse();
  test_reprepro_conf();
  test_policy_defaults();
  test_config_roundtrip();
  test_minimal_repo_config();
  test_diff();
  test_folding();
  test_checks();
  test_overrides();
  test_state_roundtrip();
  test_package_sets();
  test_nested_scan();
  test_scan_skips_rejected();
  test_stage_snapshot();
  test_stage_changes_ignores_unrelated_names();
  test_version_compare();
  test_i18n();
  test_smart_status();
  test_target_inference();
  test_default_set_selection();
  test_sync_source_lines();
  test_smart_fixes();
#if RPP_HAS_WEB
  test_archive_extract();
  test_json();
#endif
  std::error_code ec;
  fs::remove_all(cache, ec);
  if (g_fail) {
    std::cerr << g_fail << " test(s) failed\n";
    return 1;
  }
  std::cout << "all tests passed\n";
  return 0;
}
