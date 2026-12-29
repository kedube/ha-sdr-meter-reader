#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""Give the app its next version number. The workflow "Release" on GitHub uses this.

    tools/release.py minor              0.01 → 0.02, and 0.99 → 1.00
    tools/release.py major              0.42 → 1.00
    tools/release.py minor --dry-run    only print the number
    tools/release.py --notes            print what is new in the current version

It changes the version in sdr_meter_reader/config.yaml, which is how Home Assistant finds
updates, and adds what is new to sdr_meter_reader/CHANGELOG.md, which Home Assistant shows
before updating: the text under "## Unreleased" if there is any, or else the titles of the
commits since the last version.
"""
import argparse
import pathlib
import re
import subprocess

ROOT = pathlib.Path(__file__).resolve().parent.parent
CONFIG = ROOT / "sdr_meter_reader" / "config.yaml"
CHANGELOG = ROOT / "sdr_meter_reader" / "CHANGELOG.md"
URL = "https://github.com/kedube/ha-sdr-meter-reader"
# Always two decimals and in quotes: YAML would read 0.10 as the number 0.1.
VERSION = re.compile(r'^version: "(\d+)\.(\d\d)"$', re.MULTILINE)


def git(*args):
    return subprocess.run(["git", "-C", ROOT, *args], check=True, capture_output=True, text=True).stdout


def next_version(config, change):
    found = VERSION.findall(config)
    if len(found) != 1:
        raise SystemExit(f'{CONFIG} needs one line like: version: "0.01"')
    major, minor = map(int, found[0])
    number = (major + 1) * 100 if change == "major" else major * 100 + minor + 1
    return f"{major}.{minor:02}", f"{number // 100}.{number % 100:02}"


def sections(changelog):
    """The text before the first heading, then a (heading, text) for each version."""
    first, *rest = re.split(r"^## (.+)\n", changelog, flags=re.MULTILINE)
    return first, [(h.strip(), t.strip()) for h, t in zip(rest[::2], rest[1::2])]


def commits_since(version):
    since = f"{version}..HEAD" if git("tag", "--list", version).strip() else "HEAD"
    titles = git("log", "--no-merges", "--reverse", "--format=%s", since).splitlines()
    return "\n".join(f"- {t}" for t in titles if not re.fullmatch(r"Version \d+\.\d\d", t)) or "- No changes"


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("change", nargs="?", choices=["minor", "major"])
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--notes", action="store_true")
    args = parser.parse_args()
    if args.notes == bool(args.change):
        parser.error("choose minor, major or --notes")

    first, versions = sections(CHANGELOG.read_text())
    if args.notes:
        print(versions[0][1])
        if len(versions) > 1:
            print(f"\n**All changes:** {URL}/compare/{versions[1][0]}...{versions[0][0]}")
        return

    config = CONFIG.read_text()
    old, new = next_version(config, args.change)
    print(new)
    if args.dry_run:
        return
    text = ""
    if versions and versions[0][0] == "Unreleased":
        text = versions.pop(0)[1]
    versions.insert(0, (new, text or commits_since(old)))
    CONFIG.write_text(VERSION.sub(f'version: "{new}"', config))
    # Home Assistant looks for a line that has only the number.
    CHANGELOG.write_text(first + "\n\n".join(f"## {h}\n\n{t}" for h, t in versions) + "\n")


if __name__ == "__main__":
    main()
