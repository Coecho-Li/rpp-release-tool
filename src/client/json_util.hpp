#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "web/json.hpp"

namespace rpp::client {

inline const web::Json* jfield(const web::Json& obj, std::string_view key) {
  return obj.find(key);
}

inline std::string jstr(const web::Json& obj, std::string_view key,
                        std::string fallback = {}) {
  const web::Json* v = obj.find(key);
  return v && v->is_string() ? v->as_string() : std::move(fallback);
}

inline bool jbool(const web::Json& obj, std::string_view key, bool fallback = false) {
  const web::Json* v = obj.find(key);
  return v && v->is_bool() ? v->as_bool() : fallback;
}

inline std::int64_t jint(const web::Json& obj, std::string_view key,
                         std::int64_t fallback = 0) {
  const web::Json* v = obj.find(key);
  return v && v->is_number() ? v->as_int() : fallback;
}

inline std::uint64_t juint(const web::Json& obj, std::string_view key,
                           std::uint64_t fallback = 0) {
  const web::Json* v = obj.find(key);
  if (!v || !v->is_number()) return fallback;
  double d = v->as_double();
  if (d < 0) return fallback;
  return static_cast<std::uint64_t>(d);
}

inline std::vector<std::string> jstrs(const web::Json& obj, std::string_view key) {
  std::vector<std::string> out;
  const web::Json* v = obj.find(key);
  if (!v || !v->is_array()) return out;
  for (const auto& item : v->as_array()) {
    if (item.is_string()) out.push_back(item.as_string());
  }
  return out;
}

inline std::string join(const std::vector<std::string>& values, const std::string& sep) {
  std::string out;
  for (std::size_t i = 0; i < values.size(); ++i) {
    if (i) out += sep;
    out += values[i];
  }
  return out;
}

}  // namespace rpp::client
