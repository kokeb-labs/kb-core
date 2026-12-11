# `kb sbom` of a schema-2 lock: the whole image as CycloneDX, deterministic.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.sbom2 and `kb sbom` on a schema-2 lock."""

import contextlib
import copy
import io
import json
import os
import tempfile
import unittest

from kb import cli, emit, lock2, sbom2

from .test_image_lock import FACTS, GOLDEN, image


def golden_lock():
    return lock2.build(image(), FACTS, "f" * 64)["lock"]


def run(*argv):
    out, err = io.StringIO(), io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
        code = cli.main(list(argv))
    return code, out.getvalue(), err.getvalue()


class ImageSbomTest(unittest.TestCase):
    def test_golden(self):
        text = emit.canonical_json(sbom2.cyclonedx(golden_lock()))
        with open(os.path.join(GOLDEN, "image-v2.cdx.json"), encoding="utf-8") as fh:
            self.assertEqual(fh.read(), text)

    def test_every_part_of_the_image_is_a_component(self):
        doc = sbom2.cyclonedx(golden_lock())
        self.assertEqual([c["bom-ref"] for c in doc["components"]],
                         ["kb-core", "bsp:bsp-demo", "driver-pcal9555", "driver-tmc9660", "port-stm32", "kb-boot",
                          "soup:threadx", "soup:stm32cube-h7", "toolchain:arm-none-eabi-gcc"])
        by_ref = {c["bom-ref"]: c for c in doc["components"]}
        self.assertEqual(by_ref["kb-core"]["version"], "0.1.0-rc.4")
        self.assertEqual(by_ref["kb-core"]["purl"], "pkg:github/kokeb-labs/kb-core@v0.1.0-rc.4")
        self.assertIn({"name": "kb:commit", "value": "a" * 40}, by_ref["kb-core"]["properties"])
        self.assertIn({"name": "kb:commit", "value": "2" * 40}, by_ref["driver-pcal9555"]["properties"])
        self.assertEqual(by_ref["bsp:bsp-demo"]["purl"], "pkg:github/kokeb-labs/bsp-demo@v0.2.0")
        self.assertNotIn("licenses", by_ref["bsp:bsp-demo"])   # the lock does not say
        self.assertEqual(by_ref["soup:threadx"]["version"], "v6.5.2.202603b_rel")
        self.assertEqual(by_ref["soup:stm32cube-h7"]["version"], "v1.11.2")
        self.assertEqual(by_ref["toolchain:arm-none-eabi-gcc"]["version"], "13.2.1")
        self.assertEqual(by_ref["kb-boot"]["version"], "0.3.0")
        self.assertEqual(doc["dependencies"][0]["dependsOn"], sorted(by_ref))

    def test_records_the_lock_and_catalogue_hashes(self):
        lock = golden_lock()
        props = {p["name"]: p["value"] for p in sbom2.cyclonedx(lock)["metadata"]["component"]["properties"]}
        self.assertEqual(props["kb:lock-sha256"], sbom2.lock_digest(lock))
        self.assertEqual(props["kb:catalog-sha256"], "f" * 64)

    def test_deterministic_and_follows_the_lock(self):
        lock = golden_lock()
        a = emit.canonical_json(sbom2.cyclonedx(lock))
        self.assertEqual(a, emit.canonical_json(sbom2.cyclonedx(copy.deepcopy(lock))))
        other = copy.deepcopy(lock)
        other["drivers"][0]["commit"] = "9" * 40
        self.assertNotEqual(a, emit.canonical_json(sbom2.cyclonedx(other)))
        self.assertNotIn("timestamp", json.loads(a)["metadata"])
        self.assertEqual(sbom2.cyclonedx(lock, "2026-12-11T00:00:00Z")["metadata"]["timestamp"], "2026-12-11T00:00:00Z")

    def test_optional_parts_may_be_absent(self):
        lock = golden_lock()
        lock.update({"kb_boot": None, "rtos": None, "sdk": None, "toolchain": None, "ports": [], "drivers": []})
        refs = [c["bom-ref"] for c in sbom2.cyclonedx(lock)["components"]]
        self.assertEqual(refs, ["kb-core", "bsp:bsp-demo"])

    def test_a_toolchain_without_a_version(self):
        lock = golden_lock()
        lock["toolchain"] = "custom-gcc"
        comp = sbom2.cyclonedx(lock)["components"][-1]
        self.assertEqual((comp["name"], comp["version"]), ("custom-gcc", "unspecified"))


class CommandTest(unittest.TestCase):
    def test_cli_writes_the_golden_file(self):
        with tempfile.TemporaryDirectory() as tmp:
            lock = os.path.join(tmp, "kb-image.lock.yml")
            with open(lock, "w", encoding="utf-8") as fh:
                fh.write(lock2.lock_text(golden_lock()))
            out = os.path.join(tmp, "image.cdx.json")
            code, _, _ = run("sbom", lock, "-o", out)
            self.assertEqual(code, 0)
            with open(out, encoding="utf-8") as fh, open(os.path.join(GOLDEN, "image-v2.cdx.json"), encoding="utf-8") as gold:
                self.assertEqual(fh.read(), gold.read())
            code, text, _ = run("sbom", lock)
            self.assertEqual((code, json.loads(text)["bomFormat"]), (0, "CycloneDX"))

    def test_spdx_is_not_written_for_schema_2(self):
        with tempfile.TemporaryDirectory() as tmp:
            lock = os.path.join(tmp, "kb-image.lock.yml")
            with open(lock, "w", encoding="utf-8") as fh:
                fh.write(lock2.lock_text(golden_lock()))
            code, _, err = run("sbom", lock, "--format", "spdx")
            self.assertEqual(code, 2)
            self.assertIn("CycloneDX only", err)


if __name__ == "__main__":
    unittest.main()
