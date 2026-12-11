# Builds the merged devicetree of ADR-0034 point 2: the layers (SoC .dtsi, board .dts, shields, overlays) in the order
# given, run through the host C preprocessor with the Zephyr flags, parsed by the vendored dtlib. File and line
# markers are kept (no -P) so every finding can name the source file and line of a node.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""`load(layers, include_dirs, cpp) -> dtlib.DT`, with the small pure steps it is made of."""

import os
import re
import shutil
import subprocess
import sys
import tempfile

from .yamlio import InputError

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
VENDOR = os.path.join(ROOT, "third_party", "python-devicetree")

# The preprocessor flags of ADR-0034 point 6, without -P: the line markers carry file and line into dtlib.
CPP_FLAGS = ("-E", "-x", "assembler-with-cpp", "-nostdinc", "-undef", "-D__DTS__")

_DTS_V1 = re.compile(r"/dts-v1/\s*;")


def dtlib():
    """The vendored dtlib module (third_party/python-devicetree, ADR-0034 point 6)."""
    if VENDOR not in sys.path:
        sys.path.insert(0, VENDOR)
    from devicetree import dtlib as mod  # noqa: E402 - path set just above

    return mod


def blank_header(text):
    """`text` with every `/dts-v1/;` replaced by spaces of the same length, so line and column numbers stay. The
    merged tree states it once, at the top; a layer that states it again would stop dtlib (it accepts the header
    only at the start)."""
    return _DTS_V1.sub(lambda m: " " * len(m.group(0)), text)


def layer_text(path, text):
    """One layer as the preprocessor sees it: a line marker naming the real file, then its text without the
    header. The marker keeps findings pointing at the real file, not the temporary copy."""
    if any(ord(c) < 32 or ord(c) == 127 for c in path):
        raise InputError(f"kb dt: {path!r}: a control character in a layer file name")
    quoted = path.replace("\\", "\\\\").replace('"', '\\"')
    return f'#line 1 "{quoted}"\n{blank_header(text)}'


def top_text(copies):
    """The top file: the header once, an empty root (so a layer that starts with `&label` gets a parse error, not a
    crash, when the label is unknown), then each layer copy in order."""
    return "/dts-v1/;\n/ { };\n" + "".join(f'#include "{c}"\n' for c in copies)


def include_flags(layers, include_dirs):
    """-I flags: each layer's own folder first (a layer's relative #include keeps working from its copy), then the
    given folders, in order, without repeats."""
    seen = []
    for d in [os.path.dirname(os.path.abspath(p)) for p in layers] + [os.path.abspath(d) for d in include_dirs]:
        if d not in seen:
            seen.append(d)
    return [f"-I{d}" for d in seen]


def cpp_command(cpp, top, out, flags):
    """The preprocessor command line."""
    return [cpp, *CPP_FLAGS, *flags, "-o", out, top]


def find_cpp(cpp=None):
    """The preprocessor to use: the given one, $CC, then cc, gcc, clang on PATH."""
    for name in [cpp, os.environ.get("CC"), "cc", "gcc", "clang"]:
        if name and shutil.which(name):
            return shutil.which(name)
    raise InputError("kb dt: no C preprocessor found (set CC or pass --cpp)")


def load(layers, include_dirs=(), cpp=None):
    """The merged tree of `layers` (paths, in merge order). Raises InputError for a missing file, a preprocessor
    error or a parse error."""
    if not layers:
        raise InputError("kb dt: name at least one layer (.dtsi, .dts or .overlay)")
    cpp = find_cpp(cpp)
    mod = dtlib()
    with tempfile.TemporaryDirectory(prefix="kb-dt-") as tmp:
        copies = []
        for i, path in enumerate(layers):
            try:
                with open(path, encoding="utf-8") as fh:
                    text = fh.read()
            except OSError as exc:
                raise InputError(f"kb dt: cannot read {path}: {exc.strerror}") from exc
            copy = os.path.join(tmp, f"layer{i}.dts")
            with open(copy, "w", encoding="utf-8", newline="\n") as fh:
                fh.write(layer_text(path, text))
            copies.append(copy)
        top = os.path.join(tmp, "top.dts")
        with open(top, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(top_text(copies))
        merged = os.path.join(tmp, "merged.dts")
        run = subprocess.run(cpp_command(cpp, top, merged, include_flags(layers, include_dirs)),
                             capture_output=True, text=True, check=False)
        if run.returncode != 0:
            raise InputError(f"kb dt: the preprocessor failed:\n{run.stderr.strip()}")
        try:
            return mod.DT(merged)
        except mod.DTError as exc:
            raise InputError(f"kb dt: {exc}") from exc
