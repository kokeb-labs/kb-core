# Capability derivation and the generated kb_dt_<domain>.hpp (kb.dtcaps): data files, each derivation step on small
# inline trees, golden headers of the fixture boards, and a C++20 syntax check of the goldens.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.dtcaps."""

import os
import shutil
import subprocess
import tempfile
import unittest

from kb import cli, dtcaps, dtload, yamlio
from kb.yamlio import InputError

from . import dtfixtures

DATA = {"cpus": {"arm,cortex-m7": {"kind": "cortex-m7", "fpu": "optional"},
                 "arm,cortex-m4f": {"kind": "cortex-m4", "fpu": "single"},
                 "arm,cortex-m0": {"kind": "cortex-m0", "fpu": "none"}},
        "engines": {"x,can": "can", "x,crc": "crc", "x,rng": "rng"}}


def cpus(*bodies):
    inner = "".join(f"cpu@{i} {{ device_type = \"cpu\"; reg = <{i}>; {b} }};" for i, b in enumerate(bodies))
    return f"/ {{ cpus {{ #address-cells = <1>; #size-cells = <0>; {inner} }}; }};"


class DataTest(unittest.TestCase):
    def doc(self, **kw):
        d = {"schema": 1}
        d.update(kw)
        return d

    def test_merge(self):
        data = dtcaps.merge_data([("a", self.doc(cpus={"c": {"kind": "k", "fpu": "none"}})),
                                  ("b", self.doc(engines={"can": ["x"], "rng": ["y"]}))])
        self.assertEqual(data, {"cpus": {"c": {"kind": "k", "fpu": "none"}}, "engines": {"x": "can", "y": "rng"}})

    def test_refusals(self):
        cases = [
            [("a", {"schema": 2})],
            [("a", ["no"])],
            [("a", self.doc(cpus={"c": {"fpu": "none"}}))],
            [("a", self.doc(cpus={"c": {"kind": "k", "fpu": "quad"}}))],
            [("a", self.doc(cpus={"c": {"kind": "k", "fpu": "none"}})),
             ("b", self.doc(cpus={"c": {"kind": "k", "fpu": "none"}}))],
            [("a", self.doc(engines={"gpu": ["x"]}))],
            [("a", self.doc(engines={"can": ["x"], "crc": ["x"]}))],
        ]
        for docs in cases:
            with self.subTest(docs=docs), self.assertRaises(dtcaps.CapsError):
                dtcaps.merge_data(docs)

    def test_shipped_data_loads(self):
        data = dtcaps.load_data()
        self.assertEqual(data["engines"]["st,stm32h7-fdcan"], "can")
        self.assertEqual(data["cpus"]["arm,cortex-m4f"]["fpu"], "single")

    def entries(self):
        """(compatible, entry) of every cpu and engine entry of the shipped data files."""
        out = []
        for name in sorted(os.listdir(dtcaps.DATA_DIR)):
            if not name.endswith(".yml"):
                continue
            doc = yamlio.load(os.path.join(dtcaps.DATA_DIR, name))
            out += list((doc.get("cpus") or {}).items())
            for items in (doc.get("engines") or {}).values():
                out += [(i["compatible"], i) for i in items]
        return out

    def test_every_entry_says_whether_it_is_verified_and_where(self):
        for compat, entry in self.entries():
            with self.subTest(compat=compat):
                self.assertIn(entry.get("verified"), (True, False))
                if entry["verified"]:
                    self.assertTrue(entry.get("source", "").startswith("dts/"))

    @unittest.skipUnless(os.environ.get("KB_DT_ZEPHYR"), "KB_DT_ZEPHYR: a kb dt fetch folder")
    def test_verified_strings_are_in_the_fetched_tree(self):
        root = os.environ["KB_DT_ZEPHYR"]
        for compat, entry in self.entries():
            if not entry["verified"]:
                continue
            files = [f.strip() for f in entry["source"].split(" (")[0].split(",")]
            folder = os.path.dirname(files[0])
            paths = [f if "/" in f else os.path.join(folder, f) for f in files]
            with self.subTest(compat=compat):
                found = False
                for p in paths:
                    with open(os.path.join(root, p), encoding="utf-8") as fh:
                        found = found or f'"{compat}"' in fh.read()
                self.assertTrue(found, f"{compat} not in {paths}")

    def test_engine_entry_without_compatible(self):
        with self.assertRaises(dtcaps.CapsError):
            dtcaps.merge_data([("a", self.doc(engines={"can": [{"verified": True}]}))])

    def test_bad_data_dir_is_input_error(self):
        with tempfile.TemporaryDirectory() as tmp:
            with open(os.path.join(tmp, "x.yml"), "w", encoding="utf-8") as fh:
                fh.write("schema: 3\n")
            with self.assertRaises(InputError):
                dtcaps.load_data(tmp)


class TreeAccessTest(unittest.TestCase):
    def test_enabled(self):
        dt = dtfixtures.tree('/ { a { status = "okay"; }; b { status = "ok"; }; c { }; d { status = "disabled"; }; };')
        n = dt.root.nodes
        self.assertEqual([dtcaps.enabled(n[k]) for k in "abcd"], [True, True, True, False])

    def test_enabled_nodes_skip_disabled_subtrees(self):
        dt = dtfixtures.tree('/ { p { status = "disabled"; c { }; }; q { r { }; }; };')
        self.assertEqual([n.path for n in dtcaps.enabled_nodes(dt)], ["/", "/q", "/q/r"])

    def test_domains_sorted_and_only_enabled(self):
        dt = dtfixtures.tree('/ { a { kb,owner = "z"; }; b { kb,owner = "a"; }; c { kb,owner = "x"; '
                             'status = "disabled"; }; };')
        self.assertEqual(dtcaps.domains(dt), ["a", "z"])

    def test_first_reg_uses_parent_cells(self):
        dt = dtfixtures.tree("/ { #address-cells = <2>; #size-cells = <2>; m@0 { reg = <0x1 0x2 0x0 0x10>; }; "
                             "p { #address-cells = <1>; #size-cells = <1>; m@4 { reg = <0x4 0x8>; }; "
                             "s { reg = <0x4>; }; n { }; }; };")
        self.assertEqual(dtcaps.first_reg(dt.get_node("/m@0")), (0x100000002, 0x10))
        self.assertEqual(dtcaps.first_reg(dt.get_node("/p/m@4")), (4, 8))
        self.assertIsNone(dtcaps.first_reg(dt.get_node("/p/s")))
        self.assertIsNone(dtcaps.first_reg(dt.get_node("/p/n")))

    def test_first_reg_spec_defaults(self):
        dt = dtfixtures.tree("/ { m { reg = <0x0 0x20 0x40>; }; };")
        self.assertEqual(dtcaps.first_reg(dt.get_node("/m")), (0x20, 0x40))


class TranslateTest(unittest.TestCase):
    TEXT = ('/ { #address-cells = <1>; #size-cells = <1>; '
            'soc { #address-cells = <1>; #size-cells = <1>; ranges; '
            'lp: memory@50000000 { compatible = "mmio-sram"; reg = <0x50000000 0x4000>; #address-cells = <1>; '
            '#size-cells = <1>; ranges = <0x0 0x50000000 0x4000>; '
            'a: memory@0 { compatible = "mmio-sram"; reg = <0x0 0x100>; }; '
            'b: memory@3c00 { compatible = "mmio-sram"; reg = <0x3c00 0x10>; }; }; '
            'nomap { #address-cells = <1>; #size-cells = <1>; c: memory@0 { compatible = "mmio-sram"; '
            'reg = <0x0 0x10>; }; }; '
            'gap { #address-cells = <1>; #size-cells = <1>; ranges = <0x0 0x1000 0x10>; '
            'd: memory@20 { compatible = "mmio-sram"; reg = <0x20 0x10>; }; }; }; };')

    def test_ranges(self):
        dt = dtfixtures.tree(self.TEXT)
        n = dt.label2node
        self.assertEqual(dtcaps.cpu_reg(n["lp"]), (0x50000000, 0x4000))
        self.assertEqual(dtcaps.cpu_reg(n["a"]), (0x50000000, 0x100))
        self.assertEqual(dtcaps.cpu_reg(n["b"]), (0x50003C00, 0x10))
        self.assertIsNone(dtcaps.cpu_reg(n["c"]))
        self.assertIsNone(dtcaps.cpu_reg(n["d"]))

    def test_untranslatable_region_is_an_error(self):
        regs, errors = dtcaps.regions(dtfixtures.tree(self.TEXT), "x")
        self.assertEqual([r["base"] for r in regs], [0x50000000, 0x50000000, 0x50003C00])
        self.assertEqual(len(errors), 2)

    def test_tcm_and_backup_sram_are_ram(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; '
                             'd: memory@20000000 { compatible = "zephyr,memory-region", "arm,dtcm"; '
                             'reg = <0x20000000 0x20000>; }; '
                             'b: memory@38800000 { compatible = "zephyr,memory-region", "st,stm32-backup-sram"; '
                             'reg = <0x38800000 0x1000>; }; '
                             'r: memory@40000000 { compatible = "zephyr,memory-region"; '
                             'reg = <0x40000000 0x100>; }; };')
        self.assertEqual([r["name"] for r in dtcaps.regions(dt, "x")[0]], ["d", "b"])


class CoreTest(unittest.TestCase):
    def test_all_cpus_when_none_is_owned(self):
        dt = dtfixtures.tree(cpus('compatible = "arm,cortex-m0";', 'compatible = "arm,cortex-m0";'))
        self.assertEqual(len(dtcaps.domain_cpus(dtcaps.cpu_nodes(dt), "any")), 2)

    def test_owned_cpus(self):
        dt = dtfixtures.tree(cpus('kb,owner = "a";', 'kb,owner = "b";', 'kb,owner = "a";'))
        self.assertEqual([c.name for c in dtcaps.domain_cpus(dtcaps.cpu_nodes(dt), "a")], ["cpu@0", "cpu@2"])

    def test_unowned_cpus_belong_to_a_single_domain_only(self):
        one = dtfixtures.tree(cpus("").replace("}; };", '}; n { kb,owner = "a"; }; };'))
        self.assertEqual(len(dtcaps.cpus_of(one, "a")), 1)
        two = dtfixtures.tree(cpus("", "").replace("}; };", '}; n { kb,owner = "a"; }; m { kb,owner = "b"; }; };'))
        self.assertEqual(dtcaps.cpus_of(two, "a"), [])
        self.assertEqual(dtcaps.cpus_of(two, "b"), [])
        self.assertEqual(dtcaps.domain_cpus(dtcaps.cpu_nodes(two), "a", 2), [])
        _, _, _, errors = dtcaps.core_caps(two, "a", DATA)
        self.assertEqual(len(errors), 1)
        self.assertIn("several domains but no cpu node has kb,owner", errors[0])

    def test_disabled_cpu_and_other_children_skipped(self):
        dt = dtfixtures.tree('/ { cpus { #address-cells = <1>; #size-cells = <0>; cpu@0 { reg = <0>; }; '
                             'cpu@1 { reg = <1>; status = "disabled"; }; l2-cache { }; }; };')
        self.assertEqual([c.name for c in dtcaps.cpu_nodes(dt)], ["cpu@0"])

    def test_no_cpus_node(self):
        self.assertEqual(dtcaps.cpu_nodes(dtfixtures.tree("/ { };")), [])

    def test_fpu(self):
        dt = dtfixtures.tree(cpus('compatible = "arm,cortex-m4f";', 'compatible = "arm,cortex-m7";',
                                  'compatible = "arm,cortex-m7"; kb,fpu = "double";', 'compatible = "x,unknown";',
                                  'compatible = "arm,cortex-m0"; kb,fpu = "half";',
                                  'compatible = "x,unknown"; kb,fpu = "none";'))
        got = [dtcaps.cpu_fpu(c, DATA) for c in dtcaps.cpu_nodes(dt)]
        self.assertEqual(got[0], ("single", None))
        self.assertIsNone(got[1][0])
        self.assertIn("kb,fpu", got[1][1])
        self.assertEqual(got[2], ("double", None))
        self.assertIn("tools/kb/data/caps", got[3][1])
        self.assertIn("must be one of", got[4][1])
        self.assertEqual(got[5], ("none", None))

    def test_riscv_isa_extensions(self):
        self.assertEqual(dtcaps.isa_fpu(["i", "m", "a", "c", "zicsr"]), "none")
        self.assertEqual(dtcaps.isa_fpu(["i", "m", "a", "f", "c"]), "single")
        self.assertEqual(dtcaps.isa_fpu(["i", "f", "d"]), "double")
        dt = dtfixtures.tree(cpus('compatible = "espressif,riscv"; riscv,isa-extensions = "i", "f";',
                                  'compatible = "espressif,riscv"; riscv,isa-extensions = "i", "f"; kb,fpu = "none";'))
        data = {"cpus": {"espressif,riscv": {"kind": "riscv", "fpu": "optional"}}, "engines": {}}
        self.assertEqual([dtcaps.cpu_fpu(c, data) for c in dtcaps.cpu_nodes(dt)], [("single", None), ("none", None)])

    def test_weakest_fpu(self):
        self.assertEqual(dtcaps.weakest_fpu(["double", "single"]), "single")
        self.assertEqual(dtcaps.weakest_fpu(["double"]), "double")
        self.assertEqual(dtcaps.weakest_fpu([]), "none")

    def test_core_caps(self):
        dt = dtfixtures.tree(cpus('compatible = "arm,cortex-m4f"; kb,owner = "a";',
                                  'compatible = "arm,cortex-m4f"; kb,owner = "a";'))
        self.assertEqual(dtcaps.core_caps(dt, "a", DATA), (2, "cortex-m4", "single", []))

    def test_core_caps_errors(self):
        dt = dtfixtures.tree(cpus('compatible = "arm,cortex-m4f"; kb,owner = "a";',
                                  'compatible = "arm,cortex-m0"; kb,owner = "a";'))
        n, kind, _, errors = dtcaps.core_caps(dt, "a", DATA)
        self.assertEqual((n, kind), (2, ""))
        self.assertTrue(any("different kinds" in e for e in errors))
        _, _, _, errors = dtcaps.core_caps(dt, "b", DATA)
        self.assertTrue(any("no cpu node" in e for e in errors))


class FlashTest(unittest.TestCase):
    FLASH = 'compatible = "soc-nv-flash"; erase-block-size = <4096>; write-block-size = <4>;'

    def test_only_flash(self):
        dt = dtfixtures.tree(f"/ {{ #address-cells = <1>; #size-cells = <1>; "
                             f"f@0 {{ reg = <0 0x1000>; {self.FLASH} }}; }};")
        self.assertEqual(dtcaps.flash_caps(dt), ({"known": True, "bytes": 0x1000, "erase": 4096, "write": 4}, []))

    def test_none(self):
        self.assertEqual(dtcaps.flash_caps(dtfixtures.tree("/ { };"))[0]["known"], False)
        self.assertEqual(dtcaps.flash_caps(dtfixtures.tree("/ { };"))[1], [])

    def test_two_need_chosen(self):
        text = (f"/ {{ #address-cells = <1>; #size-cells = <1>; a: f@0 {{ reg = <0 0x10>; {self.FLASH} }}; "
                f"b: f@10 {{ reg = <0x10 0x20>; {self.FLASH} }}; %s }};")
        caps, errors = dtcaps.flash_caps(dtfixtures.tree(text % ""))
        self.assertFalse(caps["known"])
        self.assertIn("zephyr,flash", errors[0])
        caps, errors = dtcaps.flash_caps(dtfixtures.tree(text % "chosen { zephyr,flash = &b; };"))
        self.assertEqual((caps["bytes"], errors), (0x20, []))

    def test_flash_per_domain(self):
        text = (f"/ {{ #address-cells = <1>; #size-cells = <1>; a: f@0 {{ reg = <0 0x10>; {self.FLASH} "
                f'kb,owner = "x"; }}; b: f@10 {{ reg = <0x10 0x20>; {self.FLASH} kb,owner = "y"; }}; '
                f'c: f@30 {{ reg = <0x30 0x40>; {self.FLASH} kb,owner = "y"; }}; }};')
        dt = dtfixtures.tree(text)
        self.assertEqual(dtcaps.flash_caps(dt, "x")[0]["bytes"], 0x10)
        caps, errors = dtcaps.flash_caps(dt, "y")
        self.assertIn("more than one", errors[0])
        self.assertIn("zephyr,flash", dtcaps.flash_caps(dt, "z")[1][0])

    def test_chosen_flash_that_is_disabled_does_not_count(self):
        text = (f'/ {{ #address-cells = <1>; #size-cells = <1>; a: f@0 {{ reg = <0 0x10>; {self.FLASH} '
                f'status = "disabled"; }}; chosen {{ zephyr,flash = &a; }}; }};')
        caps, errors = dtcaps.flash_caps(dtfixtures.tree(text))
        self.assertFalse(caps["known"])
        self.assertIn("chosen zephyr,flash is disabled", errors[0])
        under = (f'/ {{ #address-cells = <1>; #size-cells = <1>; bus {{ status = "disabled"; ranges; '
                 f'a: f@0 {{ reg = <0 0x10>; {self.FLASH} }}; }}; chosen {{ zephyr,flash = &a; }}; }};')
        self.assertFalse(dtcaps.flash_caps(dtfixtures.tree(under))[0]["known"])

    def test_flash_without_reg_has_unknown_size(self):
        dt = dtfixtures.tree(f"/ {{ f {{ {self.FLASH} }}; }};")
        self.assertEqual(dtcaps.flash_caps(dt), ({"known": True, "bytes": 0, "erase": 4096, "write": 4}, []))

    def test_disabled_flash_ignored(self):
        dt = dtfixtures.tree(f'/ {{ f {{ {self.FLASH} status = "disabled"; }}; }};')
        self.assertFalse(dtcaps.flash_caps(dt)[0]["known"])

    def test_missing_block_sizes(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; f@0 { compatible = "soc-nv-flash"; '
                             "reg = <0 0x10>; write-block-size = <4>; }; };")
        caps, errors = dtcaps.flash_caps(dt)
        self.assertEqual(caps, {"known": False, "bytes": 0, "erase": 0, "write": 4})
        self.assertIn("erase-block-size", errors[0])


class RegionTest(unittest.TestCase):
    def test_names(self):
        dt = dtfixtures.tree('/ { a: m@0 { kb,region-name = "R"; zephyr,memory-region = "Z"; }; '
                             'b: m@1 { zephyr,memory-region = "Z"; }; c: m@2 { }; m@3 { }; };')
        self.assertEqual([dtcaps.region_name(n) for n in dt.root.nodes.values()], ["R", "Z", "c", "m"])

    def test_identifier(self):
        self.assertEqual(dtcaps.identifier("D2_DMA"), "kD2Dma")
        self.assertEqual(dtcaps.identifier("sram-1"), "kSram1")
        self.assertEqual(dtcaps.identifier("AXI_SRAM"), "kAxiSram")

    REGIONS = ('/ { #address-cells = <1>; #size-cells = <1>; '
               'z: memory@30000000 { compatible = "mmio-sram"; reg = <0x30000000 0x100>; }; '
               'a: memory@20000000 { device_type = "memory"; reg = <0x20000000 0x100>; }; '
               'k: memory@38000000 { compatible = "kb,memory-region"; reg = <0x38000000 0x10>; kb,region-name = "K"; '
               'kb,dma-capable; kb,retained; kb,domains = "d1"; }; '
               'w: memory@39000000 { compatible = "kb,memory-region"; reg = <0x39000000 0x10>; '
               'kb,region-name = "W"; kb,cache = "write-through"; }; '
               'off: memory@40000000 { compatible = "mmio-sram"; reg = <0x40000000 0x10>; status = "disabled"; }; '
               'dev@50000000 { compatible = "x,can"; reg = <0x50000000 0x10>; }; };')

    def test_regions_of_a_domain(self):
        dt = dtfixtures.tree(self.REGIONS)
        regs, errors = dtcaps.regions(dt, "d1")
        self.assertEqual(errors, [])
        self.assertEqual([r["name"] for r in regs], ["a", "z", "K", "W"])
        k = regs[2]
        self.assertEqual((k["base"], k["size"], k["cache"], k["dma"], k["retained"]),
                         (0x38000000, 0x10, "none", True, True))
        self.assertIsNone(regs[0]["cache"])
        self.assertEqual(regs[3]["cache"], "write-through")

    def test_region_limited_to_its_domains(self):
        regs, _ = dtcaps.regions(dtfixtures.tree(self.REGIONS), "d2")
        self.assertEqual([r["name"] for r in regs], ["a", "z", "W"])

    def test_region_errors(self):
        dt = dtfixtures.tree('/ { #address-cells = <2>; #size-cells = <1>; '
                             'a { compatible = "mmio-sram"; }; '
                             'b@0 { compatible = "kb,memory-region"; reg = <0 0 0x10>; kb,cache = "maybe"; }; '
                             'c@0 { compatible = "mmio-sram"; reg = <1 0 0x10>; }; '
                             'd@0 { compatible = "mmio-sram"; reg = <0 0xfffffff0 0x20>; }; };')
        regs, errors = dtcaps.regions(dt, "x")
        self.assertEqual(regs, [])
        self.assertEqual(len(errors), 4)
        self.assertIn("needs a reg", errors[0])
        self.assertIn("kb,cache", errors[1])
        self.assertIn("32-bit", errors[2])
        self.assertIn("32-bit", errors[3])

    def test_region_reaching_the_top_of_32_bits_is_allowed(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; '
                             'a@fffffff0 { compatible = "mmio-sram"; reg = <0xfffffff0 0x10>; }; '
                             'b@0 { compatible = "mmio-sram"; reg = <0x0 0xffffffff>; }; '
                             'c@ffffffff { compatible = "mmio-sram"; reg = <0xffffffff 0x1>; }; };')
        self.assertEqual(dtcaps.regions(dt, "x")[1], [])

    def test_empty_region_above_32_bits(self):
        dt = dtfixtures.tree('/ { #address-cells = <2>; #size-cells = <1>; '
                             'a@0 { compatible = "mmio-sram"; reg = <0x1 0x0 0x0>; }; };')
        self.assertIn("32-bit", dtcaps.regions(dt, "x")[1][0])

    def test_duplicate_identifiers(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; '
                             'a@0 { compatible = "mmio-sram"; reg = <0 0x10>; zephyr,memory-region = "S_1"; }; '
                             'b@10 { compatible = "mmio-sram"; reg = <0x10 0x10>; zephyr,memory-region = "s-1"; }; };')
        _, errors = dtcaps.regions(dt, "x")
        self.assertEqual(len(errors), 1)
        self.assertIn("kS1", errors[0])


class EngineTest(unittest.TestCase):
    def test_counts_owned_and_enabled_only(self):
        dt = dtfixtures.tree('/ { a { compatible = "x,can"; kb,owner = "d"; }; '
                             'b { compatible = "y,other", "x,can"; kb,owner = "d"; }; '
                             'c { compatible = "x,can"; kb,owner = "e"; }; '
                             'e { compatible = "x,can"; kb,owner = "d"; status = "disabled"; }; '
                             'f { compatible = "x,crc"; }; '
                             'g { compatible = "x,rng"; kb,owner = "d"; }; };')
        self.assertEqual(dtcaps.engine_counts(dt, "d", DATA), {"can": 2, "crc": 0, "rng": 1, "hash": 0, "aes": 0})
        self.assertEqual(dtcaps.engine_class(dt.get_node("/f"), DATA), "crc")
        self.assertIsNone(dtcaps.engine_class(dt.get_node("/"), DATA))


class OwnerInheritanceTest(unittest.TestCase):
    """ADR-0034 amendment 2026-12-11: `kb,owner` on a bus or soc node is inherited by its children."""

    def counts(self, text, domain):
        return dtcaps.engine_counts(dtfixtures.tree(text), domain, DATA)["can"]

    def test_child_of_owned_soc_counts(self):
        text = '/ { soc { kb,owner = "d"; a { compatible = "x,can"; }; }; };'
        self.assertEqual(self.counts(text, "d"), 1)

    def test_nearest_ancestor_wins(self):
        text = ('/ { soc { kb,owner = "d"; bus { kb,owner = "e"; a { compatible = "x,can"; }; '
                'deep { x { compatible = "x,can"; }; }; }; }; };')
        self.assertEqual(self.counts(text, "e"), 2)
        self.assertEqual(self.counts(text, "d"), 0)

    def test_child_override(self):
        text = '/ { soc { kb,owner = "d"; a { compatible = "x,can"; }; b { compatible = "x,can"; kb,owner = "e"; }; }; };'
        self.assertEqual((self.counts(text, "d"), self.counts(text, "e")), (1, 1))

    def test_sibling_domains(self):
        text = ('/ { s1 { kb,owner = "d"; a { compatible = "x,can"; }; }; '
                's2 { kb,owner = "e"; b { compatible = "x,can"; }; c { compatible = "x,can"; }; }; };')
        self.assertEqual((self.counts(text, "d"), self.counts(text, "e")), (1, 2))

    def test_unowned_parent_with_owned_child(self):
        text = '/ { soc { a { compatible = "x,can"; kb,owner = "d"; }; b { compatible = "x,can"; }; }; };'
        self.assertEqual(self.counts(text, "d"), 1)
        dt = dtfixtures.tree(text)
        self.assertIsNone(dtcaps.effective_owner(dt.get_node("/soc/b")))

    def test_disabled_parent_disables_children(self):
        text = '/ { soc { kb,owner = "d"; status = "disabled"; a { compatible = "x,can"; }; }; };'
        self.assertEqual(self.counts(text, "d"), 0)
        self.assertEqual(dtcaps.domains(dtfixtures.tree(text)), [])

    def test_flash_child_of_owned_bank(self):
        text = ('/ { bank { kb,owner = "d"; flash { compatible = "soc-nv-flash"; erase-block-size = <4>; '
                'write-block-size = <4>; }; }; other { kb,owner = "e"; }; };')
        node, err = dtcaps.flash_node(dtfixtures.tree(text), "d")
        self.assertIsNone(err)
        self.assertEqual(node.path, "/bank/flash")

    def test_cpu_needs_its_own_owner(self):
        text = ('/ { kb,owner = "d"; cpus { kb,owner = "d"; #address-cells = <1>; #size-cells = <0>; '
                'cpu@0 { device_type = "cpu"; reg = <0>; }; }; };')
        dt = dtfixtures.tree(text)
        self.assertIsNone(dtcaps.effective_owner(dt.get_node("/cpus/cpu@0")))

    def test_chosen_does_not_inherit(self):
        dt = dtfixtures.tree('/ { kb,owner = "d"; chosen { }; soc { }; };')
        self.assertIsNone(dtcaps.effective_owner(dt.get_node("/chosen")))
        self.assertEqual(dtcaps.effective_owner(dt.get_node("/soc")), "d")


class DeriveTest(unittest.TestCase):
    def test_bad_domain_name(self):
        _, errors = dtcaps.derive(dtfixtures.tree(cpus('compatible = "arm,cortex-m0";')), "Bad-Name", DATA)
        self.assertTrue(any("lower case" in e for e in errors))

    def test_generate_without_domains(self):
        files, errors = dtcaps.generate(dtfixtures.tree("/ { };"), [], DATA)
        self.assertEqual(files, {})
        self.assertIn("no domain", errors[0])

    def test_generate_skips_a_domain_with_errors(self):
        dt = dtfixtures.tree(cpus('compatible = "arm,cortex-m7"; kb,owner = "a";',
                                  'compatible = "arm,cortex-m0"; kb,owner = "b";'))
        files, errors = dtcaps.generate(dt, ["x.dts"], DATA)
        self.assertEqual(sorted(files), ["kb_dt_b.hpp"])
        self.assertEqual(len(errors), 1)

    def test_render_values(self):
        caps = {"domain": "d", "cores": 2, "kind": "k", "fpu": "double",
                "flash": {"known": True, "bytes": 0x200000, "erase": 131072, "write": 32},
                "engines": {"can": 2, "crc": 1, "rng": 0, "hash": 0, "aes": 3},
                "regions": [{"name": "R_1", "base": 0x10, "size": 0x20, "cache": "write-back", "dma": True,
                             "retained": False}]}
        text = dtcaps.render(caps, ["/abs/path/soc.dtsi", "b.dts"])
        for line in ("from soc.dtsi, b.dts (domain d)", "#ifndef KB_DT_D_HPP", "kCores = 2U;",
                     'kCoreKind{"k"}', "kFpu = Fpu::Double;", "kFlashKnown = true;", "kFlashBytes = 0x00200000U;",
                     "kFlashEraseBytes = 131072U;", "kFlashWriteBytes = 32U;", "kCanControllers = 2U;",
                     "kCrcEngine = true;", "kRng = false;", "kHashEngine = false;", "kAesEngine = true;",
                     "kR1{0x00000010U, 0x00000020U, Cache::WriteBack, true, false};",
                     "std::array<Region, 1U> kRegions{{kR1}};"):
            self.assertIn(line, text)
        self.assertNotIn("/abs/path", text)
        self.assertTrue(text.endswith("#endif // KB_DT_D_HPP\n"))

    def test_render_no_regions(self):
        caps = {"domain": "d", "cores": 1, "kind": "k", "fpu": "none",
                "flash": {"known": False, "bytes": 0, "erase": 0, "write": 0},
                "engines": dict.fromkeys(dtcaps.ENGINE_CLASSES, 0), "regions": []}
        text = dtcaps.render(caps, [])
        self.assertIn("std::array<Region, 0U> kRegions{{}};", text)
        self.assertIn("kFlashKnown = false;", text)


@unittest.skipUnless(dtfixtures.have_cpp(), "a C preprocessor is needed")
class GoldenTest(unittest.TestCase):
    def check(self, layers):
        files, errors = dtcaps.generate(dtload.load(layers), layers, dtfixtures.data())
        self.assertEqual(errors, [])
        for name, text in files.items():
            path = os.path.join(dtfixtures.GOLDEN, name)
            if os.environ.get("KB_DT_UPDATE_GOLDEN") == "1":
                with open(path, "w", encoding="utf-8", newline="\n") as fh:
                    fh.write(text)
            with open(path, encoding="utf-8", newline="") as fh:
                self.assertEqual(text, fh.read(), f"{name} differs from its golden file")
        return files

    def test_one_domain(self):
        self.assertEqual(sorted(self.check(dtfixtures.ONE)), ["kb_dt_app.hpp"])

    def test_two_domains(self):
        self.assertEqual(sorted(self.check(dtfixtures.TWO)), ["kb_dt_cm4.hpp", "kb_dt_cm7.hpp"])

    def test_byte_stable(self):
        self.assertEqual(self.check(dtfixtures.TWO), self.check(dtfixtures.TWO))

    def test_cli_gen_and_check(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(cli.main(["dt", "gen", *dtfixtures.TWO, "-o", tmp]), cli.EXIT_OK)
            self.assertEqual(sorted(os.listdir(tmp)), ["kb_dt_cm4.hpp", "kb_dt_cm7.hpp"])
            self.assertEqual(cli.main(["dt", "gen", *dtfixtures.TWO, "-o", tmp, "--check"]), cli.EXIT_OK)
            with open(os.path.join(tmp, "kb_dt_cm4.hpp"), "a", encoding="utf-8") as fh:
                fh.write("// edited\n")
            self.assertEqual(cli.main(["dt", "gen", *dtfixtures.TWO, "-o", tmp, "--check"]), cli.EXIT_RESOLVE)
            os.remove(os.path.join(tmp, "kb_dt_cm7.hpp"))
            self.assertEqual(cli.stale_files({"kb_dt_cm7.hpp": "x", "kb_dt_cm4.hpp": "y"}, tmp),
                             ["kb_dt_cm4.hpp", "kb_dt_cm7.hpp"])

    def test_cli_only_one_domain(self):
        with tempfile.TemporaryDirectory() as tmp:
            self.assertEqual(cli.main(["dt", "gen", *dtfixtures.TWO, "-o", tmp, "--domain", "cm7"]), cli.EXIT_OK)
            self.assertEqual(os.listdir(tmp), ["kb_dt_cm7.hpp"])

    def test_cli_gen_refuses_a_tree_with_errors(self):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "b.dts")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write('/dts-v1/;\n/ { cpus { cpu@0 { device_type = "cpu"; compatible = "arm,cortex-m7"; '
                         'kb,owner = "a"; }; }; };\n')
            self.assertEqual(cli.main(["dt", "gen", p, "-o", os.path.join(tmp, "out")]), cli.EXIT_RESOLVE)
            self.assertFalse(os.path.exists(os.path.join(tmp, "out")))

    def test_cli_bad_input_exits_2(self):
        self.assertEqual(cli.main(["dt", "gen", dtfixtures.path("absent.dts"), "-o", "unused"]), cli.EXIT_USAGE)


CXX = shutil.which(os.environ.get("CXX") or "c++")


@unittest.skipUnless(CXX, "a C++ compiler is needed")
class GoldenCompilesTest(unittest.TestCase):
    def test_goldens_are_valid_cpp20(self):
        for name in sorted(os.listdir(dtfixtures.GOLDEN)):
            with self.subTest(name=name), tempfile.TemporaryDirectory() as tmp:
                src = os.path.join(tmp, "use.cpp")
                with open(src, "w", encoding="utf-8") as fh:
                    fh.write(f'#include "{name}"\n'
                             "static_assert(kb::dt::caps::kCores >= 1U);\n"
                             "static_assert(kb::dt::mem::kRegions.size() >= 1U);\n")
                run = subprocess.run([CXX, "-std=c++20", "-fsyntax-only", "-Wall", "-Wextra", "-Werror",
                                      f"-I{dtfixtures.GOLDEN}", src], capture_output=True, text=True, check=False)
                self.assertEqual(run.returncode, 0, run.stderr)


if __name__ == "__main__":
    unittest.main()
