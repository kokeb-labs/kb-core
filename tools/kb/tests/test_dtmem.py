# Flash partitions and the layout rules KB-DT-CAP-003 (partitions) and KB-DT-CAP-004 (RAM overlap) of kb.dtmem.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.dtmem."""

import contextlib
import io
import os
import unittest

from kb import cli, dtcaps, dtload, dtmem

from . import dtfixtures

FLASH = ('/ { #address-cells = <1>; #size-cells = <1>; f: flash@8000000 { compatible = "soc-nv-flash"; '
         'reg = <0x08000000 0x100000>; erase-block-size = <0x1000>; write-block-size = <4>; '
         'partitions { compatible = "fixed-partitions"; #address-cells = <1>; #size-cells = <1>; %s }; }; };')


def parts(body):
    return dtfixtures.tree(FLASH % body)


def messages(findings):
    return [f["message"] for f in findings]


class PureTest(unittest.TestCase):
    def test_overlaps(self):
        self.assertTrue(dtmem.overlaps(0, 10, 9, 1))
        self.assertFalse(dtmem.overlaps(0, 10, 10, 1))
        self.assertFalse(dtmem.overlaps(10, 1, 0, 10))
        self.assertTrue(dtmem.overlaps(5, 1, 0, 10))

    def test_inside(self):
        self.assertTrue(dtmem.inside(0, 10, 0, 10))
        self.assertTrue(dtmem.inside(2, 3, 0, 10))
        self.assertFalse(dtmem.inside(8, 3, 0, 10))
        self.assertFalse(dtmem.inside(0, 10, 1, 10))

    def test_misaligned(self):
        self.assertTrue(dtmem.misaligned(0x800, 0x1000))
        self.assertFalse(dtmem.misaligned(0x2000, 0x1000))
        self.assertFalse(dtmem.misaligned(0x7, 0))

    def test_identifier(self):
        self.assertEqual(dtmem.partition_identifier("slot-a"), "kPartSlotA")
        self.assertEqual(dtmem.partition_identifier("kb-boot"), "kPartKbBoot")


class PartitionTest(unittest.TestCase):
    def test_records(self):
        dt = parts('b: partition@2000 { label = "b"; reg = <0x2000 0x1000>; kb,slot = "a"; }; '
                   'partition@0 { reg = <0x0 0x2000>; }; '
                   'x: partition@3000 { reg = <0x3000 0x1000>; }; '
                   'partition@4000 { reg = <0x4000 0x1000>; status = "disabled"; };')
        got = dtmem.partitions(dt)
        self.assertEqual([(p["label"], p["base"], p["offset"], p["size"], p["slot"]) for p in got],
                         [("partition", 0x08000000, 0, 0x2000, None), ("b", 0x08002000, 0x2000, 0x1000, "a"),
                          ("x", 0x08003000, 0x3000, 0x1000, None)])
        self.assertEqual(got[1]["flash"], "/flash@8000000")

    def test_clean_layout(self):
        dt = parts('partition@0 { label = "a"; reg = <0x0 0x2000>; }; '
                   'partition@2000 { label = "b"; reg = <0x2000 0xfe000>; };')
        self.assertEqual(dtmem.check_partitions(dt), [])

    def test_faults(self):
        dt = parts('partition@0 { label = "a"; reg = <0x0 0x2000>; }; '
                   'partition@1000 { label = "b"; reg = <0x1000 0x1000>; }; '
                   'partition@3000 { label = "c"; reg = <0x3000 0x800>; }; '
                   'partition@ff000 { label = "d"; reg = <0xff000 0x2000>; }; '
                   'partition@5000 { label = "e"; reg = <0x5000 0x0>; }; '
                   'partition@6000 { label = "f"; };')
        got = messages(dtmem.check_partitions(dt))
        self.assertIn("overlaps /flash@8000000/partitions/partition@0 (a)", got)
        self.assertIn("size 0x800 is not a multiple of the erase block (0x1000)", got)
        self.assertIn("ends at 0x101000, past the flash size 0x100000", got)
        self.assertIn("a partition of size 0", got)
        self.assertIn("a partition needs reg", got)
        self.assertEqual(len(got), 5)

    def test_misaligned_offset_and_finding_location(self):
        dt = parts('partition@800 { label = "a"; reg = <0x800 0x1000>; };')
        f = dtmem.check_partitions(dt)[0]
        self.assertEqual(f["code"], "KB-DT-CAP-003")
        self.assertEqual(f["node"], "/flash@8000000/partitions/partition@800")
        self.assertEqual(f["line"], 2)
        self.assertEqual(f["message"], "offset 0x800 is not a multiple of the erase block (0x1000)")

    def test_partitions_outside_a_flash(self):
        dt = dtfixtures.tree('/ { p { compatible = "fixed-partitions"; }; };')
        self.assertEqual(messages(dtmem.check_partitions(dt)),
                         ["fixed-partitions is not a child of a soc-nv-flash node"])

    def test_flash_without_erase_block(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; f@0 { compatible = "soc-nv-flash"; '
                             'reg = <0 0x1000>; p { compatible = "fixed-partitions"; #address-cells = <1>; '
                             '#size-cells = <1>; partition@0 { reg = <0 0x800>; }; }; }; };')
        self.assertEqual(messages(dtmem.check_partitions(dt)), ["the flash has partitions but no erase-block-size"])

    def test_same_identifier_twice(self):
        dt = parts('partition@0 { label = "slot-a"; reg = <0x0 0x1000>; }; '
                   'partition@1000 { label = "slot_a"; reg = <0x1000 0x1000>; };')
        got = messages(dtmem.check_partitions(dt))
        self.assertEqual(len(got), 1)
        self.assertIn("kPartSlotA", got[0])
        _, errors = dtcaps.partition_records(dt)
        self.assertEqual(len(errors), 1)


class RamTest(unittest.TestCase):
    BASE = ('/ { #address-cells = <1>; #size-cells = <1>; '
            's: memory@20000000 { compatible = "mmio-sram"; reg = <0x20000000 0x10000>; }; %s };')

    def kb_region(self, name, base, size):
        return (f'{name}: memory@{base:x} {{ compatible = "kb,memory-region"; reg = <0x{base:x} 0x{size:x}>; '
                f'kb,region-name = "{name.upper()}"; }};')

    def test_carve_out_is_allowed(self):
        dt = dtfixtures.tree(self.BASE % self.kb_region("c", 0x20001000, 0x1000))
        self.assertEqual(dtmem.check_ram(dt), [])

    def test_partial_overlap(self):
        dt = dtfixtures.tree(self.BASE % self.kb_region("c", 0x2000f000, 0x2000))
        got = dtmem.check_ram(dt)
        self.assertEqual([f["code"] for f in got], ["KB-DT-CAP-004"])
        self.assertIn("overlaps /memory@20000000", got[0]["message"])

    def test_two_kb_regions_overlap(self):
        dt = dtfixtures.tree(self.BASE % (self.kb_region("a", 0x20001000, 0x1000)
                                          + self.kb_region("b", 0x20001800, 0x1000)))
        self.assertEqual(len(dtmem.check_ram(dt)), 1)

    def test_kb_region_inside_a_kb_region(self):
        dt = dtfixtures.tree(self.BASE % (self.kb_region("a", 0x20001000, 0x1000)
                                          + self.kb_region("b", 0x20001400, 0x400)))
        self.assertEqual(len(dtmem.check_ram(dt)), 1)

    def test_plain_node_wholly_inside_a_larger_plain_node_is_a_carve_out(self):
        dt = dtfixtures.tree(self.BASE % 'c: memory@20001000 { compatible = "mmio-sram"; reg = <0x20001000 0x400>; };')
        self.assertEqual(dtmem.check_ram(dt), [])

    def test_two_equal_plain_nodes_are_not_a_carve_out(self):
        dt = dtfixtures.tree(self.BASE % 'c: sram@20000000 { compatible = "mmio-sram"; reg = <0x20000000 0x10000>; };')
        self.assertEqual(len(dtmem.check_ram(dt)), 1)

    def test_two_plain_nodes_overlap(self):
        dt = dtfixtures.tree(self.BASE % ('t: memory@20008000 { compatible = "mmio-sram"; '
                                          'reg = <0x20008000 0x10000>; };'))
        self.assertEqual(len(dtmem.check_ram(dt)), 1)

    def test_plain_inside_kb_region_is_not_a_carve_out(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; '
                             + self.kb_region("big", 0x20000000, 0x10000)
                             + 's: memory@20001000 { compatible = "mmio-sram"; reg = <0x20001000 0x100>; }; };')
        self.assertEqual(len(dtmem.check_ram(dt)), 1)

    def test_child_regions_of_a_ram_block(self):
        dt = dtfixtures.tree('/ { #address-cells = <1>; #size-cells = <1>; '
                             'p: memory@50000000 { compatible = "mmio-sram"; reg = <0x50000000 0x4000>; '
                             '#address-cells = <1>; #size-cells = <1>; ranges = <0x0 0x50000000 0x4000>; '
                             'c: memory@0 { compatible = "mmio-sram"; reg = <0x0 0x100>; }; '
                             'd: memory@80 { compatible = "mmio-sram"; reg = <0x80 0x100>; }; }; };')
        got = dtmem.check_ram(dt)
        self.assertEqual(len(got), 1)
        self.assertEqual(got[0]["node"], "/memory@50000000/memory@80")

    def test_adjacent_regions(self):
        dt = dtfixtures.tree(self.BASE % 't: memory@20010000 { compatible = "mmio-sram"; reg = <0x20010000 0x10>; };')
        self.assertEqual(dtmem.check_ram(dt), [])


@unittest.skipUnless(dtfixtures.have_cpp(), "a C preprocessor is needed")
class CommandTest(unittest.TestCase):
    def run_cli(self, *layers):
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = cli.main(["dt", "check", *layers])
        return code, err.getvalue()

    def test_layout_clean_without_requires(self):
        self.assertEqual(self.run_cli(*dtfixtures.TWO)[0], cli.EXIT_OK)
        self.assertEqual(self.run_cli(*dtfixtures.ONE)[0], cli.EXIT_OK)

    def test_layout_faults(self):
        layers = dtfixtures.TWO[:2] + [dtfixtures.path("layout_bad.overlay")]
        code, err = self.run_cli(*layers)
        self.assertEqual(code, cli.EXIT_RESOLVE)
        self.assertEqual(err.count("KB-DT-CAP-003"), 4)
        self.assertEqual(err.count("KB-DT-CAP-004"), 1)
        self.assertIn("layout_bad.overlay:8: error KB-DT-CAP-003", err)
        self.assertIn("layout_bad.overlay:15: error KB-DT-CAP-004 [/memory@3001f000]", err)

    def test_fixture_partitions_reach_the_header(self):
        dt = dtload.load(dtfixtures.TWO)
        recs, errors = dtcaps.partition_records(dt)
        self.assertEqual(errors, [])
        self.assertEqual([p["ident"] for p in recs], ["kPartKbBoot", "kPartParams", "kPartSlotA", "kPartSlotB"])
        self.assertTrue(os.path.exists(dtfixtures.path("layout_bad.overlay")))


if __name__ == "__main__":
    unittest.main()
