# `kb export --archive`: a reproducible source archive of exactly the sources a schema-2 lock pins, and a manifest with
# the SHA-256 of every file and of the archive. The files are read from the pinned commits (git objects), never from
# the working tree, so local edits and untracked files cannot enter and the same lock gives the same bytes.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Source archive and manifest of a schema-2 image."""

import gzip
import hashlib
import io
import os
import subprocess
import tarfile

from . import emit, lock2, yamlio

MANIFEST_SCHEMA = 1
INNER_MANIFEST = "kb-export.json"
ARCHIVE_SUFFIX = "-sources.tar.gz"
MANIFEST_SUFFIX = "-sources.manifest.json"
THREADX_REPO = "eclipse-threadx/threadx"
THREADX_PATH = "third_party/threadx"
CODES = {
    "KB-EXP-001": "a pinned source is not initialised, or does not have the commit the lock names",
    "KB-EXP-002": "the lock's drivers are not kb-core's driver pins (rule in docs/design/image-lock.md)",
}


def sources(lock):
    """Every source the archive holds, in a fixed order: the pins of the lock, then the pinned RTOS source (ThreadX
    is a submodule of kb-core that no pin of the lock lists)."""
    out = [dict(p) for p in lock2.pins(lock)]
    rtos = lock.get("rtos")
    if rtos and rtos["name"] == "threadx" and rtos.get("commit"):
        out.append({"label": f"rtos threadx {rtos['version']}", "path": f"{lock['kb_core']['path']}/{THREADX_PATH}",
                    "parent": lock["kb_core"]["path"], "repo": THREADX_REPO, "tag": rtos["version"],
                    "commit": rtos["commit"]})
    return out


def _git(folder, *args, data=None):
    res = subprocess.run(["git", "-C", folder, *args], input=data, capture_output=True, check=False)
    return res.stdout if res.returncode == 0 else None


def _tree(folder, commit):
    """``[(mode, oid, path)]`` of every file of ``commit`` (a nested submodule's gitlink is left out)."""
    raw = _git(folder, "ls-tree", "-r", "-z", "--full-tree", commit)
    if raw is None:
        return None
    out = []
    for rec in raw.decode("utf-8", "surrogateescape").split("\0"):
        if not rec:
            continue
        meta, _, path = rec.partition("\t")
        mode, kind, oid = meta.split()
        if kind == "blob":
            out.append((mode, oid, path))
    return out


def _blobs(folder, oids):
    """``{oid: bytes}`` for the object ids, with one ``git cat-file --batch``."""
    raw = _git(folder, "cat-file", "--batch", data="".join(f"{o}\n" for o in oids).encode())
    if raw is None:
        return None
    out, pos = {}, 0
    for oid in oids:
        end = raw.index(b"\n", pos)
        head = raw[pos:end].split()
        if len(head) != 3 or head[0].decode() != oid:
            return None
        size = int(head[2])
        out[oid] = raw[end + 1:end + 1 + size]
        pos = end + 1 + size + 1
    return out


def collect(lock, top):
    """``(files, findings)``: ``files`` is ``[{path, mode, data, link}]`` sorted by path, every source of
    :func:`sources` read at its pinned commit from the checkout under ``top``."""
    findings, files = [], []
    for src in sources(lock):
        folder = os.path.join(top, src["path"])
        tree = _tree(folder, src["commit"]) if os.path.isdir(folder) else None
        blobs = _blobs(folder, sorted({oid for _, oid, _ in tree})) if tree is not None else None
        if blobs is None:
            findings.append({"code": "KB-EXP-001", "subject": src["path"],
                             "message": f"{src['label']}: not initialised at {src['commit']}; run kb fetch"})
            continue
        for mode, oid, path in tree:
            files.append({"path": f"{src['path']}/{path}", "mode": mode, "data": blobs[oid], "src": src["path"]})
    files.append({"path": emit.LOCK_FILE, "mode": "100644", "data": lock2.lock_text(lock).encode("utf-8"), "src": None})
    files.sort(key=lambda f: f["path"].encode("utf-8", "surrogateescape"))
    return files, findings


def _entry(f):
    kind = {"120000": "symlink", "100755": "executable"}.get(f["mode"], "file")
    return {"path": f["path"], "type": kind, "size": len(f["data"]), "sha256": hashlib.sha256(f["data"]).hexdigest()}


def manifest(lock, files):
    """The manifest without the archive's own hash (it is also the file ``kb-export.json`` inside the archive)."""
    srcs = []
    for src in sources(lock):
        n = sum(1 for f in files if f["src"] == src["path"])
        srcs.append({"label": src["label"], "path": src["path"], "repo": src["repo"], "tag": src["tag"],
                     "commit": src["commit"], "files": n})
    return {
        "schema": MANIFEST_SCHEMA,
        "image": lock["image"],
        "root": f"{lock['image']}-sources",
        "lock_sha256": hashlib.sha256(lock2.lock_text(lock).encode("utf-8")).hexdigest(),
        "sources": srcs,
        "files": [_entry(f) for f in files],
    }


def _add(tar, name, data, mode, link=None):
    info = tarfile.TarInfo(name)
    info.mtime, info.uid, info.gid, info.uname, info.gname = 0, 0, 0, "", ""
    if link is not None:
        info.type, info.linkname, info.mode = tarfile.SYMTYPE, link, 0o777
        tar.addfile(info)
        return
    info.size, info.mode = len(data), mode
    tar.addfile(info, io.BytesIO(data))


def tar_bytes(files, man):
    """The uncompressed tar: members sorted by name, mtime 0, owner 0 and no names, mode 0644 or 0755."""
    root = man["root"]
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.GNU_FORMAT) as tar:
        members = [(f"{root}/{f['path']}", f) for f in files]
        members.append((f"{root}/{INNER_MANIFEST}", {"mode": "100644", "data": emit.canonical_json(man).encode("utf-8")}))
        members.sort(key=lambda m: m[0].encode("utf-8", "surrogateescape"))
        for name, f in members:
            if f["mode"] == "120000":
                _add(tar, name, b"", 0, f["data"].decode("utf-8", "surrogateescape"))
            else:
                _add(tar, name, f["data"], 0o755 if f["mode"] == "100755" else 0o644)
    return buf.getvalue()


def gzip_bytes(raw):
    """Gzip without a file name or time in the header, so the bytes depend on the content (and the zlib build)."""
    buf = io.BytesIO()
    with gzip.GzipFile(filename="", mode="wb", fileobj=buf, compresslevel=9, mtime=0) as gz:
        gz.write(raw)
    return buf.getvalue()


def paths_for(target, image):
    """``(archive path, manifest path)`` for ``--archive``: a ``.tar.gz``/``.tgz`` file name, or a folder."""
    low = target.lower()
    if low.endswith((".tar.gz", ".tgz")):
        stem = target[:-7] if low.endswith(".tar.gz") else target[:-4]
        return target, stem + ".manifest.json"
    return os.path.join(target, image + ARCHIVE_SUFFIX), os.path.join(target, image + MANIFEST_SUFFIX)


def drivers_lock_of_kb_core(top, lock):
    """kb-core's ``drivers.lock.yml`` entries at the commit the lock names, or None when that commit is not there."""
    folder = os.path.join(top, lock["kb_core"]["path"])
    raw = _git(folder, "show", f"{lock['kb_core']['commit']}:{lock2.DRIVERS_DIR}/drivers.lock.yml")
    if raw is None:
        return None
    doc = yamlio.loads(raw.decode("utf-8"), "drivers.lock.yml") or {}
    return [d for d in doc.get("drivers") or [] if isinstance(d, dict)]


def export(lock, top, target):
    """Write the archive and its manifest. Returns ``(result, findings)``; nothing is written when findings exist."""
    findings = []
    pins = drivers_lock_of_kb_core(top, lock)
    if pins is not None:
        findings += lock2.driver_pin_findings(lock, pins, "KB-EXP-002")
    files, found = collect(lock, top)
    findings += found
    if findings:
        return None, findings
    man = manifest(lock, files)
    raw = tar_bytes(files, man)
    blob = gzip_bytes(raw)
    archive_path, manifest_path = paths_for(target, lock["image"])
    full = dict(man, archive={"name": os.path.basename(archive_path), "sha256": hashlib.sha256(blob).hexdigest(),
                              "size": len(blob), "tar_sha256": hashlib.sha256(raw).hexdigest()})
    os.makedirs(os.path.dirname(os.path.abspath(archive_path)), exist_ok=True)
    with open(archive_path, "wb") as fh:
        fh.write(blob)
    with open(manifest_path, "w", encoding="utf-8", newline="\n") as fh:
        fh.write(emit.canonical_json(full))
    return {"archive": archive_path, "manifest": manifest_path, "files": len(files), "sha256": full["archive"]["sha256"]}, []
