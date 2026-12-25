#include "client/config.hpp"

#include <cstdlib>
#include <filesystem>
#include <toml++/toml.hpp>

#include "client/messages.hpp"

namespace rpp::client {
namespace {

std::string env_value(const char* name) {
  const char* v = std::getenv(name);
  return v ? std::string(v) : std::string{};
}

std::string expand_tilde(const std::string& path) {
  if (path.size() >= 1 && path[0] == '~' && (path.size() == 1 || path[1] == '/')) {
    std::string home = env_value("HOME");
    if (!home.empty()) return home + path.substr(1);
  }
  return path;
}

}  // namespace

std::string default_client_config_path() {
  std::string xdg = env_value("XDG_CONFIG_HOME");
  std::filesystem::path base =
      xdg.empty() ? std::filesystem::path(expand_tilde("~/.config")) : std::filesystem::path(xdg);
  return (base / "rpp-release-tool" / "client.toml").string();
}

bool load_client_config(const std::string& explicit_path, ClientConfig* out) {
  if (!out) return false;
  ClientConfig cfg;
  cfg.server = "http://127.0.0.1:8787";

  std::string path = explicit_path;
  if (path.empty()) {
    std::string env_path = env_value("RPP_RELEASE_CLIENT_CONFIG");
    if (!env_path.empty()) path = expand_tilde(env_path);
    else path = default_client_config_path();
  } else {
    path = expand_tilde(path);
  }
  cfg.path = path;

  std::error_code ec;
  bool exists = std::filesystem::exists(path, ec);
  if (!exists) {
    if (!explicit_path.empty() || !env_value("RPP_RELEASE_CLIENT_CONFIG").empty()) {
      cfg.error = ctrf("c.cfg.not_found", path);
      if (out) *out = std::move(cfg);
      return false;
    }
    if (out) *out = std::move(cfg);
    return true;
  }

  try {
    toml::table tbl = toml::parse_file(path);
    const toml::table* section = &tbl;
    if (const toml::table* client = tbl["client"].as_table()) section = client;
    if (auto v = (*section)["server"].value<std::string>()) cfg.server = *v;
    else if (auto top = tbl["server"].value<std::string>()) cfg.server = *top;
    if (auto v = (*section)["language"].value<std::string>()) cfg.language = *v;
    else if (auto top = tbl["language"].value<std::string>()) cfg.language = *top;
    if (auto v = (*section)["notify"].value<bool>()) cfg.notify = *v;
    if (auto v = (*section)["show_unchanged"].value<bool>()) cfg.show_unchanged = *v;
    cfg.loaded = true;
    if (out) *out = std::move(cfg);
    return true;
  } catch (const toml::parse_error& e) {
    cfg.error = ctrf("c.cfg.parse", path, std::string(e.description()));
    if (out) *out = std::move(cfg);
    return false;
  } catch (const std::exception& e) {
    cfg.error = ctrf("c.cfg.read", path, e.what());
    if (out) *out = std::move(cfg);
    return false;
  }
}

}  // namespace rpp::client
