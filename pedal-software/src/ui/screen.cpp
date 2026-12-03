#include "ui/screen.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace pedal {

namespace {
const Color kBg(12, 15, 19), kPanel(23, 28, 35), kPanel2(33, 40, 50), kText(232, 236, 241), kDim(125, 134, 147), kLine(52, 60, 72);
const Color kAccent(38, 198, 190), kGreen(76, 217, 100), kAmber(255, 193, 7), kRed(239, 83, 80);

// ------------------------------------------------------------------ state helpers

std::string numText(double v, int decimals = -1) {
  char b[48];
  if (decimals < 0) decimals = std::fabs(v - std::round(v)) < 1e-9 ? 0 : 1;
  std::snprintf(b, sizeof b, "%.*f", decimals, v);
  return b;
}

std::string jsonText(const Json& v, int decimals = -1) {
  if (v.isString()) return v.asString();
  if (v.isNumber()) return numText(v.asNumber(), decimals);
  if (v.isBool()) return v.asBool() ? "on" : "off";
  return "";
}

double num(const StateBus& bus, const std::string& key, double def = 0.0) { return bus.get(key).asNumber(def); }

// ------------------------------------------------------------------ expressions

struct Val {
  enum T { Null, Bool, Num, Str } t = Null;
  bool b = false;
  double n = 0;
  std::string s;
  static Val ofBool(bool v) { Val r; r.t = Bool; r.b = v; return r; }
  static Val ofNum(double v) { Val r; r.t = Num; r.n = v; return r; }
  static Val ofStr(const std::string& v) { Val r; r.t = Str; r.s = v; return r; }
  bool truthy() const { return t == Bool ? b : t == Num ? n != 0 : t == Str ? !s.empty() : false; }
  std::string str() const { return t == Str ? s : t == Num ? numText(n) : t == Bool ? (b ? "true" : "false") : ""; }
};

Val fromJson(const Json& j) {
  if (j.isBool()) return Val::ofBool(j.asBool());
  if (j.isNumber()) return Val::ofNum(j.asNumber());
  if (j.isString()) return Val::ofStr(j.asString());
  return Val();
}

// Index of the '}' that closes the '{' at `open` (nested braces count), or npos.
size_t closeBrace(const std::string& t, size_t open) {
  int depth = 0;
  for (size_t i = open; i < t.size(); ++i) {
    if (t[i] == '{') ++depth;
    else if (t[i] == '}' && --depth == 0) return i;
  }
  return std::string::npos;
}

std::string expandTemplateImpl(const std::string& t, const StateBus& bus);

class Parser {
 public:
  Parser(const std::string& s, const StateBus& bus) : s_(s), bus_(bus) {}
  bool run(bool& result, std::string* err) {
    Val v;
    const bool ok = runValue(v, err);
    result = ok && v.truthy();
    return ok;
  }
  bool runValue(Val& out, std::string* err) {
    try {
      out = orExpr();
      ws();
      if (i_ != s_.size()) throw std::runtime_error("unexpected '" + std::string(1, s_[i_]) + "'");
      return true;
    } catch (const std::exception& e) {
      if (err) *err = e.what();
      out = Val();
      return false;
    }
  }

 private:
  void ws() { while (i_ < s_.size() && std::isspace(static_cast<unsigned char>(s_[i_]))) ++i_; }
  bool eat(const char* tok) {
    ws();
    const size_t n = std::char_traits<char>::length(tok);
    if (s_.compare(i_, n, tok) == 0) {
      i_ += n;
      return true;
    }
    return false;
  }
  Val orExpr() {
    Val l = andExpr();
    while (eat("||")) {
      const Val r = andExpr();
      l = Val::ofBool(l.truthy() || r.truthy());
    }
    return l;
  }
  Val andExpr() {
    Val l = cmp();
    while (eat("&&")) {
      const Val r = cmp();
      l = Val::ofBool(l.truthy() && r.truthy());
    }
    return l;
  }
  Val cmp() {
    const Val l = addExpr();
    const char* ops[] = {"==", "!=", "<=", ">=", "<", ">"};
    for (const char* op : ops)
      if (eat(op)) {
        const Val r = addExpr();
        const bool numeric = l.t == Val::Num && r.t == Val::Num;
        int c;
        if (l.t == Val::Null || r.t == Val::Null) {
          const bool eq = l.t == r.t;
          return Val::ofBool(std::string(op) == "==" ? eq : std::string(op) == "!=" ? !eq : false);
        }
        c = numeric ? (l.n < r.n ? -1 : l.n > r.n ? 1 : 0) : l.str().compare(r.str());
        const std::string o = op;
        return Val::ofBool(o == "==" ? c == 0 : o == "!=" ? c != 0 : o == "<" ? c < 0 : o == "<=" ? c <= 0 : o == ">" ? c > 0 : c >= 0);
      }
    return l;
  }
  Val addExpr() {
    Val l = mulExpr();
    for (;;) {
      ws();
      if (i_ >= s_.size()) return l;
      const char op = s_[i_];
      if (op != '+' && op != '-') return l;
      ++i_;
      const Val r = mulExpr();
      if (op == '+' && (l.t == Val::Str || r.t == Val::Str)) l = Val::ofStr(l.str() + r.str());
      else l = Val::ofNum(op == '+' ? l.n + r.n : l.n - r.n);
    }
  }
  Val mulExpr() {
    Val l = unary();
    for (;;) {
      ws();
      if (i_ >= s_.size()) return l;
      const char op = s_[i_];
      if (op != '*' && op != '/' && op != '%') return l;
      ++i_;
      const Val r = unary();
      if (op == '*') l = Val::ofNum(l.n * r.n);
      else {
        if (r.n == 0) throw std::runtime_error("division by zero");
        l = Val::ofNum(op == '/' ? l.n / r.n : std::fmod(l.n, r.n));
      }
    }
  }
  Val unary() {
    ws();
    if (i_ < s_.size() && s_[i_] == '!' && !(i_ + 1 < s_.size() && s_[i_ + 1] == '=')) {
      ++i_;
      return Val::ofBool(!unary().truthy());
    }
    if (i_ < s_.size() && s_[i_] == '-' && !(i_ + 1 < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_ + 1])))) {
      ++i_;
      return Val::ofNum(-unary().n);
    }
    return primary();
  }
  Val call(const std::string& fn) {
    std::vector<Val> a;
    if (!eat(")")) {
      for (;;) {
        a.push_back(orExpr());
        if (eat(")")) break;
        if (!eat(",")) throw std::runtime_error("missing , or ) in " + fn + "()");
      }
    }
    auto need = [&](size_t lo, size_t hi) {
      if (a.size() < lo || a.size() > hi) throw std::runtime_error(fn + "() takes " + std::to_string(lo) + (lo == hi ? "" : "-" + std::to_string(hi)) + " argument(s)");
    };
    if (fn == "if") { need(3, 3); return a[0].truthy() ? a[1] : a[2]; }
    if (fn == "min") { need(2, 2); return Val::ofNum(std::min(a[0].n, a[1].n)); }
    if (fn == "max") { need(2, 2); return Val::ofNum(std::max(a[0].n, a[1].n)); }
    if (fn == "abs") { need(1, 1); return Val::ofNum(std::fabs(a[0].n)); }
    if (fn == "clamp") { need(3, 3); return Val::ofNum(std::max(a[1].n, std::min(a[2].n, a[0].n))); }
    if (fn == "round") {
      need(1, 2);
      const double k = a.size() > 1 ? std::pow(10.0, std::max(0.0, std::min(9.0, a[1].n))) : 1.0;
      return Val::ofNum(std::round(a[0].n * k) / k);
    }
    if (fn == "upper" || fn == "lower") {
      need(1, 1);
      std::string v = a[0].str();
      for (auto& c : v) c = static_cast<char>(fn == "upper" ? std::toupper(static_cast<unsigned char>(c)) : std::tolower(static_cast<unsigned char>(c)));
      return Val::ofStr(v);
    }
    if (fn == "len") { need(1, 1); return Val::ofNum(static_cast<double>(a[0].str().size())); }
    if (fn == "str") {
      need(1, 2);
      return Val::ofStr(a[0].t == Val::Num && a.size() > 1 ? numText(a[0].n, static_cast<int>(std::max(0.0, std::min(9.0, a[1].n)))) : a[0].str());
    }
    throw std::runtime_error("unknown function '" + fn + "'");
  }
  Val primary() {
    ws();
    if (i_ >= s_.size()) throw std::runtime_error("unexpected end");
    const char ch = s_[i_];
    if (ch == '(') {
      ++i_;
      const Val v = orExpr();
      if (!eat(")")) throw std::runtime_error("missing )");
      return v;
    }
    if (ch == '\'' || ch == '"') {
      const size_t e = s_.find(ch, i_ + 1);
      if (e == std::string::npos) throw std::runtime_error("unterminated string");
      const std::string v = s_.substr(i_ + 1, e - i_ - 1);
      i_ = e + 1;
      return Val::ofStr(v);
    }
    if (ch == '`') {
      const size_t e = s_.find('`', i_ + 1);
      if (e == std::string::npos) throw std::runtime_error("unterminated key");
      std::string k = s_.substr(i_ + 1, e - i_ - 1);
      i_ = e + 1;
      if (k.find('{') != std::string::npos) k = expandTemplateImpl(k, bus_);  // `node.{ui.node}.bypass`
      return fromJson(bus_.get(k));
    }
    if (std::isdigit(static_cast<unsigned char>(ch)) || (ch == '-' && i_ + 1 < s_.size() && std::isdigit(static_cast<unsigned char>(s_[i_ + 1])))) {
      char* end = nullptr;
      const double v = std::strtod(s_.c_str() + i_, &end);
      i_ = static_cast<size_t>(end - s_.c_str());
      return Val::ofNum(v);
    }
    if (std::isalpha(static_cast<unsigned char>(ch)) || ch == '_') {
      size_t e = i_;
      while (e < s_.size() && (std::isalnum(static_cast<unsigned char>(s_[e])) || s_[e] == '_' || s_[e] == '.' || s_[e] == '#')) ++e;
      const std::string id = s_.substr(i_, e - i_);
      i_ = e;
      if (id == "true") return Val::ofBool(true);
      if (id == "false") return Val::ofBool(false);
      ws();
      if (i_ < s_.size() && s_[i_] == '(' && id.find('.') == std::string::npos) {
        ++i_;
        return call(id);
      }
      return fromJson(bus_.get(id));
    }
    throw std::runtime_error(std::string("unexpected '") + ch + "'");
  }
  const std::string& s_;
  const StateBus& bus_;
  size_t i_ = 0;
};

// ------------------------------------------------------------------ drawing helpers

int sizeIndex(const std::string& s, int def) {
  if (s == "sm") return 0;
  if (s == "md") return 1;
  if (s == "lg") return 2;
  if (s == "xl") return 3;
  return def;
}

void panel(Canvas& c, const Rect& r, const Color& fill = kPanel, const Color* stroke = nullptr) {
  c.fillRoundRect(r.x, r.y, r.w, r.h, 10, fill);
  if (stroke) c.strokeRoundRect(r.x + 0.5f, r.y + 0.5f, r.w - 1, r.h - 1, 10, 1.5f, *stroke);
}

std::vector<std::string> bindList(const Json& cfg) {
  std::vector<std::string> keys;
  const Json& b = cfg["bind"];
  if (b.isString()) keys.push_back(b.asString());
  if (b.isArray())
    for (const auto& k : b.items()) keys.push_back(k.asString());
  return keys;
}

Color levelColor(double db) { return db > -3.0 ? kRed : (db > -12.0 ? kAmber : kGreen); }

void drawMeterBar(Canvas& c, float x, float y, float w, float h, double db, double lo, double hi) {
  const float seg = 7.0f, gap = 2.0f;
  const int n = std::max(4, static_cast<int>((w + gap) / seg));
  const float sw = (w - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
  const double frac = std::max(0.0, std::min(1.0, (db - lo) / (hi - lo)));
  for (int i = 0; i < n; ++i) {
    const double segDb = lo + (hi - lo) * (static_cast<double>(i) + 0.5) / n;
    const bool on = (static_cast<double>(i) + 0.5) / n <= frac;
    const Color col = on ? levelColor(segDb) : kPanel2;
    c.fillRoundRect(x + static_cast<float>(i) * (sw + gap), y, sw, h, 1.5f, col);
  }
}

void drawStateText(Canvas& c, const Rect& r, const std::string& s, int size, const Color& col, Align a, float pad = 0) {
  const float y = r.y + (r.h - static_cast<float>(Canvas::lineHeight(size))) * 0.5f;
  const float x = a == Align::Left ? r.x + pad : (a == Align::Center ? r.x + r.w * 0.5f : r.x + r.w - pad);
  c.text(x, y, s, size, col, a, r.w - 2 * pad);
}

Align alignOf(const Json& cfg, Align def) {
  const std::string a = cfg["align"].asString();
  return a == "center" ? Align::Center : a == "right" ? Align::Right : a == "left" ? Align::Left : def;
}

bool visible(const Widget& w, const StateBus& bus) {
  const std::string v = w.cfg["visible"].asString();
  return v.empty() || evalCondition(v, bus);
}

// scene rows: shared by drawing and hit testing
struct Row {
  Rect r;
  std::string name;
  int index;
};
std::vector<Row> sceneRows(const Rect& r, const StateBus& bus) {
  std::vector<Row> rows;
  const Json names = bus.get("preset.scenes");
  const int n = static_cast<int>(names.size());
  if (n == 0) return rows;
  const float gap = 8.0f;
  const float h = std::min(64.0f, (r.h - gap * static_cast<float>(n - 1)) / static_cast<float>(n));
  for (int i = 0; i < n; ++i) rows.push_back({{r.x, r.y + static_cast<float>(i) * (h + gap), r.w, h}, names.at(static_cast<size_t>(i)).asString(), i});
  return rows;
}

// Colour field: "#rrggbb"/name, or "=expr" evaluated against the bus (result parsed as a colour).
Color colorField(const Json& cfg, const StateBus& bus, const Color& def) {
  const std::string v = cfg["color"].asString();
  if (!v.empty() && v[0] == '=') {
    std::string e;
    const std::string r = evalText(v.substr(1), bus, &e);
    return e.empty() ? Color::parse(r, def) : def;
  }
  return Color::parse(v, def);
}

// ------------------------------------------------------------------ widgets

void drawLabel(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  const int size = sizeIndex(w.cfg["size"].asString(), 1);
  const Color col = colorField(w.cfg, bus, kText);
  drawStateText(c, r, expandTemplate(w.cfg["text"].asString(), bus), size, col, alignOf(w.cfg, Align::Left));
}

void drawStatus(Canvas& c, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const float mid = r.y + (r.h - static_cast<float>(Canvas::lineHeight(1))) * 0.5f;
  c.text(r.x + 16, mid, expandTemplate("{preset.name}", bus), 1, kText, Align::Left, r.w * 0.28f);
  float x = r.x + r.w - 16;
  auto chip = [&](const std::string& txt, const Color& col) {
    const float tw = Canvas::measure(txt, 0);
    c.fillRoundRect(x - tw - 18, r.y + r.h * 0.5f - 11, tw + 18, 22, 11, col.withAlpha(60));
    c.text(x - tw - 9, r.y + r.h * 0.5f - static_cast<float>(Canvas::lineHeight(0)) * 0.5f, txt, 0, col, Align::Left);
    x -= tw + 18 + 8;
  };
  if (bus.get("safe_mode").asBool()) chip("SAFE MODE", kRed);
  const std::string th = bus.get("thermal.state").asString();
  if (bus.has("thermal.temp_c")) chip(numText(num(bus, "thermal.temp_c"), 0) + " C" + (th.empty() || th == "normal" ? "" : " " + th), th == "critical" ? kRed : th == "normal" || th.empty() ? kDim : kAmber);
  const double cpu = num(bus, "cpu.load_pct");
  chip("CPU " + numText(cpu, 0) + "%", cpu > 85 ? kRed : cpu > 65 ? kAmber : kDim);
  if (bus.has("budget.live_pct")) {
    const double b = num(bus, "budget.live_pct");
    chip("BUDGET " + numText(b, 0) + "%", b > 90 ? kRed : b > 70 ? kAmber : kDim);
  }
  chip(bus.get("host.connected").asBool() ? "HOST " + bus.get("host.app").asString() : "NO HOST", bus.get("host.connected").asBool() ? kGreen : kDim);
  const std::string refused = bus.get("budget.refused").asString();
  if (!refused.empty()) c.text(r.x + r.w * 0.30f, mid, refused, 0, kAmber, Align::Left, x - (r.x + r.w * 0.30f) - 10);
}

void drawMeter(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const std::vector<std::string> keys = bindList(w.cfg);
  const double lo = w.cfg["range"].at(0).asNumber(-60), hi = w.cfg["range"].at(1).asNumber(0);
  const std::string label = expandTemplate(w.cfg["label"].asString(), bus);
  const float lw = label.empty() ? 0.0f : 54.0f;
  if (!label.empty()) c.text(r.x + 12, r.y + (r.h - static_cast<float>(Canvas::lineHeight(0))) * 0.5f, label, 0, kDim, Align::Left);
  const int n = std::max<int>(1, static_cast<int>(keys.size()));
  const float inner = r.h - 20;
  const float bh = std::min(14.0f, (inner - 4.0f * static_cast<float>(n - 1)) / static_cast<float>(n));
  const float total = bh * static_cast<float>(n) + 4.0f * static_cast<float>(n - 1);
  float y = r.y + (r.h - total) * 0.5f;
  for (const auto& k : keys) {
    drawMeterBar(c, r.x + 12 + lw, y, r.w - 24 - lw, bh, num(bus, k, -90), lo, hi);
    y += bh + 4;
  }
}

void drawKnobRect(Canvas& c, const Rect& r, const std::string& label, const std::string& key, double lo, double hi, const Color& col, int decimals, const std::string& unit, const StateBus& bus) {
  panel(c, r);
  const double v = num(bus, key, lo);
  const double frac = hi > lo ? std::max(0.0, std::min(1.0, (v - lo) / (hi - lo))) : 0.0;
  const float labelH = static_cast<float>(Canvas::lineHeight(1)) + 6;
  const float d = std::min(r.w - 24, r.h - labelH - 16);
  const float cx = r.x + r.w * 0.5f, cy = r.y + 10 + d * 0.5f, rad = d * 0.5f - 6;
  const float a0 = 2.356194f, a1 = a0 + 4.712389f;  // 135 deg .. 405 deg
  c.arc(cx, cy, rad, 7, a0, a1, kPanel2);
  if (frac > 0.002) c.arc(cx, cy, rad, 7, a0, a0 + static_cast<float>(frac) * (a1 - a0), col);
  const float ang = a0 + static_cast<float>(frac) * (a1 - a0);
  c.line(cx + std::cos(ang) * rad * 0.35f, cy + std::sin(ang) * rad * 0.35f, cx + std::cos(ang) * rad * 0.75f, cy + std::sin(ang) * rad * 0.75f, 3, kText);
  c.text(cx, cy - static_cast<float>(Canvas::lineHeight(0)) * 0.5f + rad * 0.25f, numText(v, decimals) + unit, 0, kDim, Align::Center, d);
  c.text(cx, r.y + r.h - labelH, label, 1, kText, Align::Center, r.w - 12);
}

void drawKnob(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  const std::string key = w.cfg["bind"].asString();
  double lo = w.cfg["range"].at(0).asNumber(0), hi = w.cfg["range"].at(1).asNumber(1);
  if (!w.cfg.has("range") && key.compare(0, 6, "param.") == 0) {
    const Json rg = bus.get("range." + key.substr(6));
    if (rg.isArray()) {
      lo = rg.at(0).asNumber(0);
      hi = rg.at(1).asNumber(1);
    }
  }
  drawKnobRect(c, r, expandTemplate(w.cfg["label"].asString(), bus), key, lo, hi, colorField(w.cfg, bus, kAccent), w.cfg["decimals"].asInt(-1), w.cfg["unit"].asString(), bus);
}

void drawButton(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  const bool lit = evalCondition(w.cfg["lit"].asString(), bus);
  const Color col = colorField(w.cfg, bus, kAccent);
  if (lit) {
    c.fillRoundRect(r.x, r.y, r.w, r.h, 12, col.withAlpha(70));
    c.strokeRoundRect(r.x + 1, r.y + 1, r.w - 2, r.h - 2, 12, 3, col);
  } else {
    c.fillRoundRect(r.x, r.y, r.w, r.h, 12, kPanel2);
    c.strokeRoundRect(r.x + 0.5f, r.y + 0.5f, r.w - 1, r.h - 1, 12, 1.5f, kLine);
  }
  drawStateText(c, r, expandTemplate(w.cfg["label"].asString(), bus), sizeIndex(w.cfg["size"].asString(), 1), lit ? kText : kDim, Align::Center, 10);
}

void drawSceneList(Canvas& c, const Widget& /*w*/, const Rect& r, const StateBus& bus) {
  const int cur = bus.get("scene.index").asInt(-1);
  for (const Row& row : sceneRows(r, bus)) {
    const bool on = row.index == cur;
    if (on) {
      c.fillRoundRect(row.r.x, row.r.y, row.r.w, row.r.h, 12, kAccent.withAlpha(60));
      c.strokeRoundRect(row.r.x + 1, row.r.y + 1, row.r.w - 2, row.r.h - 2, 12, 3, kAccent);
    } else {
      c.fillRoundRect(row.r.x, row.r.y, row.r.w, row.r.h, 12, kPanel2);
      c.strokeRoundRect(row.r.x + 0.5f, row.r.y + 0.5f, row.r.w - 1, row.r.h - 1, 12, 1.5f, kLine);
    }
    c.text(row.r.x + 16, row.r.y + (row.r.h - static_cast<float>(Canvas::lineHeight(2))) * 0.5f, std::to_string(row.index + 1), 2, on ? kAccent : kDim, Align::Left);
    c.text(row.r.x + 52, row.r.y + (row.r.h - static_cast<float>(Canvas::lineHeight(2))) * 0.5f, row.name, 2, on ? kText : kDim, Align::Left, row.r.w - 68);
  }
}

void drawTransport(Canvas& c, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const bool host = bus.get("host.connected").asBool();
  const bool play = host && bus.get("host.transport.playing").asBool(), rec = host && bus.get("host.transport.recording").asBool();
  const float cy = r.y + r.h * 0.5f;
  const float s = std::min(r.h * 0.28f, 18.0f);
  float x = r.x + 20;
  c.fillTriangle(x, cy - s, x, cy + s, x + s * 1.6f, cy, play ? kGreen : kPanel2);
  x += s * 1.6f + 24;
  c.fillCircle(x + s * 0.5f, cy, s * 0.62f, rec ? kRed : kPanel2);
  x += s * 2 + 8;
  if (!host) {
    c.text(x, cy - static_cast<float>(Canvas::lineHeight(1)) * 0.5f, "no host connected", 1, kDim, Align::Left, r.x + r.w - x - 12);
    return;
  }
  const int bar = bus.get("host.transport.bar").asInt(), beat = bus.get("host.transport.beat").asInt();
  c.text(x, cy - static_cast<float>(Canvas::lineHeight(2)) * 0.5f, std::to_string(bar) + "." + std::to_string(beat), 2, kText, Align::Left);
  c.text(r.x + r.w - 16, cy - static_cast<float>(Canvas::lineHeight(1)) * 0.5f, numText(num(bus, "host.transport.bpm"), 0) + " bpm", 1, kDim, Align::Right);
}

void drawTracks(Canvas& c, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const int n = bus.get("host.tracks.count").asInt(0);
  if (n == 0) {
    c.text(r.x + r.w * 0.5f, r.y + (r.h - static_cast<float>(Canvas::lineHeight(1))) * 0.5f, "no backing tracks", 1, kDim, Align::Center);
    return;
  }
  const int first = bus.has("host.track.0.name") ? 0 : 1;
  const float rowH = std::min(44.0f, (r.h - 12) / static_cast<float>(n));
  for (int k = 0; k < n; ++k) {
    const std::string p = "host.track." + std::to_string(first + k) + ".";
    const float y = r.y + 6 + static_cast<float>(k) * rowH;
    const std::string state = bus.get(p + "state").asString();
    const Color col = Color::parse(bus.get(p + "color").asString(), kAccent);
    const bool muted = state == "mute";
    c.fillRoundRect(r.x + 12, y + rowH * 0.5f - 7, 14, 14, 4, muted ? kPanel2 : col);
    c.text(r.x + 36, y + (rowH - static_cast<float>(Canvas::lineHeight(1))) * 0.5f, bus.get(p + "name").asString(), 1, muted ? kDim : kText, Align::Left, r.w * 0.38f);
    const Color sc = state == "solo" ? kAmber : state == "arm" ? kRed : state == "play" ? kGreen : kDim;
    c.text(r.x + r.w * 0.5f, y + (rowH - static_cast<float>(Canvas::lineHeight(0))) * 0.5f, state, 0, sc, Align::Left);
    const double lv = std::max(0.0, std::min(1.0, num(bus, p + "level", 0.0)));
    c.fillRoundRect(r.x + r.w * 0.62f, y + rowH * 0.5f - 4, r.w * 0.34f, 8, 4, kPanel2);
    c.fillRoundRect(r.x + r.w * 0.62f, y + rowH * 0.5f - 4, std::max(8.0, r.w * 0.34 * lv), 8, 4, muted ? kDim : col);
  }
}


// ------------------------------------------------------------------ interactive widgets (nav, list, param_grid, bar, info)

// Template with row context: {i} 0-based index, {n} 1-based, {count}, {item}, {item.field}; anything else is a bus key.
std::string expandRow(const std::string& t, const Json& item, int i, int count, const StateBus& bus) {
  std::string out;
  for (size_t k = 0; k < t.size();) {
    const size_t e = t[k] == '{' ? closeBrace(t, k) : std::string::npos;
    if (e == std::string::npos) {
      out += t[k++];
      continue;
    }
    std::string key = t.substr(k + 1, e - k - 1);
    if (key.size() && key[0] != '=' && key.find('{') != std::string::npos) key = expandRow(key, item, i, count, bus);
    int dec = -1;
    const size_t bar = key.find('|');
    if (bar != std::string::npos) {
      dec = std::atoi(key.c_str() + bar + 1);
      key = key.substr(0, bar);
    }
    Json v;
    if (key == "i") v = Json(i);
    else if (key == "n") v = Json(i + 1);
    else if (key == "count") v = Json(count);
    else if (key == "item") v = item;
    else if (key.compare(0, 5, "item.") == 0) v = item[key.substr(5)];
    else if (!key.empty() && key[0] == '=') {
      std::string ex = key.substr(1);
      out += evalText(ex, bus);
      k = e + 1;
      continue;
    } else v = bus.get(key);
    out += jsonText(v, dec);
    k = e + 1;
  }
  return out;
}

Json expandActionWith(const Json& a, const Json& item, int i, int count, const StateBus& bus) {
  if (a.isString()) return a.asString().find('{') == std::string::npos ? a : Json(expandRow(a.asString(), item, i, count, bus));
  if (a.isObject()) {
    Json o = Json::object();
    for (const auto& kv : a.members()) o.set(kv.first, expandActionWith(kv.second, item, i, count, bus));
    return o;
  }
  return a;
}

Json pageAction(const std::string& id) {
  Json a = Json::object();
  a.set("action", Json("page"));
  a.set("target", Json(id));
  return a;
}

Json setAction(const std::string& key, const Json& v) {
  Json a = Json::object();
  a.set("action", Json("ui_set"));
  a.set("key", Json(key));
  a.set("value", v);
  return a;
}

// ---- nav: a tab bar across the page.
struct NavTab {
  Rect r;
  std::string page, label;
};
std::vector<NavTab> navTabs(const Widget& w, const Rect& r) {
  std::vector<NavTab> tabs;
  const Json& items = w.cfg["items"];
  const int n = static_cast<int>(items.size());
  if (n == 0) return tabs;
  const float gap = 4.0f;
  const float tw = (r.w - gap * static_cast<float>(n - 1)) / static_cast<float>(n);
  for (int i = 0; i < n; ++i)
    tabs.push_back({{r.x + static_cast<float>(i) * (tw + gap), r.y, tw, r.h}, items.at(static_cast<size_t>(i))["page"].asString(), items.at(static_cast<size_t>(i))["label"].asString()});
  return tabs;
}

void drawNav(Canvas& c, const Widget& w, const Rect& r, const std::string& currentPage) {
  const auto tabs = navTabs(w, r);
  int size = 1;
  for (const auto& t : tabs)
    if (Canvas::measure(t.label, 1) > t.r.w - 10) size = 0;
  for (const auto& t : tabs) {
    const bool on = t.page == currentPage;
    if (on) {
      c.fillRoundRect(t.r.x, t.r.y, t.r.w, t.r.h, 10, kAccent.withAlpha(60));
      c.strokeRoundRect(t.r.x + 1, t.r.y + 1, t.r.w - 2, t.r.h - 2, 10, 2.5f, kAccent);
    } else {
      c.fillRoundRect(t.r.x, t.r.y, t.r.w, t.r.h, 10, kPanel);
      c.strokeRoundRect(t.r.x + 0.5f, t.r.y + 0.5f, t.r.w - 1, t.r.h - 1, 10, 1.5f, kLine);
    }
    c.text(t.r.x + t.r.w * 0.5f, t.r.y + (t.r.h - static_cast<float>(Canvas::lineHeight(size))) * 0.5f, t.label, size, on ? kText : kDim, Align::Center, t.r.w - 8);
  }
}

// ---- list: rows from a state-bus array, with scroll arrows, a current row, and an optional toggle pill per row.
struct ListGeom {
  Json items;
  int count = 0, visible = 1, offset = 0, current = -1;
  float rowH = 48, gap = 6;
  Rect rows;      // area holding the rows
  Rect up, down;  // scroll buttons (zero-size when everything fits)
  bool scroll = false;
};

ListGeom listGeom(const Widget& w, const Rect& r, const StateBus& bus) {
  ListGeom g;
  g.items = bus.get(w.cfg["bind"].asString());
  g.count = static_cast<int>(g.items.size());
  g.rowH = static_cast<float>(w.cfg["row_h"].asInt(48));
  g.visible = std::max(1, static_cast<int>((r.h + g.gap) / (g.rowH + g.gap)));
  g.scroll = g.count > g.visible;
  const float armW = g.scroll ? 56.0f : 0.0f;
  g.rows = {r.x, r.y, r.w - (g.scroll ? armW + 8.0f : 0.0f), r.h};
  if (g.scroll) {
    const float bh = std::min(72.0f, (r.h - 8.0f) / 2.0f);
    g.up = {r.x + r.w - armW, r.y, armW, bh};
    g.down = {r.x + r.w - armW, r.y + r.h - bh, armW, bh};
  }
  const std::string ck = w.cfg["current_key"].asString();
  if (!ck.empty()) {
    const std::string field = w.cfg["current_field"].asString();
    const Json cv = bus.get(ck);
    for (int i = 0; i < g.count; ++i) {
      const Json& it = g.items.at(static_cast<size_t>(i));
      if (!field.empty() ? (it[field].isString() && cv.isString() && it[field].asString() == cv.asString()) : (cv.isNumber() && i == cv.asInt() - w.cfg["current_base"].asInt(0))) {
        g.current = i;
        break;
      }
    }
  }
  const int maxOff = std::max(0, g.count - g.visible);
  const std::string sk = "ui.scroll." + w.cfg["id"].asString();
  if (!w.cfg["id"].asString().empty() && bus.has(sk)) g.offset = bus.get(sk).asInt(0);
  else if (g.current >= 0) g.offset = g.current - g.visible / 2;
  g.offset = std::max(0, std::min(maxOff, g.offset));
  return g;
}

Rect listRow(const ListGeom& g, int slot) { return {g.rows.x, g.rows.y + static_cast<float>(slot) * (g.rowH + g.gap), g.rows.w, g.rowH}; }

void drawList(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  const ListGeom g = listGeom(w, r, bus);
  const std::string rowT = w.cfg["row"].asString("{item}"), subT = w.cfg["sub"].asString();
  const bool hasToggle = w.cfg["on_toggle"].isObject();
  const std::string tfield = w.cfg["toggle_field"].asString("on");
  if (g.count == 0) {
    c.text(r.x + r.w * 0.5f, r.y + (r.h - static_cast<float>(Canvas::lineHeight(1))) * 0.5f, w.cfg["empty"].asString("nothing here"), 1, kDim, Align::Center, r.w - 16);
    return;
  }
  for (int slot = 0; slot < g.visible && g.offset + slot < g.count; ++slot) {
    const int i = g.offset + slot;
    const Json& it = g.items.at(static_cast<size_t>(i));
    const Rect rr = listRow(g, slot);
    const bool on = i == g.current;
    if (on) {
      c.fillRoundRect(rr.x, rr.y, rr.w, rr.h, 10, kAccent.withAlpha(60));
      c.strokeRoundRect(rr.x + 1, rr.y + 1, rr.w - 2, rr.h - 2, 10, 2.5f, kAccent);
    } else {
      c.fillRoundRect(rr.x, rr.y, rr.w, rr.h, 10, kPanel);
      c.strokeRoundRect(rr.x + 0.5f, rr.y + 0.5f, rr.w - 1, rr.h - 1, 10, 1.5f, kLine);
    }
    float right = rr.x + rr.w - 12;
    if (hasToggle) {
      const bool active = it[tfield].asBool();
      const float pw = 64;
      const Color col = active ? kGreen : kDim;
      c.fillRoundRect(right - pw, rr.y + rr.h * 0.5f - 14, pw, 28, 14, col.withAlpha(active ? 70 : 40));
      c.strokeRoundRect(right - pw + 0.5f, rr.y + rr.h * 0.5f - 13.5f, pw - 1, 27, 14, 1.5f, col);
      c.text(right - pw * 0.5f, rr.y + (rr.h - static_cast<float>(Canvas::lineHeight(0))) * 0.5f, active ? "ON" : "BYP", 0, col, Align::Center);
      right -= pw + 12;
    }
    if (!subT.empty()) {
      const std::string sub = expandRow(subT, it, i, g.count, bus);
      const float sw = std::min(Canvas::measure(sub, 0), rr.w * 0.35f);
      c.text(right, rr.y + (rr.h - static_cast<float>(Canvas::lineHeight(0))) * 0.5f, sub, 0, kDim, Align::Right, sw);
      right -= sw + 12;
    }
    const std::string txt = expandRow(rowT, it, i, g.count, bus);
    const int size = rr.h >= 44 ? 1 : 0;
    c.text(rr.x + 16, rr.y + (rr.h - static_cast<float>(Canvas::lineHeight(size))) * 0.5f, txt, size, on ? kText : kDim, Align::Left, right - (rr.x + 16));
  }
  if (g.scroll) {
    auto arrow = [&](const Rect& b, bool upward, bool enabled) {
      c.fillRoundRect(b.x, b.y, b.w, b.h, 10, kPanel2);
      c.strokeRoundRect(b.x + 0.5f, b.y + 0.5f, b.w - 1, b.h - 1, 10, 1.5f, kLine);
      const float cx = b.x + b.w * 0.5f, cy = b.y + b.h * 0.5f, s = 11;
      const Color col = enabled ? kText : kLine;
      if (upward) c.fillTriangle(cx - s, cy + s * 0.6f, cx + s, cy + s * 0.6f, cx, cy - s * 0.8f, col);
      else c.fillTriangle(cx - s, cy - s * 0.6f, cx + s, cy - s * 0.6f, cx, cy + s * 0.8f, col);
    };
    arrow(g.up, true, g.offset > 0);
    arrow(g.down, false, g.offset < g.count - g.visible);
    const std::string pos = std::to_string(g.offset + 1) + "-" + std::to_string(std::min(g.count, g.offset + g.visible)) + "/" + std::to_string(g.count);
    c.text(g.up.x + g.up.w * 0.5f, r.y + r.h * 0.5f - static_cast<float>(Canvas::lineHeight(0)) * 0.5f, pos, 0, kDim, Align::Center, g.up.w + 8);
  }
}

bool listHit(const Widget& w, const Rect& r, const StateBus& bus, float x, float y, Json& action) {
  const ListGeom g = listGeom(w, r, bus);
  const std::string id = w.cfg["id"].asString();
  if (g.scroll && !id.empty()) {
    const int maxOff = g.count - g.visible, step = std::max(1, g.visible - 1);
    if (g.up.contains(x, y)) {
      action = setAction("ui.scroll." + id, Json(std::max(0, g.offset - step)));
      return true;
    }
    if (g.down.contains(x, y)) {
      action = setAction("ui.scroll." + id, Json(std::min(maxOff, g.offset + step)));
      return true;
    }
  }
  for (int slot = 0; slot < g.visible && g.offset + slot < g.count; ++slot) {
    const int i = g.offset + slot;
    const Rect rr = listRow(g, slot);
    if (!rr.contains(x, y)) continue;
    const Json& it = g.items.at(static_cast<size_t>(i));
    if (w.cfg["on_toggle"].isObject() && x >= rr.x + rr.w - 12 - 64 - 6) action = expandActionWith(w.cfg["on_toggle"], it, i, g.count, bus);
    else if (w.cfg["on_select"].isObject()) action = expandActionWith(w.cfg["on_select"], it, i, g.count, bus);
    else action = Json::object();
    return true;
  }
  return false;
}

// ---- param_grid: knobs for the parameters of the node named by a bus key (the Edit page).
struct GridKnob {
  Rect r;
  std::string name, key;
  double lo = 0, hi = 1;
};
std::vector<GridKnob> gridKnobs(const Widget& w, const Rect& r, const StateBus& bus) {
  std::vector<GridKnob> out;
  const std::string id = bus.get(w.cfg["node_key"].asString("ui.node")).asString();
  if (id.empty()) return out;
  const Json names = bus.get("node." + id + ".params");
  const int n = std::min(12, static_cast<int>(names.size()));
  if (n == 0) return out;
  const int cols = std::max(1, w.cfg["cols"].asInt(4));
  const int rows = (n + cols - 1) / cols;
  const float gap = 8.0f;
  const float cw = (r.w - gap * static_cast<float>(cols - 1)) / static_cast<float>(cols);
  const float ch = std::min(cw * 1.1f, (r.h - gap * static_cast<float>(rows - 1)) / static_cast<float>(rows));
  for (int i = 0; i < n; ++i) {
    GridKnob k;
    k.name = names.at(static_cast<size_t>(i)).asString();
    k.key = "param." + id + "." + k.name;
    const Json rg = bus.get("range." + id + "." + k.name);
    k.lo = rg.at(0).asNumber(0);
    k.hi = rg.at(1).asNumber(1);
    k.r = {r.x + static_cast<float>(i % cols) * (cw + gap), r.y + static_cast<float>(i / cols) * (ch + gap), cw, ch};
    out.push_back(k);
  }
  return out;
}

void drawParamGrid(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  const auto knobs = gridKnobs(w, r, bus);
  if (knobs.empty()) {
    panel(c, r);
    c.text(r.x + r.w * 0.5f, r.y + (r.h - static_cast<float>(Canvas::lineHeight(1))) * 0.5f, "Pick a block on the Chain page", 1, kDim, Align::Center, r.w - 20);
    return;
  }
  for (const auto& k : knobs) drawKnobRect(c, k.r, k.name, k.key, k.lo, k.hi, kAccent, -1, "", bus);
}

// ---- bar: a labelled horizontal gauge with warn/crit colours.
void drawBar(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const double lo = w.cfg["range"].at(0).asNumber(0), hi = w.cfg["range"].at(1).asNumber(100);
  const double v = num(bus, w.cfg["bind"].asString(), lo);
  const double frac = hi > lo ? std::max(0.0, std::min(1.0, (v - lo) / (hi - lo))) : 0.0;
  const double warn = w.cfg["warn"].asNumber(1e18), crit = w.cfg["crit"].asNumber(1e18);
  const Color col = v >= crit ? kRed : v >= warn ? kAmber : kAccent;
  const std::string label = expandTemplate(w.cfg["label"].asString(), bus);
  const float lh = static_cast<float>(Canvas::lineHeight(0));
  c.text(r.x + 14, r.y + 8, label, 0, kDim, Align::Left, r.w * 0.6f);
  c.text(r.x + r.w - 14, r.y + 8, numText(v, w.cfg["decimals"].asInt(0)) + w.cfg["unit"].asString(), 0, kText, Align::Right);
  const float by = r.y + std::max(8.0f + lh + 6.0f, r.h - 22.0f), bh = std::max(6.0f, std::min(14.0f, r.y + r.h - by - 8.0f));
  c.fillRoundRect(r.x + 14, by, r.w - 28, bh, bh * 0.5f, kPanel2);
  if (frac > 0.003) c.fillRoundRect(r.x + 14, by, std::max(bh, static_cast<float>(frac) * (r.w - 28)), bh, bh * 0.5f, col);
}

// ---- tuner: LED cents strip, note name and string/frequency line. Reads tuner.* from the state bus.
void drawTuner(Canvas& c, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const bool active = bus.get("tuner.active").asBool();
  const bool live = bus.get("tuner.live").asBool();
  const double cents = active ? num(bus, "tuner.cents") : 0.0;
  const bool inTune = bus.get("tuner.in_tune").asBool();
  const int n = 41;  // -50 .. +50 cents in steps of 2.5
  const float pad = 24.0f, gap = 4.0f;
  const float lw = (r.w - 2 * pad - gap * (n - 1)) / n;
  const float ly = r.y + 28.0f, lh = std::max(24.0f, r.h * 0.22f);
  const int hot = static_cast<int>(std::lround(cents / 2.5)) + 20;
  for (int i = 0; i < n; ++i) {
    const double cc = (i - 20) * 2.5;
    const Color base = std::fabs(cc) <= 2.5 ? kGreen : std::fabs(cc) <= 12.5 ? kAmber : kRed;
    const bool lit = active && (i == hot || (i == 20 && inTune));
    const bool near = active && std::abs(i - hot) == 1;
    const float x = r.x + pad + i * (lw + gap);
    const float extra = i == 20 ? 10.0f : 0.0f;
    c.fillRoundRect(x, ly - extra * 0.5f, lw, lh + extra, 3.0f, lit ? base : near ? Color(base.r / 2, base.g / 2, base.b / 2) : kPanel2);
  }
  const float lf = static_cast<float>(Canvas::lineHeight(0));
  c.text(r.x + pad, ly + lh + 14, "FLAT", 0, kDim, Align::Left);
  c.text(r.x + r.w - pad, ly + lh + 14, "SHARP", 0, kDim, Align::Right);
  c.text(r.x + r.w * 0.5f, ly + lh + 14, active ? (cents > 0 ? "+" : "") + numText(cents, 1) + " cents" : "play a note", 0, inTune ? kGreen : kDim, Align::Center);
  const std::string note = active ? bus.get("tuner.note").asString() : "-";
  const Color nc = !active ? kDim : inTune ? kGreen : live ? kText : kDim;
  // The font has no giant size, so draw the note at size 3 into a scratch canvas and enlarge it 3x.
  const int ns = 3, sc = 3;
  const std::string oct = active ? numText(num(bus, "tuner.octave"), 0) : "";
  const float nwSmall = Canvas::measure(note, ns), nhSmall = static_cast<float>(Canvas::lineHeight(ns));
  Canvas tmp(static_cast<int>(nwSmall) + 4, static_cast<int>(nhSmall) + 2, Color(0, 0, 0));
  tmp.text(2, 1, note, ns, Color(255, 255, 255), Align::Left);
  const float bigW = tmp.width() * static_cast<float>(sc), bigH = tmp.height() * static_cast<float>(sc);
  const float octW = oct.empty() ? 0.0f : Canvas::measure(oct, 2) + 10.0f;
  const float avail = r.y + r.h - 20.0f - lf - (ly + lh + 14 + lf + 10);
  const float ny = std::round(ly + lh + 14 + lf + 10 + std::max(0.0f, (avail - bigH) * 0.5f));
  const float nx = std::round(r.x + (r.w - bigW - octW) * 0.5f);
  const auto& px = tmp.rgba();
  for (int yy = 0; yy < tmp.height(); ++yy)
    for (int xx = 0; xx < tmp.width(); ++xx) {
      const int a = px[(static_cast<size_t>(yy) * static_cast<size_t>(tmp.width()) + static_cast<size_t>(xx)) * 4];
      if (a > 16) c.fillRect(nx + static_cast<float>(xx * sc), ny + static_cast<float>(yy * sc), static_cast<float>(sc), static_cast<float>(sc), nc.withAlpha(a));
    }
  if (!oct.empty()) c.text(nx + bigW + 10.0f, ny + bigH - static_cast<float>(Canvas::lineHeight(2)) - 8.0f, oct, 2, kDim, Align::Left);
  const float by = r.y + r.h - lf - 14.0f;
  std::string info = bus.get("tuner.mode_label").asString() + "   A=" + numText(num(bus, "tuner.ref", 440.0), 0) + " Hz";
  if (active) info += "   " + numText(num(bus, "tuner.freq"), 1) + " Hz";
  c.text(r.x + pad, by, info, 0, kDim, Align::Left);
  const int str = active ? bus.get("tuner.string").asInt() : 0;
  if (str > 0) c.text(r.x + r.w - pad, by, "STRING " + std::to_string(str), 0, kAccent, Align::Right);
}

// ---- info: label / value rows in a panel.
void drawInfo(Canvas& c, const Widget& w, const Rect& r, const StateBus& bus) {
  panel(c, r);
  const Json& rows = w.cfg["rows"];
  const int n = static_cast<int>(rows.size());
  if (n == 0) return;
  const float rh = std::min(40.0f, (r.h - 16.0f) / static_cast<float>(n));
  const int size = rh >= 28 ? 1 : 0;
  float y = r.y + 8 + (r.h - 16.0f - rh * static_cast<float>(n)) * 0.5f;
  for (int i = 0; i < n; ++i) {
    const float ty = y + (rh - static_cast<float>(Canvas::lineHeight(size))) * 0.5f;
    c.text(r.x + 16, ty, expandTemplate(rows.at(static_cast<size_t>(i)).at(0).asString(), bus), size, kDim, Align::Left, r.w * 0.42f);
    c.text(r.x + r.w - 16, ty, expandTemplate(rows.at(static_cast<size_t>(i)).at(1).asString(), bus), size, kText, Align::Right, r.w * 0.55f);
    y += rh;
  }
}

}  // namespace

// ------------------------------------------------------------------ public

namespace {
std::string expandTemplateImpl(const std::string& t, const StateBus& bus) {
  std::string out;
  for (size_t i = 0; i < t.size();) {
    if (t[i] == '{') {
      const size_t e = closeBrace(t, i);
      if (e != std::string::npos && i + 1 < t.size() && t[i + 1] == '=') {
        Val v;
        std::string perr;
        const std::string ex = t.substr(i + 2, e - i - 2);
        Parser q(ex, bus);
        out += q.runValue(v, &perr) ? v.str() : "?";
        i = e + 1;
        continue;
      }
      if (e != std::string::npos) {
        std::string key = t.substr(i + 1, e - i - 1);
        if (key.find('{') != std::string::npos) key = expandTemplateImpl(key, bus);
        int dec = -1;
        const size_t bar = key.find('|');
        if (bar != std::string::npos) {
          dec = std::atoi(key.c_str() + bar + 1);
          key = key.substr(0, bar);
        }
        out += jsonText(bus.get(key), dec);
        i = e + 1;
        continue;
      }
    }
    out += t[i++];
  }
  return out;
}
}  // namespace

std::string expandTemplate(const std::string& t, const StateBus& bus) { return expandTemplateImpl(t, bus); }

std::string evalText(const std::string& expr, const StateBus& bus, std::string* err) {
  Val v;
  Parser p(expr, bus);
  return p.runValue(v, err) ? v.str() : std::string();
}

bool evalCondition(const std::string& expr, const StateBus& bus, std::string* err) {
  if (expr.empty()) return false;
  bool r = false;
  Parser p(expr, bus);
  p.run(r, err);
  return r;
}

int Layout::pageIndex(const std::string& id) const {
  for (size_t i = 0; i < pages.size(); ++i)
    if (pages[i].id == id) return static_cast<int>(i);
  return -1;
}

bool Layout::parse(const std::string& text, Layout& out, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = "screen layout: " + m;
    return false;
  };
  Json doc;
  try {
    doc = Json::parse(text);
  } catch (const std::exception& e) {
    return fail(std::string("parse error: ") + e.what());
  }
  if (!doc.isObject()) return fail("must be an object");
  Layout l;
  l.name = doc["name"].asString("screen");
  l.width = doc["size"].at(0).asInt(1024);
  l.height = doc["size"].at(1).asInt(600);
  if (l.width < 64 || l.height < 64 || l.width > 4096 || l.height > 4096) return fail("size must be between 64 and 4096 pixels");
  if (!doc["pages"].isArray() || doc["pages"].size() == 0) return fail("needs a non-empty \"pages\" array");
  static const char* known[] = {"label", "status", "meter", "knob", "button", "scene_list", "transport", "tracks", "strips", "nav", "list", "param_grid", "bar", "info", "tuner"};
  for (const auto& pj : doc["pages"].items()) {
    Page p;
    p.id = pj["id"].asString();
    if (p.id.empty()) return fail("every page needs an \"id\"");
    if (l.pageIndex(p.id) >= 0) return fail("duplicate page id '" + p.id + "'");
    p.takeover = pj["takeover"].asString();
    p.cols = pj["grid"]["cols"].asInt(12);
    p.rows = pj["grid"]["rows"].asInt(6);
    p.gap = pj["grid"]["gap"].asInt(8);
    if (p.cols < 1 || p.rows < 1 || p.cols > 64 || p.rows > 64 || p.gap < 0 || p.gap > 64) return fail("page '" + p.id + "': bad grid");
    for (const auto& wj : pj["widgets"].items()) {
      Widget w;
      w.type = wj["type"].asString();
      bool ok = false;
      for (const char* k : known) ok = ok || w.type == k;
      if (!ok) return fail("page '" + p.id + "': unknown widget type '" + w.type + "'");
      if (!wj["at"].isArray() || wj["at"].size() != 4) return fail("page '" + p.id + "': widget '" + w.type + "' needs \"at\": [col,row,cols,rows]");
      w.col = wj["at"].at(0).asInt();
      w.row = wj["at"].at(1).asInt();
      w.cols = wj["at"].at(2).asInt();
      w.rows = wj["at"].at(3).asInt();
      if (w.col < 0 || w.row < 0 || w.cols < 1 || w.rows < 1 || w.col + w.cols > p.cols || w.row + w.rows > p.rows)
        return fail("page '" + p.id + "': widget '" + w.type + "' does not fit the " + std::to_string(p.cols) + "x" + std::to_string(p.rows) + " grid");
      w.cfg = wj;
      p.widgets.push_back(std::move(w));
    }
    l.pages.push_back(std::move(p));
  }
  out = std::move(l);
  return true;
}

bool Layout::load(const std::string& path, Layout& out, std::string* err) {
  std::ifstream f(path, std::ios::binary);
  if (!f) {
    if (err) *err = "cannot open screen layout '" + path + "'";
    return false;
  }
  std::stringstream ss;
  ss << f.rdbuf();
  return parse(ss.str(), out, err);
}

bool resolveLayout(const std::string& layoutPath, const std::string& presetPath, const std::string& presetScreen, Layout& out, std::string* err) {
  if (!layoutPath.empty()) return Layout::load(layoutPath, out, err);
  if (!presetScreen.empty()) {
    std::string path = presetScreen;
    const size_t slash = presetPath.find_last_of('/');
    if (path[0] != '/' && slash != std::string::npos) path = presetPath.substr(0, slash + 1) + path;
    return Layout::load(path, out, err);
  }
  return Layout::parse(defaultLayoutJson(), out, err);
}

Rect widgetRect(const Page& p, const Widget& w, int width, int height) {
  const float g = static_cast<float>(p.gap);
  const float cw = (static_cast<float>(width) - g * static_cast<float>(p.cols + 1)) / static_cast<float>(p.cols);
  const float rh = (static_cast<float>(height) - g * static_cast<float>(p.rows + 1)) / static_cast<float>(p.rows);
  Rect r;
  r.x = g + static_cast<float>(w.col) * (cw + g);
  r.y = g + static_cast<float>(w.row) * (rh + g);
  r.w = static_cast<float>(w.cols) * cw + static_cast<float>(w.cols - 1) * g;
  r.h = static_cast<float>(w.rows) * rh + static_cast<float>(w.rows - 1) * g;
  return r;
}

void renderStrip(Canvas& c, const StateBus& bus, int n, float x, float y, float w, float h) {
  const std::string p = "fs." + std::to_string(n) + ".";
  const std::string label = bus.get(p + "label").asString();
  const bool lit = bus.get(p + "led").asBool();
  const bool used = !label.empty();
  const Color col = Color::parse(bus.get(p + "color").asString(), kDim);
  c.fillRoundRect(x, y, w, h, 10, kPanel);
  if (lit) {
    c.fillRoundRect(x, y, w, h, 10, col.withAlpha(46));
    c.strokeRoundRect(x + 1, y + 1, w - 2, h - 2, 10, 3, col);
  } else {
    c.strokeRoundRect(x + 0.5f, y + 0.5f, w - 1, h - 1, 10, 1.5f, kLine);
  }
  if (used) c.fillRoundRect(x + 12, y + 10, w - 24, 5, 2.5f, lit ? col : col.mix(kPanel, 0.55f));
  const int size = w >= 150 ? 1 : 0;
  c.text(x + w * 0.5f, y + h * 0.5f - static_cast<float>(Canvas::lineHeight(size)) * 0.5f + 2, used ? label : "FS" + std::to_string(n), size, used ? (lit ? kText : kDim) : kLine, Align::Center, w - 16);
  c.fillCircle(x + w - 16, y + h - 16, 5, lit ? col : kPanel2);
  c.text(x + 12, y + h - 8 - static_cast<float>(Canvas::lineHeight(0)), std::to_string(n), 0, kLine, Align::Left);
}

void renderStripMontage(Canvas& c, const StateBus& bus, int switches) {
  switches = std::max(1, std::min(10, switches));
  const int perRow = switches > 5 ? 5 : switches;
  const int rows = switches > 5 ? 2 : 1;
  const float gap = 8.0f;
  const float w = (static_cast<float>(c.width()) - gap * static_cast<float>(perRow + 1)) / static_cast<float>(perRow);
  const float h = (static_cast<float>(c.height()) - gap * static_cast<float>(rows + 1)) / static_cast<float>(rows);
  for (int i = 0; i < switches; ++i) {
    // top row holds 6..10, bottom row 1..5 (like the unit); a single row is just 1..n
    const int row = rows == 2 ? (i < 5 ? 1 : 0) : 0;
    const int col = i % 5;
    renderStrip(c, bus, i + 1, gap + static_cast<float>(col) * (w + gap), gap + static_cast<float>(row) * (h + gap), w, h);
  }
}

void renderPage(const Layout& l, int pi, const StateBus& bus, Canvas& c) {
  c.clear(kBg);
  if (pi < 0 || pi >= static_cast<int>(l.pages.size())) return;
  const Page& p = l.pages[static_cast<size_t>(pi)];
  for (const Widget& w : p.widgets) {
    if (!visible(w, bus)) continue;
    const Rect r = widgetRect(p, w, c.width(), c.height());
    if (w.type == "label") drawLabel(c, w, r, bus);
    else if (w.type == "status") drawStatus(c, r, bus);
    else if (w.type == "meter") drawMeter(c, w, r, bus);
    else if (w.type == "knob") drawKnob(c, w, r, bus);
    else if (w.type == "button") drawButton(c, w, r, bus);
    else if (w.type == "scene_list") drawSceneList(c, w, r, bus);
    else if (w.type == "transport") drawTransport(c, r, bus);
    else if (w.type == "tracks") drawTracks(c, r, bus);
    else if (w.type == "nav") drawNav(c, w, r, p.id);
    else if (w.type == "list") drawList(c, w, r, bus);
    else if (w.type == "param_grid") drawParamGrid(c, w, r, bus);
    else if (w.type == "bar") drawBar(c, w, r, bus);
    else if (w.type == "info") drawInfo(c, w, r, bus);
    else if (w.type == "tuner") drawTuner(c, r, bus);
    else if (w.type == "strips") {
      const int n = std::max(1, std::min(10, w.cfg["switches"].asInt(10)));
      const int perRow = n > 5 ? 5 : n, rows = n > 5 ? 2 : 1;
      const float g = 8.0f;
      const float sw = (r.w - g * static_cast<float>(perRow - 1)) / static_cast<float>(perRow), sh = (r.h - g * static_cast<float>(rows - 1)) / static_cast<float>(rows);
      for (int i = 0; i < n; ++i) {
        const int row = rows == 2 ? (i < 5 ? 1 : 0) : 0, col = i % 5;
        renderStrip(c, bus, i + 1, r.x + static_cast<float>(col) * (sw + g), r.y + static_cast<float>(row) * (sh + g), sw, sh);
      }
    }
  }
}

TapHit hitTest(const Layout& l, int pi, const StateBus& bus, float x, float y) {
  TapHit hit;
  if (pi < 0 || pi >= static_cast<int>(l.pages.size())) return hit;
  const Page& p = l.pages[static_cast<size_t>(pi)];
  for (auto it = p.widgets.rbegin(); it != p.widgets.rend(); ++it) {  // topmost (last drawn) first
    const Widget& w = *it;
    if (!visible(w, bus)) continue;
    const Rect r = widgetRect(p, w, l.width, l.height);
    if (!r.contains(x, y)) continue;
    if (w.type == "button" && (w.cfg["on_tap"].isObject() || w.cfg["on_hold"].isObject())) {
      hit.hit = true;
      if (w.cfg["on_tap"].isObject()) hit.action = w.cfg["on_tap"];
      hit.hold = w.cfg["on_hold"];
      hit.widget = w.type;
      return hit;
    }
    if (w.type == "nav") {
      for (const NavTab& t : navTabs(w, r))
        if (t.r.contains(x, y)) {
          hit.hit = true;
          hit.action = pageAction(t.page);
          hit.widget = w.type;
          return hit;
        }
    }
    if (w.type == "list") {
      Json a;
      if (listHit(w, r, bus, x, y, a)) {
        hit.hit = true;
        hit.action = a;
        hit.widget = w.type;
        return hit;
      }
    }
    if (w.type == "scene_list") {
      for (const Row& row : sceneRows(r, bus))
        if (row.r.contains(x, y)) {
          hit.hit = true;
          hit.action = Json::object();
          hit.action.set("action", Json("scene"));
          hit.action.set("target", Json(row.name));
          hit.widget = w.type;
          return hit;
        }
    }
    hit.widget = w.type;  // a widget was touched but it does nothing
    return hit;
  }
  return hit;
}

static bool knobRange(const Widget& w, const StateBus& bus, std::string& key, double& lo, double& hi) {
  key = w.cfg["bind"].asString();
  lo = w.cfg["range"].at(0).asNumber(0);
  hi = w.cfg["range"].at(1).asNumber(1);
  if (!w.cfg.has("range") && key.compare(0, 6, "param.") == 0) {
    const Json rg = bus.get("range." + key.substr(6));
    if (rg.isArray()) {
      lo = rg.at(0).asNumber(0);
      hi = rg.at(1).asNumber(1);
    }
  }
  return key.compare(0, 6, "param.") == 0 && hi > lo;
}

KnobHit knobAt(const Layout& l, int pi, const StateBus& bus, float x, float y) {
  KnobHit k;
  if (pi < 0 || pi >= static_cast<int>(l.pages.size())) return k;
  const Page& p = l.pages[static_cast<size_t>(pi)];
  for (auto it = p.widgets.rbegin(); it != p.widgets.rend(); ++it) {
    if (!visible(*it, bus) || !widgetRect(p, *it, l.width, l.height).contains(x, y)) continue;
    if (it->type == "knob") k.hit = knobRange(*it, bus, k.key, k.lo, k.hi);
    if (it->type == "param_grid") {
      const Rect wr = widgetRect(p, *it, l.width, l.height);
      for (const GridKnob& gk : gridKnobs(*it, wr, bus))
        if (gk.r.contains(x, y)) {
          k.hit = true;
          k.key = gk.key;
          k.lo = gk.lo;
          k.hi = gk.hi;
        }
    }
    return k;  // the topmost widget under the finger decides
  }
  return k;
}

int effectivePage(const Layout& l, int page, const StateBus& bus) {
  for (size_t i = 0; i < l.pages.size(); ++i)
    if (!l.pages[i].takeover.empty() && evalCondition(l.pages[i].takeover, bus)) return static_cast<int>(i);
  return page;
}

bool ScreenSession::setPage(const std::string& id) {
  const int i = layout_.pageIndex(id);
  if (i < 0) return false;
  page_ = i;
  publishPage();
  return true;
}

void ScreenSession::publishPage() { bus_.set("ui.page", Json(layout_.pages.empty() ? std::string() : layout_.pages[static_cast<size_t>(page_)].id)); }

// UI-local actions never reach the pedal: page, ui_set {key,value}, ui_step {key,delta,min,max,wrap}.
// Returns true if `a` was one of them (and ran). String fields containing {key} were expanded against the bus first.
bool ScreenSession::runLocal(const Json& a) {
  const std::string act = a["action"].asString();
  if (act == "page") {
    setPage(a["target"].asString());
    return true;
  }
  if (act == "ui_set") {
    const std::string k = a["key"].asString();
    if (k.compare(0, 3, "ui.") == 0) bus_.set(k, a["value"]);  // only the ui.* namespace is writable from a screen
    return true;
  }
  if (act == "ui_step") {
    const std::string k = a["key"].asString();
    if (k.compare(0, 3, "ui.") != 0) return true;
    const double lo = a["min"].asNumber(0), hi = a["max"].asNumber(0), d = a["delta"].asNumber(1);
    double v = bus_.get(k).asNumber(lo) + d;
    if (a["wrap"].asBool()) v = v > hi ? lo : v < lo ? hi : v;
    bus_.set(k, Json(std::max(lo, std::min(hi, v))));
    return true;
  }
  return false;
}

void ScreenSession::prevPage() {
  const int n = static_cast<int>(layout_.pages.size());
  for (int k = 0; k < n; ++k) {  // takeover pages (the tuner) are not part of the swipe cycle
    page_ = (page_ + n - 1) % n;
    if (layout_.pages[static_cast<size_t>(page_)].takeover.empty()) break;
  }
  publishPage();
}

std::vector<Json> ScreenSession::pointer(const PointerEvent& e, int64_t nowMs) {
  std::vector<Gesture> gs;
  gr_.pointer(e, nowMs, gs);
  return handle(gs);
}

std::vector<Json> ScreenSession::tick(int64_t nowMs) {
  std::vector<Gesture> gs;
  gr_.tick(nowMs, gs);
  return handle(gs);
}

std::vector<Json> ScreenSession::handle(const std::vector<Gesture>& gs) {
  std::vector<Json> acts;
  for (const Gesture& g : gs) {
    switch (g.kind) {
      case Gesture::Tap: {
        const Json a = tap(g.x, g.y);
        if (a.isObject()) acts.push_back(a);
        break;
      }
      case Gesture::LongPress: {
        const TapHit h = hitTest(layout_, effectivePage(layout_, page_, bus_), bus_, g.x, g.y);
        if (!h.hold.isObject()) break;
        const Json ha = expandActionWith(h.hold, Json(), 0, 0, bus_);
        if (!runLocal(ha)) acts.push_back(ha);
        break;
      }
      case Gesture::DragStart: {
        const KnobHit k = knobAt(layout_, effectivePage(layout_, page_, bus_), bus_, g.startX, g.startY);
        knobActive_ = k.hit;
        if (k.hit) {
          knobKey_ = k.key;
          knobLo_ = k.lo;
          knobHi_ = k.hi;
          const double v = bus_.get(k.key).asNumber(k.lo);
          knobStartFrac_ = std::max(0.0, std::min(1.0, (v - k.lo) / (k.hi - k.lo)));
        }
        break;
      }
      case Gesture::DragMove:
        if (knobActive_) {
          const double frac = std::max(0.0, std::min(1.0, knobStartFrac_ - static_cast<double>(g.dy) / 220.0));  // up = more
          Json a = Json::object();
          a.set("action", Json("param"));
          a.set("target", Json(knobKey_.substr(6)));
          a.set("amount", Json(frac));
          a.set("from", Json(knobLo_));
          a.set("to", Json(knobHi_));
          acts.push_back(a);
        }
        break;
      case Gesture::DragEnd:
        lastDragKnob_ = knobActive_;
        knobActive_ = false;
        break;
      case Gesture::Swipe:
        if (lastDragKnob_) break;
        if (g.dir == SwipeDir::Left) nextPage();
        else if (g.dir == SwipeDir::Right) prevPage();
        break;
    }
  }
  return acts;
}

void ScreenSession::nextPage() {
  const int n = static_cast<int>(layout_.pages.size());
  for (int k = 0; k < n; ++k) {
    page_ = (page_ + 1) % n;
    if (layout_.pages[static_cast<size_t>(page_)].takeover.empty()) break;
  }
  publishPage();
}

Json ScreenSession::tap(float x, float y) {
  const TapHit h = hitTest(layout_, effectivePage(layout_, page_, bus_), bus_, x, y);
  if (!h.hit || !h.action.isObject() || !h.action.has("action")) return Json();
  const Json a = expandActionWith(h.action, Json(), 0, 0, bus_);
  if (runLocal(a)) return Json();
  return a;
}

std::string defaultLayoutJson() {
  return R"JSON({
 "version": 1,
 "name": "Main",
 "size": [
  1024,
  600
 ],
 "pages": [
  {
   "id": "perform",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      6,
      1
     ],
     "text": "{scene.name}",
     "size": "xl"
    },
    {
     "type": "button",
     "at": [
      6,
      1,
      2,
      1
     ],
     "label": "Tuner",
     "size": "md",
     "on_tap": {
      "action": "tuner",
      "target": "on"
     },
     "color": "amber"
    },
    {
     "type": "label",
     "at": [
      0,
      2,
      6,
      1
     ],
     "text": "{setlist.item}   song {setlist.index} of {setlist.count}",
     "size": "md",
     "color": "grey",
     "visible": "setlist.count > 0"
    },
    {
     "type": "label",
     "at": [
      6,
      2,
      2,
      1
     ],
     "text": "{= round(tempo.bpm) } BPM",
     "size": "md",
     "color": "teal",
     "align": "right",
     "visible": "tempo.bpm > 0"
    },
    {
     "type": "meter",
     "at": [
      8,
      1,
      2,
      2
     ],
     "bind": [
      "meter.out.main_l",
      "meter.out.main_r"
     ],
     "label": "OUT",
     "range": [
      -60,
      0
     ]
    },
    {
     "type": "button",
     "at": [
      10,
      1,
      2,
      1
     ],
     "label": "< Song",
     "size": "md",
     "on_tap": {
      "action": "prev_preset"
     },
     "visible": "setlist.count > 1"
    },
    {
     "type": "button",
     "at": [
      10,
      2,
      2,
      1
     ],
     "label": "Song >",
     "size": "md",
     "on_tap": {
      "action": "next_preset"
     },
     "visible": "setlist.count > 1"
    },
    {
     "type": "strips",
     "at": [
      0,
      3,
      12,
      4
     ],
     "switches": 10
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "library",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      8,
      1
     ],
     "text": "{setlist.name}",
     "size": "lg"
    },
    {
     "type": "list",
     "at": [
      0,
      2,
      8,
      5
     ],
     "id": "lib",
     "bind": "setlist.items",
     "row": "{n}.  {item}",
     "current_key": "setlist.index",
     "current_base": 1,
     "on_select": {
      "action": "goto_preset",
      "target": "{n}"
     },
     "row_h": 52,
     "empty": "No set-list loaded"
    },
    {
     "type": "info",
     "at": [
      8,
      1,
      4,
      3
     ],
     "rows": [
      [
       "Song",
       "{setlist.index} of {setlist.count}"
      ],
      [
       "Preset",
       "{preset.name}"
      ],
      [
       "Compute",
       "{preset.cost_pct|0}% of budget"
      ],
      [
       "Latency",
       "{preset.latency_ms|1} ms"
      ]
     ]
    },
    {
     "type": "button",
     "at": [
      8,
      4,
      2,
      1
     ],
     "label": "< Prev",
     "size": "md",
     "on_tap": {
      "action": "prev_preset"
     }
    },
    {
     "type": "button",
     "at": [
      10,
      4,
      2,
      1
     ],
     "label": "Next >",
     "size": "md",
     "on_tap": {
      "action": "next_preset"
     }
    },
    {
     "type": "label",
     "at": [
      8,
      5,
      4,
      2
     ],
     "text": "{setlist.error}",
     "size": "md",
     "color": "amber",
     "visible": "len(setlist.error) > 0"
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "scenes",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      8,
      1
     ],
     "text": "{preset.name}",
     "size": "lg"
    },
    {
     "type": "list",
     "at": [
      0,
      2,
      8,
      5
     ],
     "id": "scn",
     "bind": "preset.scenes",
     "row": "{n}.  {item}",
     "current_key": "scene.index",
     "current_base": 0,
     "on_select": {
      "action": "scene",
      "target": "{item}"
     },
     "row_h": 56,
     "empty": "This preset has no scenes"
    },
    {
     "type": "info",
     "at": [
      8,
      1,
      4,
      2
     ],
     "rows": [
      [
       "Scene",
       "{scene.index} of {scene.count}"
      ],
      [
       "Name",
       "{scene.name}"
      ]
     ]
    },
    {
     "type": "button",
     "at": [
      8,
      3,
      2,
      1
     ],
     "label": "< Prev",
     "size": "md",
     "on_tap": {
      "action": "prev_scene"
     }
    },
    {
     "type": "button",
     "at": [
      10,
      3,
      2,
      1
     ],
     "label": "Next >",
     "size": "md",
     "on_tap": {
      "action": "next_scene"
     }
    },
    {
     "type": "label",
     "at": [
      8,
      4,
      4,
      1
     ],
     "text": "Tap a scene to recall it.",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "label",
     "at": [
      8,
      5,
      4,
      2
     ],
     "text": "{budget.refused}",
     "size": "md",
     "color": "amber",
     "visible": "len(budget.refused) > 0"
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "chain",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      8,
      1
     ],
     "text": "Signal chain - tap a block to select, tap ON/BYP to switch",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "list",
     "at": [
      0,
      2,
      8,
      5
     ],
     "id": "chain",
     "bind": "chain.nodes",
     "row": "{item.id}",
     "sub": "{item.type}   {item.cost|1}%",
     "current_key": "ui.node",
     "current_field": "id",
     "on_select": {
      "action": "ui_set",
      "key": "ui.node",
      "value": "{item.id}"
     },
     "on_toggle": {
      "action": "toggle_bypass",
      "target": "{item.id}"
     },
     "toggle_field": "on",
     "row_h": 52,
     "empty": "No blocks"
    },
    {
     "type": "info",
     "at": [
      8,
      1,
      4,
      3
     ],
     "rows": [
      [
       "Block",
       "{ui.node}"
      ],
      [
       "Type",
       "{node.{ui.node}.type}"
      ],
      [
       "State",
       "{= if(`node.{ui.node}.bypass`,'bypassed','active')}"
      ],
      [
       "Blocks",
       "{chain.count}"
      ]
     ]
    },
    {
     "type": "button",
     "at": [
      8,
      4,
      4,
      1
     ],
     "label": "Edit this block",
     "size": "md",
     "on_tap": {
      "action": "page",
      "target": "edit"
     },
     "color": "teal"
    },
    {
     "type": "button",
     "at": [
      8,
      5,
      4,
      1
     ],
     "label": "{= if(`node.{ui.node}.bypass`,'Enable','Bypass')}",
     "size": "md",
     "on_tap": {
      "action": "toggle_bypass",
      "target": "{ui.node}"
     },
     "lit": "!`node.{ui.node}.bypass`",
     "color": "green"
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "edit",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      6,
      1
     ],
     "text": "{ui.node}",
     "size": "lg"
    },
    {
     "type": "label",
     "at": [
      6,
      1,
      3,
      1
     ],
     "text": "{node.{ui.node}.type}",
     "size": "md",
     "color": "grey",
     "align": "right"
    },
    {
     "type": "button",
     "at": [
      9,
      1,
      3,
      1
     ],
     "label": "{= if(`node.{ui.node}.bypass`,'Enable','Bypass')}",
     "size": "md",
     "on_tap": {
      "action": "toggle_bypass",
      "target": "{ui.node}"
     },
     "lit": "!`node.{ui.node}.bypass`",
     "color": "green"
    },
    {
     "type": "param_grid",
     "at": [
      0,
      2,
      12,
      5
     ],
     "node_key": "ui.node",
     "cols": 4
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "controls",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      12,
      1
     ],
     "text": "Controls in this preset",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "list",
     "at": [
      0,
      2,
      12,
      5
     ],
     "id": "ctl",
     "bind": "controls.list",
     "row": "{item.src}  -  {item.what}",
     "sub": "{item.on}   {item.label}",
     "row_h": 44,
     "empty": "This preset has no controls"
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "io",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "info",
     "at": [
      0,
      1,
      6,
      4
     ],
     "rows": [
      [
       "Backend",
       "{io.backend}"
      ],
      [
       "Device",
       "{io.device}"
      ],
      [
       "Sample rate",
       "{io.rate|0} Hz"
      ],
      [
       "Buffer",
       "{io.buffer} frames"
      ],
      [
       "Channels",
       "{io.channels}"
      ],
      [
       "Round trip",
       "{io.latency_ms|1} ms"
      ]
     ]
    },
    {
     "type": "meter",
     "at": [
      6,
      1,
      6,
      1
     ],
     "bind": [
      "meter.in.in1",
      "meter.in.in2"
     ],
     "label": "IN",
     "range": [
      -60,
      0
     ]
    },
    {
     "type": "meter",
     "at": [
      6,
      2,
      6,
      1
     ],
     "bind": [
      "meter.out.main_l",
      "meter.out.main_r"
     ],
     "label": "OUT",
     "range": [
      -60,
      0
     ]
    },
    {
     "type": "info",
     "at": [
      6,
      3,
      6,
      2
     ],
     "rows": [
      [
       "Driver xruns",
       "{io.xruns|0}"
      ],
      [
       "Late callbacks",
       "{io.late|0}"
      ],
      [
       "Host underruns",
       "{host.underruns|0}"
      ]
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      5,
      3,
      1
     ],
     "text": "Mode",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "button",
     "at": [
      0,
      6,
      3,
      1
     ],
     "label": "Standalone",
     "size": "md",
     "on_tap": {
      "action": "mode",
      "target": "standalone"
     },
     "lit": "mode == 'standalone'"
    },
    {
     "type": "button",
     "at": [
      3,
      6,
      3,
      1
     ],
     "label": "Interface",
     "size": "md",
     "on_tap": {
      "action": "mode",
      "target": "interface"
     },
     "lit": "mode == 'interface'"
    },
    {
     "type": "button",
     "at": [
      6,
      6,
      3,
      1
     ],
     "label": "Hybrid",
     "size": "md",
     "on_tap": {
      "action": "mode",
      "target": "hybrid"
     },
     "lit": "mode == 'hybrid'"
    },
    {
     "type": "button",
     "at": [
      9,
      6,
      3,
      1
     ],
     "label": "Monitor",
     "size": "md",
     "on_tap": {
      "action": "setting",
      "target": "monitor",
      "value": "toggle"
     },
     "lit": "monitor",
     "color": "green"
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "host",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "info",
     "at": [
      0,
      1,
      6,
      2
     ],
     "rows": [
      [
       "Host",
       "{= if(host.connected, host.app, 'not connected')}"
      ],
      [
       "Protocol",
       "{= if(host.connected, str(host.protocol), '-')}"
      ],
      [
       "Underruns",
       "{host.underruns|0}"
      ]
     ]
    },
    {
     "type": "transport",
     "at": [
      6,
      1,
      6,
      2
     ]
    },
    {
     "type": "tracks",
     "at": [
      0,
      3,
      7,
      4
     ]
    },
    {
     "type": "info",
     "at": [
      7,
      3,
      5,
      4
     ],
     "rows": [
      [
       "Marker",
       "{= if(host.connected, host.marker.name, '-')}"
      ],
      [
       "Marker bar",
       "{= if(host.connected, str(host.marker.bar), '-')}"
      ],
      [
       "Program",
       "{= if(host.connected, host.program.name, '-')}"
      ],
      [
       "Tempo",
       "{= if(host.connected, str(round(host.transport.bpm)) + ' bpm', '-')}"
      ],
      [
       "Position",
       "{= if(host.connected, str(host.transport.bar) + '.' + str(host.transport.beat), '-')}"
      ]
     ]
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "settings",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      1,
      4,
      1
     ],
     "text": "Panel brightness",
     "size": "md"
    },
    {
     "type": "button",
     "at": [
      4,
      1,
      1,
      1
     ],
     "label": "-",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "brightness",
      "delta": -10
     }
    },
    {
     "type": "bar",
     "at": [
      5,
      1,
      5,
      1
     ],
     "bind": "settings.brightness",
     "range": [
      0,
      100
     ],
     "unit": "%",
     "label": ""
    },
    {
     "type": "button",
     "at": [
      10,
      1,
      1,
      1
     ],
     "label": "+",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "brightness",
      "delta": 10
     }
    },
    {
     "type": "label",
     "at": [
      0,
      2,
      4,
      1
     ],
     "text": "MIDI input channel",
     "size": "md"
    },
    {
     "type": "button",
     "at": [
      4,
      2,
      1,
      1
     ],
     "label": "-",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "midi_channel",
      "delta": -1
     }
    },
    {
     "type": "label",
     "at": [
      5,
      2,
      5,
      1
     ],
     "text": "{settings.midi_label}",
     "size": "lg",
     "align": "center"
    },
    {
     "type": "button",
     "at": [
      10,
      2,
      1,
      1
     ],
     "label": "+",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "midi_channel",
      "delta": 1
     }
    },
    {
     "type": "label",
     "at": [
      0,
      3,
      3,
      1
     ],
     "text": "Expression 1",
     "size": "md"
    },
    {
     "type": "label",
     "at": [
      3,
      3,
      5,
      1
     ],
     "text": "{= if(surface.connected, 'raw ' + settings.exp1.range + '   now ' + str(settings.exp1.raw), 'no panel connected')}",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "button",
     "at": [
      8,
      3,
      2,
      1
     ],
     "label": "Learn",
     "size": "md",
     "on_tap": {
      "action": "setting",
      "target": "exp1_learn",
      "value": true
     },
     "lit": "settings.exp1.learning",
     "color": "amber"
    },
    {
     "type": "button",
     "at": [
      10,
      3,
      2,
      1
     ],
     "label": "Done",
     "size": "md",
     "on_tap": {
      "action": "setting",
      "target": "exp1_done",
      "value": true
     }
    },
    {
     "type": "label",
     "at": [
      0,
      4,
      3,
      1
     ],
     "text": "Expression 2",
     "size": "md"
    },
    {
     "type": "label",
     "at": [
      3,
      4,
      5,
      1
     ],
     "text": "{= if(surface.connected, 'raw ' + settings.exp2.range + '   now ' + str(settings.exp2.raw), 'no panel connected')}",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "button",
     "at": [
      8,
      4,
      2,
      1
     ],
     "label": "Learn",
     "size": "md",
     "on_tap": {
      "action": "setting",
      "target": "exp2_learn",
      "value": true
     },
     "lit": "settings.exp2.learning",
     "color": "amber"
    },
    {
     "type": "button",
     "at": [
      10,
      4,
      2,
      1
     ],
     "label": "Done",
     "size": "md",
     "on_tap": {
      "action": "setting",
      "target": "exp2_done",
      "value": true
     }
    },
    {
     "type": "label",
     "at": [
      0,
      5,
      12,
      1
     ],
     "text": "Learn: press Learn, rock the pedal heel to toe, then Done.",
     "size": "sm",
     "color": "grey"
    },
    {
     "type": "button",
     "at": [
      0,
      6,
      4,
      1
     ],
     "label": "Safe mode (hold)",
     "size": "md",
     "on_hold": {
      "action": "setting",
      "target": "safe_mode",
      "value": "toggle"
     },
     "lit": "safe_mode",
     "color": "red"
    },
    {
     "type": "label",
     "at": [
      4,
      6,
      8,
      1
     ],
     "text": "Saved to: {system.settings_file}",
     "size": "md",
     "color": "grey",
     "align": "right"
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "system",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "bar",
     "at": [
      0,
      1,
      4,
      1
     ],
     "bind": "cpu.load_pct",
     "range": [
      0,
      100
     ],
     "unit": "%",
     "label": "CPU",
     "warn": 65,
     "crit": 85
    },
    {
     "type": "bar",
     "at": [
      4,
      1,
      4,
      1
     ],
     "bind": "cpu.max_pct",
     "range": [
      0,
      100
     ],
     "unit": "%",
     "label": "CPU peak",
     "warn": 65,
     "crit": 85
    },
    {
     "type": "bar",
     "at": [
      8,
      1,
      4,
      1
     ],
     "bind": "budget.live_pct",
     "range": [
      0,
      100
     ],
     "unit": "%",
     "label": "Compute budget",
     "warn": 70,
     "crit": 90
    },
    {
     "type": "bar",
     "at": [
      0,
      2,
      4,
      1
     ],
     "bind": "budget.ram_pct",
     "range": [
      0,
      100
     ],
     "unit": "%",
     "label": "Memory budget",
     "decimals": 1,
     "warn": 70,
     "crit": 90
    },
    {
     "type": "bar",
     "at": [
      4,
      2,
      4,
      1
     ],
     "bind": "thermal.temp_c",
     "range": [
      20,
      100
     ],
     "unit": " C",
     "label": "Temperature",
     "warn": 70,
     "crit": 85,
     "visible": "thermal.temp_c > 0"
    },
    {
     "type": "bar",
     "at": [
      8,
      2,
      4,
      1
     ],
     "bind": "thermal.derate_pct",
     "range": [
      0,
      100
     ],
     "unit": "%",
     "label": "Thermal headroom"
    },
    {
     "type": "info",
     "at": [
      0,
      3,
      6,
      4
     ],
     "rows": [
      [
       "Cartridge profile",
       "{budget.profile}"
      ],
      [
       "Budget policy",
       "{budget.policy}"
      ],
      [
       "Thermal",
       "{thermal.state}"
      ],
      [
       "Preset memory",
       "{budget.ram_mb|1} MB"
      ],
      [
       "Latency",
       "{preset.latency_ms|1} ms"
      ]
     ]
    },
    {
     "type": "info",
     "at": [
      6,
      3,
      6,
      4
     ],
     "rows": [
      [
       "Software",
       "{system.version}"
      ],
      [
       "Uptime",
       "{system.uptime}"
      ],
      [
       "Panel",
       "{system.surface}"
      ],
      [
       "Host link",
       "{= if(host.connected, host.app, 'none')}"
      ],
      [
       "Safe mode",
       "{= if(safe_mode, 'ON', 'off')}"
      ]
     ]
    },
    {
     "type": "nav",
     "at": [
      0,
      7,
      12,
      1
     ],
     "items": [
      {
       "label": "Perform",
       "page": "perform"
      },
      {
       "label": "Library",
       "page": "library"
      },
      {
       "label": "Scenes",
       "page": "scenes"
      },
      {
       "label": "Chain",
       "page": "chain"
      },
      {
       "label": "Edit",
       "page": "edit"
      },
      {
       "label": "Controls",
       "page": "controls"
      },
      {
       "label": "I/O",
       "page": "io"
      },
      {
       "label": "Host",
       "page": "host"
      },
      {
       "label": "Settings",
       "page": "settings"
      },
      {
       "label": "System",
       "page": "system"
      }
     ]
    }
   ]
  },
  {
   "id": "tuner",
   "grid": {
    "cols": 12,
    "rows": 8,
    "gap": 8
   },
   "widgets": [
    {
     "type": "status",
     "at": [
      0,
      0,
      12,
      1
     ]
    },
    {
     "type": "tuner",
     "at": [
      0,
      1,
      12,
      4
     ]
    },
    {
     "type": "label",
     "at": [
      0,
      5,
      3,
      1
     ],
     "text": "Mode",
     "size": "md",
     "color": "grey"
    },
    {
     "type": "button",
     "at": [
      3,
      5,
      1,
      1
     ],
     "label": "<",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "tuner_mode",
      "delta": -1
     }
    },
    {
     "type": "label",
     "at": [
      4,
      5,
      3,
      1
     ],
     "text": "{tuner.mode_label}",
     "size": "lg",
     "align": "center"
    },
    {
     "type": "button",
     "at": [
      7,
      5,
      1,
      1
     ],
     "label": ">",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "tuner_mode",
      "delta": 1
     }
    },
    {
     "type": "label",
     "at": [
      8,
      5,
      1,
      1
     ],
     "text": "A =",
     "size": "md",
     "color": "grey",
     "align": "right"
    },
    {
     "type": "button",
     "at": [
      9,
      5,
      1,
      1
     ],
     "label": "-",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "tuner_ref",
      "delta": -1
     }
    },
    {
     "type": "label",
     "at": [
      10,
      5,
      1,
      1
     ],
     "text": "{= round(tuner.ref)}",
     "size": "lg",
     "align": "center"
    },
    {
     "type": "button",
     "at": [
      11,
      5,
      1,
      1
     ],
     "label": "+",
     "size": "lg",
     "on_tap": {
      "action": "setting_step",
      "target": "tuner_ref",
      "delta": 1
     }
    },
    {
     "type": "button",
     "at": [
      0,
      6,
      3,
      1
     ],
     "label": "Mute out",
     "size": "md",
     "on_tap": {
      "action": "setting",
      "target": "tuner_mute",
      "value": "toggle"
     },
     "lit": "tuner.mute",
     "color": "red"
    },
    {
     "type": "button",
     "at": [
      3,
      6,
      3,
      1
     ],
     "label": "Input {= tuner.input + 1}",
     "size": "md",
     "on_tap": {
      "action": "setting_step",
      "target": "tuner_input",
      "delta": 1
     }
    },
    {
     "type": "label",
     "at": [
      6,
      6,
      3,
      1
     ],
     "text": "{= if(tuner.live, 'listening', 'play a note')}",
     "size": "md",
     "color": "grey",
     "align": "center"
    },
    {
     "type": "button",
     "at": [
      9,
      6,
      3,
      1
     ],
     "label": "Done",
     "size": "md",
     "on_tap": {
      "action": "tuner",
      "target": "off"
     },
     "color": "green"
    }
   ],
   "takeover": "tuner.on"
  }
 ]
})JSON";
}

}  // namespace pedal
