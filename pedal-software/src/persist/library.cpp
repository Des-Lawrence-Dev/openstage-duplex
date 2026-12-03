#include "persist/library.hpp"

#include <algorithm>
#include <filesystem>

#include "persist/atomic_file.hpp"

namespace pedal {

bool PresetLibrary::validFileName(const std::string& f) {
  if (f.size() < 6 || f.size() > 80 || f.compare(f.size() - 5, 5, ".json") != 0 || f[0] == '.') return false;
  for (char c : f)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.')) return false;
  return f.find("..") == std::string::npos;
}

bool PresetLibrary::exists(const std::string& file) const {
  std::error_code ec;
  return validFileName(file) && std::filesystem::is_regular_file(path(file), ec);
}

std::vector<LibraryEntry> PresetLibrary::list() const {
  std::vector<LibraryEntry> out;
  std::error_code ec;
  for (const auto& e : std::filesystem::directory_iterator(dir_, ec)) {
    const std::string f = e.path().filename().string();
    if (!e.is_regular_file() || !validFileName(f)) continue;
    LibraryEntry le;
    le.file = f;
    std::string text;
    if (!readWholeFile(e.path().string(), text)) {
      le.parses = false;
      le.error = "cannot read";
    } else {
      try {
        const Json j = Json::parse(text);
        le.name = j["name"].asString();
        for (size_t k = 0; k < j["scenes"].size(); ++k) le.scenes.push_back(j["scenes"].at(k)["name"].asString());
        if (!j.isObject()) {
          le.parses = false;
          le.error = "not a preset";
        }
      } catch (const std::exception& ex) {
        le.parses = false;
        le.error = ex.what();
      }
    }
    if (le.name.empty()) le.name = f.substr(0, f.size() - 5);
    out.push_back(std::move(le));
  }
  std::sort(out.begin(), out.end(), [](const LibraryEntry& a, const LibraryEntry& b) { return a.file < b.file; });
  return out;
}

bool SetList::parse(const std::string& text, SetList& out, std::string* err) {
  auto fail = [&](const std::string& m) {
    if (err) *err = m;
    return false;
  };
  Json j;
  try {
    j = Json::parse(text);
  } catch (const std::exception& e) {
    return fail(std::string("set-list is not valid JSON: ") + e.what());
  }
  if (!j.isObject() || !j["items"].isArray()) return fail("a set-list needs an \"items\" list");
  SetList sl;
  sl.name = j["name"].asString();
  if (j["items"].size() == 0) return fail("the set-list has no items");
  if (j["items"].size() > 500) return fail("a set-list can hold at most 500 items");
  for (size_t i = 0; i < j["items"].size(); ++i) {
    const Json& it = j["items"].at(i);
    const std::string where = "item " + std::to_string(i + 1) + ": ";
    if (!it.isObject() || !it["preset"].isString()) return fail(where + "needs a \"preset\" file name");
    SetListItem x;
    x.preset = it["preset"].asString();
    if (!PresetLibrary::validFileName(x.preset)) return fail(where + "'" + x.preset + "' is not a plain preset file name (letters, digits, _ . - and ending in .json)");
    x.scene = it["scene"].asString();
    x.label = it["label"].asString();
    sl.items.push_back(std::move(x));
  }
  out = std::move(sl);
  return true;
}

bool SetList::load(const std::string& path, SetList& out, std::string* err) {
  std::string text;
  if (!readWholeFile(path, text)) {
    if (err) *err = "cannot open set-list '" + path + "'";
    return false;
  }
  return parse(text, out, err);
}

Json SetList::toJson() const {
  Json j = Json::object();
  j.set("version", Json(1));
  j.set("name", Json(name));
  Json arr = Json::array();
  for (const auto& it : items) {
    Json o = Json::object();
    o.set("preset", Json(it.preset));
    if (!it.scene.empty()) o.set("scene", Json(it.scene));
    if (!it.label.empty()) o.set("label", Json(it.label));
    arr.push(o);
  }
  j.set("items", arr);
  return j;
}

bool SetList::save(const std::string& path, std::string* err) const { return writeFileAtomic(path, toJson().dump(2) + "\n", err); }

std::vector<std::string> SetList::problems(const PresetLibrary& lib) const {
  std::vector<std::string> p;
  for (size_t i = 0; i < items.size(); ++i)
    if (!lib.exists(items[i].preset)) p.push_back("item " + std::to_string(i + 1) + ": preset '" + items[i].preset + "' is not in the library");
  return p;
}

SetList SetList::fromLibrary(const PresetLibrary& lib) {
  SetList sl;
  sl.name = "Library";
  for (const auto& e : lib.list())
    if (e.parses) {
      SetListItem it;
      it.preset = e.file;
      sl.items.push_back(it);
    }
  return sl;
}

SetListPlayer::SetListPlayer(Pedal& pedal, const PresetLibrary& lib) : pedal_(pedal), lib_(lib) {
  pedal_.setPresetNavigator([this](int v, bool absolute) { return absolute ? goTo(v - 1) : step(v); });
}

SetListPlayer::~SetListPlayer() { pedal_.setPresetNavigator(nullptr); }

bool SetListPlayer::loadItem(int i, std::string* err) {
  const SetListItem& it = list_.items[static_cast<size_t>(i)];
  std::string e;
  if (!lib_.exists(it.preset)) {
    e = "'" + it.preset + "' is not in the library";
  } else if (!pedal_.loadPresetFile(lib_.path(it.preset), &e)) {
    // e holds the loader's reason
  } else {
    if (!it.scene.empty()) pedal_.setSceneByName(it.scene);  // an unknown scene leaves the preset's own start scene
    index_ = i;
    labels_[static_cast<size_t>(i)] = it.label.empty() ? pedal_.preset().name : it.label;
    return true;
  }
  if (err) *err = "song " + std::to_string(i + 1) + " (" + it.preset + "): " + e;
  return false;
}

void SetListPlayer::publish() {
  StateBus& bus = pedal_.state();
  bus.set("setlist.name", Json(list_.name));
  bus.set("setlist.count", Json(count()));
  bus.set("setlist.index", Json(index_ + 1));
  Json arr = Json::array();
  for (size_t i = 0; i < labels_.size(); ++i) arr.push(Json(labels_[i].empty() ? list_.items[i].preset.substr(0, list_.items[i].preset.size() - 5) : labels_[i]));
  bus.set("setlist.items", arr);
  bus.set("setlist.item", Json(index_ >= 0 ? labels_[static_cast<size_t>(index_)] : std::string()));
  bus.set("setlist.error", Json(error_));
}

bool SetListPlayer::load(const SetList& list, int start, std::string* err) {
  if (list.items.empty()) {
    if (err) *err = "the set-list is empty";
    return false;
  }
  list_ = list;
  labels_.clear();
  for (const auto& it : list_.items) labels_.push_back(it.label);  // until a song is loaded, show its label or file name
  index_ = -1;
  error_.clear();
  const int n = count();
  start = std::max(0, std::min(n - 1, start));
  std::string first;
  for (int k = 0; k < n; ++k) {
    std::string e;
    if (loadItem((start + k) % n, &e)) {
      if (k > 0) error_ = "skipped: " + first;
      publish();
      return true;
    }
    if (k == 0) first = e;
  }
  error_ = first;
  publish();
  if (err) *err = "no song in the set-list will load; first problem: " + first;
  return false;
}

bool SetListPlayer::goTo(int index, std::string* err) {
  if (index < 0 || index >= count()) {
    error_ = "no song " + std::to_string(index + 1);
    publish();
    if (err) *err = error_;
    return false;
  }
  std::string e;
  if (!loadItem(index, &e)) {
    error_ = e;
    publish();
    if (err) *err = e;
    return false;
  }
  error_.clear();
  publish();
  return true;
}

bool SetListPlayer::step(int delta) {
  const int n = count();
  if (n == 0 || delta == 0) return false;
  const int dir = delta > 0 ? 1 : -1;
  int cur = index_ < 0 ? (dir > 0 ? -1 : 0) : index_;
  std::string first;
  for (int k = 0; k < n - 1 || (index_ < 0 && k < n); ++k) {
    cur = ((cur + dir) % n + n) % n;
    std::string e;
    if (loadItem(cur, &e)) {
      error_ = k > 0 ? "skipped: " + first : "";
      publish();
      return true;
    }
    if (k == 0) first = e;
  }
  error_ = first.empty() ? "no other song" : first;  // stays on the current song
  publish();
  return false;
}

}  // namespace pedal
