# Pedal Companion

Desktop-style editor for the pedal. Runs in any modern browser (Chrome/Edge/Safari), no install.

## Run it
- With the engine (recommended): `./cbuild/pedal_edit --dir presets --assets .` then open http://127.0.0.1:8090/companion/index.html.
  Enables **Check on pedal engine** (builds the preset exactly as the pedal would) and **Save** (writes presets/ and setlists/ through the editor API, keeping .bak files).
- Standalone: open `companion/index.html` from disk (needs `../library/art`). Save writes into a folder you pick (Chrome/Edge) or downloads a bundle.
- macOS: double-click `Open Companion.command` (starts pedal_edit if built, then opens the browser).

## Use it
- Drag any card from the library onto the chain (or double-click). Drag blocks to reorder; select a block to edit knobs, cab speaker and mic.
- Choose **Editing: Scene …** on the Chain tab to record per-scene overrides. Controls tab assigns footswitches/knobs/expression (real `controls` array).
- Bank & Setlists tab: drag songs into setlists, drag to reorder, pick the starting scene. Drop a preset `.json` anywhere to import (single-chain presets only).
