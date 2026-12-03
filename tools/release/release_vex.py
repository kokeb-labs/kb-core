#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""The OpenVEX statements of a kb-core release, from the reviewed advisories of the vulnerability scan.

  release_vex.py build --tag v0.1.0-rc.2 --commit SHA --out DIR     write kb-core-<version>.openvex.json into DIR
  release_vex.py check FILE...                                      validate OpenVEX files against the schema

One statement per advisory that tools/vuln/reviewed.json (kb-vex/1) covers for a component of the scan snapshot
(configurator/data/vulnerabilities.json). A review of status `fixed_in_pinned_version` becomes the OpenVEX status `fixed`:
the product is the component at its pinned version (its package URL, the same as in the SBOM), and the notes carry
the reviewer's reason and the primary source. Open advisories get no statement: nothing has been decided about them.
The review status `not_affected` is refused here until the review data carries an OpenVEX justification.
No reviewed advisory, no file (OpenVEX needs at least one statement); the build says so and exits 0.

Deterministic: the document time is the commit's, every statement's time is the review date. The same snapshot check as
the SBOM applies: a snapshot that does not match the pins of the commit stops the build. Standard library only.
"""

from __future__ import annotations

import argparse
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import jsonschema_lite  # noqa: E402
import release_sbom as sbom  # noqa: E402

TOOL = "kb-release-vex/1 (tools/release/release_vex.py)"
CONTEXT = "https://openvex.dev/ns/v0.2.0"
SCHEMA = "openvex-0.2.0.schema.json"
REVIEWED = "tools/vuln/reviewed.json"
OSV_URL = "https://osv.dev/vulnerability/"


def statements(snapshot: dict, aliases: dict[str, list[str]]) -> list[dict]:
    """The `fixed` statements for every reviewed advisory of the snapshot, ordered by advisory and product."""
    out = []
    for c in snapshot["components"]:
        for a in c["advisories"]:
            review = a.get("review")
            if not review:
                continue
            if review["status"] != "fixed_in_pinned_version":
                raise sbom.SbomError(f"{c['name']} {a['id']}: review status {review['status']!r} has no OpenVEX "
                                     "justification in the data; only fixed_in_pinned_version can be written")
            repo, ref = sbom.repo_of(c["purl"])
            purl = sbom.purl_of(repo, ref)
            other = sorted({x for x in aliases.get(a["id"], []) if x != a["id"]})
            vuln = {"@id": a["url"], "name": a["id"], "description": a["summary"]}
            if other:
                vuln["aliases"] = other
            out.append({
                "vulnerability": vuln,
                "timestamp": f"{review['reviewed']}T00:00:00Z",
                "products": [{"@id": purl, "identifiers": {"purl": purl}}],
                "status": "fixed",
                "status_notes": f"{review['reason']} Source: {review['source']}",
            })
    out.sort(key=lambda s: (s["vulnerability"]["name"], s["products"][0]["@id"]))
    return out


def reviewed_aliases(root: pathlib.Path) -> dict[str, list[str]]:
    """advisory id -> every id the review names for it (its own id and its aliases)."""
    out = {}
    for e in sbom.read_json(root, REVIEWED)["entries"]:
        ids = [e["id"], *e["aliases"]]
        for i in ids:
            out[i] = ids
    return out


def document(snapshot: dict, aliases: dict, tag: str, created: str) -> dict | None:
    stmts = statements(snapshot, aliases)
    if not stmts:
        return None
    version = tag[1:]
    return {
        "@context": CONTEXT,
        "@id": f"https://github.com/kokeb-labs/kb-core/releases/download/{tag}/kb-core-{version}.openvex.json",
        "author": "The kb-core authors", "role": "Document Creator",
        "timestamp": created, "last_updated": created, "version": 1,
        "tooling": f"{TOOL}; scan of {snapshot['checked_at']}",
        "statements": stmts,
    }


def validate(doc: dict) -> list[str]:
    return jsonschema_lite.validate(doc, SCHEMA, sbom.SCHEMAS)


def build(root: pathlib.Path, tag: str, commit: str, out: pathlib.Path) -> pathlib.Path | None:
    if not sbom.re.match(r"^v\d+\.\d+\.\d+(-rc\.\d+)?$", tag):
        raise sbom.SbomError(f"{tag!r} is not a release tag (vX.Y.Z or vX.Y.Z-rc.N)")
    commit = sbom.git(root, "rev-parse", f"{commit}^{{commit}}").strip()
    snapshot = sbom.read_json(root, sbom.SNAPSHOT)
    sbom.check_snapshot(snapshot, sbom.gitlinks(root, commit))
    doc = document(snapshot, reviewed_aliases(root), tag, sbom.commit_time(root, commit))
    if doc is None:
        print("release_vex: no reviewed advisory in the snapshot, no OpenVEX file written")
        return None
    errs = validate(doc)
    if errs:
        raise sbom.SbomError("the OpenVEX document is not valid: " + "; ".join(errs[:5]))
    out.mkdir(parents=True, exist_ok=True)
    path = out / f"kb-core-{tag[1:]}.openvex.json"
    path.write_text(sbom.dumps(doc), encoding="utf-8")
    return path


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("--root", type=pathlib.Path, default=sbom.ROOT)
    b.add_argument("--tag", required=True)
    b.add_argument("--commit", default="HEAD")
    b.add_argument("--out", type=pathlib.Path, required=True)
    c = sub.add_parser("check")
    c.add_argument("files", nargs="+", type=pathlib.Path)
    args = ap.parse_args(argv)
    try:
        if args.cmd == "build":
            path = build(args.root, args.tag, args.commit, args.out)
            if path:
                print(f"release_vex: wrote {path}")
            return 0
        bad = 0
        for p in args.files:
            errs = validate(json.loads(p.read_text(encoding="utf-8")))
            for e in errs[:20]:
                print(f"release_vex: {p}: {e}")
            bad += bool(errs)
            if not errs:
                print(f"release_vex: {p} is valid")
        return 1 if bad else 0
    except sbom.SbomError as exc:
        print(f"release_vex: FAILED: {exc}")
        return 2
    except (OSError, json.JSONDecodeError, ValueError) as exc:
        print(f"release_vex: FAILED: {type(exc).__name__}: {exc}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
