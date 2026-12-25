#pragma once

#include <format>
#include <string>

namespace rpp::client {

// client_tr uses rpp::current_lang() (set from --lang, client.toml or the
// process locale) so every rpp-client message can follow the same language.
std::string ctr(std::string_view key);
std::string ctr_lang(std::string_view key, bool zh);

template <typename... Args>
std::string ctrf(std::string_view key, const Args&... args) {
  return std::vformat(ctr(key), std::make_format_args(args...));
}

template <typename... Args>
std::string ctrf_lang(std::string_view key, bool zh, const Args&... args) {
  return std::vformat(ctr_lang(key, zh), std::make_format_args(args...));
}

}  // namespace rpp::client

