# Bill of materials and cost estimate

**Status: planning estimate, not a quote.** All prices are in GBP excluding VAT, for prototype and low-volume quantities. Lines marked *Sourced* are based on a published supplier price; all others are *Estimates* by the designer and must be replaced with supplier quotes before any price is promised to backers. Source data: [`BOM.csv`](BOM.csv).

**What is not included:** PCB fabrication and assembly labour, tooling, compliance testing (EMC, safety, CE/UKCA), packaging, shipping, VAT, import duty, warranty, and your own time.

## Total (parts and mechanics): £607 to £1,667

The low end assumes volume pricing on the enclosure and cheap scribble strips; the high end assumes prototype pricing. The enclosure and display parts are the biggest swing factors.

| Ref | Category | Item | Qty | Unit £ | Line £ | Basis |
|---|---|---|---|---|---|---|
| C1 | Compute | ARM compute cartridge (CM5-class module, 8GB RAM) | 1 | 55-110 | 55-110 | Sourced |
| C2 | Compute | Cartridge socket/connector and heat-spreader interface | 1 | 15-40 | 15-40 | Estimate |
| C3 | Compute | M.2 NVMe SSD 256GB (user upgradeable) | 1 | 20-40 | 20-40 | Estimate |
| C4 | Compute | Temperature sensors | 3 | 1-3 | 3-9 | Estimate |
| D1 | Display | Touchscreen 10-12in IPS capacitive | 1 | 45-110 | 45-110 | Estimate |
| D2 | Display | Footswitch scribble strips (small OLED/LCD) | 10 | 4-12 | 40-120 | Estimate |
| D3 | Display | Encoder scribble strips | 6 | 4-12 | 24-72 | Estimate |
| U1 | Controls | Footswitches, rugged momentary with LED ring | 10 | 6-20 | 60-200 | Estimate |
| U2 | Controls | Endless push encoders with LED ring | 6 | 4-14 | 24-84 | Estimate |
| U3 | Controls | Encoder knobs | 6 | 1-4 | 6-24 | Estimate |
| U4 | Controls | Switch module PCBs (daisy-chained) | 4 | 3-8 | 12-32 | Estimate |
| U5 | Controls | Control board (I/O MCU, LED/scribble drivers, MIDI opto) | 1 | 12-30 | 12-30 | Estimate |
| A1 | Audio | ADC/DAC codec (2 in / 6 out class) | 1 | 15-45 | 15-45 | Estimate |
| A2 | Audio | Input stages: mic/line/Hi-Z, 2 channels | 2 | 4-12 | 8-24 | Estimate |
| A3 | Audio | Balanced output drivers (XLR L/R, TRS L/R) | 4 | 2-5 | 8-20 | Estimate |
| A4 | Audio | Low-jitter master clock oscillator | 1 | 3-10 | 3-10 | Estimate |
| A5 | Audio | USB audio isolator | 1 | 6-15 | 6-15 | Estimate |
| A6 | Audio | Headphone amplifier | 1 | 3-8 | 3-8 | Estimate |
| A7 | Audio | Phantom 48V supply and relays | 1 | 5-15 | 5-15 | Estimate |
| A8 | Audio | Audio I/O board (PCB, passives, regulators) | 1 | 25-60 | 25-60 | Estimate |
| K1 | Connectors | Combo XLR/TRS inputs (Neutrik NCJ-series) | 2 | 3-6 | 6-12 | Sourced |
| K2 | Connectors | XLR male outputs, balanced | 2 | 3-7 | 6-14 | Estimate |
| K3 | Connectors | 1/4in TRS outputs, balanced | 2 | 1.5-4 | 3-8 | Sourced |
| K4 | Connectors | 1/4in jacks: 2 FX send/returns | 4 | 1.5-3.5 | 6-14 | Estimate |
| K5 | Connectors | 1/4in jacks: EXP 1-2, AUX 1-2 | 4 | 1.5-3.5 | 6-14 | Estimate |
| K6 | Connectors | Headphone jack | 1 | 1.5-4 | 2-4 | Estimate |
| K7 | Connectors | MIDI in/out 5-pin DIN | 2 | 1-3 | 2-6 | Estimate |
| K8 | Connectors | USB-C (computer), USB-C (service), 2x USB-A | 4 | 0.8-3 | 3-12 | Estimate |
| K9 | Connectors | Ethernet RJ45 with magnetics | 1 | 2-6 | 2-6 | Estimate |
| K10 | Connectors | SD card slot | 1 | 1-3 | 1-3 | Estimate |
| K11 | Connectors | S/PDIF and word clock jacks | 2 | 2-5 | 4-10 | Estimate |
| K12 | Connectors | Ground-lift switches (XLR) | 2 | 1-3 | 2-6 | Estimate |
| K13 | Connectors | IEC C14 inlet with fuse and mains filter | 1 | 4-10 | 4-10 | Estimate |
| P1 | Power | Certified AC-DC module, 24V 60-100W | 1 | 18-40 | 18-40 | Estimate |
| P2 | Power | Rail generation and regulation | 1 | 8-20 | 8-20 | Estimate |
| T1 | Thermal | Heat spreader, thermal interface and low-noise rear fan | 1 | 10-30 | 10-30 | Estimate |
| M1 | Mechanical | Aluminium enclosure, faceplate and rear panels | 1 | 120-350 | 120-350 | Estimate |
| M2 | Mechanical | Fasteners, standoffs, shielding, gaskets, cabling | 1 | 15-40 | 15-40 | Estimate |
| | | **Total** | | | **607-1,667** | |

## Sourced anchors

- Raspberry Pi Compute Module 5: list price from $45 to $135 depending on RAM and storage (raspberrypi.com product brief); UK distributor Farnell lists the 8GB RAM / 16GB eMMC wireless version at £63.91 ex VAT.
- Neutrik combo XLR/TRS receptacles: roughly $4 to $6 each at LCSC and Mouser; Neutrik NJ3FD-V 1/4in jack about $1.73 at Mouser.
- SMARC 2.1 i.MX 8M-class modules cost far more than CM5-class modules (distributor listings run from about $90 to several hundred dollars), which is why the CM5-class cartridge is the cost-driven choice.

## Against the cost goal

The goal is a DIY build at about half the price of a Line 6 Helix, Kemper or Fender Tone Master (roughly £600 to £1,000). The estimate straddles that: the low case meets it, the high case does not. Biggest levers: enclosure method (extrusion plus printed or folded panels instead of full CNC), scribble-strip technology, and display size.
