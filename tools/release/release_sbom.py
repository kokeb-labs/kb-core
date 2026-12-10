#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""The software bill of materials of a kb-core release: SPDX 2.3 and CycloneDX 1.6 JSON, from the repository's own data.

  release_sbom.py build --tag v0.1.0-rc.2 --commit SHA --out DIR     write the two files into DIR
  release_sbom.py check FILE...                                      validate SPDX / CycloneDX files against the schemas

The components are the ones the vulnerability scan covers (configurator/data/vulnerabilities.json, written by
tools/vuln/scan.py): the pinned drivers, ThreadX, ESP-IDF and its vendored libraries, the toolchains, the ESP32 port.
Every component carries its package URL, the commit it was pinned at and its licence. Licences are never guessed:

  * a driver's comes from configurator/data/catalog.json (its own LICENSE file),
  * kb-core's from its own LICENSE at the released commit,
  * every other one from tools/release/licences.json (the package's own licence file, linked there).

A component without a licence stops the build. The snapshot must also agree with the commit being released: every driver
and ThreadX gitlink at that commit must be the commit the snapshot scanned, and no gitlink may be missing from it.
Deterministic: the creation time is the commit's, the identifiers derive from the content.

The files are named kb-core-<version>.sbom.spdx.json and kb-core-<version>.sbom.cdx.json. Standard library only;
the schemas are in tools/release/schemas (jsonschema_lite.py judges them).
"""

from __future__ import annotations

import argparse
import datetime
import hashlib
import json
import pathlib
import re
import subprocess
import sys
import urllib.parse
import uuid

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(ROOT / "tools"))

import jsonschema_lite  # noqa: E402
from kb import catalog as kb_catalog  # noqa: E402

TOOL = "kb-release-sbom"
TOOL_VERSION = "1"
SCHEMAS = HERE / "schemas"
SNAPSHOT = "configurator/data/vulnerabilities.json"
CATALOG = "configurator/data/catalog.json"
LICENCES = "tools/release/licences.json"
NOASSERTION = "NOASSERTION"
PURPOSE = {"driver": "LIBRARY", "rtos": "OPERATING-SYSTEM", "sdk": "FRAMEWORK", "sdk-library": "LIBRARY",
           "toolchain": "APPLICATION", "port": "LIBRARY", "framework": "LIBRARY"}
CDX_TYPE = {"driver": "library", "rtos": "operating-system", "sdk": "framework", "sdk-library": "library",
            "toolchain": "application", "port": "library", "framework": "library"}
GITHUB = re.compile(r"^pkg:github/([^/@]+/[^/@]+)@(.+)$")


class SbomError(Exception):
    pass


def git(root: pathlib.Path, *args: str) -> str:
    try:
        return subprocess.run(["git", "-C", str(root), *args], capture_output=True, text=True, check=True,
                              timeout=120).stdout
    except (OSError, subprocess.SubprocessError) as exc:
        raise SbomError(f"git {' '.join(args)}: {exc}") from exc


def purl_of(repo: str, ref: str) -> str:
    """The package URL of a GitHub repository at a tag or commit (the version is percent-encoded, as the spec says)."""
    return f"pkg:github/{repo}@{urllib.parse.quote(ref, safe='')}"


def repo_of(purl: str) -> tuple[str, str]:
    m = GITHUB.match(purl)
    if not m:
        raise SbomError(f"not a GitHub package URL: {purl}")
    return m.group(1), urllib.parse.unquote(m.group(2))


def expression_ids(expr: str) -> list[str]:
    return [t for t in re.split(r"[\s()]+", expr) if t and t not in ("AND", "OR", "WITH")]


# --- inputs -----------------------------------------------------------------------------------------------------

def read_json(root: pathlib.Path, rel: str) -> dict:
    try:
        return json.loads((root / rel).read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise SbomError(f"cannot read {rel}: {exc}") from exc


def commit_time(root: pathlib.Path, commit: str) -> str:
    text = git(root, "show", "-s", "--format=%cI", commit).strip()
    when = datetime.datetime.fromisoformat(text).astimezone(datetime.timezone.utc)
    return when.strftime("%Y-%m-%dT%H:%M:%SZ")


def gitlinks(root: pathlib.Path, commit: str) -> dict[str, str]:
    """name -> pinned commit of every driver gitlink, ThreadX and CANopenNode at `commit` (read from the tree, no checkout)."""
    out = {}
    for line in git(root, "ls-tree", commit, "components/drivers/", "third_party/threadx",
                           "third_party/canopennode").splitlines():
        meta, _, path = line.partition("\t")
        fields = meta.split()
        if fields[0] == "160000":
            out[path.rsplit("/", 1)[-1]] = fields[2]
    return out


def check_snapshot(snapshot: dict, links: dict[str, str]) -> None:
    """The vulnerability snapshot must be the one for this commit's pins."""
    have = {c["name"]: c["commit"] for c in snapshot["components"]}
    problems = []
    for name, commit in sorted(links.items()):
        if name not in have:
            problems.append(f"{name} is pinned but not in {SNAPSHOT}")
        elif have[name] != commit:
            problems.append(f"{name}: the snapshot scanned {have[name][:12]}, the commit pins {commit[:12]}")
    if problems:
        raise SbomError("the vulnerability snapshot does not match the pins (run tools/vuln/scan.py): "
                        + "; ".join(problems))


def driver_licences(root: pathlib.Path) -> dict[str, dict]:
    """component name (driver-<chip>) -> {spdx, copyright} from the catalogue's reading of each driver's LICENSE."""
    compat = read_json(root, "catalog/compat.json")
    cat = read_json(root, CATALOG)
    by_name = {d["name"]: d.get("licence") for d in cat["drivers"]}
    out = {}
    for d in compat["drivers"]:
        lic = by_name.get(d["name"])
        if lic:
            out[d["repo"].split("/")[-1]] = lic
    return out


def kb_core_licence(root: pathlib.Path, commit: str) -> dict:
    text = git(root, "show", f"{commit}:LICENSE")
    spdx = kb_catalog.detect_license(text)
    if spdx == NOASSERTION:
        raise SbomError("the LICENSE of kb-core is not a licence this tool can name")
    m = re.search(r"^Copyright \(c\) .+$", text, re.M)
    return {"spdx": spdx, "copyright": m.group(0).strip() if m else NOASSERTION}


def gather(root: pathlib.Path, tag: str, commit: str) -> dict:
    """Everything the two writers need: the main package and the components, each with its licence."""
    if not re.match(r"^v\d+\.\d+\.\d+(-rc\.\d+)?$", tag):
        raise SbomError(f"{tag!r} is not a release tag (vX.Y.Z or vX.Y.Z-rc.N)")
    commit = git(root, "rev-parse", f"{commit}^{{commit}}").strip()
    snapshot = read_json(root, SNAPSHOT)
    check_snapshot(snapshot, gitlinks(root, commit))
    return assemble(snapshot, read_json(root, LICENCES)["components"], driver_licences(root),
                    kb_core_licence(root, commit), tag, commit, commit_time(root, commit))


def assemble(snapshot: dict, own: dict, drivers: dict, main_lic: dict, tag: str, commit: str, created: str) -> dict:
    """The model of the release from the scan snapshot and the licence records (pure)."""
    main = {"name": "kb-core", "kind": "framework", "version": tag[1:], "commit": commit, "repo": "kokeb-labs/kb-core",
            "purl": purl_of("kokeb-labs/kb-core", tag), "licence": main_lic["spdx"], "copyright": main_lic["copyright"],
            "licence_source": f"LICENSE at {commit}"}
    comps, missing = [], []
    for c in snapshot["components"]:
        if c["name"] == "kb-core":
            continue  # the release being built replaces the newest published one
        lic = drivers.get(c["name"]) if c["kind"] == "driver" else own.get(c["name"])
        if not lic or not lic.get("spdx"):
            missing.append(c["name"])
            continue
        repo, ref = repo_of(c["purl"])
        comps.append({"name": c["name"], "kind": c["kind"], "version": c["version"], "commit": c["commit"],
                      "repo": repo, "purl": purl_of(repo, ref), "licence": lic["spdx"],
                      "copyright": lic.get("copyright", NOASSERTION),
                      "licence_source": lic.get("source", "its LICENSE file"),
                      **({"note": c["note"]} if "note" in c else {})})
    if missing:
        raise SbomError("no licence on record for: " + ", ".join(missing))
    comps.sort(key=lambda c: c["name"])
    return {"tag": tag, "commit": commit, "created": created, "main": main, "components": comps,
            "checked_at": snapshot["checked_at"]}


# --- writers ----------------------------------------------------------------------------------------------------

def spdx_id(name: str) -> str:
    return "SPDXRef-Package-" + re.sub(r"[^A-Za-z0-9.-]", "-", name)


def digest(data: dict) -> str:
    return hashlib.sha256(json.dumps(data, sort_keys=True).encode()).hexdigest()


def _spdx_package(c: dict, main: bool = False) -> dict:
    repo = c["repo"]
    pkg = {
        "SPDXID": spdx_id(c["name"]), "name": c["name"], "versionInfo": c["version"],
        "supplier": f"Organization: {repo.split('/')[0]}",
        "downloadLocation": f"git+https://github.com/{repo}@{c['commit']}",
        "filesAnalyzed": False, "homepage": f"https://github.com/{repo}",
        "licenseConcluded": c["licence"], "licenseDeclared": c["licence"], "copyrightText": c["copyright"],
        "primaryPackagePurpose": PURPOSE[c["kind"]],
        "sourceInfo": f"commit {c['commit']}; licence from {c['licence_source']}",
        "externalRefs": [{"referenceCategory": "PACKAGE-MANAGER", "referenceType": "purl", "referenceLocator": c["purl"]}],
    }
    if c.get("note"):
        pkg["comment"] = c["note"]
    return pkg


def relationships(doc: dict) -> list[tuple[str, str, str]]:
    """(from, type, to) over component names; the main package is "kb-core"."""
    out = [("SPDXRef-DOCUMENT", "DESCRIBES", "kb-core")]
    sdk = next((c["name"] for c in doc["components"] if c["kind"] == "sdk"), None)
    for c in doc["components"]:
        if c["kind"] == "toolchain":
            out.append((c["name"], "BUILD_TOOL_OF", "kb-core"))
        elif c["kind"] == "sdk-library" and sdk:
            out.append((sdk, "CONTAINS", c["name"]))
        elif c["kind"] == "port":
            out.append((c["name"], "DEPENDS_ON", "kb-core"))
        else:
            out.append(("kb-core", "DEPENDS_ON", c["name"]))
    return out


def spdx(doc: dict) -> dict:
    main = doc["main"]
    version = main["version"]
    body = {
        "spdxVersion": "SPDX-2.3", "dataLicense": "CC0-1.0", "SPDXID": "SPDXRef-DOCUMENT",
        "name": f"kb-core-{version}",
        "creationInfo": {"created": doc["created"], "creators": [f"Tool: {TOOL}-{TOOL_VERSION}"],
                         "comment": f"Components and advisory scope of the scan of {doc['checked_at']}; licences from each "
                                    "package's own licence file."},
        "packages": [_spdx_package(main, True)] + [_spdx_package(c) for c in doc["components"]],
    }
    ids = {c["name"]: spdx_id(c["name"]) for c in [main, *doc["components"]]}
    body["relationships"] = [
        {"spdxElementId": ids.get(a, a), "relationshipType": t, "relatedSpdxElement": ids.get(b, b)}
        for a, t, b in relationships(doc)]
    body["documentNamespace"] = (f"https://github.com/kokeb-labs/kb-core/releases/{doc['tag']}/"
                                 f"kb-core-{version}.sbom.spdx.json#{uuid.uuid5(uuid.NAMESPACE_URL, digest(body))}")
    return body


def _cdx_licence(expr: str) -> list[dict]:
    ids = expression_ids(expr)
    if len(ids) == 1 and " " not in expr:
        return [{"license": {"id": expr}}]
    return [{"expression": expr}]


def _cdx_component(c: dict) -> dict:
    out = {"type": CDX_TYPE[c["kind"]], "bom-ref": c["purl"], "name": c["name"], "version": c["version"],
           "purl": c["purl"], "licenses": _cdx_licence(c["licence"]),
           "externalReferences": [{"type": "vcs", "url": f"https://github.com/{c['repo']}"}],
           "properties": [{"name": "kb:kind", "value": c["kind"]}, {"name": "kb:commit", "value": c["commit"]}]}
    if c["copyright"] != NOASSERTION:
        out["copyright"] = c["copyright"]
    if c.get("note"):
        out["description"] = c["note"]
    return out


def cyclonedx(doc: dict) -> dict:
    main = doc["main"]
    refs = {c["name"]: c["purl"] for c in [main, *doc["components"]]}
    deps: dict[str, list[str]] = {refs[c["name"]]: [] for c in [main, *doc["components"]]}
    for a, t, b in relationships(doc):
        if t == "DEPENDS_ON":
            deps[refs[a]].append(refs[b])
        elif t == "CONTAINS":
            deps[refs[a]].append(refs[b])
    body = {
        "bomFormat": "CycloneDX", "specVersion": "1.6", "version": 1,
        "metadata": {"timestamp": doc["created"],
                     "tools": {"components": [{"type": "application", "name": TOOL, "version": TOOL_VERSION}]},
                     "component": _cdx_component(main)},
        "components": [_cdx_component(c) for c in doc["components"]],
        "dependencies": [{"ref": r, "dependsOn": sorted(set(d))} for r, d in sorted(deps.items())],
    }
    body["serialNumber"] = f"urn:uuid:{uuid.uuid5(uuid.NAMESPACE_URL, digest(body))}"
    return body


def dumps(doc: dict) -> str:
    return json.dumps(doc, indent=1, sort_keys=True, ensure_ascii=False) + "\n"


# --- validation -------------------------------------------------------------------------------------------------

def validate(doc: dict) -> list[str]:
    """Violations against the SPDX 2.3 or CycloneDX 1.6 schema, whichever the document says it is."""
    if doc.get("spdxVersion") == "SPDX-2.3":
        return jsonschema_lite.validate(doc, "spdx-2.3.schema.json", SCHEMAS)
    if doc.get("bomFormat") == "CycloneDX" and doc.get("specVersion") == "1.6":
        return jsonschema_lite.validate(doc, "bom-1.6.schema.json", SCHEMAS)
    return ["neither SPDX 2.3 nor CycloneDX 1.6"]


def build(root: pathlib.Path, tag: str, commit: str, out: pathlib.Path) -> list[pathlib.Path]:
    doc = gather(root, tag, commit)
    docs = {f"kb-core-{tag[1:]}.sbom.spdx.json": spdx(doc), f"kb-core-{tag[1:]}.sbom.cdx.json": cyclonedx(doc)}
    out.mkdir(parents=True, exist_ok=True)
    written = []
    for name, body in docs.items():
        errs = validate(body)
        if errs:
            raise SbomError(f"{name} is not valid: " + "; ".join(errs[:5]))
        (out / name).write_text(dumps(body), encoding="utf-8")
        written.append(out / name)
    return written


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    b = sub.add_parser("build")
    b.add_argument("--root", type=pathlib.Path, default=ROOT)
    b.add_argument("--tag", required=True)
    b.add_argument("--commit", default="HEAD")
    b.add_argument("--out", type=pathlib.Path, required=True)
    c = sub.add_parser("check")
    c.add_argument("files", nargs="+", type=pathlib.Path)
    args = ap.parse_args(argv)
    try:
        if args.cmd == "build":
            for p in build(args.root, args.tag, args.commit, args.out):
                print(f"release_sbom: wrote {p}")
            return 0
        bad = 0
        for p in args.files:
            errs = validate(json.loads(p.read_text(encoding="utf-8")))
            for e in errs[:20]:
                print(f"release_sbom: {p}: {e}")
            bad += bool(errs)
            if not errs:
                print(f"release_sbom: {p} is valid")
        return 1 if bad else 0
    except SbomError as exc:
        print(f"release_sbom: FAILED: {exc}")
        return 2
    except (OSError, json.JSONDecodeError, ValueError) as exc:
        print(f"release_sbom: FAILED: {type(exc).__name__}: {exc}")
        return 2


if __name__ == "__main__":
    sys.exit(main())
