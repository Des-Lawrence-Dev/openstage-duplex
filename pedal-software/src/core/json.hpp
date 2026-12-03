#pragma once
// Small dependency-free JSON value, parser and writer. Used for presets,
// neural model files and the screen layout format. Not for the audio thread.

#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace pedal {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Json() = default;
  Json(bool v) : type_(Type::Bool), bool_(v) {}
  Json(int v) : type_(Type::Number), num_(v) {}
  Json(double v) : type_(Type::Number), num_(v) {}
  Json(const char* v) : type_(Type::String), str_(v) {}
  Json(std::string v) : type_(Type::String), str_(std::move(v)) {}

  static Json array() { Json j; j.type_ = Type::Array; return j; }
  static Json object() { Json j; j.type_ = Type::Object; return j; }

  Type type() const { return type_; }
  bool isNull() const { return type_ == Type::Null; }
  bool isBool() const { return type_ == Type::Bool; }
  bool isNumber() const { return type_ == Type::Number; }
  bool isString() const { return type_ == Type::String; }
  bool isArray() const { return type_ == Type::Array; }
  bool isObject() const { return type_ == Type::Object; }

  bool asBool(bool def = false) const { return type_ == Type::Bool ? bool_ : def; }
  double asNumber(double def = 0.0) const { return type_ == Type::Number ? num_ : def; }
  int asInt(int def = 0) const { return type_ == Type::Number ? static_cast<int>(std::lround(num_)) : def; }
  std::string asString(const std::string& def = "") const { return type_ == Type::String ? str_ : def; }

  size_t size() const {
    return type_ == Type::Array ? arr_.size() : (type_ == Type::Object ? obj_.size() : 0);
  }
  const Json& at(size_t i) const { return i < arr_.size() ? arr_[i] : nullRef(); }
  const std::vector<Json>& items() const { return arr_; }
  const std::map<std::string, Json>& members() const { return obj_; }

  bool has(const std::string& key) const { return type_ == Type::Object && obj_.count(key) > 0; }
  const Json& operator[](const std::string& key) const {
    if (type_ != Type::Object) return nullRef();
    auto it = obj_.find(key);
    return it == obj_.end() ? nullRef() : it->second;
  }

  void push(Json v) { type_ = Type::Array; arr_.push_back(std::move(v)); }
  void set(const std::string& key, Json v) { type_ = Type::Object; obj_[key] = std::move(v); }

  static Json parse(const std::string& text);  // throws std::runtime_error
  std::string dump(int indent = -1) const;

 private:
  static const Json& nullRef() {
    static const Json n;
    return n;
  }
  void dumpTo(std::string& out, int indent, int level) const;

  Type type_ = Type::Null;
  bool bool_ = false;
  double num_ = 0.0;
  std::string str_;
  std::vector<Json> arr_;
  std::map<std::string, Json> obj_;
};

}  // namespace pedal
