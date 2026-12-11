# `kb scope`: which parts of an image a safety, MISRA or coverage claim covers, from the lock alone (pure).
# A part is in scope when Kokeb Labs publishes its source and its own release carries the evidence (kb-core, each
# driver, the board support package, ports, kb-boot) or when it is the HAL's own code (the image). Third-party
# software the image runs on (RTOS, SDK, toolchain) is outside: it is SOUP with its own evidence.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""The scope table of a schema-2 lock."""

from . import semver

IN = "in scope"
OUT = "outside (SOUP)"
OUT_TOOL = "outside (tool)"


def _kind(entry):
    return entry.get("kind") or semver.tag_kind(entry.get("tag")) or "dev"


def _row(part, name, entry, scope, note=""):
    commit = entry.get("commit")
    pin = _kind(entry) if entry.get("tag") else None
    return {"part": part, "name": name, "version": entry.get("version"), "commit": commit, "pin": pin, "scope": scope,
            "note": note}


def rows(lock):
    """The rows of the table, in a fixed order: kb-core, drivers by name, the HAL, the BSP, ports, kb-boot, then the
    parts that are outside. Each row: part, name, version, commit, pin (release, rc, dev or None), scope, note."""
    out = [_row("kb-core", "kb-core", lock["kb_core"], IN, "all parts the image links")]
    out += [_row("driver", d["name"], d, IN) for d in lock["drivers"]]
    board = lock["board"]
    out.append({"part": "HAL", "name": lock["image"], "version": None, "commit": None, "pin": None, "scope": IN,
                "note": "this repository: board configuration and glue, versioned with the HAL"})
    out.append(_row("BSP", board["bsp"], board, IN, f"variant {board['variant']}"))
    out += [_row("port", f"port-{p['name']}", p, IN) for p in lock["ports"]]
    if lock.get("kb_boot"):
        out.append(_row("kb-boot", "kb-boot", lock["kb_boot"], IN))
    if lock.get("rtos"):
        r = lock["rtos"]
        out.append(_row("rtos", r["name"], {"version": r.get("version"), "commit": r.get("commit")}, OUT))
    if lock.get("sdk"):
        out.append(_row("sdk", lock["sdk"]["name"], lock["sdk"], OUT))
    if lock.get("toolchain"):
        out.append(_row("toolchain", lock["toolchain"], {}, OUT_TOOL))
    for row in out:
        if row["scope"] == IN and row["pin"] in ("rc", "dev"):
            kind = "release candidate" if row["pin"] == "rc" else "development revision"
            row["note"] = (row["note"] + "; " if row["note"] else "") + f"{kind}: no release evidence yet"
    return out


def unreleased(table):
    """The in-scope rows whose pin is not a release."""
    return [r for r in table if r["scope"] == IN and r["pin"] in ("rc", "dev")]


def text(table):
    head = ("Part", "Name", "Version", "Commit", "Pin", "Scope", "Note")
    body = [(r["part"], r["name"], r["version"] or "-", (r["commit"] or "-")[:12], r["pin"] or "-", r["scope"], r["note"])
            for r in table]
    widths = [max(len(row[i]) for row in [head, *body]) for i in range(len(head))]
    return "".join("  ".join(cell.ljust(widths[i]) for i, cell in enumerate(row)).rstrip() + "\n" for row in [head, *body])
