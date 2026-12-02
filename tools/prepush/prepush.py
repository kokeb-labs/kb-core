#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""One command before every push: derive what goes stale, then verify what CI checks about it.

Generated data (catalogue, per-release evidence, vulnerabilities, SRI hashes, offline.html) goes stale after a
release or a driver change. This tool reads tools/prepush/manifest.json (the commands CI runs, in the order they
derive from each other) and runs them in two stages:

  smoke  cheap and offline: SRI, offline.html, evidence, vulnerability data and the unit tests of these tools. When
         anything here is stale the run stops, so the expensive stage never runs on a tree that is already known bad.
  full   the catalogue from FRESH clones of every public driver repository (network), the SRI hashes and
         offline.html again (the catalogue feeds them), the node tests and the page in headless Chrome.

Exit 0 when nothing is stale; otherwise 1, with the list of what is stale and the command that fixes each.

Usage:
  prepush.py                   smoke, then full
  prepush.py --smoke           the smoke stage only
  prepush.py --fix             derive stale generated files (in manifest order), then verify again
  prepush.py --drivers-root D  where the fresh clones live (default: <kb-core>/../.kb-prepush/drivers)
  prepush.py --offline         skip the checks that need the network (the catalogue); says so, never silently
"""

from __future__ import annotations

import argparse
import glob
import json
import os
import shutil
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
MANIFEST = HERE / "manifest.json"
DRIVER_ORG = "kokeb-labs-drivers"
CHROME_MAC = "/Applications/Google Chrome.app/Contents/MacOS/Google Chrome"


def load_manifest(path: Path = MANIFEST) -> list[dict]:
    data = json.loads(path.read_text())
    if data.get("schema") != "kb-prepush/1":
        raise SystemExit(f"prepush: {path}: unknown schema {data.get('schema')!r}")
    return data["checks"]


def expand(argv: list[str], drivers_root: Path) -> list[str]:
    out: list[str] = []
    for a in argv:
        out.append(a.replace("{drivers_root}", str(drivers_root)))
    return out


def run(argv: list[str], cwd: Path = ROOT) -> tuple[int, str]:
    try:
        p = subprocess.run(argv, cwd=cwd, capture_output=True, text=True, timeout=1800)
    except FileNotFoundError as exc:
        return 127, f"{exc}"
    return p.returncode, (p.stdout + p.stderr)


def release_tags(root: Path) -> list[str]:
    """The release versions (v<version> tags of this repository) known locally and on origin."""
    tags: set[str] = set()
    for argv in (["git", "tag", "--list", "v*"], ["git", "ls-remote", "--tags", "--refs", "origin", "v*"]):
        code, text = run(argv, root)
        if code != 0:
            continue
        for line in text.splitlines():
            name = line.split("refs/tags/")[-1].strip()
            if name.startswith("v") and name[1:2].isdigit():
                tags.add(name[1:])
    return sorted(tags)


def check_evidence_releases(root: Path) -> tuple[bool, str]:
    have = {p.stem for p in (root / "configurator" / "data" / "evidence").glob("*.json")}
    missing = [v for v in release_tags(root) if v not in have]
    if not missing:
        return True, f"evidence present for {len(have)} release(s)"
    return False, ("no evidence file for " + ", ".join(missing) + ". Create it from the release's CI run: "
                   "gh run download <run> -D artifacts; gh release download v<version> -D assets; "
                   "python3 tools/evidence/collect.py --artifacts artifacts --assets assets --version <version> "
                   "-o configurator/data/evidence/<version>.json; then python3 tools/prepush/prepush.py --fix")


def chrome_path() -> str | None:
    for c in (os.environ.get("CHROME"), CHROME_MAC):
        if c and Path(c).exists():
            return c
    for name in ("google-chrome", "chromium", "chromium-browser"):
        if shutil.which(name):
            return name
    return None


def fresh_clones(dest: Path) -> tuple[bool, str]:
    """Clone every public driver repository, or bring an earlier clone fully up to date (tags included).

    A clone with a missing tag made the local catalogue say `tag-online` where CI said `tag`: never reuse one
    without fetching every tag and branch first."""
    code, text = run(["gh", "repo", "list", DRIVER_ORG, "--limit", "200", "--json", "name,visibility",
                      "--jq", '.[] | select(.visibility=="PUBLIC") | .name'])
    if code != 0:
        return False, "gh repo list failed (is gh signed in?): " + text.strip()[-300:]
    names = sorted(n for n in text.split() if n.startswith("driver-"))
    if not names:
        return False, "gh listed no public driver repositories"
    dest.mkdir(parents=True, exist_ok=True)
    for d in dest.iterdir():  # a clone of a repository that is no longer public must not feed the catalogue
        if d.is_dir() and d.name.startswith("driver-") and d.name not in names:
            shutil.rmtree(d)
    for n in names:
        url = f"https://github.com/{DRIVER_ORG}/{n}.git"
        d = dest / n
        if (d / ".git").is_dir():
            steps = [["git", "fetch", "--quiet", "--force", "--prune", "--prune-tags", "--tags", "origin",
                      "+refs/heads/*:refs/remotes/origin/*"],
                     ["git", "remote", "set-head", "origin", "--auto"],
                     ["git", "checkout", "--quiet", "--force", "--detach", "origin/HEAD"]]
        else:
            steps = [["git", "clone", "--quiet", url, str(d)]]
        for s in steps:
            c, t = run(s, d if (d / ".git").is_dir() else dest)
            if c != 0:
                return False, f"{n}: {' '.join(s[:3])} failed: {t.strip()[-300:]}"
    return True, f"{len(names)} fresh driver clone(s) in {dest}"


def run_check(chk: dict, drivers_root: Path) -> tuple[bool, str]:
    if chk.get("builtin") == "evidence-releases":
        return check_evidence_releases(ROOT)
    argv = expand(chk["run"], drivers_root)
    # No shell here: a glob in the manifest (the one CI's shell expands) is expanded the same way.
    argv = [x for a in argv for x in (sorted(glob.glob(str(ROOT / a))) if "*" in a else [a])]
    code, text = run(argv)
    return code == 0, text.strip()[-1500:]


def fix_command(chk: dict, drivers_root: Path) -> str:
    if chk.get("builtin"):
        return "see the message above"
    steps = [" ".join(expand(s, drivers_root)) for s in chk.get("fix", [])]
    cmd = " && ".join(steps) if steps else "fix the failing test or tool, then rerun"
    return cmd + (f"   ({chk['fix_note']})" if chk.get("fix_note") else "")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--smoke", action="store_true", help="only the cheap offline stage")
    ap.add_argument("--fix", action="store_true", help="derive stale generated files, then verify again")
    ap.add_argument("--offline", action="store_true", help="skip the checks that need clones and the network")
    ap.add_argument("--drivers-root", type=Path, default=ROOT.parent / ".kb-prepush" / "drivers")
    ap.add_argument("--manifest", type=Path, default=MANIFEST)
    args = ap.parse_args(argv)
    checks = load_manifest(args.manifest)
    drivers_root = args.drivers_root.resolve()
    stale: list[tuple[dict, str]] = []
    skipped: list[str] = []

    def have(needs: list[str]) -> str | None:
        if "node" in needs and not shutil.which("node"):
            return "node not found"
        if "chrome" in needs and not chrome_path():
            return "Chrome not found (set CHROME)"
        if "clones" in needs and args.offline:
            return "--offline"
        return None

    def stage(name: str) -> list[tuple[dict, str]]:
        bad: list[tuple[dict, str]] = []
        if name == "full" and not args.offline and any("clones" in c.get("needs", []) for c in checks):
            ok, msg = fresh_clones(drivers_root)
            print(f"{'ok   ' if ok else 'FAIL '} fresh-clones: {msg}")
            if not ok:
                return [({"id": "fresh-clones", "run": [], "fix": [["gh", "auth", "status"]]}, msg)]
        for chk in (c for c in checks if c["stage"] == name):
            why = have(chk.get("needs", []))
            if why:
                skipped.append(f"{chk['id']} ({why})")
                print(f"skip  {chk['id']}: {why}")
                continue
            ok, msg = run_check(chk, drivers_root)
            print(f"{'ok   ' if ok else 'STALE'} {chk['id']}")
            if not ok:
                bad.append((chk, msg))
        return bad

    stages = ["smoke"] if args.smoke else ["smoke", "full"]
    for name in stages:
        print(f"== {name}")
        bad = stage(name)
        if bad and args.fix:
            print(f"== deriving ({name})")
            seen: set[str] = set()
            for chk, _ in bad:
                for step in chk.get("fix", []):
                    cmd = expand(step, drivers_root)
                    if " ".join(cmd) in seen:
                        continue
                    seen.add(" ".join(cmd))
                    code, text = run(cmd)
                    print(f"{'ran  ' if code == 0 else 'FAIL '} {' '.join(cmd)}")
                    if code != 0:
                        print(text.strip()[-600:])
            print(f"== {name} again")
            bad = stage(name)
        if bad:
            stale = bad
            break
    if stale:
        print("\nSTALE: do not push.")
        for chk, msg in stale:
            print(f"\n- {chk['id']}: {chk.get('stale', '')}")
            for line in msg.splitlines()[-8:]:
                print(f"    {line}")
            print(f"  fix: {fix_command(chk, drivers_root)}")
        if not args.smoke and all(c.get("stage") == "smoke" for c, _ in stale):
            print("\nThe full stage (fresh clones, catalogue, headless) did not run: fix the above first.")
        return 1
    if skipped:
        print("\nNOT CHECKED: " + "; ".join(skipped))
    print("\nprepush: nothing is stale" + (" (smoke stage only)" if args.smoke else ""))
    return 0


if __name__ == "__main__":
    sys.exit(main())
