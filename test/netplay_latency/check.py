#!/usr/bin/env python3
"""Run the real-core test with frontend system and explicit trace directories."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

exe = str(Path(sys.argv[1]).resolve())

def run(system, override=None):
    env = dict(os.environ)
    env.pop("HB_NP_TRACE_DIR", None)
    if override is not None:
        env["HB_NP_TRACE_DIR"] = str(override)
    subprocess.run([exe, str(system)], check=True, env=env)

def check(directory):
    files = sorted(directory.glob("np_*.tsv"))
    assert len(files) == 3, files
    modes = []
    for path in files:
        data = path.read_text(encoding="utf-8")
        mode = "standard" if path.name.endswith("_standard.tsv") else "optimized"
        modes.append(mode)
        assert f"META latency={mode} role=host" in data
        if mode == "standard":
            assert "META wait_backend=nanosleep-standard" in data
        else:
            assert "META wait_backend=" in data and "META wait_backend=nanosleep-standard" not in data
        assert " txQ " in data and " gotR " in data and " stop " in data
    assert sorted(modes) == ["optimized", "optimized", "standard"]

with tempfile.TemporaryDirectory(prefix="Gambatte latency ") as tmp:
    system = Path(tmp) / "system"
    system.mkdir()
    trace = system / "gambatte-netplay-traces"
    run(system)
    assert not trace.exists()  # no opt-in folder, no automatic creation
    trace.mkdir()
    run(system)
    check(trace)
    override = Path(tmp) / "override"
    override.mkdir()
    run(system, override)
    check(override)
    check(trace)  # environment override took priority; no new files here
    run(system, Path(tmp) / "missing-parent" / "not-writable")
    check(trace)  # explicit invalid path does not create arbitrary directories
    assert not (Path(tmp) / "missing-parent").exists()
print("PASS: absent folder, automatic traces, separate session filenames, metadata, explicit override and open failure")
