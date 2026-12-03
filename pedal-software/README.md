# Pedal Software

The software that runs on the pedal: a single audio-graph engine that can run on-device DSP and
neural models, act as a USB audio interface, or split any point of the signal chain out to a host
computer (MainStage, Logic, Ableton, plugin hosts) and bring it back. Plugins can also load on the pedal itself as chain nodes (CLAP, in-process, early: `docs/plugins.md`).

C++17, no third-party dependencies. Written to compile on macOS, Linux and (later) the pedal's own
Linux image.

## Build and run

You need a C++17 compiler (`c++`, which on a Mac means Xcode Command Line Tools: `xcode-select --install`).

```sh
sh build.sh                      # or: cmake -B build && cmake --build build
./build/pedal_tests              # 47 tests
./build/pedal_sim --seconds 6 --wav demo.wav
```

`pedal_sim` loads `presets/lead_tone.json`, plays a footswitch script (scene changes, drive on/off,
host FX, host transport, a knob turn), runs a simulated host, and prints levels, latency, compute
cost, and the state-bus values a screen would show. Open `demo.wav` to listen (the demo neural models use
random weights; they test the machinery, they don't sound like an amp).

Useful options: `--preset file.json`, `--script "0.5:fs5:press,0.6:fs5:release"`, `--no-host`,
`--block 32`, `--rate 96000`. Run one test group with `./build/pedal_tests neural`.

## Layout

```
src/core/      types, JSON, parameters, lock-free queues
src/dsp/       Node, Graph (latency alignment), built-in nodes
src/neural/    WaveNet-lite model + runner
src/host/      HostLink: audio between pedal and host
src/engine/    Engine: the real-time loop, modes, safety
src/preset/    preset loader + validation
src/control/   Pedal (control facade), StateBus, HostBridge
tools/         pedal_sim
tests/         test suite
presets/       example presets
contracts/     file and protocol formats other software depends on
docs/          architecture, resource budget and roadmap
```

## Read next

- `docs/architecture.md` - how it fits together and the real-time rules
- `contracts/preset-format.md` - write your own presets
- `contracts/host-protocol.md`, `contracts/state-keys.md` - what the companion app and the host agent talk to
- `tools/pedal_render.cpp` - render a preset to a WAV file you can listen to (`bash build.sh`, then `build/pedal_render --help`)
- `docs/resource-budget.md` - processing and memory budget, cartridge profiles, calibration
- `docs/roadmap.md` - what is built, what isn't, and the caveats

## Live audio
`./build/pedal_live --list-devices`, then `./build/pedal_live --device UMC --preset presets/lead_tone.json`. See `docs/live-audio.md` (macOS CoreAudio; `--sim` runs a simulated card anywhere).

## Screens
`./build/pedal_ui --preset presets/lead_tone.json --out screen.png` renders the live screen; `./build/pedal_live --sim --ui 8080` serves it in a browser with clickable footswitches. Layouts: `screens/`, format: `contracts/screen-layout-format.md`.

`--fb /dev/fb0 --touch /dev/input/event0` drives a real framebuffer and touch panel on Linux, see `docs/display.md` (untested on hardware).

## The touchscreen UI
`pedal_live --ui 7700 --preset presets/lead_tone.json` serves it to a browser (or `--fb` / `--touch` on the device): ten pages (Perform, Library, Scenes, Chain, Edit, Controls, I/O, Host, Settings, System). Plus a full-screen chromatic tuner while the tuner is on (`docs/tuner.md`). See `docs/ui.md`. Change pages in `tools/gen_layout.py`.

## Host agent, MIDI out, ALSA
`pedal_live --host-port 7700` opens the host control plane; `pedal_agent --port 7700 --adapter sim` is a fake DAW, `--adapter midi --midi-in DEV --midi-out DEV` follows MIDI clock/transport and sends MMC/program change/CC (`contracts/host-protocol.md`). `--midi-out DEVICE` lets presets send MIDI (`midi` action, scene `midi`, `midi_on_load`; `contracts/preset-format.md`). On Linux with libasound installed `build.sh` adds the ALSA backend automatically. None of this has run on real DAWs or sound cards.

## Set-lists and settings
`--setlist gig.json --settings settings.json` plays a set-list and remembers where you were, plus expression calibration and panel brightness. Controls `next_preset`, `prev_preset`, `goto_preset` move through songs. See `docs/persistence.md`.

## Hardware panel and MIDI
`--surface /dev/ttyACM0` talks to the front-panel microcontroller (footswitches, encoders, expression pedals, LEDs, scribble strips) using `contracts/surface-protocol.md`; `--midi-in DEVICE` takes MIDI (`pc.N`, `cc.N`, `note.N` control sources). Stdin commands `exp-learn N` / `exp-done N` calibrate an expression pedal. Untested on real hardware.

## Editing presets
`./build/pedal_edit --dir presets --screens screens`, then open http://127.0.0.1:8090. See `docs/editor.md`.
