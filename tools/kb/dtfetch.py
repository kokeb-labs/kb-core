# `kb dt fetch`: the SoC devicetree sources and dt-bindings headers of the pinned Zephyr commit (ADR-0034 point 6),
# by a shallow sparse clone into a new folder outside the repository, and a lock of every file's SHA-256. The pin is
# third_party/python-devicetree/VENDOR.yml: the tree and the parser come from one commit. A clone at any other commit
# is refused. The fetched tree is data: nothing in it is built, run or imported; git runs with hooks off.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""`fetch(dest)`, `verify(dest)` and the pure steps they are made of."""

import hashlib
import json
import os
import shutil
import subprocess

from . import yamlio
from .emit import canonical_json
from .yamlio import InputError

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
VENDOR_RECORD = os.path.join(ROOT, "third_party", "python-devicetree", "VENDOR.yml")
PATHS_FILE = os.path.join(os.path.dirname(__file__), "data", "dt", "zephyr-paths.txt")
LOCK_NAME = "kb-dt-fetch.lock.json"
# One git command may take this long (a sparse clone of the Zephyr repository over a slow link) before it is stopped.
GIT_TIMEOUT_SECONDS = 900
# Hooks off, no credential prompt: a fetch that needs a login fails instead of asking.
GIT = ("git", "-c", "core.hooksPath=/dev/null", "-c", "credential.helper=", "-c", "core.askPass=")


def pin(record):
    """{repository, tag, commit} from the VENDOR.yml document of python-devicetree."""
    out = {k: record.get(k) for k in ("repository", "tag", "commit")} if isinstance(record, dict) else {}
    if not all(isinstance(v, str) and v for v in out.values()) or len(out) != 3:
        raise InputError("VENDOR.yml of python-devicetree has no repository, tag and commit")
    return out


def parse_paths(text):
    """The path list: one relative path per line, '#' comments and blank lines skipped. Refuses absolute paths and
    paths with `..` or a leading dash."""
    out = []
    for n, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = line.split("/")
        if line.startswith("/") or line.startswith("-") or ".." in parts or "" in parts:
            raise InputError(f"zephyr-paths.txt:{n}: {line!r} is not a plain relative path")
        out.append(line)
    if not out:
        raise InputError("zephyr-paths.txt: no path")
    return out


def clone_command(repository, tag, dest):
    """Shallow, blob-less, sparse clone of one tag."""
    return [*GIT, "clone", "--quiet", "--depth", "1", "--filter=blob:none", "--sparse", "--branch", tag, "--",
            repository, dest]


def sparse_command(dest, paths):
    return [*GIT, "-C", dest, "sparse-checkout", "set", "--no-cone", "--", *paths]


def head_command(dest):
    return [*GIT, "-C", dest, "rev-parse", "HEAD"]


def missing_paths(dest, paths):
    """The listed paths absent from the checkout."""
    return [p for p in paths if not os.path.exists(os.path.join(dest, p))]


def file_hashes(dest, paths):
    """{relative path: sha256} of every file under the listed paths, sorted; symbolic links are refused."""
    out = {}
    for p in paths:
        top = os.path.join(dest, p)
        files = [top] if os.path.isfile(top) else [os.path.join(d, f) for d, _, fs in os.walk(top) for f in fs]
        for f in files:
            if os.path.islink(f):
                raise InputError(f"{os.path.relpath(f, dest)}: a symbolic link in the fetched tree")
            with open(f, "rb") as fh:
                out[os.path.relpath(f, dest).replace(os.sep, "/")] = hashlib.sha256(fh.read()).hexdigest()
    return dict(sorted(out.items()))


def lock_doc(the_pin, paths, hashes, missing):
    return {"schema": 1, "repository": the_pin["repository"], "tag": the_pin["tag"], "commit": the_pin["commit"],
            "paths": paths, "missing": missing, "files": hashes}


def lock_problems(lock, hashes, the_pin):
    """Differences between a lock and the files now on disk, and between the lock's pin and the current pin."""
    out = [f"lock {k} {lock.get(k)} differs from the pin {the_pin[k]}" for k in ("repository", "tag", "commit")
           if lock.get(k) != the_pin[k]]
    want = lock.get("files") or {}
    out += [f"{p}: changed" for p in sorted(set(want) & set(hashes)) if want[p] != hashes[p]]
    out += [f"{p}: missing" for p in sorted(set(want) - set(hashes))]
    out += [f"{p}: not in the lock" for p in sorted(set(hashes) - set(want))]
    return out


def _run(what, cmd):
    try:
        r = subprocess.run(cmd, capture_output=True, text=True, check=False, timeout=GIT_TIMEOUT_SECONDS,
                           env=dict(os.environ, GIT_TERMINAL_PROMPT="0"))
    except subprocess.TimeoutExpired as exc:
        raise InputError(f"kb dt fetch: git {what} took longer than {GIT_TIMEOUT_SECONDS} s: stopped") from exc
    if r.returncode != 0:
        raise InputError(f"kb dt fetch: git {what} failed: {r.stderr.strip()}")
    return r.stdout.strip()


def current_pin():
    return pin(yamlio.load(VENDOR_RECORD))


def check_dest(dest):
    """The real path of a fetch folder. It must not be a file, must be empty if it exists, and must lie outside the
    kb-core repository (symbolic links are resolved first, so a link into the repository is caught)."""
    real = os.path.realpath(dest)
    if os.path.exists(real) and not os.path.isdir(real):
        raise InputError(f"kb dt fetch: {dest} is a file: give a new folder")
    if os.path.isdir(real) and os.listdir(real):
        raise InputError(f"kb dt fetch: {dest} is not empty: give a new folder")
    if os.path.commonpath([real, os.path.realpath(ROOT)]) == os.path.realpath(ROOT):
        raise InputError("kb dt fetch: the folder is inside the kb-core repository: give one outside it")
    return real


def fetch(dest, the_pin=None, paths=None):
    """Clone into `dest` (must not exist or be empty), refuse another commit, write the lock. Returns the lock. A
    clone that is refused or fails after it was made is removed. The commit pin is the only thing the first fetch
    can guarantee: the file hashes are taken from what was just fetched; `verify` later detects any change."""
    the_pin = the_pin or current_pin()
    if paths is None:
        with open(PATHS_FILE, encoding="utf-8") as fh:
            paths = parse_paths(fh.read())
    dest = check_dest(dest)
    try:
        _run("clone", clone_command(the_pin["repository"], the_pin["tag"], dest))
        head = _run("rev-parse", head_command(dest))
        if head != the_pin["commit"]:
            raise InputError(f"kb dt fetch: tag {the_pin['tag']} is at {head}, not the pinned {the_pin['commit']}: "
                             "refused, the clone is removed")
        _run("sparse-checkout", sparse_command(dest, paths))
        missing = missing_paths(dest, paths)
        lock = lock_doc(the_pin, paths, file_hashes(dest, [p for p in paths if p not in missing]), missing)
        with open(os.path.join(dest, LOCK_NAME), "w", encoding="utf-8", newline="\n") as fh:
            fh.write(canonical_json(lock))
    except InputError:
        shutil.rmtree(dest, ignore_errors=True)
        raise
    return lock


def path_problems(lock, paths):
    """Why a lock was made from another path list than the current one (empty when they are the same)."""
    have = lock.get("paths")
    if have == paths:
        return []
    old = sorted(set(have or []) - set(paths))
    new = sorted(set(paths) - set(have or []))
    detail = "; ".join(x for x in (("only in the lock: " + ", ".join(old)) if old else "",
                                   ("only in the list: " + ", ".join(new)) if new else "") if x)
    return ["the lock's path list differs from zephyr-paths.txt" + (f" ({detail})" if detail else " (order)")
            + ": fetch again into a new folder with `kb dt fetch <new folder>`"]


def verify(dest, the_pin=None, paths=None):
    """Problems of an earlier fetch against its lock, the current pin and the current path list (empty when it still
    holds)."""
    the_pin = the_pin or current_pin()
    try:
        with open(os.path.join(dest, LOCK_NAME), encoding="utf-8") as fh:
            lock = json.loads(fh.read())
    except (OSError, ValueError) as exc:
        raise InputError(f"kb dt fetch --verify: no readable {LOCK_NAME} in {dest}") from exc
    if paths is None:
        with open(PATHS_FILE, encoding="utf-8") as fh:
            paths = parse_paths(fh.read())
    present = [p for p in lock.get("paths", []) if p not in lock.get("missing", [])]
    return path_problems(lock, paths) + lock_problems(lock, file_hashes(dest, present), the_pin)
