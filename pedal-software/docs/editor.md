# Preset editor (browser)

```
./build/pedal_edit --dir presets          # then open http://127.0.0.1:8090
```

Edit a preset's signal chain without touching JSON. Status: working and tested in a browser in the cloud;
not yet tried on your Mac.

## What you can do
- **Open** any preset in the folder (left list) or **New**. **Save** writes it back and keeps the previous
  version as `name.json.bak`. A preset that does not load is refused unless you confirm "save as work in
  progress".
- **See the chain** as a graph (inputs on the left, flowing right). Bypassed nodes are dimmed, stereo nodes tagged.
- **Add after selection** inserts a node of any type from the catalogue into the selected node's single outgoing
  connection (or just connects it if there are several). **Connect**: select the source, press Connect, click the
  target. Click a connection to set its gain or remove it. **Delete selected** removes a node and bridges its
  neighbours when it had one input and one output.
- **Edit a node**: rename (scenes and control bindings that mention it are updated), bypass at load, stereo,
  every parameter with its real range (slider + number), and the node's config JSON.
- **Live checking**: after every change the preset is built exactly as the pedal would (in a scratch engine,
  nothing is played). The footer shows "Loads OK" or the exact problem, and compute (now / peak scene / all on)
  and memory against the **cartridge profile** you pick in the top right.
- **Undo** (button or Ctrl/Cmd-Z), 60 steps.
- **Scenes tab**: add, rename, duplicate, reorder and delete scenes; pick the default scene; per scene set which
  nodes are bypassed/active and which parameters change (each parameter shows its range). Renaming a scene
  updates the controls that recall it.
- **Controls tab**: one row per binding: source (footswitch, knob or expression pedal), when (press, release,
  tap, hold for footswitches), action, target (the pickers list only valid nodes, scenes or parameters), the
  extra field the action needs (bypass/activate, nudge step, host message), strip label and colour.
- **Set-lists tab**: pick or create a set-list (`pedal_edit --setlists DIR`, default `<presets>/../setlists`), add songs from
  the preset library, label, reorder and remove them. *Check* loads every song in a scratch pedal and reports missing files,
  preset errors and scene names that do not exist; *Save* validates and writes atomically (keeps a `.bak`).
- **JSON tab**: the whole preset as text, for anything not covered by the other tabs (e.g. the `screen` path).
  Edits apply when you leave the field or switch to another tab.

## Notes and limits
- `chains` shorthand is expanded into `edges` when a preset is opened, so a saved preset uses `edges`.
- The screen layout is still edited as JSON (a visual screen designer is not built). Deleting a node or scene that
  something refers to shows the problem in the footer instead of silently fixing it (renames are fixed up).
- The graph layout is automatic (no dragging); a very wide preset scrolls sideways.
- Auditioning (hearing the edit) is not wired in: render with `pedal_render` or run `pedal_live` on the saved file.
- Security: the server listens on 127.0.0.1 only; requests must carry a local Host header and, for saves, a
  same-origin Origin; file names are limited to `[A-Za-z0-9._-]+.json` inside the folder. There is no login, so do not
  expose it with a tunnel.
- Structure: `src/ui/editor_api.*` (REST back end, socket-free and unit-tested), `src/ui/http_server.*`
  (tiny local server), `src/ui/editor_page.cpp` (the page), `tools/pedal_edit.cpp`.

## Screen tab: the live-screen designer

The **Screen** tab edits the touchscreen layouts (`screens/*.json`, format in `contracts/screen-layout-format.md`).

- Pick a layout file, or **New** to start from the built-in default. **Save layout** validates it with the real
  loader (a layout that does not load is never written), keeps a `.bak` and writes atomically.
- **Use for this preset** sets the preset's `"screen"` path (relative to the preset file); save the preset to keep it.
- Pages: add, delete, rename (buttons that switch page are re-pointed), grid columns / rows / gap, screen size.
- The preview is rendered by the same C++ renderer the pedal uses (`POST /api/screen/render`), from the **saved**
  preset played briefly so meters move. Choose the scene to show, and tick *fake host* to see transport and tracks.
- Click a widget in the preview or the list to edit it: position on the grid, text, bind keys, colours, `lit` /
  `visible` conditions, and what a button does when tapped (any footswitch action, or `page`). Duplicate, reorder
  (later widgets draw on top) and delete are there too. Undo covers layout edits.
- Invalid edits (for example a widget off the grid) show the loader's message under the toolbar and keep the last
  good preview.

Not done: dragging widgets or resizing by mouse (use the position boxes), previewing unsaved preset edits.
