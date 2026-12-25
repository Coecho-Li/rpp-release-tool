#pragma once

#include <string>

namespace rpp::client {

struct ClientConfig {
  std::string server;
  std::string language = "auto";
  bool notify = true;
  bool show_unchanged = false;

  std::string path;
  bool loaded = false;
  std::string error;
};

// Default path: ${XDG_CONFIG_HOME:-~/.config}/rpp-release-tool/client.toml
std::string default_client_config_path();

// Loads the optional client TOML file.  An explicitly requested file must
// exist; the default file may be missing.  Returns false on parse/IO errors.
bool load_client_config(const std::string& explicit_path, ClientConfig* out);

}  // namespace rpp::client
