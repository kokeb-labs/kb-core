# `kb resolve` for schema-2 images, `kb fetch` and `kb verify`: the commands that tie a HAL's kb-image.yml, its lock
# and its submodules together. Pure rules are in image2.py and lock2.py; the git access is here.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Resolve, fetch and verify the schema-2 image of a HAL board."""

import hashlib
import os
import re

from . import emit, kbtree, lock2, yamlio

VERIFY_CODES = {
    "KB-IMG-V01": "the lock is missing, or is not what the image resolves to now",
    "KB-IMG-V02": "a submodule is missing or is not at the commit the lock names",
    "KB-IMG-V03": "kb_image.cmake is missing or differs from the lock",
    "KB-IMG-V04": "a submodule follows a branch (.gitmodules has a branch entry)",
    "KB-IMG-V05": "the catalogue is not the one the lock records",
    "KB-IMG-V06": "a driver of the lock is not kb-core's pin of that driver",
}


def default_kb_core():
    """The kb-core checkout this tool runs from (tools/kb is two folders below its root)."""
    return os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", ".."))


def sha256_of(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def resolve(image_path, kb_core_dir=None, catalog_path=None, catalog_sha256=None):
    """Resolve the schema-2 image file: ``lock2.build`` result. A catalogue file gives its SHA-256 for the lock."""
    image = yamlio.load(image_path)
    if catalog_path is not None:
        catalog_sha256 = sha256_of(catalog_path)
    facts = kbtree.facts(kb_core_dir or default_kb_core())
    return lock2.build(image, facts, catalog_sha256)


def schema_of(image_path):
    """The schema number an image file declares, or None."""
    doc = yamlio.load(image_path)
    return doc.get("schema") if isinstance(doc, dict) else None


def _read(path):
    try:
        with open(path, encoding="utf-8") as fh:
            return fh.read()
    except OSError:
        return None


def _gitlink(top, path):
    """The commit of the gitlink ``path`` in the index of the repository at ``top``, or None."""
    line = kbtree.git(top, "ls-files", "-s", "--", path) or ""
    fields = line.split()
    return fields[1] if len(fields) >= 2 and fields[0] == "160000" else None


def _nested_commit(top, parent, path):
    """The commit of the gitlink ``path`` inside the submodule ``parent`` (its HEAD tree)."""
    rel = path[len(parent) + 1:]
    line = kbtree.git(os.path.join(top, parent), "ls-tree", "HEAD", "--", rel) or ""
    fields = line.split()
    return fields[2] if len(fields) >= 3 and fields[0] == "160000" else None


def verify(image_path, top, kb_core_dir=None, catalog_path=None):
    """Check the committed lock of ``image_path`` against a fresh resolve and the gitlinks of the repository ``top``.
    Returns a list of findings (empty when everything agrees)."""
    out = []
    folder = os.path.dirname(os.path.abspath(image_path))
    lock_path = os.path.join(folder, emit.LOCK_FILE)
    have = _read(lock_path)
    if have is None:
        return [{"code": "KB-IMG-V01", "subject": lock_path, "message": "the lock is missing; run kb resolve"}]
    old = yamlio.loads(have, lock_path)
    old_sha = (old.get("catalog") or {}).get("sha256") if isinstance(old, dict) else None
    sha = sha256_of(catalog_path) if catalog_path else old_sha
    if catalog_path and sha != old_sha:
        out.append({"code": "KB-IMG-V05", "subject": catalog_path,
                    "message": f"the catalogue is {sha}, the lock records {old_sha}"})
    facts = kbtree.facts(kb_core_dir or default_kb_core())
    if lock2.is_lock(old):
        out += lock2.driver_pin_findings(old, facts["drivers"])
    res = lock2.build(yamlio.load(image_path), facts, sha)
    if not res["ok"]:
        return out + [{"code": e["code"], "subject": e["subject"], "message": e["message"]} for e in res["errors"]]
    lock = res["lock"]
    if have != lock2.lock_text(lock):
        out.append({"code": "KB-IMG-V01", "subject": lock_path,
                    "message": "the lock is not what the image resolves to; run kb resolve and commit the result"})
    cmake_path = os.path.join(folder, emit.CMAKE_FILE)
    if _read(cmake_path) != lock2.cmake_text(lock):
        out.append({"code": "KB-IMG-V03", "subject": cmake_path, "message": f"{emit.CMAKE_FILE} is missing or stale"})
    for pin in lock2.pins(lock):
        got = (_nested_commit(top, pin["parent"], pin["path"]) if pin["parent"]
               else _gitlink(top, pin["path"]))
        if got != pin["commit"]:
            out.append({"code": "KB-IMG-V02", "subject": pin["path"],
                        "message": f"{pin['label']}: the gitlink is {got}, the lock names {pin['commit']}"})
    modules = _read(os.path.join(top, ".gitmodules")) or ""
    if re.search(r"^\s*branch\s*=", modules, re.M):
        out.append({"code": "KB-IMG-V04", "subject": ".gitmodules", "message": "a submodule has a branch entry; pin tags only"})
    return out


def fetch(lock, top):
    """Initialise exactly the submodules the lock lists and check each one's commit and tag. Returns findings."""
    out = []
    for pin in lock2.pins(lock):
        parent = os.path.join(top, pin["parent"]) if pin["parent"] else top
        rel = pin["path"][len(pin["parent"]) + 1:] if pin["parent"] else pin["path"]
        if kbtree.git(parent, "submodule", "update", "--init", "--quiet", "--", rel) is None:
            out.append({"code": "KB-IMG-V02", "subject": pin["path"], "message": f"{pin['label']}: cannot initialise the submodule"})
            continue
        folder = os.path.join(top, pin["path"])
        head = kbtree.git(folder, "rev-parse", "HEAD")
        if head != pin["commit"]:
            out.append({"code": "KB-IMG-V02", "subject": pin["path"],
                        "message": f"{pin['label']}: checked out at {head}, the lock names {pin['commit']}"})
            continue
        if pin["tag"]:
            kbtree.git(folder, "fetch", "--quiet", "origin", f"+refs/tags/{pin['tag']}:refs/tags/{pin['tag']}")
            tagged = kbtree.git(folder, "rev-parse", f"refs/tags/{pin['tag']}^{{commit}}")
            if tagged is not None and tagged != pin["commit"]:
                out.append({"code": "KB-IMG-V02", "subject": pin["path"],
                            "message": f"{pin['label']}: tag {pin['tag']} points at {tagged}; it moved and is not used"})
    return out
