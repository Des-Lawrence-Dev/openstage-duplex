# Hardware specification (v0.3 design)

Status: design stage. Nothing here has been built or measured. Figures marked *target* are goals to validate on a prototype. Part-level costs are in [`../hardware/BOM.md`](../hardware/BOM.md).

## What it is

A hybrid guitar processor in three modes in one device:

1. **Standalone:** runs its own DSP and neural amp models on board.
2. **Interface / controller:** USB audio interface and control surface for host software (Logic, MainStage, Ableton, plugin hosts).
3. **Hybrid:** split the signal anywhere in the on-board chain, send it to the host, bring it back with timing kept aligned. Host and backing-track state show on the pedal.

## Controls and display

| Item | Spec |
|---|---|
| Footswitches | 10 (chassis can be built with 4-10), rear-mounted, each with LED ring and a scribble strip |
| Encoders | 6 endless push encoders with LED rings, 3 each side of the screen, each with a scribble strip |
| Screen | Large capacitive touchscreen (10-12in class) for live display and editing |
| Layout | Two angled footswitch rows (second row stepped up), screen and encoder zone tilted toward the player |
| Customisation | Footswitches, encoders and on-unit screens assignable to blocks, groups, scenes and host controls through the companion app |

## Compute and storage

- Fanless-by-default design with a swappable **ARM compute cartridge** (CM5-class or SMARC); RAM is soldered to the cartridge, so RAM and processor upgrades are done by swapping the cartridge.
- Cartridge grades planned: Base, Performance, Pro (each must fit within the chassis's passive cooling limit).
- M.2 NVMe SSD, user-upgradeable, for sample, impulse-response and model libraries.
- Cooling: heat spreader into the chassis. The current render also shows a rear fan above the mains inlet; whether it is fitted by default or optional is an open decision.

## Rear-panel I/O (per current render)

| Group | Connectors |
|---|---|
| Input A / B | 2 combo XLR / 1/4in (mic, line, 48V; Hi-Z guitar) |
| FX loop | 2 sends and 2 returns, 1/4in |
| Output L / R | XLR balanced L/R and 1/4in TRS balanced L/R, with ground-lift switches |
| Control | EXP 1-2, AUX 1-2, MIDI in, MIDI out, headphones |
| USB / network | USB-C (computer), USB-C (service), 2x USB-A, Ethernet, SD card, S/PDIF, word clock |
| Power | IEC C14 inlet with fuse (a knocked cable pulls out instead of breaking) |

## Audio targets (to validate, not measured)

- A-weighted dynamic range better than 110 dB analog-in to analog-out
- THD+N below -100 dB
- Low-jitter master clock on the audio board; compute slaves to it
- Isolated USB audio path to avoid ground-loop hum

## Mechanical

- Baseline geometry (to test): depth 330 mm, front edge 40 mm, rear height 112 mm, footswitch pitch 85 mm, row step 10 mm, footswitch rake 8 degrees (an engineering judgement; no published optimum exists, so a swappable-wedge test rig is planned), screen zone tilted 15 degrees.
- Conductive enclosure bonded to mains earth; seams and apertures designed for EMC.
- Serviceable cartridge and SSD via a bottom or service panel, single-screwdriver access.

## Compliance targets (to confirm with a test lab)

EU/UK: EN 62368-1 (safety), EN 55032 (emissions), EN 55035 (immunity), EN 61000-3-2 and -3-3, RoHS, REACH, WEEE, CE and UKCA marking. Wireless is left out of v1 to avoid radio-equipment compliance. This is a target list, not a compliance opinion.

## Software

Audio engine, preset system, host link, control layer and simulator exist as an early version (builds and passes its tests in the simulator). It is not published in this repository yet. Hosting of third-party plugins and models is a design goal.

## Build and ordering paths

- **Build it yourself:** use these designs under the project licence for personal use.
- **Order one:** a made-to-spec build through a manufacturer is the long-term goal; this depends on the licence terms for commercial builders (20% revenue share).

## Open decisions

Cartridge standard (SMARC vs CM5-class), converter family, screen panel and interface, scribble-strip technology, fan default, front vs rear headphone jack, final footswitch angle after player testing.
