# The schema-2 image description (kb-image.yml of a HAL board, ADR-0035 point 6): shape checks only, pure.
# Specification: docs/design/image-lock.md. Codes KB-IMG-001 to 003; the lock rules are in lock2.py.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Check the shape of a schema-2 kb-image.yml and return every problem as a structured finding."""

import re

from . import semver

NAME_RE = re.compile(r"^[a-z0-9][a-z0-9-]{0,62}$")
DRIVER_RE = re.compile(r"^[a-z][a-z0-9_]*$")
COMMIT_RE = re.compile(r"^[0-9a-f]{40}$")
REPO_RE = re.compile(r"^[A-Za-z0-9._-]+/[A-Za-z0-9._-]+$")
TOOLCHAIN_RE = re.compile(r"^[a-z0-9][a-z0-9._+-]{0,62}$")
PATH_RE = re.compile(r"^[A-Za-z0-9._/-]+$")

KEYS = ("board", "config", "drivers", "image", "kb_boot", "kb_core", "overlays", "ports", "rtos", "schema", "sdk",
        "shields", "toolchain")
BOARD_KEYS = ("bsp", "commit", "file", "variant", "version")
PIN_KEYS = ("commit", "repository", "version")


def _find(code, subject, message):
    return {"code": code, "subject": subject, "message": message}


def _is_obj(v):
    return isinstance(v, dict)


def _is_str(v):
    return isinstance(v, str)


def _pin(obj, where, out, with_name=False):
    """A pinned repository: repository (owner/name), version (X.Y.Z or X.Y.Z-rc.N), commit (40 hex)."""
    allowed = PIN_KEYS + (("name",) if with_name else ())
    for key in sorted(k for k in obj if k not in allowed):
        out.append(_find("KB-IMG-002", f"{where}.{key}", f"unknown field '{where}.{key}'"))
    if with_name and not (_is_str(obj.get("name")) and NAME_RE.match(obj["name"])):
        out.append(_find("KB-IMG-001", f"{where}.name", f"{where}.name must be a lower-case name"))
    if not (_is_str(obj.get("repository")) and REPO_RE.match(obj["repository"])):
        out.append(_find("KB-IMG-001", f"{where}.repository", f"{where}.repository must be owner/name"))
    if semver.parse_version(obj.get("version")) is None:
        out.append(_find("KB-IMG-003", f"{where}.version",
                         f"{where}.version must be X.Y.Z or X.Y.Z-rc.N, not {obj.get('version')!r}"))
    if not (_is_str(obj.get("commit")) and COMMIT_RE.match(obj["commit"])):
        out.append(_find("KB-IMG-003", f"{where}.commit", f"{where}.commit must be 40 lower-case hex digits"))


def _string_list(value, where, out):
    if not isinstance(value, list):
        out.append(_find("KB-IMG-001", where, f"{where} must be a list"))
        return
    for i, item in enumerate(value):
        if not (_is_str(item) and PATH_RE.match(item)):
            out.append(_find("KB-IMG-001", f"{where}[{i}]", f"{where}[{i}] must be a file path"))


def check(image):
    """The list of findings for ``image`` (empty when its shape is right)."""
    out = []
    if not _is_obj(image):
        return [_find("KB-IMG-001", "$", "the image must be a mapping")]
    if not all(_is_str(k) for k in image):
        return [_find("KB-IMG-001", "$", "every field name must be a string")]
    for key in sorted(k for k in image if k not in KEYS):
        out.append(_find("KB-IMG-002", key, f"unknown field '{key}'"))
    if image.get("schema") != 2 or isinstance(image.get("schema"), bool):
        out.append(_find("KB-IMG-001", "schema", "schema must be the integer 2"))
    if "image" in image and not (_is_str(image["image"]) and NAME_RE.match(image["image"])):
        out.append(_find("KB-IMG-001", "image", "image must be a lower-case name"))
    _board(image.get("board"), out)
    _string_list(image.get("shields", []), "shields", out)
    _string_list(image.get("overlays", []), "overlays", out)
    kb = image.get("kb_core")
    if not _is_obj(kb):
        out.append(_find("KB-IMG-001", "kb_core", "kb_core must be a mapping with repository and commit"))
    else:
        for key in sorted(k for k in kb if k not in ("commit", "repository")):
            out.append(_find("KB-IMG-002", f"kb_core.{key}", f"unknown field 'kb_core.{key}'"))
        if not (_is_str(kb.get("repository")) and REPO_RE.match(kb["repository"])):
            out.append(_find("KB-IMG-001", "kb_core.repository", "kb_core.repository must be owner/name"))
        if not (_is_str(kb.get("commit")) and COMMIT_RE.match(kb["commit"])):
            out.append(_find("KB-IMG-003", "kb_core.commit", "kb_core.commit must be 40 lower-case hex digits"))
    _optional_parts(image, out)
    if "config" in image and not (_is_obj(image["config"]) and all(
            _is_str(k) and re.match(r"^[a-z][a-z0-9_]*$", k) and (isinstance(v, (str, bool, int)))
            for k, v in image["config"].items())):
        out.append(_find("KB-IMG-001", "config", "config must map names ([a-z][a-z0-9_]*) to a string, number or boolean"))
    return sorted(out, key=lambda f: (f["code"], f["subject"]))


def _board(board, out):
    if not _is_obj(board):
        out.append(_find("KB-IMG-001", "board", "board must be a mapping with bsp, version, variant and file"))
        return
    for key in sorted(k for k in board if k not in BOARD_KEYS):
        out.append(_find("KB-IMG-002", f"board.{key}", f"unknown field 'board.{key}'"))
    for key in ("bsp", "variant"):
        if not (_is_str(board.get(key)) and NAME_RE.match(board[key])):
            out.append(_find("KB-IMG-001", f"board.{key}", f"board.{key} must be a lower-case name"))
    if not (_is_str(board.get("file")) and PATH_RE.match(board["file"])):
        out.append(_find("KB-IMG-001", "board.file", "board.file must be a file path inside the BSP repository"))
    if semver.parse_version(board.get("version")) is None:
        out.append(_find("KB-IMG-003", "board.version",
                         f"board.version must be X.Y.Z or X.Y.Z-rc.N, not {board.get('version')!r}"))
    if not (_is_str(board.get("commit")) and COMMIT_RE.match(board["commit"])):
        out.append(_find("KB-IMG-003", "board.commit", "board.commit must be 40 lower-case hex digits"))


def _optional_parts(image, out):
    drivers = image.get("drivers", [])
    if not (isinstance(drivers, list) and all(_is_str(d) and DRIVER_RE.match(d) for d in drivers)):
        out.append(_find("KB-IMG-001", "drivers", "drivers must be a list of driver names, as kb-core names them"))
    ports = image.get("ports", [])
    if not isinstance(ports, list):
        out.append(_find("KB-IMG-001", "ports", "ports must be a list"))
    else:
        for i, port in enumerate(ports):
            if _is_obj(port):
                _pin(port, f"ports[{i}]", out, with_name=True)
            else:
                out.append(_find("KB-IMG-001", f"ports[{i}]", f"ports[{i}] must be a mapping"))
    if "kb_boot" in image:
        if _is_obj(image["kb_boot"]):
            _pin(image["kb_boot"], "kb_boot", out)
        else:
            out.append(_find("KB-IMG-001", "kb_boot", "kb_boot must be a mapping"))
    if "rtos" in image and not (_is_str(image["rtos"]) and NAME_RE.match(image["rtos"])):
        out.append(_find("KB-IMG-001", "rtos", "rtos must be a lower-case name such as threadx"))
    if "toolchain" in image and not (_is_str(image["toolchain"]) and TOOLCHAIN_RE.match(image["toolchain"])):
        out.append(_find("KB-IMG-001", "toolchain", "toolchain must be an id such as arm-none-eabi-gcc-13.2.1"))
    if "sdk" in image:
        sdk = image["sdk"]
        if not (_is_obj(sdk) and set(sdk) <= {"name", "version"} and _is_str(sdk.get("name"))
                and NAME_RE.match(sdk["name"]) and _is_str(sdk.get("version")) and sdk["version"]):
            out.append(_find("KB-IMG-001", "sdk", "sdk must be a mapping with name and the exact version, e.g. esp-idf v5.5.1"))
