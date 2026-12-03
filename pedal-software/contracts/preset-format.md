# Preset format (version 1)

A preset is one JSON file: a signal graph, optional scenes, and control bindings. The loader
(`src/preset/preset.cpp`) validates the whole document before anything reaches the audio thread.
A bad preset is rejected with a message naming the node/scene/control at fault, and the
previously loaded preset keeps playing.

Examples: `presets/lead_tone.json` (full demo), `presets/di_monitor.json` (minimal).

## Top level

| key | type | notes |
|---|---|---|
| `version` | number | must be `1` (default) |
| `name` | string | shown on screen |
| `nodes` | array | required, non-empty |
| `edges` | array | `{ "from", "to", "gain_db"? }` |
| `chains` | array | shorthand: `["a","b","c"]` = edges a→b, b→c |
| `scenes` | array | see below |
| `default_scene` | number | index into `scenes`, default 0 |
| `controls` | array | footswitch / knob / expression bindings |
| `screen` | string | optional path to a live-screen layout (see `screen-layout-format.md`) |

## Nodes

```json
{ "id": "amp", "type": "neural", "config": { "model": "builtin:demo_crunch" },
  "params": { "in_db": 0 }, "bypass": false }
```

`id` is unique and must not contain `.` (the dot separates node from parameter everywhere else).
`config` holds structural settings fixed at load; `params` are live, automatable values (clamped to
their range, with a warning if out of range).

### Neural Amp Modeler files

`config.model` can point at a `.nam` capture (neural nodes also take `"fast_math": false` to use exact activations instead of the default fast ones) (relative paths resolve against the preset's folder). The
WaveNet architecture is supported, including gated layers and Tanh/ReLU/Sigmoid activations. LSTM and
other architectures, grouped convolutions, condition DSPs and post-stack heads are refused with a
message saying which. A model trained at a different sample rate than the engine loads with a warning:
there is no sample-rate conversion yet. Details and the weight layout are in `src/neural/nam.hpp`.
**The importer has been checked against hand-built files, not yet against a real capture.** Try one
before relying on it. `pedal_sim --model-info file.nam` prints a model's cost, memory and speed.

### Stereo nodes

Add `"stereo": true` to run a node as a left/right pair (two independent instances sharing one set of
parameters and one bypass). Examples: `presets/stereo_ambient.json`.

- `input` / `output` need `bus_r` in `config` for the right channel (`"bus": "in1", "bus_r": "in2"`).
- `host_send`, `host_return`, `host_insert` need `tap_r` (a stereo host path uses two taps).
- Reverb lanes are offset slightly so the two tails differ.
- Connections: mono to mono and stereo to stereo go lane to lane; a mono source into a stereo node
  feeds both lanes; stereo into a mono node averages left and right. A stereo source cannot feed a
  mono `mixer` directly (make the mixer stereo or put a mono `gain` in between).
- `pan`, `width`, `pingpong` and `compressor` work across both channels, so they must be `"stereo": true` and take
  exactly one source (a mono source is fed to both sides).
- Other stereo nodes are not linked: a stereo `gate` or `drive` reacts to each side on its own.
- A stereo node costs twice the compute and memory. `split` cannot be stereo.

| type | config | parameters (range, default) |
|---|---|---|
| `input` | `bus` (below) | `trim_db` (-24..24, 0) |
| `output` | `bus` (below) | `level_db` (-80..12, 0); -80 = mute |
| `gain`, `split` | | `gain_db` (-80..24, 0) |
| `gate` | | `threshold_db` (-90..0, -60), `release_ms` (5..500, 80) |
| `drive` | | `drive` (0..1, .5), `tone` (0..1, .5), `level_db` (-24..12, 0) |
| `eq` | | `low_db`, `mid_db`, `high_db` (±15, 0); `low_hz` (40..400, 100), `mid_hz` (200..5000, 800), `mid_q` (.3..5, 1), `high_hz` (2000..12000, 4000) |
| `delay` | | `time_ms` (1..2000, 380), `feedback` (0..0.95, .35), `mix` (0..1, .3), `tone` (0..1, .6) |
| `reverb` | | `decay` (0..1, .5), `damp` (0..1, .5), `mix` (0..1, .25) |
| `cab` | `ir`: `builtin:cab_4x12` or a JSON file `{ "ir": [ ... ] }` (max 2048 taps) | `level_db` (-24..12, 0) |
| `pan` | stereo only | `pan` (-1..1, 0): constant power, unity at centre |
| `width` | stereo only | `width` (0..2, 1): mid/side; 0 = mono, 1 = unchanged |
| `pingpong` | stereo only | `time_ms` (1..1000, 300), `feedback` (0..0.95, .4), `mix` (0..1, .3), `tone` (0..1, .6) |
| `compressor` | stereo only | `threshold_db` (-60..0, -18), `ratio` (1..20, 4), `attack_ms` (.1..200, 10), `release_ms` (5..2000, 120), `makeup_db` (0..24, 0), `link` (0..1, 1): 1 follows the louder side, 0 treats sides independently |
| `mixer`, `join` | up to 8 inputs | `g0`..`g7` (-80..12, 0): gain per input, in the order edges were declared |
| `clap` | `path` (a `.clap` file, relative to the preset folder), optional `plugin_id`, optional `params` (list of parameter names to expose), optional `cost_macs` | the plugin's own parameters (first 16 visible writable ones, names lower-cased with `_`) |
| `lib` | `model`: any id from `library/library_index.json` (226 pedal/amp/cab/rack/mic models); cabinets also take optional `speaker` and `mic` ids | the model's controls, all 0..1, named as in `src/dsp/lib/library_registry.hpp` (e.g. `drive`, `tone`, `level`; `threshold`, `decay`, `depth`). Mono; behavioural models, not captures. |
| `neural` | `model`: `builtin:demo_clean`, `demo_crunch`, `demo_lead`, a Neural Amp Modeler `.nam` file, or a model JSON file | `in_db` (±24, 0), `out_db` (±24, -6) |
| `host_send` | `tap` (0..7) | `level_db` (-80..12, 0). Copies the signal to the host and passes it through. |
| `host_return` | `tap` (0..7) | `level_db`. A signal arriving *from* the host (backing track); has no inputs. |
| `host_insert` | `tap` (0..7) | `send_db`, `return_db` (-24..12, 0). Sends to the host and returns it; falls back to a latency-matched dry signal if the host is gone. |

### Buses

Presets never address hardware; they address logical buses, and the carrier board's routing maps
those to connectors.

- inputs: `in1`, `in2`, `usb_in_1` .. `usb_in_4`
- outputs: `main_l`, `main_r`, `usb_out_1` .. `usb_out_4`, `phones_l`, `phones_r`

## Edges, splits and joins

- One output may feed any number of nodes (a split). Declare an edge for each.
- Several edges into a single-input node are summed (a join). A `mixer`/`join` node keeps them
  separate so each has its own gain.
- `gain_db` on an edge scales that connection only.
- The graph must be acyclic. **Latency is aligned automatically**: every input to a node is delayed
  to arrive with the slowest one (e.g. a `host_insert` lane beside a plain chain), so parallel lanes
  stay in time at every join. `Graph::edgeCompensation()` reports the delay inserted.

## Scenes

A scene is a set of overrides applied atomically (all land in the same audio block):

```json
{ "name": "Lead",
  "params": { "amp.in_db": 4, "delay.mix": 0.3 },
  "bypass": { "drive": false, "delay": false } }
```

Recalling a scene sets every parameter/bypass that *any* scene touches: values the scene lists use
its value; the rest return to the preset's base value. Manual tweaks therefore never accumulate
across scene changes.

## Controls

```json
{ "source": "fs3", "on": "press", "action": "scene", "target": "Clean",
  "label": "CLEAN", "color": "teal" }
```

`source`: `fs1`..`fs10`, `knob1`..`knob4`, `exp1`, `exp2` (panel, via `surface-protocol.md`; `sw<n>` for extra panel switches), and MIDI input: `pc.<n>` (program change, as a press), `cc.<n>` (controller, a 0..1 value like an expression pedal), `note.<n>` (note on = press, off = release).
`on` (switches): `press` (default), `release`, `tap` (released before the hold time), `hold`
(held longer than 500 ms). A tap and a hold on the same switch don't both fire.
Knobs send signed detent counts; expression pedals send 0..1.

| action | target | extra fields |
|---|---|---|
| `toggle_bypass` | node id | |
| `midi` | `message`: a MIDI message object (below), sent out `--midi-out`; `"value": "input"` on a cc uses a knob/expression value |
| `next_preset`, `prev_preset` | none: step through the set-list or library (skips songs that will not load) |
| `goto_preset` | target: position in the set-list, 1 or more |
| `set_bypass` | node id | `value`: 1 = bypassed, 0 = active |
| `scene` | scene name | |
| `next_scene`, `prev_scene` | | wraps around |
| `param` | `node.param` | `from`/`to` (default: the parameter's range). Maps 0..1 onto it. |
| `param_nudge` | `node.param` | `step`: fraction of range per detent (default 0.02) |
| `tap_tempo` | delay node id | sets `time_ms` from the interval between taps (150 ms - 2.5 s) |
| `host` | | `message`: JSON sent to the host (see `host-protocol.md`) |
| `mode` | `standalone` / `interface` / `hybrid` | |
| `tuner` | `on` / `off` / `toggle` (default) | turns the tuner on or off; the touchscreen switches to the tuner page while it is on |

`label` and `color` feed the scribble strip. The LED state is derived: lit when the target is
active (`toggle_bypass`/`set_bypass`) or is the current scene (`scene`).

## Budgets

On load the pedal estimates compute (MAC/s) and memory for the preset against the installed
cartridge's `ResourceProfile` and refuses a preset that does not fit, telling you the figures.
Under the default `Scenes` policy the most expensive scene must fit, and later toggles or scene
changes that would exceed the budget are refused; under `Strict` every node must fit at once.
Full details: `docs/resource-budget.md`.

## MIDI output

Messages are objects (channel 1..16, default 1; numbers 0..127):

```json
{ "type": "pc", "program": 5, "bank": { "msb": 0, "lsb": 2 } }
{ "type": "cc", "controller": 11, "value": 64 }          // or "value": "input" on an exp/knob control binding
{ "type": "note_on", "note": 60, "velocity": 100 }       // note_off likewise
{ "type": "sysex", "data": [126, 127, 9, 1] }            // or "data": "7e 7f 09 01"; F0/F7 are added for you
{ "type": "mmc", "command": "play" }                     // stop pause record rewind fast_forward; optional "device"
{ "type": "start" }                                      // stop, continue: system real-time
```

They can be sent three ways, all validated when the preset loads (a bad message names where and why):
- a control binding with action `midi` and a `message`;
- a scene's `"midi": [ ... ]`, sent when the scene is recalled (use it to change an amp's channel or a rig's snapshot);
- the preset's `"midi_on_load": [ ... ]`, sent when the preset loads, before its first scene.

`pedal_live --midi-out DEVICE` writes them to a raw MIDI byte device (ALSA rawmidi node, USB-MIDI, a FIFO).
A host cannot make the pedal send MIDI (`pedal` messages from the host exclude `midi`). Not built: CoreMIDI
(macOS virtual ports), 5-pin DIN at 31250 baud, MIDI clock output.

## Tempo sync

```json
"tempo_sync": [ { "node": "delay", "division": "1/8." } ]
```

Each entry makes a node's `time_ms` follow the tempo: `time_ms = beats * 60000 / bpm`, clamped to the parameter's range.
`division` is `1/1`, `1/2`, `1/4`, `1/8` or `1/16`, optionally dotted (`.`, x1.5) or triplet (`t`, x2/3). The node must have a
`time_ms` parameter and exist. The tempo comes from `tap_tempo` (a tap interval is one quarter note; for a synced delay the tap
sets the tempo instead of `time_ms`) or from the host transport while it is playing (`host.transport.bpm`). Until a tempo is
known the delay keeps its own `time_ms`. The current tempo is the state key `tempo.bpm`. Valid tempo range 20-400 bpm.
