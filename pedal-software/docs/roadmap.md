# Roadmap and honest status

## Built and tested (v0.1)

- Audio graph with splits, joins, multiple inputs/outputs, automatic latency alignment, cycle detection
- Node set: input/output buses, gain, gate, drive, 3-band EQ, delay, reverb, cabinet FIR, mixer,
  WaveNet-lite neural runner, host send / return / insert
- Engine: lock-free command/event queues, atomic scene batches, glitch-free graph swap, three modes,
  safety limiter, CPU watchdog, meters, compute-budget check
- Host link (lock-free audio FIFOs, fixed round trip, dry fallback) and host bridge (transport,
  tracks, DAW-driven states and actions, timeout)
- Preset loader with precise validation errors; scenes; footswitch/knob/expression/tap/hold bindings;
  tap tempo; LEDs and scribble-strip labels derived from state
- `pedal_sim`: renders a preset with a footswitch script and a simulated host; writes a WAV
- 76 tests / 11,348 checks, clean under ASan, UBSan and TSan
- Stereo lanes (a node can run as a left/right pair; see `contracts/preset-format.md`)
- Resource budget and thermal supervision (see `resource-budget.md`)
- Screen renderer and layout format (software canvas, widgets, touch actions), browser preview with clickable footswitches (`pedal_live --ui`), PNG tool `pedal_ui` (see `contracts/screen-layout-format.md`)
- Persistence: crash-safe writes, settings (expression calibration, brightness, MIDI channel, last song), preset library, set-lists with `next_preset` / `prev_preset` / `goto_preset` (see `persistence.md`)
- Full touchscreen UI: ten pages (Perform, Library, Scenes, Chain, Edit, Controls, I/O, Host, Settings, System) with a tab bar, scrolling lists, per-block parameter knobs, settings and system pages (`docs/ui.md`; browser-tested only)
- Set-lists tab in the editor (`pedal_edit --setlists DIR`), MIDI output (`midi` action, scene `midi`, `midi_on_load`, `pedal_live --midi-out`), expression language v2 (arithmetic, functions, `{= expr}`, `"=expr"` colours), ALSA backend (`device_alsa.cpp`, only run against a fake libasound via `tests/run_alsa_mock.sh`), host control plane over TCP (`pedal_live --host-port`) with `pedal_agent` (fake-DAW and MIDI adapters; no real DAW tried)
- Control-surface link to a front-panel MCU (framed serial protocol, switches/encoders/expression in, LEDs/strips out, link supervision), expression calibration and learn, encoder acceleration, MIDI input (`pedal_live --surface --midi-in`; tested against a fake MCU and a pty only, see `contracts/surface-protocol.md`)
- Chromatic tuner modelled on a Korg Pitchblack-style pedal: pitch tracker, engine input tap with output mute, tuning modes, reference pitch, takeover page (`docs/tuner.md`; measured on synthetic tones only)
- Touch gestures: tap, long press (`on_hold`), knob drag, page swipe (touch panel and browser)
- Framebuffer display sink and evdev touch input (`pedal_live --fb --touch`; tested against files/fifos only, see `display.md`)
- Browser preset editor `pedal_edit` (chain graph, parameters, live validation and budget, scenes and controls tabs, visual live-screen layout designer with preview; save with backup; see `editor.md`)
- Live audio I/O: device interface, simulated card, `LiveIo`, `pedal_live`, CoreAudio backend (see `live-audio.md`; hardware bring-up pending)

## Library and Companion editor (v0.9.6 integration)

- **Built and tested:** the Modular Pedal Library (226 node models: pedals, amps, cabs, racks, mic stages; 11 speakers selectable inside cabs) is compiled into the engine as the `lib` node
  (`src/dsp/lib/`). `lib_node_test` builds every model (0 failures); four rig presets load and render (`presets/*_rig.json`, `multi_fx_rack_i.json`, `studio_guitar_rack.json`); the full suite passes.
- **Companion editor** (`companion/index.html`, served by `pedal_edit --assets <software root>` at `/companion/index.html`, or openable straight from disk): library browser with art for all 237 items,
  drag-and-drop signal chain, knobs, scenes, footswitch/knob assignment, Bank > Setlist > Song tree, engine check and save through the editor API. Single linear chain per song only.
- **Sanitizers:** ASan+UBSan build of `lib_node_test`, `preset_check` and the full suite ran clean (0 reports).
- **Not done:** the on-pedal Library/Chain/Edit screen pages and the classic browser editor do not yet list library models (the classic editor links to Companion instead); layout mock-ups in the Pedal Architecture/Hardware folders were not updated with library blocks.
- **Caveats:** the Bank concept is not in the engine (setlists are; bank.json is written by Companion but nothing on the pedal reads it, and bank/setlist-level control layers are not honoured by `Pedal`).
  Library models are behavioural and have never been auditioned against hardware; 36 drive models are not schematic-fitted; compressors are mono; harmonizers monophonic.
  `studio_guitar_rack` clips on the synthetic test riff (peak 0.0 dBFS) and needs its output trim lowering. Not built on macOS/ARM or run under sanitizers here. Companion is a web app, not a native/Electron app.

## Not built yet (rough priority order)

1. **Linked stereo and multichannel.** Stereo is built as left/right lane pairs, with `pan`, `width` and
   `pingpong` as cross-channel nodes. A linked stereo `compressor` exists. Still to do: a linked gate,
   stereo-aware neural models, and more than two channels per path.
2. **Real-time audio backend (CoreAudio and ALSA written, both untested on hardware; JACK not planned).** See `live-audio.md`. Original note: ALSA / JACK / CoreAudio / the USB audio gadget driver feeding
   `Pedal::processBlock`. Offline rendering is built (`pedal_render`, `src/audio/`: WAV in/out, timeline scenes,
   a synthetic riff) so presets can be heard and tests can use real audio; live sound I/O is not.
   Best written and tested on a machine with audio hardware.
3. **Neural model import, remaining work.** `.nam` WaveNet import is built but unverified against a real
   capture. Still to do: verify with real files, NAM LSTM models, AIDA-X/RTNeural formats, a
   sample-rate converter for models trained at a different rate. The `.nam` runner is now vectorised (transposed
   weights, SIMD-friendly loops, fast tanh), 2.7x faster on x86; ARM/NEON speed and the ARM denormal flush
   are written but unmeasured. Hand-written NEON/AVX kernels and int8/fp16 are the next step if autovectorisation
   falls short on the cartridge.
4. **Hosted plugins** (CLAP done in-process and tested only with a test plugin, see `docs/plugins.md`; LV2 / VST3 not started) as graph nodes, run off the audio thread or with strict
   budgets, with plugin delay compensation feeding the existing latency system.
5. **Persistence, remaining:** companion-app sync, backup/restore bundles.
6. **UI, remaining:** the screen renderer exists (see Built). Scripting is an expression language (no Lua). Still to do: a macOS window target, DRM/KMS sink, a looper page (needs the engine feature first), adding/removing/reordering blocks on the device, renaming, and the companion app.
7. **Hardware I/O, remaining:** the panel MCU firmware itself, bitmap scribble strips, DIN MIDI at 31250 baud, the FX loop node, persistence of expression calibration.
8. **Host agent** (DAW-side plugin/script) implementing `contracts/host-protocol.md`; choose the
   control-plane transport.
9. Looper, modulation effects. (Tempo sync is built: `tempo_sync` in presets, tap tempo or host BPM. Compressor exists.)
10. OTA updates, crash recovery, and a boot path that gets to pass-through audio before the full UI is up.

## Follow-on from the compute decision (fanless ARM cartridge)

- Target is an ARM Linux image. The code is portable C++; add NEON-optimised neural inner loops and
  measure on a candidate cartridge. (The x86 denormal handling is already guarded by `__SSE__`; add the
  ARM equivalent.)
- **Done:** compute and memory budget with cartridge profiles, scene/strict policy, run-time admission
  control and a calibration benchmark (see `resource-budget.md`). Still to do: detect the installed
  cartridge and RAM at boot to pick the profile, and calibrate Base/Performance/Pro on real hardware.
- **Done:** thermal supervision with load shedding and safe-mode at critical (`resource-budget.md`). Still
  to do: real sensor wiring on the cartridge, thresholds from its datasheet, a predictive model of the
  passive cooling path, and a test rig to verify the ceiling.
- Keep real-time audio memory locked in RAM (no paging) and use the SSD only for streamed content.

## Known caveats

- **Timing figures are indicative only.** The simulator measured ~9x real time on a shared cloud
  machine, with occasional blocks slower than their deadline. That machine is not the target.
  Real-time performance must be measured on the actual compute module.
- The compute budget uses a multiply-accumulate estimate, not measured cost; profile figures are illustrative until calibrated.
- The host link's USB behaviour (clock drift, asynchronous feedback, device re-enumeration) is
  simulated with a loopback; real USB audio will need resync logic beyond `requestResync()`.
- `Pedal::loadPresetText` builds a graph on the calling thread; that can take a while for large
  models, so call it from a worker, not from a UI event handler.
