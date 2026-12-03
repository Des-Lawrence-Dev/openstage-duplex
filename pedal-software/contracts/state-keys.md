# State bus keys

Everything the UI shows comes from the state bus (`src/control/state_bus.*`): a flat map of
dotted keys to JSON values. The touchscreen, scribble strips, and the companion app's live-screen
designer all bind to these keys. Meters are in dBFS (floor -90), rounded to 0.1.

## Device

| key | value |
|---|---|
| `mode` | `"standalone"` / `"interface"` / `"hybrid"` |
| `monitor` | bool - direct monitoring in interface mode |
| `safe_mode` | bool - pass-through safety mode (watchdog or manual) |
| `cpu.load_pct` | number - audio-thread load, smoothed |
| `meter.in.<bus>` | dBFS, e.g. `meter.in.in1` |
| `meter.out.<bus>` | dBFS, e.g. `meter.out.main_l` |

## Preset and scenes

| key | value |
|---|---|
| `preset.name` | string |
| `preset.cost_pct` | % of the compute budget the preset needs under the active policy |
| `budget.profile`, `budget.policy` | cartridge profile name; `scenes` or `strict` |
| `budget.live_pct` | % of compute budget used by the nodes active right now |
| `budget.scene_peak_pct`, `budget.worst_case_pct` | most expensive scene; all nodes on |
| `budget.ram_pct`, `budget.ram_mb` | memory the preset holds, as % of available and in MB |
| `thermal.temp_c`, `thermal.state` | latest reading; `normal`, `warm`, `shedding` or `critical` |
| `thermal.derate_pct`, `thermal.shed` | share of the budget currently allowed; ids of nodes bypassed to cool down |
| `budget.refused` | reason the last toggle or scene change was refused; empty if none |
| `preset.latency_samples`, `preset.latency_ms` | longest input-to-output path |
| `preset.scenes` | array of scene names |
| `scene.count`, `scene.index`, `scene.name` | current scene |
| `node.<id>.bypass` | bool |
| `param.<id>.<param>` | number, current value |
| `range.<id>.<param>` | `[min, max]` of that parameter (so a knob widget can scale itself) |

## Footswitches (scribble strips)

`fs.<n>.label` (string), `fs.<n>.color` (colour name), `fs.<n>.led` (bool), for n = 1..10, from the
first labelled binding for that switch.

## Set-list

| key | value |
|---|---|
| `setlist.name` | set-list name |
| `setlist.index`, `setlist.count` | 1-based position and length |
| `setlist.item` | label of the current song (item label, else the preset's name) |
| `setlist.items` | array of every song's label (preset file name until it has been loaded) |
| `setlist.error` | empty, or why the last move failed or which songs it skipped |

## Control surface (front-panel MCU)

| key | value |
|---|---|
| `surface.connected` | bool: a frame arrived in the last 3 s |
| `surface.fw`, `surface.switches`, `.encoders`, `.expression`, `.strips` | from the MCU's HELLO |
| `surface.errors` | bad frames (CRC, truncated) seen so far |

## Host

| key | value |
|---|---|
| `host.connected` | bool |
| `host.app`, `host.version`, `host.protocol` | from `hello` |
| `host.transport.playing`, `.recording`, `.bpm`, `.bar`, `.beat`, `.pos_beats` | from `transport` |
| `host.tracks.count`, `host.track.<i>.name`, `.state`, `.level`, `.color` | from `tracks` |
| `host.state.<key>` | any value the DAW publishes with `states` |
| `host.marker.name`, `host.marker.bar` | from `marker` |
| `host.program.name`, `host.program.index` | from `program` |
| `host.underruns` | audio-link underrun count |

Adding a key: publish it with `StateBus::set()` on the control thread and add it here. Keys are
the public API of the UI, so rename them only with a version bump.


## Tempo

| key | value |
|---|---|
| `tempo.bpm` | Tempo used by `tempo_sync` delays (tap tempo or host transport); absent until known |

## Chain, controls (for the Chain, Edit and Controls pages)

| key | value |
|---|---|
| `chain.nodes` | array of `{id, type, on, cost}` in graph order; `cost` is the block's % of the compute budget |
| `chain.count` | number of blocks |
| `node.<id>.type` | block type |
| `node.<id>.params` | array of parameter names (what the Edit page shows knobs for) |
| `controls.list` | array of `{src, on, what, label}`: what each binding does |
| `controls.count` | number of bindings |

## I/O and system (published by `pedal_live` every 250 ms)

| key | value |
|---|---|
| `io.backend`, `io.device`, `io.rate`, `io.buffer`, `io.channels` | audio backend name, device name, Hz, frames, "N in / M out" |
| `io.latency_ms` | round trip including the preset's own latency |
| `io.xruns`, `io.late` | driver-reported xruns; callbacks that missed their deadline |
| `cpu.max_pct` | worst callback load so far, as % of the deadline (can exceed 100) |
| `system.version`, `system.uptime`, `system.surface`, `system.settings_file` | text for the System page |

## Tuner (`tuner.*`)

`tuner.on`, `tuner.mute` (outputs muted while on), `tuner.input` (0 = in1 .. 3 = usb_in_2), `tuner.ref` (Hz, 436-445),
`tuner.mode` (id), `tuner.mode_label`, `tuner.mode_index`; the reading: `tuner.active` (a note is shown, live or held),
`tuner.live` (current, not held), `tuner.note` ("C", "C#", ... or "-"), `tuner.octave`, `tuner.cents` (-50..+50, to the
nearest note, or to the target string in a tuning mode), `tuner.freq` (Hz), `tuner.string` (1 = highest string, 0 =
chromatic), `tuner.in_tune` (within 3 cents). Published about every 40 ms while the tuner is on.

## Settings (`settings.*`)

`settings.brightness` (percent), `settings.midi_channel` (0 = all), `settings.midi_label`, `settings.saved` (bool),
`settings.exp1.learning`, `.raw`, `.range` (and the same for `exp2`).

## Screen-local (`ui.*`, written by the screen itself, never by the pedal engine)

`ui.page` (current page id), `ui.node` (block selected for editing), `ui.scroll.<list id>` (list scroll offset).
