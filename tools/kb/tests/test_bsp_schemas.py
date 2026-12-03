# The draft schemas of ADR-0034 and ADR-0035 (bsp.yml, vendor.lock, kb-image.yml schema 2) and the draft bindings
# under dts/bindings/. No tool reads them yet; these tests pin their shape until `kb dt` and `kb bsp` do.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Draft devicetree and BSP schemas, and the kb bindings."""

import copy
import json
import os
import re
import unittest

from kb import repolayout

from . import common, minischema

SHA = "0123456789abcdef" * 4


def _bsp():
    return {
        "schema": 1,
        "name": "bsp-example-h7",
        "description": "Example BSP",
        "family": "stm32",
        "target": "stm32h747xi",
        "module": "an example dual-core module",
        "part": "STM32H747XIH6",
        "status": "import-baseline",
        "debug": {"connector": "cortex-debug-10", "signals": ["swdio", "swclk", "swo", "nrst", "vtref"]},
        "domains": [{"name": "cm7", "core": "cortex-m7", "primary": True}, {"name": "cm4", "core": "cortex-m4"}],
        "connectors": [{"label": "hdr0", "family": "example-40pin"}],
        "vendor_tool": {"name": "stm32cubemx", "version": "6.15.0"},
        "sdk": {"name": "stm32cube-fw-h7", "version": "1.12.1"},
        "variants": [{"name": "base", "config": "variants/base/base.ioc"}],
        "boards": [{"name": "example_board", "file": "boards/example_board.dts", "variant": "base"}],
        "hooks": ["kb_bsp_after_clocks", "kb_bsp_before_rtos"],
        "interface": {"repo": "example-org/board-example", "tag": "v0.1.0"},
        "notices": [{"path": "variants/base/generated/LICENSE.st", "license": "LicenseRef-vendor"}],
    }


def _lock():
    return {
        "schema": 1,
        "downloads": [
            {"name": "stm32cubemx", "kind": "tool", "version": "6.15.0", "platform": "macos-arm64",
             "url": "https://example.invalid/cubemx.zip", "sha256": SHA, "manual": True},
            {"name": "stm32cube-fw-h7", "kind": "sdk", "version": "1.12.1", "sha256": SHA, "commit": "a" * 40},
            {"name": "board-example", "kind": "interface", "version": "0.1.0", "repo": "example-org/board-example",
             "tag": "v0.1.0", "sha256": SHA},
            {"name": "mbedtls", "kind": "source-tree", "version": "3.6.7", "sha256": SHA, "sha256_of": "manifest",
             "manifest": "docs/manifests/mbedtls.sha256", "covers": ["third_party/mbedtls-3.6.7"],
             "license": "Apache-2.0 OR GPL-2.0-or-later"},
        ],
    }


def _image2():
    return {
        "schema": 2,
        "image": "demo",
        "kb_core": {"version": "0.5.0"},
        "mcu": {"family": "stm32", "target": "stm32h747xi"},
        "rtos": "freertos",
        "board": {"name": "bsp-example-h7", "version": "0.1.0", "variant": "base", "file": "example_board"},
        "shields": ["carrier-a", {"name": "sense-b", "version": "0.2.0", "connector": "slot1"}],
        "overlays": ["boards/product.overlay"],
        "drivers": [{"name": "pf1550", "version": "0.1.0"}],
    }


class BspSchemaTest(unittest.TestCase):
    def setUp(self):
        self.schema = common.schema("bsp.schema.json")

    def test_a_full_bsp_is_valid(self):
        self.assertEqual(minischema.errors(self.schema, _bsp()), [])

    def test_the_minimum_is_valid(self):
        doc = _bsp()
        for key in ("description", "module", "part", "status", "debug", "connectors", "sdk", "hooks", "interface",
                    "notices"):
            del doc[key]
        self.assertEqual(minischema.errors(self.schema, doc), [])

    def test_bad_documents_fail(self):
        cases = {
            "name without bsp- prefix": ("name", "example-h7"),
            "schema 2": ("schema", 2),
            "no domain": ("domains", []),
            "no variant": ("variants", []),
            "no board": ("boards", []),
            "hook outside kb_bsp_": ("hooks", ["MX_Init"]),
            "variant path escapes the repository": ("variants", [{"name": "base", "config": "../x/base.ioc"}]),
            "absolute board path": ("boards", [{"name": "b", "file": "/boards/b.dts", "variant": "base"}]),
            "interface on a branch": ("interface", {"repo": "o/r", "tag": "main"}),
            "tool without version": ("vendor_tool", {"name": "stm32cubemx"}),
            "unknown field": ("extra", True),
            "part in lower case": ("part", "stm32h747xih6"),
            "unknown status": ("status", "beta"),
            "debug without signals": ("debug", {"connector": "cortex-debug-10"}),
            "unknown debug signal": ("debug", {"connector": "cortex-debug-10", "signals": ["jtag"]}),
            "a hash in bsp.yml": ("vendor_tool", {"name": "stm32cubemx", "version": "6.15.0", "sha256": SHA}),
        }
        for label, (key, value) in cases.items():
            with self.subTest(case=label):
                doc = _bsp()
                doc[key] = value
                self.assertNotEqual(minischema.errors(self.schema, doc), [])

    def test_missing_required_fields_fail(self):
        for key in self.schema["required"]:
            with self.subTest(field=key):
                doc = _bsp()
                del doc[key]
                self.assertNotEqual(minischema.errors(self.schema, doc), [])


class VendorLockSchemaTest(unittest.TestCase):
    def setUp(self):
        self.schema = common.schema("vendor-lock.schema.json")

    def test_a_lock_is_valid(self):
        self.assertEqual(minischema.errors(self.schema, _lock()), [])

    def test_bad_locks_fail(self):
        cases = {
            "short sha256": ("sha256", "abc"),
            "upper-case sha256": ("sha256", SHA.upper()),
            "unknown kind": ("kind", "firmware"),
            "plain http": ("url", "http://example.invalid/x.zip"),
            "unknown platform": ("platform", "amiga"),
            "short commit": ("commit", "abc123"),
            "unknown sha256_of": ("sha256_of", "archive"),
            "absolute manifest": ("manifest", "/docs/m.sha256"),
            "empty covers": ("covers", []),
            "covers escaping the repository": ("covers", ["../x"]),
        }
        for label, (key, value) in cases.items():
            with self.subTest(case=label):
                doc = _lock()
                doc["downloads"][0][key] = value
                self.assertNotEqual(minischema.errors(self.schema, doc), [])

    def test_an_entry_needs_its_sha256(self):
        doc = _lock()
        del doc["downloads"][1]["sha256"]
        self.assertNotEqual(minischema.errors(self.schema, doc), [])

    def test_an_empty_lock_fails(self):
        self.assertNotEqual(minischema.errors(self.schema, {"schema": 1, "downloads": []}), [])


class ImageSchemaTwoTest(unittest.TestCase):
    def setUp(self):
        self.schema = common.schema("kb-image.schema.json")

    def test_schema_two_with_a_catalogue_board(self):
        self.assertEqual(minischema.errors(self.schema, _image2()), [])

    def test_schema_two_with_a_local_board_file(self):
        doc = _image2()
        doc["board"] = {"path": "boards/esp32s3_board.dts"}
        del doc["shields"]
        self.assertEqual(minischema.errors(self.schema, doc), [])

    def test_schema_two_without_a_board(self):
        doc = _image2()
        del doc["board"]
        self.assertEqual(minischema.errors(self.schema, doc), [])

    def test_schema_two_rejects_the_schema_one_bus_list(self):
        doc = _image2()
        doc["buses"] = {"i2c0": {"model": "owner", "devices": ["pf1550"]}}
        self.assertNotEqual(minischema.errors(self.schema, doc), [])

    def test_schema_one_rejects_the_schema_two_fields(self):
        for key in ("board", "shields", "overlays"):
            with self.subTest(field=key):
                doc = {"schema": 1, "kb_core": {"version": "0.5.0"}, "mcu": {"family": "esp32"}, key: _image2()[key]}
                self.assertNotEqual(minischema.errors(self.schema, doc), [])

    def test_schema_one_is_unchanged(self):
        doc = {"schema": 1, "kb_core": {"version": "0.5.0"}, "mcu": {"family": "esp32", "target": "esp32s3"},
               "drivers": ["pcal9555"], "buses": {"i2c0": {"model": "owner", "devices": ["pcal9555"]}}}
        self.assertEqual(minischema.errors(self.schema, doc), [])

    def test_bad_schema_two_documents_fail(self):
        cases = {
            "schema 3": ("schema", 3),
            "board with both name and path": ("board", {"name": "bsp-x", "path": "boards/x.dts"}),
            "board path that is not a .dts": ("board", {"path": "boards/x.overlay"}),
            "board path that escapes the project": ("board", {"path": "../boards/x.dts"}),
            "absolute overlay": ("overlays", ["/abs/product.overlay"]),
            "overlay that is not an .overlay": ("overlays", ["boards/product.dts"]),
            "shield connector with capitals": ("shields", [{"name": "carrier-a", "connector": "Slot1"}]),
            "unknown field": ("extra", 1),
        }
        for label, (key, value) in cases.items():
            with self.subTest(case=label):
                doc = copy.deepcopy(_image2())
                doc[key] = value
                self.assertNotEqual(minischema.errors(self.schema, doc), [])


class SchemaFilesTest(unittest.TestCase):
    def test_new_schemas_name_themselves(self):
        for name in ("bsp.schema.json", "vendor-lock.schema.json", "kb-image.schema.json"):
            with self.subTest(schema=name):
                sch = common.schema(name)
                self.assertTrue(sch["$id"].endswith("/schemas/" + name))
                self.assertIn("SPDX-License-Identifier: MIT", sch["description"])


class BindingTest(unittest.TestCase):
    """The draft bindings follow the Zephyr binding format with the kb, prefix (ADR-0034)."""

    TYPES = {"int", "array", "uint8-array", "string", "string-array", "boolean", "phandle", "phandles",
             "phandle-array", "path", "compound"}

    def _bindings(self, include_files=False):
        import yaml  # the kb tool reads YAML with PyYAML; run.py skips (77) without it
        root = os.path.join(common.ROOT, repolayout.path("bindings"))
        out = []
        for folder, _, files in sorted(os.walk(root)):
            for name in sorted(files):
                if name.endswith(".yaml") and (include_files or name.startswith("kb,")):
                    with open(os.path.join(folder, name), encoding="utf-8") as fh:
                        out.append((name, yaml.safe_load(fh)))
        return out

    def test_there_are_bindings(self):
        names = [n for n, _ in self._bindings()]
        self.assertIn("kb,connector.yaml", names)
        self.assertIn("kb,memory-region.yaml", names)
        self.assertIn("kb,gpio-pins.yaml", names)
        self.assertIn("kb,middleware.yaml", names)
        self.assertIn("kb-device.yaml", [n for n, _ in self._bindings(include_files=True)])

    def test_include_files_have_no_compatible(self):
        for name, doc in self._bindings(include_files=True):
            if not name.startswith("kb,"):
                with self.subTest(binding=name):
                    self.assertRegex(name, r"^kb-[a-z0-9-]+\.yaml$")
                    self.assertNotIn("compatible", doc)
                    for prop, spec in doc["properties"].items():
                        self.assertIn(spec["type"], self.TYPES, prop)
                        self.assertTrue(spec.get("description", "").strip(), prop)

    def test_every_binding_is_well_formed(self):
        for name, doc in self._bindings():
            with self.subTest(binding=name):
                self.assertTrue(doc["description"].strip())
                self.assertTrue(doc["compatible"].startswith("kb,"))
                self.assertEqual(name, doc["compatible"] + ".yaml")
                props = dict(doc.get("properties") or {})
                child = (doc.get("child-binding") or {}).get("properties", {})
                props.update({f"child {k}": v for k, v in child.items()})
                self.assertTrue(props)
                for prop, spec in props.items():
                    self.assertIn(spec["type"], self.TYPES, prop)
                    if prop.split(" ")[-1].startswith("kb,"):
                        self.assertTrue(spec.get("description", "").strip(), prop)

    def test_the_memory_region_marks_dma_reach(self):
        doc = dict(self._bindings())["kb,memory-region.yaml"]["properties"]
        self.assertEqual(doc["kb,dma-capable"]["type"], "boolean")
        self.assertEqual(doc["kb,dma-masters"]["type"], "string-array")
        self.assertEqual(doc["kb,cache"]["default"], "none")
        self.assertTrue(doc["reg"]["required"])

    def test_the_connector_is_a_gpio_nexus(self):
        doc = dict(self._bindings())["kb,connector.yaml"]["properties"]
        for prop in ("gpio-map", "#gpio-cells", "kb,family"):
            self.assertTrue(doc[prop].get("required"), prop)
        self.assertEqual(doc["kb,buses"]["type"], "phandles")
        self.assertEqual(doc["kb,bus-names"]["type"], "string-array")

    def test_the_connector_numbers_several_parts(self):
        doc = dict(self._bindings())["kb,connector.yaml"]
        self.assertEqual(doc["properties"]["kb,parts"]["type"], "string-array")
        self.assertEqual(doc["properties"]["kb,part-stride"]["type"], "int")
        self.assertIn("<part>-<n>", doc["description"])

    def test_pins_without_a_peripheral(self):
        child = dict(self._bindings())["kb,gpio-pins.yaml"]["child-binding"]["properties"]
        for prop in ("gpios", "kb,label", "kb,owner"):
            self.assertTrue(child[prop].get("required"), prop)
        self.assertEqual(child["kb,signal"]["type"], "string")
        base = dict(self._bindings(include_files=True))["kb-device.yaml"]["properties"]
        self.assertEqual(base["kb,dedicated-pins"]["type"], "string-array")

    def test_middleware_carries_an_owner(self):
        props = dict(self._bindings())["kb,middleware.yaml"]["properties"]
        self.assertTrue(props["kb,owner"]["required"])
        self.assertTrue(props["kb,component"]["required"])


class DecisionTextTest(unittest.TestCase):
    """ADR-0034 to ADR-0036 use the canonical command names and kb,owner only; bsp.yml carries no SHA-256."""

    ADRS = ("ADR-0034-devicetree-board-description.md", "ADR-0035-bsp-contract.md",
            "ADR-0036-host-model-and-resource-contracts.md")

    def _text(self):
        out = ""
        for name in self.ADRS:
            with open(os.path.join(common.ROOT, "docs", "adr", name), encoding="utf-8") as fh:
                out += fh.read()
        return out

    def test_canonical_commands_only(self):
        text = self._text()
        self.assertEqual(sorted(set(re.findall(r"`kb dt ([a-z-]+)", text)) - {"check", "gen", "show"}), [])
        self.assertEqual(sorted(set(re.findall(r"`kb bsp ([a-z-]+)", text)) - {"read-ioc", "check", "diff"}), [])
        self.assertNotIn("kb board check", text)

    def test_owner_property_only(self):
        self.assertNotIn("kb,init-core", self._text())

    def test_bsp_schema_has_no_hash(self):
        self.assertNotIn("sha256", json.dumps(common.schema("bsp.schema.json")["properties"]))


if __name__ == "__main__":
    unittest.main()
