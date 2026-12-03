#pragma once
// Back end of the browser preset editor (tools/pedal_edit). Socket-free so it can be tested directly:
// give it an HttpRequest, get an HttpResponse.
//
//   GET  /                     the editor page
//   GET  /api/presets          {"presets":["lead_tone.json", ...]}
//   GET  /api/preset?name=X    the preset file's text
//   GET  /api/catalog          node types with parameters (name, min, max, default) and a default config
//   GET  /api/profiles         {"profiles":[{"name","description"}], "default":"..."}
//   POST /api/check?profile=P  body = preset JSON -> {ok, error, warnings[], budget{...}}   (builds the preset
//                              exactly as the pedal would, in a scratch engine; nothing is played or saved)
//   GET  /api/screens          {"screens":[...], "rel":"../screens/"}   live-screen layouts (see contracts/screen-layout-format.md)
//   GET  /api/screen?name=X    a layout file's text
//   POST /api/screen/check     body = layout JSON -> {ok, error}
//   POST /api/screen/save?name=X  validates the layout, keeps X.bak, writes X
//   POST /api/screen/render?preset=P&scene=N&page=ID[&demo=1]  body = layout JSON -> image/png of that page showing
//                              preset P (played briefly so meters move); demo=1 adds a fake host (transport, tracks)
//   GET  /api/library           every preset: {file,name,parses,error,scenes}
//   GET  /api/setlists          {"setlists":[...], "dir":...}
//   GET  /api/setlist?name=X    a set-list file's text
//   POST /api/setlist/check     body = set-list JSON -> {ok, error, items:[{ok, problem}]} (each song is really loaded)
//   POST /api/setlist/save?name=X  validates, keeps X.bak, writes X atomically
//   POST /api/save?name=X      body = preset JSON; validates, keeps X.bak, writes X. `force=1` saves a preset that
//                              parses as JSON but does not load (work in progress).
//
// Safety: requests must carry a Host of 127.0.0.1/localhost:<port> and, for POST, a same-origin Origin when one
// is sent (this stops a web page you visit from writing your presets). File names are restricted to
// [A-Za-z0-9._-]+.json inside the preset directory.

#include <string>
#include <vector>

#include "engine/budget.hpp"
#include "ui/http_server.hpp"

namespace pedal {

class EditorService {
 public:
  EditorService(const std::string& presetDir, const std::string& profilesPath, const std::string& screensDir = "", const std::string& setlistsDir = "");
  void handle(const HttpRequest& req, HttpResponse& res);
  static bool validName(const std::string& name);
  // Serve the Companion desktop editor: GET /app -> companion/index.html, GET /companion/* and /library/art/* from this folder
  // (the software root, holding companion/ and library/). Read-only, fixed extensions, no '..'.
  void setAssetsDir(const std::string& d) { assets_ = d; }

 private:
  void check(const HttpRequest& req, HttpResponse& res, bool save);
  ResourceProfile profileNamed(const std::string& name) const;
  void screens(const HttpRequest& req, HttpResponse& res);
  void setlists(const HttpRequest& req, HttpResponse& res);
  bool asset(const HttpRequest& req, HttpResponse& res);
  std::string dir_, screensDir_, setlistsDir_, assets_;
  std::vector<ResourceProfile> profiles_;
};

const char* editorHtml();

}  // namespace pedal
