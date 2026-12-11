# `kb scope`: the parts a claim covers, from the lock alone.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.scope and `kb scope`."""

import copy
import json
import os
import tempfile
import unittest

from kb import lock2, scope

from .test_sbom2 import golden_lock, run


class ScopeTest(unittest.TestCase):
    def test_rows(self):
        table = scope.rows(golden_lock())
        self.assertEqual([(r["part"], r["name"], r["scope"]) for r in table], [
            ("kb-core", "kb-core", "in scope"), ("driver", "pcal9555", "in scope"), ("driver", "tmc9660", "in scope"),
            ("HAL", "demo", "in scope"), ("BSP", "bsp-demo", "in scope"), ("port", "port-stm32", "in scope"),
            ("kb-boot", "kb-boot", "in scope"), ("rtos", "threadx", "outside (SOUP)"),
            ("sdk", "stm32cube-h7", "outside (SOUP)"), ("toolchain", "arm-none-eabi-gcc-13.2.1", "outside (tool)")])
        by = {r["name"]: r for r in table}
        self.assertEqual((by["pcal9555"]["pin"], by["tmc9660"]["pin"], by["kb-core"]["pin"]), ("release", "rc", "rc"))
        self.assertEqual(by["kb-boot"]["pin"], "release")
        self.assertEqual(by["tmc9660"]["commit"], "1" * 40)
        self.assertIn("release candidate", by["tmc9660"]["note"])
        self.assertNotIn("candidate", by["pcal9555"]["note"])
        self.assertEqual([r["name"] for r in scope.unreleased(table)], ["kb-core", "tmc9660", "port-stm32"])

    def test_text_table(self):
        lines = scope.text(scope.rows(golden_lock())).splitlines()
        self.assertTrue(lines[0].startswith("Part"))
        self.assertEqual(len(lines), 11)
        self.assertIn("tmc9660", lines[3])
        self.assertIn("111111111111", lines[3])

    def test_a_lock_without_the_optional_parts(self):
        lock = golden_lock()
        lock.update({"kb_boot": None, "rtos": None, "sdk": None, "toolchain": None, "ports": [], "drivers": []})
        self.assertEqual([r["part"] for r in scope.rows(lock)], ["kb-core", "HAL", "BSP"])


class CommandTest(unittest.TestCase):
    def lock_file(self, tmp, lock):
        path = os.path.join(tmp, "kb-image.lock.yml")
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(lock2.lock_text(lock))
        return path

    def test_table_json_and_strict(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = self.lock_file(tmp, golden_lock())
            code, text, _ = run("scope", path)
            self.assertEqual(code, 0)
            self.assertIn("outside (SOUP)", text)
            code, text, _ = run("scope", path, "--json")
            self.assertEqual(json.loads(text)[0]["name"], "kb-core")
            code, _, err = run("scope", path, "--strict")
            self.assertEqual(code, 1)
            self.assertIn("tmc9660", err)
            released = copy.deepcopy(golden_lock())
            released["kb_core"].update({"kind": "release", "tag": "v0.1.0", "version": "0.1.0"})
            released["drivers"][1].update({"kind": "release", "tag": "v0.1.0", "version": "0.1.0"})
            released["ports"][0].update({"tag": "v0.1.0", "version": "0.1.0"})
            self.assertEqual(run("scope", self.lock_file(tmp, released), "--strict")[0], 0)

    def test_not_a_lock(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, "x.yml")
            with open(path, "w", encoding="utf-8") as fh:
                fh.write('{"schema": 1}')
            self.assertEqual(run("scope", path)[0], 2)


if __name__ == "__main__":
    unittest.main()
