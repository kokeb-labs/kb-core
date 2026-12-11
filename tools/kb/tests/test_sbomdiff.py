# `kb sbom diff`: added, removed and changed components; text, JSON and exit codes.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.sbomdiff and `kb sbom diff`."""

import copy
import json
import os
import tempfile
import unittest

from kb import emit, lock2, sbom2, sbomdiff

from .test_image_lock import GOLDEN
from .test_sbom2 import golden_lock, run


def doc(lock=None):
    return sbom2.cyclonedx(lock or golden_lock())


def refs(items):
    return [c["ref"] for c in items]


class DiffTest(unittest.TestCase):
    def test_identical_sboms_have_no_difference(self):
        result = sbomdiff.diff(doc(), doc())
        self.assertFalse(sbomdiff.different(result))
        self.assertEqual(result["unchanged"], 9)
        self.assertEqual(sbomdiff.text(result), "0 added, 0 removed, 0 changed, 9 unchanged\n")

    def test_added_and_removed(self):
        old = golden_lock()
        new = copy.deepcopy(old)
        new["drivers"] = [d for d in new["drivers"] if d["name"] != "tmc9660"]
        new["kb_boot"] = None
        new["ports"].append({"name": "esp32", "repo": "kokeb-labs/port-esp32", "version": "0.2.0", "tag": "v0.2.0",
                             "commit": "7" * 40, "path": "firmware/ports/port-esp32"})
        result = sbomdiff.diff(doc(old), doc(new))
        self.assertEqual(refs(result["added"]), ["port-esp32"])
        self.assertEqual(refs(result["removed"]), ["driver-tmc9660", "kb-boot"])

    def test_a_version_and_commit_change_with_direction(self):
        old = golden_lock()
        new = copy.deepcopy(old)
        new["kb_core"].update({"version": "0.1.0", "tag": "v0.1.0", "commit": "9" * 40})
        new["drivers"][1].update({"version": "0.1.0-rc.1", "tag": "v0.1.0-rc.1", "commit": "8" * 40})
        result = sbomdiff.diff(doc(old), doc(new))
        by = {c["ref"]: c for c in result["changed"]}
        self.assertEqual(sorted(by), ["driver-tmc9660", "kb-core"])
        self.assertEqual(by["kb-core"]["direction"], "upgrade")
        self.assertEqual(by["driver-tmc9660"]["direction"], "downgrade")
        self.assertEqual(by["kb-core"]["fields"]["commit"], {"old": "a" * 40, "new": "9" * 40})
        self.assertIn("purl", by["kb-core"]["fields"])
        report = sbomdiff.text(result)
        self.assertIn("~ kb-core 0.1.0-rc.4 -> 0.1.0 (changed, upgrade)", report)
        self.assertIn("    commit: " + "a" * 40 + " -> " + "9" * 40, report)
        self.assertTrue(report.endswith("0 added, 0 removed, 2 changed, 7 unchanged\n"))

    def test_a_licence_change(self):
        old, new = doc(), doc()
        new["components"][0]["licenses"] = [{"license": {"id": "Apache-2.0"}}]
        by = {c["ref"]: c for c in sbomdiff.diff(old, new)["changed"]}
        self.assertEqual(by["kb-core"]["fields"], {"licences": {"old": ["MIT"], "new": ["Apache-2.0"]}})
        self.assertNotIn("direction", by["kb-core"])

    def test_nested_components_are_compared(self):
        old, new = doc(), doc()
        old["components"][0]["components"] = [{"bom-ref": "kb-core/utils", "name": "kb-utils", "version": "1"}]
        new["components"][0]["components"] = [{"bom-ref": "kb-core/utils", "name": "kb-utils", "version": "2"}]
        self.assertEqual(refs(sbomdiff.diff(old, new)["changed"]), ["kb-core/utils"])

    def test_not_an_sbom(self):
        with self.assertRaises(sbomdiff.NotAnSbom):
            sbomdiff.flatten({"schema": 2})
        with self.assertRaises(sbomdiff.NotAnSbom):
            sbomdiff.flatten({"bomFormat": "CycloneDX", "components": [{"name": "x"}]})


class CommandTest(unittest.TestCase):
    def files(self, tmp):
        old = golden_lock()
        new = copy.deepcopy(old)
        new["drivers"][0].update({"version": "0.2.0", "tag": "v0.2.0", "commit": "6" * 40})
        paths = []
        for name, lock in (("old.cdx.json", old), ("new.lock.yml", new)):
            path = os.path.join(tmp, name)
            with open(path, "w", encoding="utf-8") as fh:
                fh.write(emit.canonical_json(sbom2.cyclonedx(lock)) if name.endswith(".json") else lock2.lock_text(lock))
            paths.append(path)
        return paths

    def test_text_json_and_exit_codes(self):
        with tempfile.TemporaryDirectory() as tmp:
            old, new = self.files(tmp)   # an SBOM and a schema-2 lock are both accepted
            code, text, _ = run("sbom", "diff", old, new)
            self.assertEqual(code, 0)
            self.assertIn("~ driver-pcal9555 0.1.0 -> 0.2.0 (changed, upgrade)", text)
            code, _, _ = run("sbom", "diff", old, new, "--exit-code")
            self.assertEqual(code, 3)
            code, text, _ = run("sbom", "diff", old, new, "--json")
            self.assertEqual(json.loads(text)["changed"][0]["ref"], "driver-pcal9555")
            self.assertEqual(run("sbom", "diff", old, old, "--exit-code")[0], 0)
            out = os.path.join(tmp, "diff.txt")
            self.assertEqual(run("sbom", "diff", old, new, "-o", out)[0], 0)
            self.assertTrue(os.path.isfile(out))

    def test_bad_input_is_exit_2(self):
        with tempfile.TemporaryDirectory() as tmp:
            old, _ = self.files(tmp)
            self.assertEqual(run("sbom", "diff", old)[0], 2)
            lock = os.path.join(GOLDEN, "image-v2.yml")   # an image, not an SBOM
            code, _, err = run("sbom", "diff", old, lock)
            self.assertEqual(code, 2)
            self.assertIn("not a CycloneDX SBOM", err)
            self.assertEqual(run("sbom", "diff", old, os.path.join(tmp, "missing.json"))[0], 2)


if __name__ == "__main__":
    unittest.main()
