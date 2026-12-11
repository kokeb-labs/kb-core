# The merge of devicetree layers (kb.dtload): header handling, line markers, preprocessor flags and errors.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.dtload."""

import os
import tempfile
import unittest

from kb import dtload
from kb.yamlio import InputError

from . import dtfixtures


class PureStepsTest(unittest.TestCase):
    def test_blank_header_keeps_length_and_lines(self):
        text = "/dts-v1/;\n/ { };\n/dts-v1/ ;\n"
        out = dtload.blank_header(text)
        self.assertEqual(len(out), len(text))
        self.assertEqual(out.count("\n"), text.count("\n"))
        self.assertNotIn("dts-v1", out)
        self.assertIn("/ { };", out)

    def test_blank_header_leaves_other_text(self):
        self.assertEqual(dtload.blank_header("/ { a = <1>; };"), "/ { a = <1>; };")

    def test_layer_text_names_the_real_file_first(self):
        out = dtload.layer_text("boards/b.dts", "/dts-v1/;\n/ { };\n")
        self.assertTrue(out.startswith('#line 1 "boards/b.dts"\n'))
        self.assertNotIn("dts-v1", out)

    def test_layer_text_quotes_the_path(self):
        out = dtload.layer_text('a "b"\\c.dts', "/ { };\n")
        self.assertTrue(out.startswith('#line 1 "a \\"b\\"\\\\c.dts"\n'), out)
        with self.assertRaises(InputError):
            dtload.layer_text("a\nb.dts", "/ { };\n")

    def test_top_text_states_the_header_once_then_layers_in_order(self):
        out = dtload.top_text(["/t/a.dtsi", "/t/b.dts"])
        self.assertEqual(out, '/dts-v1/;\n/ { };\n#include "/t/a.dtsi"\n#include "/t/b.dts"\n')

    def test_include_flags_layer_folders_first_without_repeats(self):
        flags = dtload.include_flags(["/x/soc.dtsi", "/y/b.dts", "/x/o.overlay"], ["/inc", "/x"])
        self.assertEqual(flags, ["-I/x", "-I/y", "-I/inc"])

    def test_cpp_command_has_the_zephyr_flags_without_p(self):
        cmd = dtload.cpp_command("cc", "top.dts", "out.dts", ["-I/x"])
        self.assertEqual(cmd[0], "cc")
        for f in ("-E", "-nostdinc", "-undef", "-D__DTS__", "assembler-with-cpp"):
            self.assertIn(f, cmd)
        self.assertNotIn("-P", cmd)
        self.assertEqual(cmd[-3:], ["-o", "out.dts", "top.dts"])
        self.assertIn("-I/x", cmd)

    def test_find_cpp_refuses_when_none_is_found(self):
        old = os.environ.get("PATH")
        os.environ["PATH"] = ""
        try:
            with self.assertRaises(InputError):
                dtload.find_cpp("no-such-compiler-kb")
        finally:
            os.environ["PATH"] = old or ""

    def test_load_needs_a_layer(self):
        with self.assertRaises(InputError):
            dtload.load([])


@unittest.skipUnless(dtfixtures.have_cpp(), "a C preprocessor is needed")
class LoadTest(unittest.TestCase):
    def test_layers_merge_in_order_with_macros(self):
        dt = dtfixtures.one()
        twai = dt.label2node["twai0"]
        self.assertEqual(twai.props["status"].to_string(), "okay")
        self.assertEqual(twai.props["kb,owner"].to_string(), "app")

    def test_a_layer_with_a_quote_in_its_path_loads(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = os.path.join(tmp, 'a"b.dts')
            with open(path, "w", encoding="utf-8") as fh:
                fh.write("/ { n { }; };\n")
            dt = dtload.load([path])
        self.assertIn("n", dt.root.nodes)

    def test_nodes_and_properties_keep_their_source_file_and_line(self):
        dt = dtfixtures.one()
        twai = dt.label2node["twai0"]
        self.assertEqual(os.path.basename(twai.filename), "esp32c6_part.dtsi")
        owner = twai.props["kb,owner"]
        self.assertEqual(os.path.basename(owner.filename), "one_domain.dts")
        self.assertEqual(owner.lineno, 20)

    def test_later_layer_wins(self):
        dt = dtfixtures.two()
        self.assertEqual(dt.label2node["fdcan1"].props["status"].to_string(), "okay")
        self.assertIn("HANDOFF", [n.props["kb,region-name"].to_string() for n in dt.root.nodes.values()
                                  if "kb,region-name" in n.props])

    def test_missing_layer(self):
        with self.assertRaises(InputError) as ctx:
            dtload.load([dtfixtures.path("absent.dts")])
        self.assertIn("absent.dts", str(ctx.exception))

    def _load_text(self, text):
        with tempfile.TemporaryDirectory() as tmp:
            p = os.path.join(tmp, "b.dts")
            with open(p, "w", encoding="utf-8") as fh:
                fh.write(text)
            return dtload.load([p])

    def test_parse_error_is_input_error(self):
        with self.assertRaises(InputError):
            self._load_text("/dts-v1/;\n/ { a = <1> };\n")

    def test_unknown_label_is_input_error(self):
        with self.assertRaises(InputError):
            self._load_text("/dts-v1/;\n&nowhere { };\n")

    def test_preprocessor_error_is_input_error(self):
        with self.assertRaises(InputError) as ctx:
            self._load_text('/dts-v1/;\n#include "missing.h"\n')
        self.assertIn("preprocessor", str(ctx.exception))
        self.assertIn("missing.h", str(ctx.exception))
        self.assertNotIn("b'", str(ctx.exception))


if __name__ == "__main__":
    unittest.main()
