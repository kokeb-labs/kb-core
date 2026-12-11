# `kb sbom` for a schema-2 lock: a CycloneDX 1.6 SBOM of the whole image of a HAL board, and the diff of two SBOMs.
# Everything comes from the lock; nothing reads git or the clock, so the same lock gives the same bytes.
# Specification: docs/design/image-lock.md (SBOM section).
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""CycloneDX SBOM of a schema-2 image and the difference of two SBOMs (pure)."""

import hashlib
import re
import uuid

from . import __version__
from .emit import canonical_json

# The licence of the parts Kokeb Labs publishes (kb-core, drivers, ports, kb-boot). The lock does not carry
# licences, so a component whose repository is not one of these says NOASSERTION.
OWN_LICENCE = "MIT"
_SOUP_LICENCE = {"threadx": ("MIT", "Eclipse Foundation"), "esp-idf": ("Apache-2.0", "Espressif Systems"),
                 "freertos": ("MIT", "Amazon Web Services")}


def lock_digest(lock):
    return hashlib.sha256(canonical_json(lock).encode("utf-8")).hexdigest()


def _purl(repo, tag, commit):
    return f"pkg:github/{repo}@{tag if tag else commit}"


def _split_toolchain(text):
    """``arm-none-eabi-gcc-13.2.1`` to (``arm-none-eabi-gcc``, ``13.2.1``); no trailing version gives (text, None)."""
    m = re.match(r"^(.*?)-(\d+(?:\.\d+)*(?:-[0-9A-Za-z.]+)?)$", text)
    return (m.group(1), m.group(2)) if m else (text, None)


def _own(ref, name, kind, role, entry, repo=None):
    return {"ref": ref, "name": name, "type": kind, "role": role, "version": entry["version"], "tag": entry.get("tag"),
            "commit": entry.get("commit"), "repo": repo or entry.get("repo"), "licence": OWN_LICENCE if repo is None else "NOASSERTION",
            "path": entry.get("path")}


def components(lock):
    """The components of a schema-2 lock, in a fixed order: kb-core, board support, drivers, ports, kb-boot, then the
    pinned third-party software (RTOS, SDK, toolchain)."""
    out = [_own("kb-core", "kb-core", "framework", "kb-core", lock["kb_core"])]
    board = lock["board"]
    owner = lock["kb_core"]["repo"].split("/")[0]
    bsp = {"version": board["version"], "tag": board["tag"], "commit": board["commit"], "path": board["path"]}
    out.append(_own(f"bsp:{board['bsp']}", board["bsp"], "library", "board-support", bsp, f"{owner}/{board['bsp']}"))
    for drv in lock["drivers"]:
        out.append(_own(f"driver-{drv['name']}", drv["repo"].split("/")[-1], "library", "driver", drv))
    for port in lock["ports"]:
        out.append(_own(f"port-{port['name']}", f"port-{port['name']}", "library", "port", port))
    if lock.get("kb_boot"):
        out.append(_own("kb-boot", "kb-boot", "application", "kb-boot", lock["kb_boot"]))
    rtos = lock.get("rtos")
    if rtos:
        licence, supplier = _SOUP_LICENCE.get(rtos["name"], ("NOASSERTION", None))
        out.append({"ref": f"soup:{rtos['name']}", "name": rtos["name"], "type": "framework", "role": "rtos",
                    "version": rtos.get("version"), "tag": None, "commit": rtos.get("commit"), "repo": None,
                    "licence": licence, "supplier": supplier, "path": None})
    sdk = lock.get("sdk")
    if sdk:
        licence, supplier = _SOUP_LICENCE.get(sdk["name"], ("NOASSERTION", None))
        out.append({"ref": f"soup:{sdk['name']}", "name": sdk["name"], "type": "framework", "role": "sdk",
                    "version": sdk["version"], "tag": None, "commit": None, "repo": None, "licence": licence,
                    "supplier": supplier, "path": None})
    if lock.get("toolchain"):
        name, version = _split_toolchain(lock["toolchain"])
        out.append({"ref": f"toolchain:{name}", "name": name, "type": "application", "role": "toolchain",
                    "version": version, "tag": None, "commit": None, "repo": None, "licence": "NOASSERTION",
                    "supplier": None, "path": None})
    return out


def _component(c):
    comp = {"type": c["type"], "bom-ref": c["ref"], "name": c["name"], "version": c["version"] or "unspecified"}
    if c["repo"]:
        comp["purl"] = _purl(c["repo"], c["tag"], c["commit"])
        comp["externalReferences"] = [{"type": "vcs", "url": f"https://github.com/{c['repo']}"}]
    if c.get("supplier"):
        comp["supplier"] = {"name": c["supplier"]}
    if c["licence"] != "NOASSERTION":
        comp["licenses"] = [{"license": {"id": c["licence"]}}]
    props = [{"name": "kb:role", "value": c["role"]}]
    if c["commit"]:
        props.append({"name": "kb:commit", "value": c["commit"]})
    if c["tag"]:
        props.append({"name": "kb:tag", "value": c["tag"]})
    if c["path"]:
        props.append({"name": "kb:path", "value": c["path"]})
    comp["properties"] = props
    return comp


def cyclonedx(lock, created=None):
    """CycloneDX 1.6 JSON (a dict) of the whole image. ``created`` is an ISO 8601 UTC time, or None for no timestamp."""
    comps = [_component(c) for c in components(lock)]
    digest = lock_digest(lock)
    image_ref = f"image:{lock['image']}"
    board = f"{lock['board']['bsp']}/{lock['board']['variant']}"
    props = [{"name": "kb:lock-sha256", "value": digest}, {"name": "kb:board", "value": board}]
    if lock.get("catalog", {}).get("sha256"):
        props.append({"name": "kb:catalog-sha256", "value": lock["catalog"]["sha256"]})
    metadata = {
        "component": {"type": "firmware", "bom-ref": image_ref, "name": lock["image"], "properties": props},
        "tools": {"components": [{"type": "application", "name": "kb", "version": __version__}]},
    }
    if created is not None:
        metadata["timestamp"] = created
    return {
        "bomFormat": "CycloneDX",
        "specVersion": "1.6",
        "serialNumber": f"urn:uuid:{uuid.uuid5(uuid.NAMESPACE_URL, 'kb-lock:' + digest)}",
        "version": 1,
        "metadata": metadata,
        "components": comps,
        "dependencies": [{"ref": image_ref, "dependsOn": sorted(c["bom-ref"] for c in comps)}],
    }
