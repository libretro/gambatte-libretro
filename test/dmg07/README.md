# DMG-07 adapter protocol tests

The adapter protocol model and the opt-in externally clocked byte interface
are tested both independently and against Gambatte's actual emulated CPU.
The grouped network transport is tested with independently advanced peers
and an in-memory reliable, ordered packet bus with variable delivery delays.
The Libretro netpacket adapter is wired into the external-clock interface.
Default Link Cable and infrared paths remain in use when DMG-07 is not the
selected netplay device. All three share the netplay latency core option
(Standard/Optimized, sampled when a room starts). The grouped transport,
clock periods, and protocol versions are independent of this host-side setting.
Discovery and wire diagnostics use the same opt-in system directory as the
classic cable. They can be large; enable them only for a diagnostic session.
No trace directory is created automatically.

### Boot-sensitive games

F1 Pole Position probes the four-player adapter before the title screen.
If it detects no adapter, it falls back to the classic two-player cable
for the rest of that boot. In an ordinary RetroArch workflow, the content
has already booted before the room starts. The actual ROM trace repeatedly
returned F0 rather than the adapter acknowledgement 88/88/RATE/SIZE.
With the adapter attached at boot, four real emulated Game Boys negotiate
RATE=00/SIZE=04 and reach the multiplayer track selection.

For the known boot-sensitive internal titles (F1 POLE POSITION and its
Japanese alias F-1HERO GB92), starting/joining a DMG-07 room performs one
SRAM/RTC-preserving reset immediately before the first admitted clock plan
is consumed. The adapter is detached only during the reset itself, then
reattached before the CPU runs. This deliberately discards live gameplay,
like powering off a Game Boy and attaching the physical adapter.
The Japanese alias has not been tested with its ROM. Other games, solo
play, and explicit Link Cable selection retain their earlier behavior.
User-initiated resets and state loads during an active room still abort it.
The Libretro regression exercises both roles, checks the boot marker and
verifies that ordinary titles are not restarted.

The RATE=00/SIZE=4 data cadence uses DoubleCherryGB's corresponding
881/1864-us idle intervals plus a 128-us byte transfer, not the generic
formula. Hub and transport tests cover the pair and all port counts.

## Run

To run the entire DMG-07 and classic netpacket latency test suite from the
repository root, use a native C/C++ toolchain, Make and Python 3:

```sh
make -B -f Makefile -f test/dmg07/clock_test.mk -f test/netplay_latency/test.mk -j8 HAVE_NETWORK=1 dmg07-test latency-test
```

On Windows/UCRT64 append `EXE_EXT=.exe` and, if needed, `PYTHON=python`
instead of the default `python3`. The `dmg07-test` target runs the standalone
unit tests, the real emulated CPU and the Libretro integration with trace
checks. The `latency-test` target covers the shared wait policy and classic
link netplay. Neither target requires a commercial ROM, BIOS, RetroArch
installation or live network peers.

The GitHub Actions Netplay workflow runs these tests on Linux with the normal
compiler and again with AddressSanitizer and UndefinedBehaviorSanitizer.
The existing Link cable workflow remains separate.

### Individual tests

From the repository root, with a C++ compiler (including MSYS2 UCRT64):

```sh
g++ -std=c++98 -Wall -Wextra -Werror -pedantic -O2 test/dmg07/hub_test.cpp -o /tmp/gambatte-dmg07-hub-test
/tmp/gambatte-dmg07-hub-test
```

Run the standalone transport test as well:

```sh
g++ -std=c++98 -Wall -Wextra -Werror -pedantic -O2 test/dmg07/transport_test.cpp -o /tmp/gambatte-dmg07-transport-test
/tmp/gambatte-dmg07-transport-test
```

Test the Libretro-facing adapter (including bounded waits and a frontend
stopping during a callback):

```sh
g++ -std=c++98 -Wall -Wextra -Werror -pedantic -O2 \
  -Ilibgambatte/libretro -Ilibgambatte/src -Ilibgambatte/libretro-common/include \
  test/dmg07/netpacket_test.cpp -o /tmp/gambatte-dmg07-netpacket-test
/tmp/gambatte-dmg07-netpacket-test
```

On Linux, optionally add `-fsanitize=address,undefined -g`.
The tests need no ROMs or additional libraries.

Also run the real-CPU clock test (uses Gambatte's normal build objects):

```sh
make -B -f Makefile -f test/dmg07/clock_test.mk -j8 HAVE_NETWORK=1 clock-test
```

On Windows/UCRT64 append `TEST_BIN=/tmp/gambatte-dmg07-clock-test.exe`.
`-B` rebuilds all objects: the Makefile does not track all header dependencies,
including internal serial interfaces. This target does not replace the core DLL.
The test generates tiny diagnostic ROMs in memory; no game ROM or BIOS is used.

Test the actual Libretro entry points using a fake frontend and scripted remote
peers (host and client roles, classic netpacket byte exchange, reset, state
load and host loss):

```sh
make -B -f Makefile -f test/dmg07/clock_test.mk -j8 HAVE_NETWORK=1 netpacket-test
```

On Windows/UCRT64 append
`NETPACKET_TEST_BIN=/tmp/gambatte-dmg07-libretro-test.exe`. This is a local
diagnostic executable, not a replacement DLL.

Together, the CPU and Libretro tests check polling, serial interrupts and
HALT wakeup, CGB double speed, unarmed ports, reset/load/rebase, disconnect
during an exchange, legacy cable paths and DMG-07 exchanges with scripted
peers. A state write never invokes the clock callback.
The model completes bytes atomically, rather than exposing the eight individual
external clock edges. External peripheral state is not stored in local GB save
states: reset/load notifies the device, and the netpacket layer aborts the
room explicitly on the next retro_run. The Libretro test also checks that
battery-backed SRAM survives automatic restart on both host and client.

## Protocol / intended transport contract

- The adapter owns the clock, not the Game Boy connected to slot 1.
- Physical presence (netplay membership) and acknowledgement by a game are
  separate. The tests retain physical indices 1-4 even with holes.
- The host calls `output()` once to obtain a simultaneous clock exchange for
  the four slots, obtains all current outgoing SB bytes, then calls `advance()`
  with those bytes and the mask of actually armed external-clock ports.
- `nextDelayCycles()` supplies the proposed interval before the next exchange
  in normal-speed Game Boy cycles, not real/network time. The Memory layer
  converts these to CPU cycles, accounting for CGB double speed and counter
  rebases. Packet arrival time never determines the virtual clock.
- Each armed port is recognized from its own 88/88/RATE/SIZE reply stream.
  A F-1 Race capture on two networked cores confirmed SIZE/88/88/RATE at
  outgoing phases 0/1/2/3: SB is sampled before the new FE reaches the game.
  The parser accepts both alignments, refreshing the ready mask on each ACK
  pair; it never consumes an unarmed register as an ACK. A regression test
  covers the delayed replies, including an AA start across the ping boundary.
  With three consecutive AA replies at status positions 1..3, the next
  clock sends CC rather than an extra FE. The fourth AA/00 is then sampled
  simultaneously with that CC. Waiting for the fourth reply before issuing
  CC was one clock late and shifted real games' initial contributions.
- Slot 1 negotiates rate/length and requests the switch into data transmission.
  The four physical slots remain in the output group even at 2 or 3 players.
- Slots may be added in discovery; the participating set is locked when the
  game requests transmission. Removal does not renumber the remaining slots.
  A fresh ping phase allows a new handshake.
- The clock intervals for RATE=0x28/SIZE=4 (F-1 Race),
  RATE=0xFF/SIZE=1 (Trax, Wave Race, Faceball 2000), RATE=0x85/SIZE=3
  (Top Ranking Tennis Europe), and RATE=0x00/SIZE=4 (F1 Pole Position) use
  the reference timing pairs reported in DoubleCherryGB (idle plus active
  transfer), not ROM detection.

## Grouped network transport

- One host owns the hub; a client is mapped to a fixed physical port,
  regardless of its frontend-assigned client ID.
- During ping and synchronization, each active client receives one plan per
  byte and sends a reply with its sampled SB and external-clock armed flag.
- The broadcast block begins one clock before the contribution block.
  The final CC occupies position zero of the initial block; its reply is
  still handshake data, not a payload. The first plan contains 4*SIZE-1
  remaining zero-filled rounds and captures the first SIZE samples.
  Thereafter the hub broadcasts a full group and collects positions 1..SIZE
  (position zero is ignored). The alignment is protocol-wide, not a
  title-specific offset.
- During data transmission, the next group contains the previous group's
  bytes and is known in advance. The host announces the whole group with its
  virtual cadence. Each client returns the collected prefix in one reply
  (SIZE initially, then SIZE+1 including the ignored position zero);
  the host captures its own master bytes throughout that group (including
  stop requests). A known return-to-ping boundary may truncate a group.
- The next group is prepared only after the current group has been clocked
  locally by the host and all still-present clients have contributed.
  Clients may hold two plans: the group they are consuming and the next one.
  A delayed reply does not stall the remainder of an already-known group.
- The sink must provide reliable ordered delivery, copying packet contents
  before returning. Packets have a protocol version, connection token, sequence,
  checked lengths, and bounded sizes. Frontend callbacks must not re-enter
  the transport from the sink. It performs no socket I/O or sleeping itself.
- A disconnected peer's current contribution is discarded if not committed,
  but bytes of an already announced group are unchanged. Slots are never
  renumbered; a new peer may join only at a subsequent discovery boundary.
- A caller must distinguish an unassigned client from a missing next timing
  (see waitingForPeriod()). On Waiting retry at the same virtual clock
  boundary with the same sampled SB/SC. The netpacket integration uses
  bounded waits, network polling, and aborts on timeout or local state
  discontinuity instead of inventing missing bytes.
- For N connected Game Boys the steady-state group exchanges 2*(N-1)
  application messages, rather than 2*(N-1)*4*SIZE for a byte-by-byte
  request/reply transport. This is a message-count result, not a measured
  latency or TCP packet count.

## Testing in RetroArch

1. Build a core with `HAVE_NETWORK=1`.
2. Set **Netplay Link Device (Reload Content)** = **Auto** (default) in
   core options (Game Link category). Known DMG-07 titles, including F-1 Race
   and both regional versions of Trax, automatically select the adapter.
   Use **DMG-07** or **Link Cable** to override the detection. Existing saved
   explicit choices are preserved, so select Auto once to enable detection.
3. If changing the option, close and reopen the content on every participating
   device. A normal emulated reset is NOT a content reload. The option and
   detected title are latched during `retro_load_game` so the registered
   protocol is stable for the loaded ROM.
4. Host and join a normal netplay room before starting multiplayer in-game.
   The first client Hello is sent in retro_run rather than in the start
   callback, then retried every 250 ms until Welcome (five-second limit).
   Duplicate Hellos are harmless, and the host logs acceptance and the
   current clock plan sequence for diagnosing admission failures.
   The host maps up to three clients to physical slots 2-4. The number of
   players need not be preselected; absent slots are still in the virtual group.
5. The console logs the protocol, admitted physical ports, and host phase
   transitions. When a game has entered synchronization/data, new connections
   are refused until discovery. Existing connections may leave without
   renumbering.
6. On reset/load, missing replies (3-second limit), or admission timeout
   (5-second limit), the adapter aborts the session and stops its virtual
   clock. Stop netplay and reconnect; restart the games if required. It never
   substitutes a made-up byte into a waiting transfer. A byte that already
   completed before an abort is retained.

Outside a netplay room the DMG-07 option does not attach a device. Auto
selects the classic cable for unknown titles. The existing `gambatte-hb-link-6`
protocol is unchanged; DMG-07 advertises `gambatte-dmg07-1`. The two modes must
not be mixed, but manual and automatic choices can connect if they resolve to
the same protocol. The option is separate from the frontend-hosted local cable
and the old socket-based Network Server/Client settings. No frontend or launcher
changes are required.

## Automatic device selection

`libgambatte/libretro/dmg07_games.h` lists exact cartridge titles for the 21
commercial game families documented in Dan Docs, with regional aliases (25
unique titles, covering 26 known retail ROM variants). The title data comes
from iimarckus's Game Boy header collection, cross-checked against the GameDB-GB
metadata release 2025-07-31 where available. The latter splits some older
16-byte titles into title/manufacturer fields, so the complete DMG titles are
retained from the header collection. All 25 entries were cross-checked against
2,935 records in that collection, with no unrelated matches. F-1 Race Rev 1
was also checked directly.

- https://github.com/iimarckus/gameboy-headers
- https://github.com/niemasd/GameDB-GB
- https://shonumi.github.io/dandocs.html (DMG-07 compatible games)
- [Top Ranking Tennis manual (European version)](https://www.gamesdatabase.org/Media/SYSTEM/Nintendo_Game_Boy/Manual/formated/Top_Rank_Tennis_-_Nintendo.pdf)
- [Den of Snakes build variants](https://github.com/bbbbbr/gbdk-gb-4-player/blob/main/Makefile)

Trim only trailing NUL/space padding; retain significant leading and embedded
spaces, punctuation, and full-width DMG header strings. A CGB flag in byte
0x143 is excluded for ROM hacks that retain the original title. Do not rely on
filename, region or CRC, and do not match substrings. An unknown title falls
back to the classic Link Cable; unsupported prototypes and doubtful titles are
not included (including the unreleased F1 Challenge). Den of Snakes shares an
internal title between its multiplayer and local-only builds, so use the manual
option for multiplayer. A listed game is hardware-compatible according to the sources,
not necessarily verified end-to-end with this core. Use manual override for
new titles or patched ROMs that change their identifier.

The Libretro regression checks selection for every known identifier, padded
fields, CGB flag, unknown titles, explicit overrides and repeated reloads,
and exercises automatic selection in both network protocol paths.

## Optional traces

Create `gambatte-netplay-traces` inside the frontend's configured system
directory on each device before starting netplay. Delete or rename that
subdirectory to disable automatic traces for future sessions. The host writes
a discovery/SYNC TSV as well as a local wire TSV. Each client writes only its
local wire TSV. Files use a common per-process room prefix with UTC time,
process ID, local session counter, role, frontend client ID and latency mode,
followed by `_discovery.tsv` or `_wire.tsv`. The client ID is not the physical
port; the latter is recorded in the wire trace. The files are closed/flushed
on stop, client-side host loss, content unload and deinit. A crash or forced
process termination may lose buffered final records.
The existing `HB_NP_TRACE_DIR` directory override applies to both protocols;
an explicit invalid path does not create directories or fall back silently.
The old classic cable /tmp fallback does not enable DMG-07 traces.
For compatibility, `DMG07_TRACE_FILE` and `DMG07_WIRE_TRACE_FILE` still override
their respective output paths independently, even without the opt-in folder.

### Discovery/SYNC trace

The discovery file is opened only for a DMG-07 host session.
It records the actual bytes sent/received for the discovery and sync phases,
armed/ready/physical port masks, negotiated parameters, sequence and virtual
period, plus the host's sampled START button. Phase values 0, 1, 2 mean
discovery, sync, data. Port masks and serial bytes/rate/size are hexadecimal.
Unarmed ports' SB values are logged but still excluded from the hardware model.
Without an opt-in directory or explicit file path, no DMG-07 traces are written.

### Per-port wire trace

The wire trace is generated during an opt-in DMG-07 session on every device.
If overriding the path with `DMG07_WIRE_TRACE_FILE`, use a distinct file on
each participant; explicit paths are overwritten when a room starts.
The trace records all actual local samples, not only the collected prefix
returned over the network. It does not change transmitted packets.
The pair `sequence, offset` identifies the same virtual exchange on all ports.
`collect` is the prefix length included in the compact network reply;
`kind=3` means a single round and `kind=4` means a group. `host_phase` is
0/1/2 for discovery/sync/data on the host, -1 on a client. The raw sampled SB
is `from_gb`; the planned incoming byte is `to_gb` (only delivered when
`armed=1`). The button mask is hexadecimal. Automatically named files are
distinct per room.

To test file activation, naming, content and override precedence using the
scripted frontend, add:

```sh
make -f Makefile -f test/dmg07/clock_test.mk -j8 HAVE_NETWORK=1 netpacket-trace-test
```

This optional test requires Python 3 and uses temporary directories only.

## References and limits

- Shonumi, *Dan Docs*, DMG-07 and *Edge of Emulation #9*:
  https://shonumi.github.io/dandocs.html and https://shonumi.github.io/articles/art9.html
- Tim Oelrichs, [DoubleCherryGB DMG-07 implementation](https://github.com/TimOelrichs/doublecherryGB-libretro/blob/6be19af844e7d443aeaeae5bde9bb5d8714fa4f8/gb_core/linkcable/dmg07.cpp)
  (copyright 2023, GPL-2.0-or-later), used to cross-check protocol behavior
  and obtain the measured reference timing pairs.
- bbbbbr, hardware logic analyser captures referenced by DoubleCherryGB:
  https://github.com/bbbbbr/gbdk-gb-4-player/tree/main/hardware_data_and_notes/logic_analyzer_captures

The hub is implemented for Gambatte using the protocol documentation,
reference timing values and observed transitions above, rather than importing
DoubleCherryGB's implementation. The grouped netpacket transport and the
external-clock integration are specific to Gambatte. The initial
buffer content, inter-phase synchronization interval, timing of other rate/size
combinations, and restart delay are compatibility assumptions, not verified
hardware measurements. Unit tests validate the modeled behavior, including
all 65,280 legal RATE/SIZE pairs (group contents, clock intervals and restart
consistency). Headless experiments with real game CPUs exercised F-1 Race,
Trax, Top Ranking Tennis Europe and F1 Pole Position through the grouped
transport. Manual RetroArch tests reached gameplay with F-1 Race (2–4),
Trax (including four players on Windows), Top Ranking Tennis Europe (3–4),
Yoshi's Cookie (4) and F1 Pole Position (4). Early Trax tests had intermittent
failures that did not recur on a subsequent test. A subsequent Windows
regression test confirmed that F-1 Race host/client loss allows a new room
without restarting RetroArch, the F1 Pole Position automatic restart works
in both roles, and a classic Pokémon Link Cable trade remains saved after
a forced client exit. Full race/match completion,
return to lobby, and all cross-device combinations are not established.
Most listed games and a physical adapter remain untested. The transport test
compares its results to the same hardware model, not to physical hardware.
The Libretro test exercises actual emulated CPU serial registers through
fake frontend callbacks; remote endpoints are scripted and packets are
delivered in memory. It does not validate real RetroArch network
I/O, real games, hardware timings, or cross-device performance. The adapter
aborts on a local state discontinuity instead of coordinating remote reset or
state transfer. Further real-game and cross-platform testing remain.
