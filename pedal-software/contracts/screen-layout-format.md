# Live-screen layout format (v1, implemented)

How a user builds "what I want to see when playing live" and runs it on the pedal's touchscreen. A
**declarative JSON layout of widgets bound to state-bus keys**. One renderer (`src/ui/screen.*`) draws it
for the pedal, the tests, the browser preview (`pedal_live --ui`) and, later, the companion app.

Not built: sandboxed Lua scripting (see the end), a `tuner` widget, a
`graph_view` widget (needs the signal-chain topology published on the state bus).

## Why this shape
- Declarative layout is safe to load from anywhere, diffable, and editable by the visual designer in `pedal_edit` (Screen tab, see `docs/editor.md`).
- A screen can only read what the state bus publishes (`state-keys.md`), so it is independent of engine
  internals, and can only *do* what a footswitch binding can do (the same actions), plus switch page.
- Renderer-agnostic format; the built-in renderer is a dependency-free software canvas (anti-aliased
  shapes, embedded Inter SemiBold font, PNG output). It targets a framebuffer or a window equally.

## File

```json
{
  "version": 1,
  "name": "Gig screen",
  "size": [1024, 600],
  "pages": [
    { "id": "perform", "grid": { "cols": 12, "rows": 6, "gap": 8 }, "widgets": [ ... ] }
  ]
}
```

- `size`: pixels (64..4096). `pages`: at least one; `id` unique. `grid`: default 12x6, gap 8.
- A preset names its screen with `"screen": "path.json"` (relative to the preset file). With none, the
  built-in default (scene list, footswitch strips, system page) is used. Load errors say which page and
  widget is wrong.
- Every widget has `"type"` and `"at": [col, row, cols, rows]` on the page grid (must fit the grid).
  Optional on any widget: `"visible": "<condition>"`.

## Widgets

| type | fields | draws / does |
|---|---|---|
| `label` | `text` (template), `size` sm/md/lg/xl, `color`, `align` | text |
| `status` | | preset name, host connection, budget %, CPU %, temperature (when not normal), SAFE MODE, last refusal message |
| `meter` | `bind` (key or list of keys), `range` [-60,0], `label` | segmented level bar(s), green/amber/red |
| `knob` | `bind` (`param.<node>.<param>`), `label`, `unit`, `decimals`, `color`, optional `range` | arc knob; range defaults to the parameter's real range from `range.<node>.<param>` |
| `button` | `label` (template), `lit` (condition), `color`, `size`, `on_tap` (action) | tap target |
| `scene_list` | | one row per preset scene, current one highlighted; tapping a row recalls that scene |
| `transport` | | host play/record, bar.beat, BPM; "no host connected" otherwise |
| `tracks` | | backing tracks from the host: name, state, level |
| `strips` | `switches` (1..10) | the scribble strips: coloured edge, label, LED, two rows of five (6-10 above 1-5) |

Colours: names (`red orange amber yellow green teal cyan blue purple pink white grey`) or `#rrggbb`.

## Templates
`"{scene.name}  {cpu.load_pct|0}%"`: `{key}` is replaced by the state value; `{key|N}` formats a number with N
decimals; booleans show as on/off; a missing key shows nothing.

## Expressions (`lit`, `visible`, `{= expr}`, `"=expr"` colours)
A small safe expression language (this is the scripting layer; real Lua is not embedded). Values: state keys (put
keys with spaces in backticks, `` `host.state.Lead Boost` ``), `'strings'`, numbers, `true`/`false`.
Operators, loosest to tightest: `||`, `&&`, `== != < <= > >=`, `+ -` (`+` joins strings if either side is text),
`* / %`, unary `! -`, parentheses. Functions: `if(c,a,b)`, `min(a,b)`, `max(a,b)`, `abs(x)`, `clamp(x,lo,hi)`,
`round(x[,n])`, `upper(s)`, `lower(s)`, `len(s)`, `str(x[,n])`.
Truthiness: a non-empty string, non-zero number or true. Errors (bad syntax, unknown function, divide by zero)
never crash a screen: a condition is false, a `{= }` part shows `?`, a colour falls back to the default.
Where used:
- `lit`, `visible`: the whole field is an expression. Example: `scene.name == 'Lead'`, `cpu.load_pct > 80 || safe_mode`.
- Text templates: `{= expr}` inside any template. Example: `"CPU {= round(cpu.load_pct) }% {= if(cpu.load_pct>80,'HOT','ok')}"`.
- `color`: a value starting with `=` is evaluated, the result parsed as a colour.
  Example: `"=if(cpu.load_pct>80,'red','green')"`.

## Actions (`on_tap`, `on_hold`, list `on_select` / `on_toggle`)
The preset control actions (`preset-format.md`): `toggle_bypass`, `set_bypass`, `scene`, `next_scene`, `prev_scene`,
`param`, `param_nudge`, `tap_tempo`, `host`, `mode`, `next_preset`, `prev_preset`, `goto_preset`, `midi`, with the same
`target` and extra fields. Two more reach the pedal and exist only for the touchscreen (a preset or the host cannot send them):
`{"action":"setting","target":"<key>","value":v}` and `{"action":"setting_step","target":"<key>","delta":n}`, see `docs/ui.md`.
UI-local actions never leave the screen:
- `{"action":"page","target":"<page id>"}`
- `{"action":"ui_set","key":"ui.x","value":v}` and `{"action":"ui_step","key":"ui.x","delta":1,"min":0,"max":7,"wrap":false}`.
  Only keys under `ui.` can be written from a screen (`ui.node` = the block the Edit page shows, `ui.scroll.<list id>`, `ui.page`).
Every string in an action may contain `{key}` templates (nested ones too), expanded when the action runs, so a button can act
on "whatever is selected": `{"action":"toggle_bypass","target":"{ui.node}"}`. Templates may nest: `{node.{ui.node}.type}`, and
backtick keys in expressions too: `` !`node.{ui.node}.bypass` ``.

## More widgets
| type | what it does |
|---|---|
| `nav` | tab bar: `items: [{label, page}]`; the current page's tab is highlighted; tapping goes to that page |
| `list` | rows from a bus array (`bind`). `row`, `sub`: templates per row with `{i}` (0-based), `{n}` (1-based), `{count}`, `{item}`, `{item.field}`. `current_key` (+ `current_base` for a number, or `current_field` to match an object field) highlights a row. `on_select`: action for a tap on a row. `on_toggle` + `toggle_field` (default `on`): an ON/BYP pill at the right of each row. `id` is required for scrolling: scroll arrows appear when the rows do not fit and store the offset in `ui.scroll.<id>`. `row_h` (default 48), `empty` text |
| `param_grid` | knobs for every parameter of the block named by `node_key` (default `ui.node`), `cols` per row (default 4, max 12 knobs); drag a knob up/down to change it |
| `bar` | labelled horizontal gauge: `bind`, `range`, `unit`, `decimals`, `warn`, `crit` (turns amber / red) |
| `info` | label/value rows: `rows: [["Label", "{template}"], ...]` |
| `tuner` | LED cents strip, note and octave, string number, frequency and reference pitch; reads `tuner.*` (no config) |

A page may have `"takeover": "<condition>"`. While the condition holds that page is shown instead of the navigated page (the shipped
layout uses `tuner.on`), and it is skipped by swiping.

## Touch gestures
Recognised by `src/ui/gesture.*` (same on the touch panel and in the browser preview):

| gesture | does |
|---|---|
| tap | the widget's `on_tap` (buttons, scene list rows) |
| long press (0.5 s, finger still) | a button's `on_hold` action (any action, or `page`); no tap on release |
| drag up / down on a `knob` | sets the bound parameter over the knob's range (220 px = full range, relative to where it started) |
| quick horizontal swipe (not started on a knob) | left = next page, right = previous page, wrapping |

Buttons may have `on_hold` with or without `on_tap`. Vertical swipes and multi-finger gestures are recognised
but unused.

## Resolved design questions
- Expression syntax: the small language above (not Lua) for `lit`, `visible` and templates.
- Page switching: a `page` action on any button (so swipe or a footswitch binding can be added later).

## Still open
- Lua for the long tail (custom text, conditional colours): sandboxed, UI thread, read-only state, time budget.
- A `tuner` widget, drag on sliders/faders, pinch, and on-screen text entry.
- Font and asset packaging per screen (today: one embedded font, four sizes, ASCII only).
- Licensing/choice of the production renderer: this software canvas is enough for the touchscreen at the
  planned resolution but not tuned for a GPU path; revisit with the display hardware (LVGL/Qt are options).
