# Link netplay wait modes and diagnostics

The core option `gambatte_netlink_latency` selects `standard` or
`optimized` (default). The setting is sampled when the frontend starts
netplay, so a change takes effect in the next session. Each peer can
use a different setting; the Game Boy clock and wire protocol are unchanged.
This setting also controls DMG-07 waits; the DMG-07 adapter has its own
separately enabled discovery and wire diagnostics (see test/dmg07/README.md).

To enable classic Link Cable and infrared TSV traces, create `gambatte-netplay-traces` inside the configured
Libretro system/BIOS directory before starting netplay. No directory is
created by the core. The existing `HB_NP_TRACE_DIR` environment variable
takes precedence, and the existing `/tmp/hb_np_trace` convention remains
available. An unavailable or unwritable trace destination does not prevent
netplay. Each session has a separate filename containing its UTC start
time, process ID, session number, role and requested mode.

The META records identify the selected mode and the actual wait backend
when a wait occurs. A fallback means the optimized OS mechanism was not
available, not that netplay failed. These records are diagnostic, not
measurements of the OS timer resolution. Existing serial timing records
retain their original format. Trace I/O itself can affect timings; use
the same tracing conditions when comparing two modes.

For a native build with networking enabled, run:

    make -B -f Makefile -f test/netplay_latency/test.mk -j8 HAVE_NETWORK=1 latency-test

The test exercises the real Libretro entry points using a synthetic ROM
and a scripted peer, plus checks the wait helper and the trace files.
It requires Python 3 and a native C++ build toolchain; it is not a
substitute for a real multiplayer benchmark on the target device.
