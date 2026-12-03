#include "persist/settings.hpp"

#include <algorithm>
#include <cmath>

#include "persist/atomic_file.hpp"

namespace pedal {

namespace {
const int kBauds[] = {9600, 19200, 38400, 57600, 115200, 230400, 460800, 921600};

Json calToJson(const ExpressionCal& c) {
  Json j = Json::object();
  j.set("raw_min", Json(c.rawMin));
  j.set("raw_max", Json(c.rawMax));
  j.set("deadzone", Json(static_cast<double>(c.deadzone)));
  j.set("curve", Json(static_cast<double>(c.curve)));
  j.set("smoothing", Json(static_cast<double>(c.smoothing)));
  j.set("min_step", Json(static_cast<double>(c.minStep)));
  j.set("invert", Json(c.invert));
  return j;
}

double clampNum(const Json& j, const char* key, double lo, double hi, double def, const std::string& where, std::vector<std::string>* notes) {
  if (!j.has(key)) return def;
  if (!j[key].isNumber() || !std::isfinite(j[key].asNumber())) {
    if (notes) notes->push_back(where + key + " is not a number, using " + std::to_string(def));
    return def;
  }
  const double v = j[key].asNumber();
  if (v < lo || v > hi) {
    if (notes) notes->push_back(where + key + " out of range, clamped to " + std::to_string(std::max(lo, std::min(hi, v))));
    return std::max(lo, std::min(hi, v));
  }
  return v;
}
}  // namespace

Json Settings::toJson() const {
  Json j = Json::object();
  j.set("version", Json(1));
  j.set("midi_channel", Json(midiChannel));
  Json s = Json::object();
  s.set("baud", Json(surfaceBaud));
  s.set("brightness", Json(brightness));
  Json e = Json::object();
  for (const auto& kv : expression) e.set(std::to_string(kv.first), calToJson(kv.second));
  s.set("expression", e);
  j.set("surface", s);
  Json t = Json::object();
  t.set("reference_hz", Json(tunerRef));
  t.set("mode", Json(tunerMode));
  t.set("mute", Json(tunerMute));
  t.set("input", Json(tunerInput));
  j.set("tuner", t);
  Json l = Json::object();
  l.set("preset", Json(lastPreset));
  l.set("setlist", Json(lastSetlist));
  l.set("index", Json(lastIndex));
  j.set("last", l);
  return j;
}

Settings Settings::fromJson(const Json& j, std::vector<std::string>* notes) {
  Settings s;
  if (!j.isObject()) {
    if (notes) notes->push_back("settings file is not a JSON object, using defaults");
    return s;
  }
  s.midiChannel = static_cast<int>(clampNum(j, "midi_channel", -1, 15, -1, "", notes));
  const Json& tj = j["tuner"];
  if (tj.isObject()) {
    s.tunerRef = clampNum(tj, "reference_hz", 436, 445, 440, "tuner.", notes);
    s.tunerMode = tj["mode"].asString("chromatic");
    static const char* modes[] = {"chromatic", "guitar", "bass", "open_d", "open_e", "open_g", "open_a", "dadgad"};
    if (std::find(std::begin(modes), std::end(modes), s.tunerMode) == std::end(modes)) {
      if (notes) notes->push_back("tuner.mode '" + s.tunerMode + "' unknown, using chromatic");
      s.tunerMode = "chromatic";
    }
    s.tunerMute = tj["mute"].isBool() ? tj["mute"].asBool() : true;
    s.tunerInput = static_cast<int>(clampNum(tj, "input", 0, 3, 0, "tuner.", notes));
  }
  const Json& sf = j["surface"];
  if (sf.isObject()) {
    const int baud = static_cast<int>(clampNum(sf, "baud", 1, 4000000, 115200, "surface.", notes));
    s.surfaceBaud = std::find(std::begin(kBauds), std::end(kBauds), baud) != std::end(kBauds) ? baud : 115200;
    if (s.surfaceBaud != baud && notes) notes->push_back("surface.baud " + std::to_string(baud) + " is not a standard speed, using 115200");
    s.brightness = static_cast<int>(clampNum(sf, "brightness", 0, 255, 255, "surface.", notes));
    const Json& ex = sf["expression"];
    if (ex.isObject()) {
      for (const auto& kv : ex.members()) {
        const int id = std::atoi(kv.first.c_str());
        if (id < 1 || id > 16 || !kv.second.isObject()) {
          if (notes) notes->push_back("expression '" + kv.first + "' ignored");
          continue;
        }
        const std::string w = "expression." + kv.first + ".";
        ExpressionCal c;
        c.rawMin = static_cast<int>(clampNum(kv.second, "raw_min", 0, 4095, 0, w, notes));
        c.rawMax = static_cast<int>(clampNum(kv.second, "raw_max", 0, 4095, 4095, w, notes));
        if (std::abs(c.rawMax - c.rawMin) < 100) {  // a collapsed range would make the pedal dead
          if (notes) notes->push_back(w + "raw range too small, using the full range");
          c.rawMin = 0;
          c.rawMax = 4095;
        }
        c.deadzone = static_cast<float>(clampNum(kv.second, "deadzone", 0, 0.4, 0.02, w, notes));
        c.curve = static_cast<float>(clampNum(kv.second, "curve", 0.2, 5.0, 1.0, w, notes));
        c.smoothing = static_cast<float>(clampNum(kv.second, "smoothing", 0, 0.98, 0.35, w, notes));
        c.minStep = static_cast<float>(clampNum(kv.second, "min_step", 0, 0.1, 0.004, w, notes));
        c.invert = kv.second["invert"].asBool(false);
        s.expression[id] = c;
      }
    }
  }
  const Json& l = j["last"];
  if (l.isObject()) {
    s.lastPreset = l["preset"].asString();
    s.lastSetlist = l["setlist"].asString();
    s.lastIndex = static_cast<int>(clampNum(l, "index", 0, 100000, 0, "last.", notes));
  }
  return s;
}

Settings Settings::load(const std::string& path, Source* source, std::vector<std::string>* notes) {
  auto src = [&](Source x) {
    if (source) *source = x;
  };
  std::string text;
  if (readWholeFile(path, text)) {
    try {
      Settings s = fromJson(Json::parse(text), notes);
      src(Source::File);
      return s;
    } catch (const std::exception& e) {
      if (notes) notes->push_back("settings file is damaged (" + std::string(e.what()) + ")");
    }
    if (readWholeFile(path + ".bak", text)) {
      try {
        Settings s = fromJson(Json::parse(text), notes);
        if (notes) notes->push_back("recovered from the backup copy");
        src(Source::Backup);
        return s;
      } catch (const std::exception&) {
        if (notes) notes->push_back("the backup copy is damaged too");
      }
    }
    if (notes) notes->push_back("using default settings");
  }
  src(Source::Defaults);
  return Settings();
}

bool Settings::save(const std::string& path, std::string* err) const { return writeFileAtomic(path, toJson().dump(2) + "\n", err); }

}  // namespace pedal
