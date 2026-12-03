# Control-surface link protocol (v1, implemented host side)

How the SoC (the compute cartridge) talks to the **front-panel microcontroller** that scans the ten
footswitches, reads the endless encoders and expression inputs, and drives the LEDs and scribble-strip
displays. The MCU does the real-time electrical work (matrix scan, debounce, quadrature decoding, ADC
oversampling, LED PWM, display refresh); the SoC does everything musical. Transport: UART or USB-CDC serial,
115200 baud or more, 8N1. Host code: `src/hw/`.

Why a separate MCU: hard-real-time scanning and PWM stay off Linux, the panel can be a self-contained board,
the SoC only needs one serial port, and the same protocol works for a USB-connected desktop controller.

## Framing
`0x7E` starts and ends every frame. Inside a frame the bytes `0x7E` and `0x7D` are escaped as `0x7D`,
`byte ^ 0x20`. Frame content: `type (1 byte)`, `body`, then **CRC-16/CCITT-FALSE** (poly 0x1021, init 0xFFFF)
of `type + body`, little-endian. A frame that fails its CRC, or is longer than 255 bytes of body, is dropped
and counted; the next `0x7E` resynchronises. Multi-byte integers are little-endian.

## MCU -> host
| type | name | body |
|---|---|---|
| `0x01` | HELLO | `proto u8 (=1)`, `fw u16`, `switches u8`, `encoders u8`, `expression u8`, `strips u8`; sent at boot and in reply to a host HELLO |
| `0x03` | PONG | `seq u8` |
| `0x10` | SWITCH | `id u8 (1-based)`, `state u8 (1 = down, 0 = up)`; debounced by the MCU; sent on change |
| `0x11` | ENCODER | `id u8 (1-based)`, `delta i8` detents since the last report (positive = clockwise) |
| `0x12` | ANALOG | `id u8 (1-based)`, `raw u16` 0..4095; sent when it changes by more than the MCU's noise threshold, and on request |

## Host -> MCU
| type | name | body |
|---|---|---|
| `0x01` | HELLO | none: asks the MCU to send HELLO and the current state of every switch and analog input |
| `0x02` | PING | `seq u8`; the MCU answers PONG. The host pings once a second |
| `0x20` | LED | `id u8` (switch), `r u8, g u8, b u8` (0 = off) |
| `0x21` | STRIP | `id u8` (switch), `r,g,b` edge colour, `len u8`, `text` (ASCII, at most 12 characters) |
| `0x22` | BRIGHTNESS | `level u8` 0..255 for LEDs and strips |

## Behaviour
- **Mapping to the pedal:** SWITCH 1..10 -> `fs1..fs10` press/release; ENCODER n -> `knob<n>` deltas (accelerated
  on the host, see `src/hw/encoder.hpp`); ANALOG n -> `exp<n>` values 0..1 after host-side calibration
  (`src/hw/expression.hpp`); SWITCH ids above 10 -> `sw<id>` (encoder push buttons and spare inputs).
- **Outputs:** the host watches `fs.<n>.led/label/color` on the state bus and sends LED and STRIP frames only
  when something changed. After a HELLO (MCU reboot) everything is resent.
- **Link supervision:** the host publishes `surface.connected`. No frame from the MCU for 3 s -> disconnected,
  and `surface.errors` counts bad frames. The MCU should dim to a safe pattern if it hears nothing from the host
  for 3 s, and never act on a stale LED command after a reconnect.
- **Not covered yet:** bitmap strips (STRIP carries text only), firmware update, per-switch long-hold timing on
  the MCU (the host measures hold time), MIDI (separate path, `src/hw/midi.hpp`).

## Reference firmware
None yet. `tests/` contains a fake MCU that speaks this protocol, and `pedal_live --surface` talks to any
serial device that does.
