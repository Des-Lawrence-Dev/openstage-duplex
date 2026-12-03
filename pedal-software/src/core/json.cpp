#include "core/json.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace pedal {
namespace {

struct Parser {
  const std::string& s;
  size_t i = 0;
  int depth = 0;

  explicit Parser(const std::string& text) : s(text) {}

  [[noreturn]] void fail(const char* msg) const {
    throw std::runtime_error(std::string("JSON parse error at offset ") + std::to_string(i) + ": " + msg);
  }

  void ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\r' || s[i] == '\t')) ++i;
  }

  bool lit(const char* t) {
    const size_t n = std::strlen(t);
    if (s.compare(i, n, t) == 0) {
      i += n;
      return true;
    }
    return false;
  }

  Json value() {
    ws();
    if (i >= s.size()) fail("unexpected end of input");
    if (++depth > 64) fail("nesting too deep");
    Json r;
    const char c = s[i];
    if (c == '{') {
      r = object();
    } else if (c == '[') {
      r = array();
    } else if (c == '"') {
      r = Json(str());
    } else if (c == 't') {
      if (!lit("true")) fail("bad literal");
      r = Json(true);
    } else if (c == 'f') {
      if (!lit("false")) fail("bad literal");
      r = Json(false);
    } else if (c == 'n') {
      if (!lit("null")) fail("bad literal");
    } else {
      r = number();
    }
    --depth;
    return r;
  }

  Json object() {
    ++i;  // {
    Json o = Json::object();
    ws();
    if (i < s.size() && s[i] == '}') {
      ++i;
      return o;
    }
    for (;;) {
      ws();
      if (i >= s.size() || s[i] != '"') fail("expected string key");
      std::string k = str();
      ws();
      if (i >= s.size() || s[i] != ':') fail("expected ':'");
      ++i;
      o.set(k, value());
      ws();
      if (i >= s.size()) fail("unterminated object");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == '}') {
        ++i;
        return o;
      }
      fail("expected ',' or '}'");
    }
  }

  Json array() {
    ++i;  // [
    Json a = Json::array();
    ws();
    if (i < s.size() && s[i] == ']') {
      ++i;
      return a;
    }
    for (;;) {
      a.push(value());
      ws();
      if (i >= s.size()) fail("unterminated array");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == ']') {
        ++i;
        return a;
      }
      fail("expected ',' or ']'");
    }
  }

  unsigned hex4() {
    if (i + 4 > s.size()) fail("bad \\u escape");
    unsigned v = 0;
    for (int k = 0; k < 4; ++k) {
      const char c = s[i++];
      v <<= 4;
      if (c >= '0' && c <= '9') v |= static_cast<unsigned>(c - '0');
      else if (c >= 'a' && c <= 'f') v |= static_cast<unsigned>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F') v |= static_cast<unsigned>(c - 'A' + 10);
      else fail("bad hex digit");
    }
    return v;
  }

  static void utf8(std::string& out, unsigned cp) {
    if (cp < 0x80) {
      out += static_cast<char>(cp);
    } else if (cp < 0x800) {
      out += static_cast<char>(0xC0 | (cp >> 6));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
      out += static_cast<char>(0xE0 | (cp >> 12));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (cp >> 18));
      out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (cp & 0x3F));
    }
  }

  std::string str() {
    ++i;  // opening quote
    std::string out;
    for (;;) {
      if (i >= s.size()) fail("unterminated string");
      const char c = s[i++];
      if (c == '"') return out;
      if (static_cast<unsigned char>(c) < 0x20) fail("control character in string");
      if (c != '\\') {
        out += c;
        continue;
      }
      if (i >= s.size()) fail("bad escape");
      const char e = s[i++];
      switch (e) {
        case '"': out += '"'; break;
        case '\\': out += '\\'; break;
        case '/': out += '/'; break;
        case 'b': out += '\b'; break;
        case 'f': out += '\f'; break;
        case 'n': out += '\n'; break;
        case 'r': out += '\r'; break;
        case 't': out += '\t'; break;
        case 'u': {
          unsigned cp = hex4();
          if (cp >= 0xD800 && cp < 0xDC00 && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
            i += 2;
            const unsigned lo = hex4();
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
          }
          utf8(out, cp);
          break;
        }
        default: fail("unknown escape");
      }
    }
  }

  Json number() {
    if (!(s[i] == '-' || (s[i] >= '0' && s[i] <= '9'))) fail("unexpected character");
    const char* begin = s.c_str() + i;
    char* end = nullptr;
    const double v = std::strtod(begin, &end);
    if (end == begin) fail("bad number");
    i += static_cast<size_t>(end - begin);
    return Json(v);
  }
};

void dumpString(std::string& out, const std::string& s) {
  out += '"';
  for (const unsigned char c : s) {
    switch (c) {
      case '"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", c);
          out += b;
        } else {
          out += static_cast<char>(c);
        }
    }
  }
  out += '"';
}

}  // namespace

Json Json::parse(const std::string& text) {
  Parser p(text);
  Json v = p.value();
  p.ws();
  if (p.i != text.size()) p.fail("trailing characters after value");
  return v;
}

void Json::dumpTo(std::string& out, int indent, int level) const {
  const bool pretty = indent >= 0;
  auto newline = [&](int lvl) {
    if (!pretty) return;
    out += '\n';
    out.append(static_cast<size_t>(lvl * indent), ' ');
  };
  switch (type_) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_ ? "true" : "false"; break;
    case Type::Number: {
      char b[40];
      if (std::floor(num_) == num_ && std::fabs(num_) < 1e15) {
        std::snprintf(b, sizeof b, "%.0f", num_);
      } else {
        // Shortest representation that parses back to exactly the same double.
        for (int prec = 15; prec <= 17; ++prec) {
          std::snprintf(b, sizeof b, "%.*g", prec, num_);
          if (std::strtod(b, nullptr) == num_) break;
        }
      }
      out += b;
      break;
    }
    case Type::String: dumpString(out, str_); break;
    case Type::Array:
      out += '[';
      for (size_t k = 0; k < arr_.size(); ++k) {
        if (k) out += ',';
        newline(level + 1);
        arr_[k].dumpTo(out, indent, level + 1);
      }
      if (!arr_.empty()) newline(level);
      out += ']';
      break;
    case Type::Object: {
      out += '{';
      bool first = true;
      for (const auto& kv : obj_) {
        if (!first) out += ',';
        first = false;
        newline(level + 1);
        dumpString(out, kv.first);
        out += pretty ? ": " : ":";
        kv.second.dumpTo(out, indent, level + 1);
      }
      if (!obj_.empty()) newline(level);
      out += '}';
      break;
    }
  }
}

std::string Json::dump(int indent) const {
  std::string out;
  dumpTo(out, indent, 0);
  return out;
}

}  // namespace pedal
