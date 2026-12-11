# Shared inputs of the devicetree tests: the fixture paths under dt/, a tree from inline text, and the merged fixture
# trees (through the host preprocessor, like kb dt gen).
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Helpers of the kb dt tests."""

import os
import shutil
import tempfile

from kb import dtcaps, dtload

HERE = os.path.join(os.path.dirname(os.path.abspath(__file__)), "dt")
GOLDEN = os.path.join(HERE, "golden")

ONE = [os.path.join(HERE, "esp32c6_part.dtsi"), os.path.join(HERE, "one_domain.dts")]
TWO = [os.path.join(HERE, "stm32h747_part.dtsi"), os.path.join(HERE, "two_domains.dts"),
       os.path.join(HERE, "memory.overlay")]


def path(name):
    return os.path.join(HERE, name)


def have_cpp():
    return any(shutil.which(n) for n in [os.environ.get("CC"), "cc", "gcc", "clang"] if n)


def tree(text):
    """A tree parsed by dtlib from inline text (no preprocessor); /dts-v1/ is added."""
    mod = dtload.dtlib()
    with tempfile.TemporaryDirectory() as tmp:
        p = os.path.join(tmp, "t.dts")
        with open(p, "w", encoding="utf-8") as fh:
            fh.write("/dts-v1/;\n" + text)
        return mod.DT(p)


def data():
    return dtcaps.load_data()


def one():
    return dtload.load(ONE)


def two():
    return dtload.load(TWO)
