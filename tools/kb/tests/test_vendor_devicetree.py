# Checks the vendored python-devicetree (third_party/python-devicetree, ADR-0034) against its VENDOR.yml: every file
# hash, no extra or missing file, each file's SPDX licence, and that the parser reads a small tree.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of the vendored python-devicetree copy."""

import hashlib
import os
import pathlib
import re
import sys
import tempfile
import unittest

import yaml

ROOT = pathlib.Path(__file__).resolve().parents[3]
VENDOR = ROOT / "third_party" / "python-devicetree"
COMMIT = re.compile(r"^[0-9a-f]{40}$")


def record():
    return yaml.safe_load((VENDOR / "VENDOR.yml").read_text(encoding="utf-8"))


class VendoredDevicetree(unittest.TestCase):
    def test_pinned_commit(self):
        r = record()
        self.assertEqual(r["repository"], "https://github.com/zephyrproject-rtos/zephyr")
        self.assertRegex(r["commit"], COMMIT)
        self.assertFalse(r["modified"])

    def test_hashes_match(self):
        for rel, want in record()["files"].items():
            got = hashlib.sha256((VENDOR / rel).read_bytes()).hexdigest()
            self.assertEqual(got, want, f"{rel} differs from the vendored upstream file")

    def test_no_unlisted_files(self):
        listed = set(record()["files"])
        present = {p.relative_to(VENDOR).as_posix() for p in VENDOR.rglob("*")
                   if p.is_file() and "__pycache__" not in p.parts}
        self.assertEqual(present - listed - {"VENDOR.yml"}, set())
        self.assertEqual(listed - present, set())

    def test_licences_match_headers(self):
        for rel, lic in record()["licenses"].items():
            if not rel.endswith(".py"):
                continue
            text = (VENDOR / rel).read_text(encoding="utf-8")
            m = re.search(r"SPDX-License-Identifier:\s*(\S+)", text)
            self.assertIsNotNone(m, rel)
            self.assertEqual(m.group(1), lic, rel)

    def test_parser_reads_a_tree(self):
        sys.path.insert(0, str(VENDOR))
        try:
            from devicetree import dtlib
        finally:
            sys.path.remove(str(VENDOR))
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "t.dts")
            with open(path, "w", encoding="utf-8") as f:
                f.write('/dts-v1/;\n/ { model = "t"; n: node@0 { reg = <0>; }; };\n')
            dt = dtlib.DT(path)
        self.assertEqual(dt.root.props["model"].to_string(), "t")
        self.assertIn("node@0", dt.root.nodes)


if __name__ == "__main__":
    unittest.main()
