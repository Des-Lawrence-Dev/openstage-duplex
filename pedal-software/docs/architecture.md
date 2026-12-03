# Pedal software architecture

## One engine, three modes

A single audio graph engine runs everything, so Standalone, Interface and Hybrid are the same code
with different wiring rather than separate products.

| mode | what happens |
|---|---|
| Standalone | The preset graph runs on the pedal. Host taps are disabled. |
| Interface | The graph is bypassed; the pedal is a plain USB audio interface (inputs -> USB out, USB in -> mains/headphones, optional direct monitoring). |
| Hybrid | The graph runs, and any point in it can be tapped to the host and returned (`host_send`, `host_return`, `host_insert`). |

A mode change mutes briefly and fades back in over 10 ms. Preset changes crossfade between the outgoing and incoming graph over
10 ms, so there is no click and no silent gap.

## Layers

```
 control thread                         audio thread
 ──────────────                         ────────────
 Pedal (control/pedal.*)                Engine::process (engine/engine.*)
   presets, scenes, bindings              drains commands, runs graph(s),
   StateBus, HostBridge                   master gain, limiter, meters
        │  Command queue (SPSC, lock-free)  ▲
        └──────────────────────────────────►│
        ◄──────────────────────────────────┘
           Event queue: meters, CPU, retired graphs

 Graph (dsp/graph.*)  topological order, delay compensation
   Node (dsp/node.*)  params, smoothing, bypass crossfade, latency-matched dry path
     built-ins (dsp/nodes.*), neural (neural/wavenet.*), host nodes
 HostLink (host/host_link.*)  lock-free audio FIFOs to/from the USB driver
```

### Real-time rules (audio thread)

- No allocation, locks, file access or logging inside `Engine::process`. All buffers are sized when
  a graph is compiled.
- The control thread never touches a graph the audio thread is running. It builds a new `Graph`,
  hands ownership over in a `SwapGraph` command, and gets the old one back in a `GraphRetired`
  event to free it.
- Parameter and bypass changes are commands. A scene is one *batch* (`BeginBatch` ... `EndBatch`)
  that the engine applies all at once at a block boundary.
- Denormals are flushed to zero on x86; a safety limiter holds outputs under full scale.
- A CPU watchdog (optional) moves to a pass-through safe mode if blocks keep missing their deadline.

### Graph compilation

`Graph::compile()` orders nodes, rejects cycles, and works out each node's arrival time. Any input
that arrives earlier than the node's latest input gets a delay line, so parallel lanes with different
latencies (a host round trip beside a plain chain) line up at every join. It also adds up the
worst-case cost for budgeting (see `preset-format.md`).

### Neural models

`WaveNetRunner` runs a dilated causal convolution network (the architecture used by common amp
capture formats) sample by sample with per-layer history rings, so state carries across block
boundaries exactly (tested at block sizes 1, 64, 100). Its receptive field is checked against the
model (tested: an impulse has zero effect after exactly `receptiveField()` samples).

The built-in `demo_*` models use deterministic random weights. They exercise cost, latency and
state handling and are **not** meant to sound like an amplifier. Real captures plug in behind the
same `WaveNetModel` interface (see `roadmap.md`).

### State and UI

Everything the UI displays is published on the `StateBus` (`contracts/state-keys.md`). The UI never
reads engine internals. Footswitch LEDs/labels, meters, scene, host transport and backing-track
state all travel this way, which is also what lets the companion app mirror the unit.

## Threading contract

- `Pedal` methods other than `processBlock()` belong to **one** control thread.
- `processBlock()` belongs to the audio thread.
- `StateBus` is mutex-protected and safe to read from any thread; listeners run on the thread that
  called `set()`.
- Verified by the test suite under AddressSanitizer, UndefinedBehaviorSanitizer and ThreadSanitizer.

## Known limits of this first cut

See `roadmap.md`. Most important: stereo lanes are independent pairs (no cross-channel nodes yet), there is no real audio backend yet (the simulator
stands in), and timings are from a shared cloud machine, not target hardware.

## Offline rendering

`src/audio/` holds a WAV reader/writer and `renderOffline()`, which drives `Pedal::processBlock` from
files or a synthetic signal with no sound hardware. `tools/pedal_render.cpp` wraps it: preset in, WAV
out, optional scene changes on a timeline and a tail for reverb/delay. A real-time backend would call
`processBlock` from the device callback in the same way.
