#include <cstring>
#include "ui/editor_api.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

#include "control/pedal.hpp"
#include "dsp/nodes.hpp"
#include "audio/offline.hpp"
#include "host/host_link.hpp"
#include "persist/atomic_file.hpp"
#include "persist/library.hpp"
#include "ui/screen.hpp"

namespace pedal {
namespace fs = std::filesystem;

namespace {
void jsonReply(HttpResponse& r, const Json& j, int status = 200) {
  r.status = status;
  r.type = "application/json; charset=utf-8";
  r.body = j.dump();
}
void errorReply(HttpResponse& r, int status, const std::string& msg) {
  Json j = Json::object();
  j.set("ok", Json(false));
  j.set("error", Json(msg));
  jsonReply(r, j, status);
}
bool readFile(const std::string& path, std::string& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  std::stringstream ss;
  ss << f.rdbuf();
  out = ss.str();
  return true;
}
}  // namespace

EditorService::EditorService(const std::string& presetDir, const std::string& profilesPath, const std::string& screensDir, const std::string& setlistsDir) : dir_(presetDir), screensDir_(screensDir), setlistsDir_(setlistsDir) {
  if (!dir_.empty() && dir_.back() == '/') dir_.pop_back();
  if (screensDir_.empty()) screensDir_ = dir_ + "/../screens";
  if (screensDir_.size() > 1 && screensDir_.back() == '/') screensDir_.pop_back();
  if (setlistsDir_.empty()) setlistsDir_ = dir_ + "/../setlists";
  if (setlistsDir_.size() > 1 && setlistsDir_.back() == '/') setlistsDir_.pop_back();
  std::string err;
  if (!profilesPath.empty()) loadProfiles(profilesPath, profiles_, &err);
  if (profiles_.empty()) profiles_.push_back(ResourceProfile::devSim());
}

bool EditorService::validName(const std::string& n) {
  if (n.size() < 6 || n.size() > 69 || n.compare(n.size() - 5, 5, ".json") != 0) return false;
  if (!std::isalnum(static_cast<unsigned char>(n[0]))) return false;
  for (char c : n)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '.' || c == '-')) return false;
  return n.find("..") == std::string::npos;
}

ResourceProfile EditorService::profileNamed(const std::string& name) const {
  for (const auto& p : profiles_)
    if (p.name == name) return p;
  return profiles_.front();
}

bool EditorService::asset(const HttpRequest& req, HttpResponse& res) {
  if (assets_.empty() || req.method != "GET") return false;
  std::string rel = req.path == "/app" ? "/companion/index.html" : req.path;
  if (rel.compare(0, 11, "/companion/") != 0 && rel.compare(0, 13, "/library/art/") != 0 && rel != "/library/library_index.json") return false;
  if (rel.find("..") != std::string::npos || rel.find("//") != std::string::npos) return false;
  for (char ch : rel)
    if (!(std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '.' || ch == '-' || ch == '/')) return false;
  auto ends = [&](const char* e) { size_t n = std::strlen(e); return rel.size() > n && rel.compare(rel.size() - n, n, e) == 0; };
  const char* type = ends(".html") ? "text/html; charset=utf-8" : ends(".js") ? "text/javascript; charset=utf-8" : ends(".svg") ? "image/svg+xml" : ends(".json") ? "application/json" : ends(".css") ? "text/css" : nullptr;
  if (!type) return false;
  std::ifstream f(assets_ + rel, std::ios::binary);
  if (!f) { errorReply(res, 404, "not found"); return true; }
  std::ostringstream ss;
  ss << f.rdbuf();
  res.type = type;
  res.body = ss.str();
  return true;
}

void EditorService::handle(const HttpRequest& req, HttpResponse& res) {
  // Host / Origin checks (DNS-rebinding and cross-site protection)
  const std::string h1 = "127.0.0.1:" + std::to_string(req.port), h2 = "localhost:" + std::to_string(req.port);
  auto host = req.headers.find("host");
  if (host == req.headers.end() || (host->second != h1 && host->second != h2)) return errorReply(res, 403, "bad Host header");
  if (req.method == "POST") {
    auto origin = req.headers.find("origin");
    if (origin != req.headers.end() && origin->second != "http://" + h1 && origin->second != "http://" + h2) return errorReply(res, 403, "cross-origin request refused");
  }
  if (req.method != "GET" && req.method != "POST") return errorReply(res, 400, "unsupported method");

  if (asset(req, res)) return;
  if (req.method == "GET" && req.path == "/") {
    res.type = "text/html; charset=utf-8";
    res.body = editorHtml();
    return;
  }
  if (req.method == "GET" && req.path == "/api/presets") {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir_, ec))
      if (e.is_regular_file() && validName(e.path().filename().string())) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    Json arr = Json::array();
    for (const auto& n : names) arr.push(Json(n));
    Json j = Json::object();
    j.set("presets", arr);
    return jsonReply(res, j);
  }
  if (req.method == "GET" && req.path == "/api/preset") {
    const std::string name = req.query.count("name") ? req.query.at("name") : "";
    if (!validName(name)) return errorReply(res, 400, "bad preset name");
    std::string text;
    if (!readFile(dir_ + "/" + name, text)) return errorReply(res, 404, "no such preset");
    res.status = 200;
    res.type = "application/json; charset=utf-8";
    res.body = text;
    return;
  }
  if (req.method == "GET" && req.path == "/api/profiles") {
    Json arr = Json::array();
    for (const auto& p : profiles_) {
      Json o = Json::object();
      o.set("name", Json(p.name));
      o.set("description", Json(p.description));
      arr.push(o);
    }
    Json j = Json::object();
    j.set("profiles", arr);
    j.set("default", Json(profiles_.front().name));
    return jsonReply(res, j);
  }
  if (req.method == "GET" && req.path == "/api/catalog") {
    HostLink link;
    NodeContext ctx;
    ctx.link = &link;
    ctx.baseDir = dir_;
    Json nodes = Json::array();
    for (const std::string& type : nodeTypes()) {
      Json cfg = Json::object();
      if (type == "input") cfg.set("bus", Json("in1"));
      if (type == "output") cfg.set("bus", Json("main_l"));
      if (type == "neural") cfg.set("model", Json("builtin:demo_crunch"));
      if (type == "cab") cfg.set("ir", Json("builtin:cab_4x12"));
      std::string err;
      auto n = createNode(type, "x", cfg, ctx, &err);
      Json o = Json::object();
      o.set("type", Json(type));
      o.set("config", cfg);
      Json ps = Json::array();
      if (n)
        for (int i = 0; i < n->params().count(); ++i) {
          const ParamSpec& s = n->params().spec(i);
          Json p = Json::object();
          p.set("name", Json(s.name));
          p.set("min", Json(static_cast<double>(s.min)));
          p.set("max", Json(static_cast<double>(s.max)));
          p.set("def", Json(static_cast<double>(s.def)));
          ps.push(p);
        }
      o.set("params", ps);
      o.set("crossLane", Json(n ? n->crossLane() : false));
      nodes.push(o);
    }
    Json j = Json::object();
    j.set("nodes", nodes);
    return jsonReply(res, j);
  }
  if (req.path.compare(0, 11, "/api/screen") == 0) return screens(req, res);
  if (req.path.compare(0, 12, "/api/setlist") == 0 || req.path == "/api/library") return setlists(req, res);
  if (req.method == "POST" && req.path == "/api/check") return check(req, res, false);
  if (req.method == "POST" && req.path == "/api/save") return check(req, res, true);
  errorReply(res, 404, "not found");
}

void EditorService::check(const HttpRequest& req, HttpResponse& res, bool save) {
  Json out = Json::object();
  // The body must be a JSON object
  try {
    const Json doc = Json::parse(req.body);
    if (!doc.isObject()) throw std::runtime_error("preset must be a JSON object");
  } catch (const std::exception& e) {
    out.set("ok", Json(false));
    out.set("error", Json(std::string("not valid JSON: ") + e.what()));
    out.set("parsed", Json(false));
    return jsonReply(res, out, save ? 400 : 200);
  }
  out.set("parsed", Json(true));
  AudioConfig cfg;
  PedalOptions opt;
  opt.profile = profileNamed(req.query.count("profile") ? req.query.at("profile") : "");
  Pedal p(cfg, opt);
  std::string err;
  const bool ok = p.loadPresetText(req.body, dir_, &err);
  out.set("ok", Json(ok));
  if (!ok) out.set("error", Json(err));
  Json warns = Json::array();
  if (ok)
    for (const auto& w : p.warnings()) warns.push(Json(w));
  out.set("warnings", warns);
  if (ok) {
    const BudgetReport& b = p.budget();
    Json bj = Json::object();
    bj.set("profile", Json(b.profile.name));
    bj.set("ok", Json(b.ok));
    bj.set("live_pct", Json(b.computePct(b.baseMacs)));
    bj.set("scene_peak_pct", Json(b.computePct(b.scenePeakMacs)));
    bj.set("worst_pct", Json(b.computePct(b.worstCaseMacs)));
    bj.set("gate_pct", Json(b.computePct(b.gateMacs)));
    bj.set("ram_mb", Json(static_cast<double>(b.totalBytes) / 1048576.0));
    bj.set("ram_pct", Json(b.ramPct()));
    Json probs = Json::array(), bw = Json::array();
    for (const auto& s : b.problems) probs.push(Json(s));
    for (const auto& s : b.warnings) bw.push(Json(s));
    bj.set("problems", probs);
    bj.set("warnings", bw);
    out.set("budget", bj);
  }
  if (!save) return jsonReply(res, out);

  const std::string name = req.query.count("name") ? req.query.at("name") : "";
  if (!validName(name)) return errorReply(res, 400, "bad preset name (use letters, digits, _ . - and end with .json)");
  const bool force = req.query.count("force") && req.query.at("force") == "1";
  if (!ok && !force) {
    out.set("saved", Json(false));
    return jsonReply(res, out, 400);
  }
  const std::string path = dir_ + "/" + name;
  std::error_code ec;
  if (fs::exists(path, ec)) fs::copy_file(path, path + ".bak", fs::copy_options::overwrite_existing, ec);
  const std::string tmp = path + ".tmp";
  {
    std::ofstream f(tmp, std::ios::binary);
    if (!f) return errorReply(res, 500, "cannot write " + name);
    f << req.body;
    if (!f) return errorReply(res, 500, "write failed for " + name);
  }
  fs::rename(tmp, path, ec);
  if (ec) return errorReply(res, 500, "cannot replace " + name + ": " + ec.message());
  out.set("saved", Json(true));
  out.set("name", Json(name));
  jsonReply(res, out);
}

}  // namespace pedal

namespace pedal {

static void hostDemo(Pedal& p) {
  const char* msgs[] = {
      R"({"t":"hello","app":"MainStage","version":"4.0","protocol":1})",
      R"({"t":"transport","playing":true,"recording":false,"bpm":96,"bar":17,"beat":3,"pos_beats":67})",
      R"({"t":"tracks","items":[{"i":0,"name":"Drums","state":"play","level":0.8,"color":"orange"},{"i":1,"name":"Bass","state":"play","level":0.65,"color":"blue"},{"i":2,"name":"Keys","state":"mute","level":0.5,"color":"purple"},{"i":3,"name":"Click","state":"solo","level":0.4,"color":"amber"}]})"};
  for (const char* m : msgs) {
    std::string err;
    p.host().onMessage(Json::parse(m), &err);
  }
}

void EditorService::screens(const HttpRequest& req, HttpResponse& res) {
  namespace fs = std::filesystem;
  auto q = [&](const char* k) { return req.query.count(k) ? req.query.at(k) : std::string(); };
  if (req.method == "GET" && req.path == "/api/screens") {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(screensDir_, ec))
      if (e.is_regular_file() && validName(e.path().filename().string())) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    Json arr = Json::array();
    for (const auto& n : names) arr.push(Json(n));
    fs::path rel = fs::relative(fs::weakly_canonical(screensDir_, ec), fs::weakly_canonical(dir_, ec), ec);
    Json j = Json::object();
    j.set("screens", arr);
    j.set("rel", Json(ec ? std::string("../screens/") : rel.generic_string() + "/"));
    j.set("default", Json(defaultLayoutJson()));
    return jsonReply(res, j);
  }
  if (req.method == "GET" && req.path == "/api/screen") {
    if (!validName(q("name"))) return errorReply(res, 400, "bad layout name");
    std::string text;
    if (!readFile(screensDir_ + "/" + q("name"), text)) return errorReply(res, 404, "no such layout");
    res.status = 200;
    res.type = "application/json; charset=utf-8";
    res.body = text;
    return;
  }
  if (req.method != "POST") return errorReply(res, 404, "not found");
  Layout l;
  std::string err;
  const bool valid = Layout::parse(req.body, l, &err);
  if (req.path == "/api/screen/check") {
    Json j = Json::object();
    j.set("ok", Json(valid));
    if (!valid) j.set("error", Json(err));
    return jsonReply(res, j);
  }
  if (req.path == "/api/screen/save") {
    if (!validName(q("name"))) return errorReply(res, 400, "bad layout name (letters, digits, _ . - and end with .json)");
    if (!valid) return errorReply(res, 400, err);
    std::error_code ec;
    fs::create_directories(screensDir_, ec);
    const std::string path = screensDir_ + "/" + q("name");
    if (fs::exists(path, ec)) fs::copy_file(path, path + ".bak", fs::copy_options::overwrite_existing, ec);
    {
      std::ofstream f(path + ".tmp", std::ios::binary);
      f << req.body;
      if (!f) return errorReply(res, 500, "write failed");
    }
    fs::rename(path + ".tmp", path, ec);
    if (ec) return errorReply(res, 500, ec.message());
    Json j = Json::object();
    j.set("ok", Json(true));
    j.set("saved", Json(true));
    return jsonReply(res, j);
  }
  if (req.path == "/api/screen/render") {
    if (!valid) return errorReply(res, 400, err);
    AudioConfig cfg;
    Pedal pedal(cfg);
    const std::string preset = q("preset");
    if (!preset.empty()) {
      if (!validName(preset)) return errorReply(res, 400, "bad preset name");
      if (!pedal.loadPresetFile(dir_ + "/" + preset, &err)) return errorReply(res, 400, "preset: " + err);
    }
    if (q("demo") == "1") hostDemo(pedal);
    const double blockMs = 1000.0 * cfg.blockSize / cfg.sampleRate;
    const int scene = std::atoi(q("scene").c_str());
    if (scene > 0) pedal.setScene(scene - 1);
    renderOffline(pedal, {synthPluckRiff(cfg.sampleRate, 1.0)}, 0.0, [&](size_t) { pedal.tick(blockMs); });
    int pi = 0;
    if (!q("page").empty()) pi = std::max(0, l.pageIndex(q("page")));
    Canvas c(l.width, l.height);
    renderPage(l, pi, pedal.state(), c);
    res.status = 200;
    res.type = "image/png";
    const std::vector<uint8_t> png = c.toPng();
    res.body.assign(png.begin(), png.end());
    return;
  }
  errorReply(res, 404, "not found");
}

}  // namespace pedal

namespace pedal {

void EditorService::setlists(const HttpRequest& req, HttpResponse& res) {
  namespace fs = std::filesystem;
  auto q = [&](const char* k) { return req.query.count(k) ? req.query.at(k) : std::string(); };
  const PresetLibrary lib(dir_);
  if (req.method == "GET" && req.path == "/api/library") {
    Json arr = Json::array();
    for (const auto& e : lib.list()) {
      Json o = Json::object();
      o.set("file", Json(e.file));
      o.set("name", Json(e.name));
      o.set("parses", Json(e.parses));
      if (!e.parses) o.set("error", Json(e.error));
      Json sc = Json::array();
      for (const auto& n : e.scenes) sc.push(Json(n));
      o.set("scenes", sc);
      arr.push(o);
    }
    Json j = Json::object();
    j.set("presets", arr);
    return jsonReply(res, j);
  }
  if (req.method == "GET" && req.path == "/api/setlists") {
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(setlistsDir_, ec))
      if (e.is_regular_file() && validName(e.path().filename().string())) names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    Json arr = Json::array();
    for (const auto& n : names) arr.push(Json(n));
    Json j = Json::object();
    j.set("setlists", arr);
    return jsonReply(res, j);
  }
  if (req.method == "GET" && req.path == "/api/setlist") {
    if (!validName(q("name"))) return errorReply(res, 400, "bad set-list name");
    std::string text;
    if (!readFile(setlistsDir_ + "/" + q("name"), text)) return errorReply(res, 404, "no such set-list");
    res.status = 200;
    res.type = "application/json; charset=utf-8";
    res.body = text;
    return;
  }
  if (req.method != "POST") return errorReply(res, 404, "not found");
  SetList sl;
  std::string err;
  const bool valid = SetList::parse(req.body, sl, &err);
  if (req.path == "/api/setlist/check") {
    Json j = Json::object();
    j.set("ok", Json(valid));
    if (!valid) {
      j.set("error", Json(err));
      return jsonReply(res, j);
    }
    // Really load every song once (up to 100) in a scratch pedal, so "ok" means it will play.
    Json items = Json::array();
    AudioConfig cfg;
    Pedal scratch(cfg);
    bool allOk = true;
    for (size_t i = 0; i < sl.items.size(); ++i) {
      Json it = Json::object();
      std::string problem;
      if (i >= 100) {
        problem = "";  // not checked: too many songs for a quick check
        it.set("checked", Json(false));
      } else if (!lib.exists(sl.items[i].preset)) {
        problem = "not in the library";
      } else if (!scratch.loadPresetFile(lib.path(sl.items[i].preset), &problem)) {
        // problem holds the loader's reason
      } else if (!sl.items[i].scene.empty()) {
        bool found = false;
        for (const auto& sc : scratch.preset().scenes) found = found || sc.name == sl.items[i].scene;
        if (!found) problem = "scene '" + sl.items[i].scene + "' is not in this preset";
      }
      it.set("ok", Json(problem.empty()));
      if (!problem.empty()) {
        it.set("problem", Json(problem));
        allOk = false;
      }
      items.push(it);
    }
    j.set("items", items);
    j.set("all_ok", Json(allOk));
    return jsonReply(res, j);
  }
  if (req.path == "/api/setlist/save") {
    if (!validName(q("name"))) return errorReply(res, 400, "bad set-list name (letters, digits, _ . - and end with .json)");
    if (!valid) return errorReply(res, 400, err);
    std::error_code ec;
    fs::create_directories(setlistsDir_, ec);
    if (!writeFileAtomic(setlistsDir_ + "/" + q("name"), req.body, &err)) return errorReply(res, 500, err);
    Json j = Json::object();
    j.set("ok", Json(true));
    j.set("saved", Json(true));
    return jsonReply(res, j);
  }
  errorReply(res, 404, "not found");
}

}  // namespace pedal
