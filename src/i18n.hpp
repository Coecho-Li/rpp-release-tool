#pragma once

#include <format>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace rpp {

// A BCP 47-ish language tag stored in lower-case hyphenated form ("zh-cn",
// "en-us", "de").  Keeping the type as a value object lets existing code that
// compares against Lang::ZhCN / Lang::EnUS keep working while Weblate can add
// po/<lang>.po catalogs without code changes.
struct Lang {
  std::string code;

  Lang() = default;
  explicit Lang(std::string value) : code(std::move(value)) {}

  bool operator==(const Lang& other) const { return code == other.code; }
  bool operator!=(const Lang& other) const { return code != other.code; }

  static const Lang ZhCN;
  static const Lang EnUS;
};

Lang detect_lang();
Lang parse_lang(const std::string& s, bool* ok = nullptr);
std::string lang_code(Lang l);
std::string lang_label(Lang l);

void set_lang(Lang l);
Lang current_lang();

// "auto" followed by every language backed by a po/<lang>.po catalog.
std::vector<std::string> supported_language_codes();

std::string tr(std::string_view key);
const char* trc(std::string_view key);
// Same as tr(), but for an explicit language instead of the process-wide one.
// The browser UI uses this so concurrent requests can pick their own language.
std::string tr_lang(std::string_view key, Lang l);

// trf("key {}", value) -> translated text with std::format placeholders.
template <typename... Args>
std::string trf(std::string_view key, const Args&... args);

template <typename... Args>
std::string trf_lang(std::string_view key, Lang l, const Args&... args);

}  // namespace rpp

namespace rpp {
template <typename... Args>
std::string trf(std::string_view key, const Args&... args) {
  return std::vformat(tr(key), std::make_format_args(args...));
}
template <typename... Args>
std::string trf_lang(std::string_view key, Lang l, const Args&... args) {
  return std::vformat(tr_lang(key, l), std::make_format_args(args...));
}
}  // namespace rpp
