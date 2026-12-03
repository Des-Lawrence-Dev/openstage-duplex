#pragma once
// The preset library (a folder of preset files), set-lists (an ordered list of presets for a gig, each with an
// optional starting scene and display label), and the player that steps through them.
//
// Set-list file ("setlists/gig.json"):
//   { "version": 1, "name": "Saturday gig",
//     "items": [ { "preset": "lead_tone.json", "scene": "Clean", "label": "Opening number" }, ... ] }
// `preset` is a file name inside the library folder (no paths). `scene` and `label` are optional.
//
// Presets controls can use: `next_preset`, `prev_preset`, `goto_preset` (target = 1-based position). Stepping
// past a song whose preset will not load skips it (and says so in `setlist.error`) instead of stranding the player.
#include <string>
#include <vector>

#include "control/pedal.hpp"

namespace pedal {

struct LibraryEntry {
  std::string file, name;
  bool parses = true;
  std::string error;
  std::vector<std::string> scenes;  // scene names, for pickers
};

class PresetLibrary {
 public:
  explicit PresetLibrary(const std::string& dir) : dir_(dir) {
    while (dir_.size() > 1 && dir_.back() == '/') dir_.pop_back();
  }
  const std::string& dir() const { return dir_; }
  std::string path(const std::string& file) const { return dir_ + "/" + file; }
  bool exists(const std::string& file) const;
  // Sorted by file name; reads each file's "name" (cheap parse, no graph build).
  std::vector<LibraryEntry> list() const;
  static bool validFileName(const std::string& f);  // letters digits _ . - and ends in .json; no paths
 private:
  std::string dir_;
};

struct SetListItem {
  std::string preset, scene, label;
};

struct SetList {
  std::string name;
  std::vector<SetListItem> items;

  static bool parse(const std::string& text, SetList& out, std::string* err);
  static bool load(const std::string& path, SetList& out, std::string* err);
  bool save(const std::string& path, std::string* err = nullptr) const;
  Json toJson() const;
  // Items whose preset file is not in the library, as readable messages.
  std::vector<std::string> problems(const PresetLibrary& lib) const;
  // Every preset in the library that parses, in file-name order (used when no set-list was chosen).
  static SetList fromLibrary(const PresetLibrary& lib);
};

class SetListPlayer {
 public:
  SetListPlayer(Pedal& pedal, const PresetLibrary& lib);
  ~SetListPlayer();
  SetListPlayer(const SetListPlayer&) = delete;
  SetListPlayer& operator=(const SetListPlayer&) = delete;

  // Replaces the list and loads item `start` (clamped); if that one will not load, the first that does.
  bool load(const SetList& list, int start, std::string* err);
  bool goTo(int index, std::string* err = nullptr);  // exact item, no skipping
  bool step(int delta);                              // wraps; skips items that will not load
  int index() const { return index_; }               // 0-based, -1 before anything loaded
  int count() const { return static_cast<int>(list_.items.size()); }
  const SetList& list() const { return list_; }
  const std::string& lastError() const { return error_; }

 private:
  bool loadItem(int i, std::string* err);
  void publish();
  Pedal& pedal_;
  const PresetLibrary& lib_;
  SetList list_;
  int index_ = -1;
  std::string error_;
  std::vector<std::string> labels_;
};

}  // namespace pedal
