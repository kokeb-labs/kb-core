# The capability rules KB-DT-CAP-001 and -002 of `kb dt check` (kb.dtcheck): requires.yaml validation, each need
# kind met and unmet, findings with file, line and tree node, domains per core, and the command's exit codes.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.dtcheck."""

import contextlib
import io
import json
import os
import tempfile
import unittest

import yaml

from kb import cli, dtcheck

from . import dtfixtures


def lines_of(text):
    return dtcheck.key_lines(yaml.compose(text))


class RequiresTest(unittest.TestCase):
    def test_key_lines(self):
        got = lines_of("schema: 1\nneeds:\n  a:\n    can: 1\nimages:\n  - core: x\n    domains: [a]\n")
        self.assertEqual(got[("needs", "a", "can")], 4)
        self.assertEqual(got[("images", 0)], 6)
        self.assertEqual(got[("images", 0, "domains")], 7)
        self.assertEqual(got[("images", 0, "domains", 0)], 7)

    def test_need_problem(self):
        ok = [("cores", 2), ("can", 0), ("crc", True), ("rng", False), ("fpu", "double"), ("flash-geometry", True)]
        for key, value in ok:
            with self.subTest(key=key):
                self.assertIsNone(dtcheck.need_problem(key, value))
        bad = [("gpu", 1), ("cores", -1), ("cores", True), ("can", "2"), ("crc", 1), ("fpu", "quad"), ("fpu", 2)]
        for key, value in bad:
            with self.subTest(key=key, value=value):
                self.assertIsNotNone(dtcheck.need_problem(key, value))

    def test_validate_requires(self):
        text = ("schema: 1\nmax_domains_per_core: 0\nneeds:\n  a:\n    can: x\n    gpu: 1\n  b: [1]\n")
        problems = dtcheck.validate_requires(yaml.safe_load(text), "r.yaml", lines_of(text))
        self.assertEqual(len(problems), 4)
        self.assertTrue(problems[0].startswith("r.yaml:2:"))
        self.assertTrue(problems[1].startswith("r.yaml:5:"))
        self.assertTrue(problems[2].startswith("r.yaml:6:"))
        self.assertTrue(problems[3].startswith("r.yaml:7:"))

    def test_validate_requires_shape(self):
        self.assertEqual(len(dtcheck.validate_requires({"schema": 2}, "r", {})), 1)
        self.assertEqual(len(dtcheck.validate_requires([], "r", {})), 1)
        self.assertEqual(len(dtcheck.validate_requires({"schema": 1, "needs": [1]}, "r", {})), 1)
        self.assertEqual(dtcheck.validate_requires({"schema": 1}, "r", {}), [])
        self.assertEqual(len(dtcheck.validate_requires({"schema": 1, "max_domains_per_core": True}, "r", {})), 1)
        self.assertEqual(len(dtcheck.validate_requires({"schema": 1, "max_domains_per_core": "2"}, "r", {})), 1)
        self.assertEqual(dtcheck.validate_requires({"schema": 1, "max_domains_per_core": 2}, "r", {}), [])

    def test_fixtures_are_well_formed(self):
        for name in ("requires_met.yaml", "requires_unmet.yaml"):
            doc, lines = dtcheck.load_with_lines(dtfixtures.path(name))
            self.assertEqual(dtcheck.validate_requires(doc, name, lines), [], name)

    def test_load_with_lines_errors(self):
        from kb.yamlio import InputError
        with self.assertRaises(InputError):
            dtcheck.load_with_lines(dtfixtures.path("absent.yaml"))
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "bad.yaml")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write("a: [\n")
            with self.assertRaises(InputError):
                dtcheck.load_with_lines(p)


class MetTest(unittest.TestCase):
    def test_min(self):
        self.assertTrue(dtcheck.met("can", 2, 2))
        self.assertTrue(dtcheck.met("can", 2, 3))
        self.assertFalse(dtcheck.met("can", 2, 1))

    def test_flag(self):
        self.assertTrue(dtcheck.met("crc", True, True))
        self.assertFalse(dtcheck.met("crc", True, False))
        self.assertTrue(dtcheck.met("crc", False, False))

    def test_fpu(self):
        self.assertTrue(dtcheck.met("fpu", "single", "double"))
        self.assertTrue(dtcheck.met("fpu", "single", "single"))
        self.assertFalse(dtcheck.met("fpu", "double", "single"))
        self.assertFalse(dtcheck.met("fpu", "none", None))

    def test_shown(self):
        self.assertEqual([dtcheck.shown(v) for v in (True, False, None, 3, "single")],
                         ["true", "false", "unknown", "3", "single"])


@unittest.skipUnless(dtfixtures.have_cpp(), "a C preprocessor is needed")
class NeedsTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dt = dtfixtures.two()
        cls.data = dtfixtures.data()

    def run_needs(self, name):
        doc, lines = dtcheck.load_with_lines(dtfixtures.path(name))
        return dtcheck.check_needs(self.dt, self.data, doc, name, lines)

    def test_all_met(self):
        self.assertEqual(self.run_needs("requires_met.yaml"), [])

    def test_each_unmet_need_is_one_finding_at_its_line(self):
        got = {(f["line"], f["code"]) for f in self.run_needs("requires_unmet.yaml")}
        self.assertEqual(got, {(5, "KB-DT-CAP-001"), (6, "KB-DT-CAP-001"), (7, "KB-DT-CAP-001"),
                               (8, "KB-DT-CAP-001"), (10, "KB-DT-CAP-001"), (11, "KB-DT-CAP-001"),
                               (12, "KB-DT-CAP-001")})

    def test_findings_name_the_tree_node_with_file_and_line(self):
        found = {f["line"]: f for f in self.run_needs("requires_unmet.yaml")}
        can = found[7]
        self.assertEqual(can["message"], "domain cm4 needs can: 3; the tree gives 2")
        self.assertIn("/soc/can@4000a000 (", can["node"])
        self.assertIn("stm32h747_part.dtsi:", can["node"])
        self.assertIn("/cpus/cpu@1", found[5]["node"])
        self.assertEqual(found[6]["message"], "domain cm4 needs fpu: double; the tree gives single")
        self.assertIn("no enabled rng node owned by cm4", found[8]["node"])
        self.assertEqual(found[8]["message"], "domain cm4 needs rng: true; the tree gives false")
        self.assertIn("no such region for cm7", found[10]["node"])
        self.assertIn("domain plant is needed", found[12]["message"])
        self.assertEqual(found[12]["node"], "/")

    def test_regions_and_flash_unmet_on_a_bare_tree(self):
        dt = dtfixtures.tree('/ { cpus { #address-cells = <1>; #size-cells = <0>; cpu@0 { device_type = "cpu"; '
                             'reg = <0>; compatible = "x,unknown"; kb,owner = "a"; }; }; };')
        requires = {"needs": {"a": {"flash-geometry": True, "non-cacheable-region": True, "retained-region": True,
                                    "fpu": "none", "cores": 1}}}
        found = {f["message"]: f for f in dtcheck.check_needs(dt, self.data, requires, "r", {})}
        self.assertEqual(sorted(found), ["domain a needs flash-geometry: true; the tree gives false",
                                         "domain a needs fpu: none; the tree gives unknown",
                                         "domain a needs non-cacheable-region: true; the tree gives false",
                                         "domain a needs retained-region: true; the tree gives false"])
        self.assertEqual(found["domain a needs flash-geometry: true; the tree gives false"]["node"],
                         "no soc-nv-flash node")
        self.assertEqual(found["domain a needs flash-geometry: true; the tree gives false"]["line"], 1)

    def test_unowned_cpus_of_several_domains_meet_no_need(self):
        dt = dtfixtures.tree(
            '/ { cpus { #address-cells = <1>; #size-cells = <0>; cpu@0 { device_type = "cpu"; reg = <0>; }; '
            'cpu@1 { device_type = "cpu"; reg = <1>; }; }; a { kb,owner = "a"; }; b { kb,owner = "b"; }; };')
        requires = {"needs": {"a": {"cores": 1}}}
        found = dtcheck.check_needs(dt, self.data, requires, "r", {})
        self.assertEqual([f["message"] for f in found], ["domain a needs cores: 1; the tree gives 0"])
        self.assertIn("several domains but no cpu node has kb,owner", found[0]["node"])

    def test_disabled_chosen_flash_does_not_meet_flash_geometry(self):
        dt = dtfixtures.tree(
            '/ { #address-cells = <1>; #size-cells = <1>; cpus { }; a { kb,owner = "a"; }; '
            'f: f@0 { compatible = "soc-nv-flash"; reg = <0 0x10>; erase-block-size = <4096>; '
            'write-block-size = <4>; status = "disabled"; }; chosen { zephyr,flash = &f; }; };')
        requires = {"needs": {"a": {"flash-geometry": True}}}
        found = dtcheck.check_needs(dt, self.data, requires, "r", {})
        self.assertEqual([f["message"] for f in found], ["domain a needs flash-geometry: true; the tree gives false"])

    def test_cacheable_region_is_not_non_cacheable(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; cpus { #address-cells = <1>; '
                             '#size-cells = <0>; cpu@0 { device_type = "cpu"; reg = <0>; kb,owner = "a"; }; }; '
                             'm@0 { compatible = "kb,memory-region"; reg = <0 0x10>; kb,region-name = "M"; '
                             'kb,cache = "write-back"; }; '
                             'u@10 { compatible = "mmio-sram"; reg = <0x10 0x10>; }; };')
        requires = {"needs": {"a": {"non-cacheable-region": True}}}
        self.assertEqual(len(dtcheck.check_needs(dt, self.data, requires, "r", {})), 1)

    def test_provided_flash_names_the_node(self):
        have, source = dtcheck.provided(self.dt, "cm7", self.data, "flash-geometry")
        self.assertTrue(have)
        self.assertIn("/flash@8000000 (", source)


class DomainsPerCoreTest(unittest.TestCase):
    TEXT = ("images:\n  - core: a\n    domains: [d1]\n  - core: a\n    domains: [d2, d1]\n"
            "  - core: b\n    domains: [d3, d4]\n  - core: c\n    domains: [d5]\n")

    def run_check(self, limit):
        doc = yaml.safe_load(self.TEXT)
        return dtcheck.check_domains_per_core(doc["images"], limit, "i.yml", lines_of(self.TEXT))

    def test_over_the_limit(self):
        got = self.run_check(1)
        self.assertEqual([(f["node"], f["line"], f["code"]) for f in got],
                         [("a", 5, "KB-DT-CAP-002"), ("b", 7, "KB-DT-CAP-002")])
        self.assertIn("core a runs 2 domains (d1, d2)", got[0]["message"])

    def test_within_the_limit(self):
        self.assertEqual(self.run_check(2), [])

    def test_same_domain_twice_counts_once(self):
        text = "images:\n  - core: a\n    domains: [d1]\n  - core: a\n    domains: [d1]\n"
        doc = yaml.safe_load(text)
        self.assertEqual(dtcheck.check_domains_per_core(doc["images"], 1, "i", lines_of(text)), [])

    def test_validate_images(self):
        self.assertEqual(dtcheck.validate_images(yaml.safe_load(self.TEXT), "i", {}), [])
        self.assertEqual(len(dtcheck.validate_images({"images": [{"core": "a"}, {"domains": []},
                                                                 {"core": 1, "domains": []},
                                                                 {"core": "a", "domains": [1]}]}, "i", {})), 4)
        self.assertEqual(len(dtcheck.validate_images({}, "i", {})), 1)
        self.assertEqual(len(dtcheck.validate_images([], "i", {})), 1)


class FormatTest(unittest.TestCase):
    def test_sort_and_format(self):
        fs = [dtcheck.finding("KB-DT-CAP-001", "b", 1, "/n", "m"), dtcheck.finding("KB-DT-CAP-002", "a", 9, "c", "m"),
              dtcheck.finding("KB-DT-CAP-001", "a", 2, "/", "m")]
        out = [dtcheck.format_finding(f) for f in dtcheck.sort_findings(fs)]
        self.assertEqual(out, ["a:2: error KB-DT-CAP-001 [/]: m", "a:9: error KB-DT-CAP-002 [c]: m",
                               "b:1: error KB-DT-CAP-001 [/n]: m"])


@unittest.skipUnless(dtfixtures.have_cpp(), "a C preprocessor is needed")
class CommandTest(unittest.TestCase):
    def run_cli(self, *args):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cli.main(["dt", "check", *dtfixtures.TWO, *args])
        return code, out.getvalue(), err.getvalue()

    def test_clean(self):
        code, out, _ = self.run_cli("--requires", dtfixtures.path("requires_met.yaml"))
        self.assertEqual(code, cli.EXIT_OK)
        self.assertIn("clean", out)

    def test_findings(self):
        code, _, err = self.run_cli("--requires", dtfixtures.path("requires_unmet.yaml"),
                                    "--image", dtfixtures.path("images_shared_core.yml"))
        self.assertEqual(code, cli.EXIT_RESOLVE)
        self.assertIn("requires_unmet.yaml:7: error KB-DT-CAP-001 [/soc/can@4000a000 (", err)
        self.assertIn("images_shared_core.yml:9: error KB-DT-CAP-002 [cm7]", err)
        self.assertIn("8 finding(s)", err)

    def test_json(self):
        code, out, _ = self.run_cli("--requires", dtfixtures.path("requires_unmet.yaml"), "--json")
        self.assertEqual(code, cli.EXIT_RESOLVE)
        doc = json.loads(out)
        self.assertFalse(doc["ok"])
        self.assertEqual(len(doc["findings"]), 7)

    def test_bad_requires_exits_2(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "r.yaml")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write("schema: 1\nneeds:\n  cm4:\n    gpu: 1\n")
            code, _, err = self.run_cli("--requires", p)
        self.assertEqual(code, cli.EXIT_USAGE)
        self.assertIn("r.yaml:4: unknown need gpu", err)

    def test_bad_image_exits_2(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "i.yml")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write("images: 3\n")
            code, _, _ = self.run_cli("--requires", dtfixtures.path("requires_met.yaml"), "--image", p)
        self.assertEqual(code, cli.EXIT_USAGE)


if __name__ == "__main__":
    unittest.main()
