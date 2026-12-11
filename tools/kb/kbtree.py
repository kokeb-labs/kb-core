# What the schema-2 resolver reads from the kb-core checkout of a HAL (firmware/kb-core): its commit, version, tag,
# driver pins (drivers.lock.yml) and third-party gitlinks. The only git and file access of the resolver.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Facts of a kb-core checkout, in the shape lock2.build() takes."""

import os
import re
import subprocess

from . import repolayout, semver, yamlio


def git(repo, *args):
    """Standard output of a git command in ``repo``; None when git fails."""
    res = subprocess.run(["git", "-C", repo, *args], capture_output=True, text=True, check=False)
    return res.stdout.strip() if res.returncode == 0 else None


def _version(root):
    path = os.path.join(root, "cmake", "kb_version.cmake")
    try:
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
    except OSError:
        raise yamlio.InputError(f"{path}: not readable; is {root} a kb-core checkout?") from None
    parts = [re.search(rf"set\(KB_VERSION_{k} (\d+)\)", text) for k in ("MAJOR", "MINOR", "PATCH")]
    if not all(parts):
        raise yamlio.InputError(f"{path}: does not set the version")
    return ".".join(m.group(1) for m in parts)


def facts(root):
    """The facts of the kb-core checkout ``root``. A release or release-candidate tag on HEAD gives the version."""
    commit = git(root, "rev-parse", "HEAD")
    if commit is None:
        raise yamlio.InputError(f"{root}: not a git checkout of kb-core")
    tags = [t for t in (git(root, "tag", "--points-at", "HEAD") or "").split() if semver.is_tag(t)]
    tags.sort(key=lambda t: semver.parse_version(t[1:]))
    tag = tags[-1] if tags else None
    drivers_lock = os.path.join(root, repolayout.path("drivers", root), "drivers.lock.yml")
    doc = yamlio.load(drivers_lock) or {}
    drivers = [d for d in doc.get("drivers") or [] if isinstance(d, dict) and semver.is_tag(d.get("tag"))]
    third = {}
    for line in (git(root, "ls-tree", "HEAD", "third_party/threadx", "third_party/canopennode") or "").splitlines():
        meta, _, name = line.partition("\t")
        if meta.startswith("160000"):
            third[os.path.basename(name)] = meta.split()[2]
    return {"commit": commit, "tag": tag, "version": tag[1:] if tag else _version(root), "drivers": drivers,
            "third_party": third}
