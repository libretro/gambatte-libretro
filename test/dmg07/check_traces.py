#!/usr/bin/env python3
"""Exercise real-core DMG-07 trace activation and file lifecycle."""
import csv
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

exe = str(Path(sys.argv[1]).resolve())


def run(system, cwd, **overrides):
    env = dict(os.environ)
    for name in ("HB_NP_TRACE_DIR", "DMG07_TRACE_FILE", "DMG07_WIRE_TRACE_FILE"):
        env.pop(name, None)
    env.update({k: str(v) for k, v in overrides.items()})
    result = subprocess.run([exe, str(system)], cwd=cwd, env=env,
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    if result.returncode:
        print(result.stdout.decode(errors="replace"))
        result.check_returncode()


def check_file(path, discovery):
    with path.open(newline="", encoding="utf-8") as f:
        reader = csv.DictReader(f, delimiter="\t")
        rows = list(reader)
    assert rows and all(None not in row and None not in row.values() for row in rows), path
    if discovery:
        assert {"phase", "phase_after", "to1", "from1", "rate", "size"} <= set(reader.fieldnames)
        assert any(row["phase_after"] == "2" for row in rows), path
    else:
        assert {"sequence", "offset", "port", "to_gb", "from_gb", "armed"} <= set(reader.fieldnames)
        assert any(row["kind"] == "4" and row["armed"] == "1" for row in rows), path


def check(directory, discovery_count=5, wire_count=7):
    discovery = sorted(directory.glob("dmg07_*_discovery.tsv"))
    wire = sorted(directory.glob("dmg07_*_wire.tsv"))
    assert len(discovery) == discovery_count, discovery
    assert len(wire) == wire_count, wire
    for p in discovery + wire:
        assert re.fullmatch(
            r"dmg07_\d{8}_\d{6}Z_\d+_\d+_(host0|client51)_(standard|optimized)_(discovery|wire)\.tsv",
            p.name), p
        check_file(p, p in discovery)
    assert all("_host0_" in p.name for p in discovery)
    if wire_count:
        assert sum("_client51_" in p.name for p in wire) == 2
        assert sum("_standard_" in p.name for p in wire) == 1
        assert sum("_optimized_" in p.name for p in wire) == 6
    if discovery_count and wire_count:
        assert {p.name.replace("_discovery.tsv", "_wire.tsv") for p in discovery} == {
            p.name for p in wire if "_host0_" in p.name
        }
    return {p.name: p.read_bytes() for p in discovery + wire}


with tempfile.TemporaryDirectory(prefix="Gambatte DMG07 ") as tmp:
    root = Path(tmp)
    system = root / "system"
    system.mkdir()
    trace = system / "gambatte-netplay-traces"
    run(system, root)
    assert not trace.exists() and not list(root.rglob("dmg07_*.tsv"))
    trace.write_text("not a directory")
    run(system, root)
    assert trace.read_text() == "not a directory" and not list(root.rglob("dmg07_*.tsv"))
    trace.unlink()
    trace.mkdir()

    run(system, root)
    original = check(trace)
    # Both protocols share the existing folder, but use distinct file names.
    assert len(list(trace.glob("np_*.tsv"))) == 1

    override = root / "override folder"
    override.mkdir()
    run(system, root, HB_NP_TRACE_DIR=override)
    check(override)
    assert check(trace) == original

    # Individual legacy overrides take precedence only for their own file.
    explicit_discovery = root / "manual discovery.tsv"
    explicit_wire = root / "manual wire.tsv"
    individual = root / "individual"
    individual.mkdir()
    run(system, root, HB_NP_TRACE_DIR=individual, DMG07_TRACE_FILE=explicit_discovery)
    check(individual, discovery_count=0)
    check_file(explicit_discovery, True)
    individual2 = root / "individual2"
    individual2.mkdir()
    run(system, root, HB_NP_TRACE_DIR=individual2, DMG07_WIRE_TRACE_FILE=explicit_wire)
    check(individual2, wire_count=0)
    check_file(explicit_wire, False)

    # Explicit file paths still work without the opt-in folder.
    disabled = root / "disabled"
    disabled.mkdir()
    run(disabled, root, DMG07_TRACE_FILE=explicit_discovery, DMG07_WIRE_TRACE_FILE=explicit_wire)
    check_file(explicit_discovery, True)
    check_file(explicit_wire, False)
    assert not (disabled / trace.name).exists()

    # Invalid paths must not break netplay or fall back into the normal folder.
    run(system, root, HB_NP_TRACE_DIR=root / "missing" / "traces")
    assert not (root / "missing").exists()
    assert check(trace) == original

print("PASS: DMG-07 opt-in folder, host/client files, distinct rooms, real TSV data, shared directory and explicit overrides")
