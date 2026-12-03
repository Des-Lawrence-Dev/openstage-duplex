#pragma once
// Live-screen renderer: draws a declarative layout (contracts/screen-layout-format.md) from the state bus.
// The same code runs on the pedal's touchscreen, in tests, and in the companion app's preview.
//
// A layout is JSON pages of widgets on a grid. Widgets read state-bus keys; taps map to the same actions a
// footswitch binding can run, so a screen can do nothing a footswitch couldn't. The only extra action is
// UI-local: {"action":"page","target":"<page id>"}.

#include <string>
#include "ui/gesture.hpp"
#include <vector>

#include "control/state_bus.hpp"
#include "core/json.hpp"
#include "ui/canvas.hpp"

namespace pedal {

struct Widget {
  std::string type;
  int col = 0, row = 0, cols = 1, rows = 1;
  Json cfg;
};

struct Page {
  std::string id;
  std::string takeover;  // condition: while true this page is shown instead of the current one (e.g. the tuner)
  int cols = 12, rows = 6, gap = 8;
  std::vector<Widget> widgets;
};

struct Layout {
  std::string name;
  int width = 1024, height = 600;
  std::vector<Page> pages;

  static bool parse(const std::string& jsonText, Layout& out, std::string* err);
  static bool load(const std::string& path, Layout& out, std::string* err);
  int pageIndex(const std::string& id) const;  // -1 if unknown
};

struct Rect {
  float x = 0, y = 0, w = 0, h = 0;
  bool contains(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
};

// Where a widget lands on a page of the given pixel size.
Rect widgetRect(const Page& p, const Widget& w, int width, int height);

// "{preset.name} - {scene.name}"; {key} is replaced by the state value, {key|N} formats numbers with N decimals.
// Missing keys expand to "".
std::string expandTemplate(const std::string& tmpl, const StateBus& bus);

// Small safe expression language for `lit`, `visible`, `{= expr}` template parts and "=expr" colours:
// state keys (backtick-quote keys with spaces), 'strings', numbers, true/false, + - * / % (+ joins strings),
// == != < <= > >=, && || !, parentheses, functions if(c,a,b) min max abs clamp(x,lo,hi) round(x[,n])
// upper lower len str(x[,n]). Errors evaluate to false (conditions) or "" / "?" (text).
std::string evalText(const std::string& expr, const StateBus& bus, std::string* err = nullptr);
bool evalCondition(const std::string& expr, const StateBus& bus, std::string* err = nullptr);

void renderPage(const Layout& l, int pageIndex, const StateBus& bus, Canvas& c);

struct TapHit {
  bool hit = false;
  Json action;      // {action,target,...}; empty object if the widget is only informational
  Json hold;        // button `on_hold` action (long press), if any
  std::string widget;
};

// A knob under the finger: its bound key (param.<node>.<param>) and displayed range.
struct KnobHit {
  bool hit = false;
  std::string key;
  double lo = 0, hi = 1;
};
// The page actually shown: a page whose "takeover" condition holds wins over the navigated page.
int effectivePage(const Layout& l, int page, const StateBus& bus);
KnobHit knobAt(const Layout& l, int pageIndex, const StateBus& bus, float x, float y);
TapHit hitTest(const Layout& l, int pageIndex, const StateBus& bus, float x, float y);

// One scribble strip (a small display above a footswitch): colour edge, label, LED. `n` is 1-based.
void renderStrip(Canvas& c, const StateBus& bus, int n, float x, float y, float w, float h);
// All strips as a montage: two rows, switches 6..10 above 1..5 like the unit's layout (up to 10).
void renderStripMontage(Canvas& c, const StateBus& bus, int switches = 10);

// Pick the layout to show: an explicit file, else the preset's own `screen` (relative to the preset file),
// else the built-in default.
bool resolveLayout(const std::string& layoutPath, const std::string& presetPath, const std::string& presetScreen, Layout& out, std::string* err);

// Built-in screens used when a preset names none.
std::string defaultLayoutJson();

// A UI session: current page, touch handling. Taps run pedal actions through `act` and page changes locally.
class ScreenSession {
 public:
  ScreenSession(const Layout& l, StateBus& bus) : layout_(l), bus_(bus) { publishPage(); }
  int page() const { return page_; }
  bool setPage(const std::string& id);
  void nextPage();
  void prevPage();
  // Gesture input (touch panel or browser): down/move/up with timestamps in ms. Returns the pedal actions to run.
  //   tap = as tap(); long press = a button's `on_hold`; dragging a knob up/down sets its parameter;
  //   a quick horizontal swipe (not on a knob) changes page. Page changes happen here, not in the returned list.
  std::vector<Json> pointer(const PointerEvent& e, int64_t nowMs);
  std::vector<Json> tick(int64_t nowMs);  // call regularly so long presses fire while the finger is still down
  void render(Canvas& c) const { renderPage(layout_, effectivePage(layout_, page_, bus_), bus_, c); }
  // Returns the action to run on the pedal (null if the tap was UI-local or hit nothing).
  Json tap(float x, float y);
  const Layout& layout() const { return layout_; }

 private:
  const Layout& layout_;
  StateBus& bus_;
  std::vector<Json> handle(const std::vector<Gesture>& gs);
  bool runLocal(const Json& action);
  void publishPage();
  int page_ = 0;
  GestureRecognizer gr_;
  bool knobActive_ = false, lastDragKnob_ = false;
  std::string knobKey_;
  double knobLo_ = 0, knobHi_ = 1, knobStartFrac_ = 0;
};

}  // namespace pedal
