# Host protocol (version 1, draft)

Two planes between the pedal and a host computer (Mac, Windows, Linux running MainStage, Logic,
Ableton, a plugin host, or the companion app):

1. **Audio plane** - class-compliant USB audio. Each *tap* (0..7) is one mono channel in each
   direction: tap *n* is USB channel *n+1* out of the pedal and *n+1* back in. Stereo pairs are two taps.
   Implemented in `src/host/host_link.*`.
2. **Control plane** - small JSON messages (one object per message) over a USB control endpoint,
   a socket (companion app over Ethernet/Wi-Fi), or a test hook. Implemented in
   `src/control/host_bridge.*`. The host side is `pedal_agent` (MIDI adapter or fake-DAW adapter);
   a native per-DAW plugin is not written yet.

## Audio plane behaviour

- Round-trip latency is a fixed, known number of samples (`PedalOptions::hostRoundTripSamples`,
  never less than one block). `host_insert` reports it as its latency, so the graph delays parallel
  lanes to match.
- If the host stops responding the pedal keeps going: `host_insert` crossfades to a latency-matched
  dry signal, `host_return` goes silent. A late block is counted as an *underrun* (`host.underruns`).
- Outside Hybrid mode the link is disabled entirely.

## Control plane: host -> pedal

Every message has `"t"` (type). Unknown types are rejected with no side effects. Any valid message
marks the host as connected; 2 s without one marks it lost (send `heartbeat` about every 500 ms).

| `t` | fields | effect (state keys) |
|---|---|---|
| `hello` | `app`, `version`, `protocol` | `host.app`, `host.version`, `host.protocol` |
| `transport` | `playing`, `recording`, `bpm`, `bar`, `beat`, `pos_beats` | `host.transport.*` |
| `tracks` | `items`: `[{ i, name, state, level, color }]` (`state`: `play` `mute` `solo` `arm` `stop`) | `host.track.<i>.*`, `host.tracks.count` |
| `states` | `items`: `[{ key, value }]` | `host.state.<key>`: DAW-programmed states shown on the Perform screen |
| `marker` | `name`, `bar` | `host.marker.*` |
| `program` | `name`, `index` | `host.program.*` (host patch / set-list entry) |
| `pedal` | `action`, `target`, `value`?, `amount`? | the DAW timeline drives the pedal (below) |
| `heartbeat` | | presence only |
| `bye` | | marks the host lost immediately |

### `pedal` messages (DAW -> pedal actions)

Lets a backing track or set-list change scenes and effects at the right bar. Only this safe subset
is honoured: `toggle_bypass`, `set_bypass`, `scene`, `next_scene`, `prev_scene`, `param`,
`param_nudge`. A host can **not** change mode or make the pedal send messages; unknown targets are
ignored.

```json
{ "t": "pedal", "action": "scene", "target": "Lead" }
{ "t": "pedal", "action": "param", "target": "delay.mix", "amount": 0.4 }
```

## Control plane: pedal -> host

Whatever a preset's `host` binding contains, sent as-is. Conventional messages for the host agent:

| message | meaning |
|---|---|
| `{ "t": "transport", "op": "toggle_play" \| "play" \| "stop" \| "record" \| "loop" }` | transport control |
| `{ "t": "program", "op": "next" \| "prev" \| "set", "index": n }` | change host patch / set-list entry |
| `{ "t": "track", "i": n, "op": "mute" \| "solo" \| "arm" }` | track control |
| `{ "t": "param", "target": "...", "value": 0..1 }` | drive a host plugin parameter |

## Transport (decided)

Newline-delimited JSON over TCP, implemented in `src/host/host_server.*` (pedal side) and `src/host/agent.*` (host side).
- The pedal listens with `pedal_live --host-port N` (loopback by default). One client at a time; a new connection replaces the old.
- `--host-bind ADDR` exposes it on a LAN; that **requires** `--host-token T`. The client's first line must then be
  `{"t":"auth","token":"T"}`; a wrong or missing token closes the connection. There is no TLS: use a trusted network or an SSH tunnel.
- Lines that are not JSON objects are counted and ignored. Lines over 1 MB drop the connection.
- `pedal_agent` reconnects with back-off (250 ms doubling to 5 s) and sends `heartbeat` every 500 ms.
- Over USB the same JSON can ride a virtual serial port (CDC) with no change; that path is not built.

## MIDI standards mapping (`pedal_agent --adapter midi`)

For DAWs that cannot run a plugin or script, the agent speaks MIDI. It needs a MIDI input (the DAW's clock/transport output) and a
MIDI output (to the DAW). On macOS use an IAC/virtual port; on Linux an ALSA rawmidi node or FIFO.

| DAW -> pedal (MIDI in) | becomes |
|---|---|
| Start `FA`, Continue `FB`, Stop `FC` | `transport.playing` |
| Clock `F8` (24 per quarter note) | `transport.bpm` (smoothed), `bar`, `beat`, `pos_beats` (assumes `--beats-per-bar`, default 4) |
| Song Position Pointer `F2` | position (`pos_beats`) |
| Program change | `program` `{name:"Program n", index}` |
| clocks silent for 1 s while playing | treated as stopped |

| pedal -> DAW (`t`, `op`) | MIDI out |
|---|---|
| `transport` `play`/`stop`/`record` | MMC play / stop / record (`F0 7F <dev> 06 cmd F7`) |
| `transport` `toggle_play` | MMC stop if the clock says it is playing, else MMC play |
| `transport` `loop` | MMC rewind (MMC has no loop command) |
| `program` `next`/`prev`/`set` | program change on `--channel` (the agent tracks the number) |
| `track` `mute`/`solo`/`arm` | CC 80/81/82 value 127 on MIDI channel = track number (1..16) |
| `param` target `cc.N` or `chC.cc.N` | CC N, value 0..1 -> 0..127 |

The MIDI adapter cannot supply track names, levels or markers (MIDI does not carry them); use the `sim` adapter to see those,
or write a per-DAW plugin/script later. No DAW has been tested against this mapping.

## Not yet decided / not built

- A native plugin or script for MainStage, Logic, Ableton (track names, levels, markers, plugin parameters).
- Mapping to OSC.
- USB transport for the control plane (the TCP framing is what a CDC port would carry).
