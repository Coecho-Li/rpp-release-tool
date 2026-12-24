#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace rpp::web {

// Small self-contained JSON value used by the /api/v1 endpoints.  The project
// deliberately avoids another dependency; the parser is strict (no comments,
// no trailing commas, duplicate object keys rejected) and bounded in depth.
class Json {
 public:
  enum class Type { Null, Bool, Int, Double, String, Array, Object };
  using Array = std::vector<Json>;
  using Object = std::map<std::string, Json>;

  Json() = default;

  static Json boolean(bool v);
  static Json integer(std::int64_t v);
  static Json uinteger(std::uint64_t v);
  static Json number(double v);
  static Json string(std::string v);
  static Json array(Array v = {});
  static Json object(Object v = {});

  static bool parse(std::string_view text, Json* out, std::string* error = nullptr,
                    int max_depth = 64);

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_int() const { return type_ == Type::Int; }
  bool is_number() const { return type_ == Type::Int || type_ == Type::Double; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  bool as_bool(bool fallback = false) const { return is_bool() ? bool_ : fallback; }
  std::int64_t as_int(std::int64_t fallback = 0) const;
  double as_double(double fallback = 0.0) const;
  const std::string& as_string() const;
  const Array& as_array() const;
  Array& as_array();
  const Object& as_object() const;
  Object& as_object();

  // Object member access; operator[] creates a null member when missing.
  Json& operator[](const std::string& key);
  const Json* find(std::string_view key) const;
  bool contains(std::string_view key) const;

  void push_back(Json v);
  std::size_t size() const;

  std::string dump() const;

 private:
  void dump_to(std::string& out) const;
  Type type_ = Type::Null;
  bool bool_ = false;
  std::int64_t int_ = 0;
  double double_ = 0.0;
  std::string str_;
  Array arr_;
  Object obj_;
};

}  // namespace rpp::web
