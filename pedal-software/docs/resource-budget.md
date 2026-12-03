# Processing and memory budget

The pedal runs neural amp models, impulse responses, effects and host taps on a fanless ARM
cartridge. This document explains how the software decides whether a preset fits, and what it does
when you ask for more than the cartridge can give.

> **Status: illustrative numbers.** The mechanism is built and tested. The figures for the Base,
> Performance and Pro grades in `profiles/cartridges.json` are placeholders until each is calibrated
> on a real cartridge with `pedal_sim --calibrate`. Timings from a shared cloud machine are not
> evidence of what the target will do.

## What is counted

**Compute** is a cost model in multiply-accumulate equivalents per second (MAC/s). Each node reports
`macsPerSample()`; a transcendental such as `tanh` counts as 20 MACs (`kTranscendentalCostMacs`).
A neural node's cost comes from its channel and layer counts. A bypassed node still copies its input,
which is counted as about one operation per sample.

**Memory** is every byte a preset holds: model weights and history, delay lines, reverb buffers,
impulse responses, per-node working buffers, the graph's own buffers (outputs, sums, latency
compensation) and the host audio link FIFOs (2 MB in total at present).

## Profiles

A `ResourceProfile` describes one cartridge grade:

| field | meaning |
|---|---|
| `peak_gmacs` | sustained throughput in cost-model units (measure it; do not copy a datasheet) |
| `usable_fraction` | share of peak the audio thread may plan on; the rest is headroom for cache misses, OS jitter, UI and host link. Default 0.5 |
| `ram_mb`, `reserved_mb` | RAM on the cartridge, and what the OS, UI and companion link keep for themselves |
| `illustrative` | true until the figures are calibrated on real hardware |

Usable compute is `peak_gmacs × usable_fraction`; usable memory is `ram_mb − reserved_mb`.
RAM is soldered on the cartridge, so a profile is also the upgrade path: a bigger cartridge is a
different profile.

## Two policies

- **Scenes (default).** The most expensive *scene* must fit. Nodes that no scene turns on cost
  nothing, so a preset can hold two heavy amps as long as no scene runs both. At run time the pedal
  **refuses** a footswitch toggle or scene change that would push the live load over budget, sets
  `budget.refused` to the reason, and keeps the current sound. This is the "more power than you can
  use at once" model Helix-style units use.
- **Strict.** Every node must fit with everything on. Nothing is ever refused at run time.

`allowOverBudget` loads and allows anything, for development. It is not for performance use.

## Reading the report

`pedal_sim --budget [--profile base] [--strict]` prints cost per node (largest first), the cost of
each scene, worst case, and the memory split between nodes, graph and audio link, then a verdict:

```
./build/pedal_sim --seconds 1 --budget --profile base
./build/pedal_sim --list-profiles
./build/pedal_sim --calibrate --budget          # measure this machine, then evaluate
./build/pedal_sim --measured 6.5 --budget       # supply a measured peak in GMAC/s
```

## Calibrating a real cartridge

1. Build for the cartridge (`bash build.sh`).
2. Run `pedal_sim --calibrate --budget`. It runs a single-thread, cache-warm neural workload for a
   second and replaces the profile's peak with what it achieved.
3. Put that number in `profiles/cartridges.json` with `"illustrative": false`.
4. Validate against reality: run a heavy preset and compare `budget.live_pct` with the measured
   `cpu.load_pct`. Adjust `usable_fraction` until the planned load leaves the headroom you want.
   Trust measured load over the estimate wherever they disagree.

## Thermal supervision (fanless)

With no fan, sustained load is bounded by passive cooling, so the pedal watches temperature and
backs off before the processor throttles. Feed it readings with `Pedal::reportTemperature()` or
`setTemperatureSource()` (polled once a second; `readLinuxThermal()` reads the hottest Linux thermal
zone). The state machine in `src/engine/thermal.*`:

| state | from (default) | what happens |
|---|---|---|
| normal | below 70 C | nothing |
| warm | 70 C | published only |
| shedding | 80 C | budget multiplied by 0.7; the costliest processing nodes (never inputs, outputs or host taps) are bypassed until the live load fits; toggles that would exceed the reduced budget are refused with a message saying the unit is hot |
| critical | 90 C | safe pass-through |

Falling back needs 5 C of hysteresis, and shed nodes return (cheapest-last-shed first) only after the
unit has stayed cool for 5 s and they fit. A node you switch yourself is never auto-restored.
The thresholds are placeholders: set them from the real cartridge's limits, and test with
`pedal_sim --temp 60:92` to watch the behaviour. Keys: `thermal.temp_c`, `thermal.state`,
`thermal.derate_pct`, `thermal.shed`.

## What real-size models cost

`tools/make_test_nam.py` writes random-weight `.nam` files at realistic layouts, and
`pedal_sim --model-info file.nam` reports cost, memory and measured speed. Figures from the shared
cloud machine, scalar code, one thread (indicative only, not the target):

| model layout | cost (cost model) | weights + state | speed here |
|---|---|---|---|
| lite (8 and 4 channels) | 223 MMAC/s | 11 + 24 KB | 17.7x real time |
| standard (16 and 8 channels, kernel 3, dilations to 512) | 870 MMAC/s | 54 + 193 KB | 5.6x real time |
| heavy (gated, 32 and 16 channels, 20 layers each) | 10.6 GMAC/s | 723 + 771 KB | 0.7x real time |

(Before the SIMD work the scalar runner managed 7.9x, 2.1x and 0.2x. Built with baseline x86-64 SSE2
at -O3; with `-march=native` on this machine's AVX2/AVX-512 the standard model reaches 8.0x. The
fast-math activations are on by default for neural nodes, with `"fast_math": false` to turn them off;
their output stays about 125 dB below the signal peak, which is inaudible.)

Takeaways: for neural amps **compute is the constraint, not memory**. A standard capture needs a
fraction of a megabyte, but about 0.9 GMAC/s, and a stereo node runs it twice. After vectorising,
this machine fits roughly five real-time standard models in one thread, but ARM figures are not
measured, so calibrate on the real cartridge and plan the grades around compute, not RAM.

## Stereo cost

A stereo node runs two instances, so it costs twice the compute and memory. The report marks these
`[stereo]`. Neural amps are the big item: a stereo neural node is two model runs.

## State keys

`budget.profile`, `budget.policy`, `budget.live_pct` (nodes active now), `budget.scene_peak_pct`,
`budget.worst_case_pct`, `budget.ram_pct`, `budget.ram_mb`, `budget.refused` (last refusal, empty if
none), and `preset.cost_pct` (the figure compared with the budget under the active policy).

## Limits to keep in mind

- The cost model counts arithmetic, not memory bandwidth. Large impulse responses and big models may
  be bandwidth-bound on a small cartridge; calibration with representative models is the check.
- The benchmark measures one thread. Multi-core scheduling of parallel branches is not built yet.
- The bundled demo neural models are small placeholders (tens of KB). Real captures are far larger
  and will dominate both compute and memory.
- Thermal supervision reacts to a temperature reading; it does not predict one. The passive cooling
  ceiling of the chassis is still unverified, and the thresholds are placeholders.
