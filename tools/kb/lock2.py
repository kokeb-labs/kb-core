# The schema-2 image lock: built from a schema-2 image and the facts of the kb-core checkout (pure, deterministic).
# Specification and field table: docs/design/image-lock.md.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Build the schema-2 lock, its CMake fragment and the list of pinned sources; no I/O, no clock."""

from . import emit, image2, sbom, semver

LOCK_HEADER = "# kb image lock (schema 2), written by kb resolve: do not edit.\n"
LAYOUT = "firmware"
KB_CORE_PATH = "firmware/kb-core"
DRIVERS_DIR = "components/drivers"   # inside kb-core; the folder of each driver is its repository name
CODES = {
    "KB-IMG-001": "malformed image: a field is missing or has the wrong type",
    "KB-IMG-002": "unknown field",
    "KB-IMG-003": "not a version (X.Y.Z or X.Y.Z-rc.N) or not a 40-digit commit",
    "KB-IMG-010": "the kb-core checkout is not at the commit the image names",
    "KB-IMG-011": "the driver is not pinned by this kb-core",
    "KB-IMG-012": "a driver is listed twice",
    "KB-IMG-013": "the RTOS has no pin in this kb-core",
    "KB-IMG-V06": "a driver of the lock is not kb-core's pin of that driver",
    "KB-IMG-W01": "kb-core is a release candidate or an unreleased revision",
}


def is_lock(doc):
    """True for a schema-2 lock (written by kb resolve), false for a schema-2 image (which has no ``layout``)."""
    return isinstance(doc, dict) and doc.get("schema") == 2 and doc.get("layout") == "firmware" and "kb_core" in doc \
        and "version" in doc["kb_core"]


def _kb_core(image, facts, out):
    named = image["kb_core"]
    if facts["commit"] != named["commit"]:
        out["errors"].append({"code": "KB-IMG-010", "subject": "kb_core.commit",
                              "message": f"firmware/kb-core is at {facts['commit']}, the image names {named['commit']}"})
    kind = semver.tag_kind(facts.get("tag")) or "dev"
    if kind != "release":
        out["warnings"].append({"code": "KB-IMG-W01", "subject": "kb_core",
                                "message": f"kb-core {facts['version']} is a {'release candidate' if kind == 'rc' else 'development revision'}"})
    tag = facts.get("tag")
    return {"version": facts["version"], "repo": named["repository"], "tag": tag, "commit": facts["commit"],
            "kind": kind, "path": KB_CORE_PATH}


def _drivers(image, facts, out):
    pins = {d["name"]: d for d in facts["drivers"]}
    seen = set()
    result = []
    for name in image.get("drivers", []):
        if name in seen:
            out["errors"].append({"code": "KB-IMG-012", "subject": name, "message": f"driver '{name}' is listed twice"})
            continue
        seen.add(name)
        pin = pins.get(name)
        if pin is None:
            out["errors"].append({"code": "KB-IMG-011", "subject": name,
                                  "message": f"kb-core {facts['version']} pins no driver '{name}'"})
            continue
        folder = pin["repo"].split("/")[-1]
        result.append({"name": name, "version": pin["tag"][1:], "repo": pin["repo"], "tag": pin["tag"],
                       "commit": pin["commit"], "kind": pin["kind"], "path": f"{KB_CORE_PATH}/{DRIVERS_DIR}/{folder}",
                       "source": "kb-core"})
    return sorted(result, key=lambda d: d["name"])


def driver_pin_findings(lock, pins, code="KB-IMG-V06"):
    """The driver-pin rule: every driver of ``lock`` is exactly kb-core's own pin of that driver (``pins``: the
    entries of its ``drivers.lock.yml``). There is no per-image override. Returns a list of findings."""
    by_name = {p.get("name"): p for p in pins}
    out = []
    for drv in lock.get("drivers", []):
        name = drv["name"]
        pin = by_name.get(name)
        hint = "drivers follow kb-core's pins: run kb resolve again, or move the driver in a kb-core release"
        if pin is None:
            out.append({"code": code, "subject": f"drivers.{name}",
                        "message": f"driver '{name}' is not pinned by kb-core {lock['kb_core']['version']}; {hint}"})
        elif drv.get("source") != "kb-core":
            out.append({"code": code, "subject": f"drivers.{name}",
                        "message": f"driver '{name}' comes from '{drv.get('source')}', not from kb-core's pins; {hint}"})
        elif (drv["repo"], drv["tag"], drv["commit"]) != (pin.get("repo"), pin.get("tag"), pin.get("commit")):
            out.append({"code": code, "subject": f"drivers.{name}",
                        "message": f"driver '{name}': the lock has {drv['tag']} ({drv['commit']}), kb-core pins "
                                   f"{pin.get('tag')} ({pin.get('commit')}); {hint}"})
    return out


def _rtos(image, facts, out):
    name = image.get("rtos")
    if name is None:
        return None
    if name == "threadx":
        commit = facts["third_party"].get("threadx")
        if commit is None:
            out["errors"].append({"code": "KB-IMG-013", "subject": "rtos", "message": "kb-core pins no ThreadX"})
            return None
        return {"name": name, "version": sbom.THREADX_PIN, "commit": commit}
    return {"name": name, "version": None, "commit": None}   # reached through the SDK (esp-idf, FreeRTOS)


def _source(entry, path, with_name):
    pin = {"repo": entry["repository"], "version": entry["version"], "tag": "v" + entry["version"],
           "commit": entry["commit"], "path": path}
    if with_name:
        pin["name"] = entry["name"]
    return pin


def build(image, facts, catalog_sha256=None):
    """``{"ok", "errors", "warnings", "lock"}`` for a schema-2 ``image`` and the ``facts`` of its kb-core checkout
    ({commit, version, tag, drivers: [drivers.lock.yml entries], third_party: {name: commit}})."""
    out = {"errors": image2.check(image), "warnings": []}
    if out["errors"]:
        return _result(out, None)
    board = image["board"]
    kb_core = _kb_core(image, facts, out)
    drivers = _drivers(image, facts, out)
    rtos = _rtos(image, facts, out)
    if out["errors"]:
        return _result(out, None)
    ports = sorted((_source(p, f"firmware/ports/port-{p['name']}", True) for p in image.get("ports", [])),
                   key=lambda p: p["name"])
    kb_boot = image.get("kb_boot")
    lock = {
        "schema": 2,
        "image": image.get("image", board["variant"]),
        "layout": LAYOUT,
        "board": {"bsp": board["bsp"], "version": board["version"], "tag": "v" + board["version"],
                  "commit": board["commit"], "variant": board["variant"], "file": board["file"],
                  "path": f"firmware/bsp/{board['bsp']}"},
        "shields": list(image.get("shields", [])),
        "overlays": list(image.get("overlays", [])),
        "kb_core": kb_core,
        "drivers": drivers,
        "ports": ports,
        "kb_boot": None if kb_boot is None else _source(kb_boot, "firmware/kb-boot", False),
        "rtos": rtos,
        "sdk": image.get("sdk"),
        "toolchain": image.get("toolchain"),
        "config": {k: image["config"][k] for k in sorted(image.get("config", {}))},
        "catalog": {"sha256": catalog_sha256},
    }
    return _result(out, lock)


def _result(out, lock):
    key = lambda f: (f["code"], f["subject"])  # noqa: E731
    return {"ok": not out["errors"], "errors": sorted(out["errors"], key=key), "warnings": sorted(out["warnings"], key=key),
            "lock": lock}


def lock_text(lock):
    return LOCK_HEADER + emit.canonical_json(lock)


def _cmake_value(value):
    if isinstance(value, bool):
        return "ON" if value else "OFF"
    return str(value)


def cmake_text(lock):
    """kb_image.cmake, written beside the lock in firmware/boards/<board>/: paths relative to firmware/."""
    kb = lock["kb_core"]
    lines = [
        f"# kb image {lock['image']}: written by kb resolve from kb-image.yml (schema 2); do not edit.",
        f"# kb-core {kb['version']} at {kb['commit']}, board {lock['board']['bsp']}/{lock['board']['variant']}.",
        'set(KB_FIRMWARE_DIR "${CMAKE_CURRENT_LIST_DIR}/../..")',
        f'set(KB_BOARD_BSP "{lock["board"]["bsp"]}")',
        f'set(KB_BOARD_VARIANT "{lock["board"]["variant"]}")',
    ]
    if lock["rtos"] is not None:
        lines.append(f'set(KB_RTOS "{lock["rtos"]["name"].upper()}")')
    for key in sorted(lock["config"]):
        lines.append(f'set(KB_CONFIG_{key.upper()} "{_cmake_value(lock["config"][key])}")')
    for drv in lock["drivers"]:
        name = drv["name"].upper()
        lines.append(f"set(KB_ENABLE_{name} ON)")
        lines.append(f'set(KB_DRIVER_{name}_DIR "${{KB_FIRMWARE_DIR}}/{drv["path"][len("firmware/"):]}")')
    return "\n".join(lines) + "\n"


def pins(lock):
    """Every source the lock pins, in fetch order: ``{label, path, parent, repo, tag, commit}``. ``parent`` is the
    submodule that holds ``path`` (kb-core for a nested driver), or None when the repository root holds it."""
    kb = lock["kb_core"]
    out = [{"label": f"kb-core {kb['version']}", "path": kb["path"], "parent": None, "repo": kb["repo"],
            "tag": kb["tag"], "commit": kb["commit"]}]
    bsp = lock["board"]
    out.append({"label": f"bsp {bsp['bsp']} {bsp['version']}", "path": bsp["path"], "parent": None,
                "repo": f"{kb['repo'].split('/')[0]}/{bsp['bsp']}", "tag": bsp["tag"], "commit": bsp["commit"]})
    for drv in lock["drivers"]:
        out.append({"label": f"driver {drv['name']} {drv['version']}", "path": drv["path"], "parent": kb["path"],
                    "repo": drv["repo"], "tag": drv["tag"], "commit": drv["commit"]})
    for port in lock["ports"]:
        out.append({"label": f"port-{port['name']} {port['version']}", "path": port["path"], "parent": None,
                    "repo": port["repo"], "tag": port["tag"], "commit": port["commit"]})
    if lock["kb_boot"] is not None:
        boot = lock["kb_boot"]
        out.append({"label": f"kb-boot {boot['version']}", "path": boot["path"], "parent": None, "repo": boot["repo"],
                    "tag": boot["tag"], "commit": boot["commit"]})
    return out


def files(lock):
    """The files `kb resolve` writes for a schema-2 image, name to text."""
    return {emit.CMAKE_FILE: cmake_text(lock), emit.LOCK_FILE: lock_text(lock)}
