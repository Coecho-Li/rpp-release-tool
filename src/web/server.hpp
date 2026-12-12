#pragma once

#include <filesystem>
#include <ostream>
#include <string>

#include "model.hpp"

namespace rpp {

// Start the optional browser UI.  `listen_override` accepts host:port or
// unix:/path and overrides config `[web].listen`; systemd socket activation
// takes precedence when LISTEN_FDS is present.
int run_web(const Config& cfg, const fs::path& cfg_path, const std::string& listen_override);

// Ready-to-paste systemd units: the service plus a TCP and a Unix socket
// variant.  Activate one socket unit only.
void print_systemd(std::ostream& os, const Config& cfg, const fs::path& cfg_path = {});

// Minimal nginx reverse-proxy snippet; only the upload body size is specific.
void print_nginx(std::ostream& os, const Config& cfg);

}  // namespace rpp
