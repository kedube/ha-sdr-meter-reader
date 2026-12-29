#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Copy the parts that this app shares with the ESP32 firmware from its repository.

    tools/sync_upstream.py                  copy them from the commit in UPSTREAM
    tools/sync_upstream.py --ref 0.15.0     move on to another commit, tag or branch
    tools/sync_upstream.py --check          only say whether the copies are still the same

Everything in sdr_meter_reader/src/upstream comes from there, so change it there and not
here. The only difference is how numbers are printed: a uint32_t is an `unsigned long` on
the ESP32, but an `unsigned int` on the computers that Home Assistant runs on.
"""
import argparse
import pathlib
import re
import subprocess
import sys
import tempfile

URL = "https://github.com/kedube/esp32-sdr-meter.git"
TARGET = pathlib.Path(__file__).resolve().parent.parent / "sdr_meter_reader" / "src" / "upstream"
PIN = TARGET / "UPSTREAM"

FILES = """
components/amr_decoder/include/amr_decoder.h
components/amr_decoder/src/amr_decoder.c
components/fsk_decoder/include/orion.h
components/fsk_decoder/include/wmbus_radio.h
components/fsk_decoder/src/fsk.c
components/fsk_decoder/src/fsk.h
components/fsk_decoder/src/orion.c
components/fsk_decoder/src/wmbus_radio.c
components/wmbus/include/wmbus.h
components/wmbus/src/formats.c
components/wmbus/src/formats.h
components/wmbus/src/wmbus.c
components/wmbus/src/wmbus_makers.c
main/address.c
main/address.h
main/capture.c
main/capture.h
main/history.c
main/history.h
main/meters.c
main/meters.h
main/names.c
main/names.h
main/orion_rx.c
main/orion_rx.h
main/packet_log.c
main/packet_log.h
main/packet_rate.c
main/packet_rate.h
main/quiet.c
main/quiet.h
main/reading.c
main/reading.h
main/tune.c
main/tune.h
main/tune_plan.c
main/tune_plan.h
test/host/aes.c
test/host/aes.h
test/host/fsk_signal.h
test/host/test_decoder.c
test/host/test_fsk.c
test/host/test_settings.c
test/host/test_wmbus.c
""".split()

LONG_FORMAT = re.compile(r"%(0?\d*)l([uxX])")


def git(*args, cwd=None):
    return subprocess.run(["git", *args], cwd=cwd, check=True, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True).stdout.strip()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--ref", help="commit, tag or branch to copy from")
    ap.add_argument("--from", dest="source", default=URL, help="another place of the repository, such as a folder")
    ap.add_argument("--check", action="store_true", help="change nothing, and fail if something differs")
    args = ap.parse_args()
    if not args.ref and not PIN.exists():
        sys.exit("Nothing was copied yet: say what to copy with --ref")
    ref = args.ref or PIN.read_text().split()[0]

    with tempfile.TemporaryDirectory() as folder:
        git("clone", "--quiet", args.source, folder)
        git("checkout", "--quiet", "--detach", ref, cwd=folder)
        commit = git("rev-parse", "HEAD", cwd=folder)
        there = pathlib.Path(folder)
        version = (there / "version.txt").read_text().strip()
        want = {name: LONG_FORMAT.sub(r"%\1\2", (there / name).read_text()) for name in FILES}
    want[PIN.name] = f"{commit}\nesp32-sdr-meter {version}\n"

    have = {str(p.relative_to(TARGET)): p.read_text() for p in TARGET.rglob("*") if p.is_file() and p.name != ".DS_Store"}
    different = sorted(name for name in want.keys() | have.keys() if want.get(name) != have.get(name))
    if args.check:
        for name in different:
            print(f"differs from {commit[:7]}: {name}")
        sys.exit(1 if different else 0)
    for name in different:
        path = TARGET / name
        if name in want:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(want[name])
        else:
            path.unlink()
    print(f"esp32-sdr-meter {version}, {commit[:7]}: {len(different)} files changed")


if __name__ == "__main__":
    main()
