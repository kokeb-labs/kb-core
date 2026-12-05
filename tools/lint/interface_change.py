#!/usr/bin/env python3
"""Make every change to the interface deliberate (ADR-0040).

usage: python3 -I interface_change.py [--root DIR] [--base REF] [--head REF]
exit 1 when the change touches the interface without saying so, 0 otherwise.

The interface is what ports, HALs and drivers build against: the contracts in components/lib/interfaces/inc/ and the
vocabulary headers of kb::utils they use (INTERFACE below). When `git diff BASE...HEAD` changes one of them, the lines
the change adds to CHANGELOG.md must hold an entry that says `Interface change`, and either:

- name an ADR (`ADR-NNNN`) whose file exists in docs/adr/, the decision behind the change; or
- say `Interface change (editorial)`: comments or formatting only, nothing a port could notice.

A change that touches none of them passes. Standard library only.
"""
from __future__ import annotations

import argparse
import re
import subprocess
import sys
from pathlib import Path

INTERFACE_DIRS = ("components/lib/interfaces/inc/",)
INTERFACE_FILES = frozenset(
    "components/lib/utils/inc/kb/utils/" + name
    for name in ("status.hpp", "time.hpp", "result.hpp", "type_erasure.hpp", "reset_reason.hpp")
)
MARK = "Interface change"
EDITORIAL = re.compile(r"Interface change \(editorial\)")
ADR = re.compile(r"\bADR-(\d{4})\b")


def interface_files(changed: list[str]) -> list[str]:
    """The changed paths that are part of the interface."""
    return [f for f in changed if f in INTERFACE_FILES or f.startswith(INTERFACE_DIRS)]


def check(changed: list[str], added: list[str], adrs: set[str]) -> list[str]:
    """Problems with a change: `changed` paths, the lines it adds to CHANGELOG.md, the ADR numbers that exist."""
    touched = interface_files(changed)
    if not touched:
        return []
    marked = [line for line in added if MARK in line]
    where = ", ".join(touched)
    if not marked:
        return [f"the interface changed ({where}) but CHANGELOG.md adds no '{MARK}' entry (ADR-0040)"]
    if any(EDITORIAL.search(line) for line in marked):
        return []
    named = {n for line in added for n in ADR.findall(line)}
    if not named:
        return [f"the '{MARK}' entry names no ADR; name the decision (ADR-NNNN), or write "
                f"'{MARK} (editorial)' for comments and formatting only"]
    missing = sorted(named - adrs)
    if missing and not (named & adrs):
        return [f"the '{MARK}' entry names ADR-{', ADR-'.join(missing)}, which docs/adr/ does not have"]
    return []


def git(root: Path, *args: str) -> str:
    return subprocess.run(["git", "-C", str(root), *args], check=True, capture_output=True, text=True).stdout


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--root", default=".", type=Path)
    ap.add_argument("--base", default="origin/main")
    ap.add_argument("--head", default="HEAD")
    a = ap.parse_args(argv)
    span = f"{a.base}...{a.head}"
    changed = git(a.root, "diff", "--name-only", span).splitlines()
    diff = git(a.root, "diff", "--unified=0", span, "--", "CHANGELOG.md").splitlines()
    added = [line[1:] for line in diff if line.startswith("+") and not line.startswith("+++")]
    adrs = {m.group(1) for p in (a.root / "docs/adr").glob("ADR-*.md") if (m := ADR.search(p.name))}
    problems = check(changed, added, adrs)
    for p in problems:
        print(f"interface_change: {p}", file=sys.stderr)
    touched = len(interface_files(changed))
    print(f"interface_change: {len(changed)} changed file(s), {touched} in the interface, {len(problems)} problem(s)")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
