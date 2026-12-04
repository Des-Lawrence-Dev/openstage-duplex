# Openstage Duplex

**An open, buildable hardware guitar processor** (Helix-class, aiming to be built for about half the price): hybrid on-board DSP plus plugin hosting, so it works as a standalone unit and as a controller and host for your DAW (Logic, MainStage, Ableton and others).

[![Stars](https://img.shields.io/github/stars/Des-Lawrence-Dev/openstage-duplex?style=social)](https://github.com/Des-Lawrence-Dev/openstage-duplex/stargazers) [![Licence](https://img.shields.io/badge/licence-ORSL%20source--available-blue)](LICENSE) [![Status](https://img.shields.io/badge/status-design%20stage-orange)](#status)

**If this interests you, please star the repo** (top right). It helps other players and builders find it.

## Status

> Design stage. Renders, UI mockups, architecture notes and an early software prototype exist (the software prototype is published in `pedal-software/` and `companion-software/`; it has not been tested on real hardware). **No physical prototype has been built yet.**

## 3D model views

Captured from the interactive 3D build-design model (assembled and exploded):

![Front 3/4 view](docs/images/3d-assembled-front.png)

| | |
|---|---|
| ![Rear 3/4 view with connectors](docs/images/3d-assembled-rear.png) | ![Exploded view, side](docs/images/3d-exploded-side.png) |
| ![Partly exploded](docs/images/3d-exploded-partial.png) | ![Fully exploded](docs/images/3d-exploded-full.png) |

## Front panel and rear panel

![Front panel, top](docs/images/pedal-front-top.png)

![Front panel, footswitches](docs/images/pedal-front-bottom.png)

![Rear panel](docs/images/pedal-rear-panel.png)

## On-device OS screens

Captured from the live OS and UI demo (audio is simulated; this shows controls, routing and behaviour):

| | |
|---|---|
| ![Perform](docs/images/os-perform.png) | ![Browse](docs/images/os-browse.png) |
| ![Chain](docs/images/os-chain.png) | ![Backing tracks](docs/images/os-backing.png) |
| ![Scenes](docs/images/os-scenes.png) | ![Host](docs/images/os-host.png) |

![System](docs/images/os-system.png)

## Spec and cost

- [Hardware specification](docs/SPEC.md)
- [Bill of materials and cost estimate](hardware/BOM.md) (planning estimates, not quotes)

## Design goals

- Large touch screen, 10 footswitches with scribble strips, 6 push-able endless encoders with LED rings (3 each side of the screen)
- Hybrid routing: split the signal chain anywhere between the pedal and a host machine
- Swappable ARM compute cartridge (RAM and processor upgrades by swapping the cartridge)
- Full rear I/O: 1/4" and XLR/Speakon in and out (L/R), 2 send/returns, MIDI in/out, expression and aux inputs, USB and USB-C, Ethernet, SD card, S/PDIF and word clock, headphone out, IEC mains inlet
- Customisable chassis and on-screen layouts through a companion app
- Backing-track-driven scenes that change automatically as the song plays
- Low-noise design that meets EU and UK electronics standards

## Repository layout

| Folder | Contents |
| --- | --- |
| `chassis-design/` | 3D model (Blender) and build script |
| `hardware/` | Bill of materials and cost estimate (PCB and electronics designs to come) |
| `docs/` | Specification, 3D model notes and images |
| `pedal-software/` | On-device C++17 audio engine, DSP model library, touchscreen UI and tests (early prototype, not yet tested on real hardware) |
| `companion-software/` | Browser-based companion editor app (open `index.html`, or use the macOS launcher) |

## 3D model

The pedal model is a Blender file (stored gzip-compressed as `pedal_3d_v3.blend.gz`; decompress before opening) with a build script that regenerates it: see [`chassis-design/`](chassis-design/) and [`docs/3D-MODEL.md`](docs/3D-MODEL.md). An interactive exploded build view is planned and is not in the repo yet.

## Licence

This project is **source-available, not OSI open source**. The full design is public, and you can:

- Read, build, modify and share it for free for personal, hobby, educational and research use, as long as you credit the author.
- Use it commercially (selling units, kits, services, pre-orders) only if you pay the author **20% of revenue** from that use.

All rights not granted stay with the author. See [LICENSE](LICENSE) for the legal terms, and [CONTRIBUTING.md](CONTRIBUTING.md) before submitting changes.

## Contributing

Anyone can read, download and clone the repo within the licence. All changes go through the project owner: fork, then open a pull request for review.

## Support the project

Crowdfunding (Kickstarter): _coming soon_. You can also use the **Sponsor** button on this repo, and you can give a star to help others find it.

## Contact

Desmond Lawrence: desmondlawrence50@yahoo.com

## Is it open source?

In plain terms, yes: the full design is public and free for personal use, with credit. Strictly, the 20% commercial revenue share means it is *source-available* rather than OSI open source, and the licence says so. This is a draft licence that has not yet been reviewed by a solicitor.
