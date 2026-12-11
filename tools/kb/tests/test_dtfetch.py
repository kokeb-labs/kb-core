# `kb dt fetch` (kb.dtfetch): the pin, the path list, the git commands, and a whole fetch from a local repository
# standing in for Zephyr (no network): tag at the pinned commit, a moved tag refused, missing paths, the lock, verify.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.dtfetch."""

import json
import os
import shutil
import subprocess
import tempfile
import unittest

from kb import cli, dtfetch
from kb.yamlio import InputError

from . import gitfixture


class PureTest(unittest.TestCase):
    def test_pin_from_vendor_record(self):
        p = dtfetch.current_pin()
        self.assertEqual(p["repository"], "https://github.com/zephyrproject-rtos/zephyr")
        self.assertEqual(p["tag"], "v4.5.0")
        self.assertRegex(p["commit"], r"^[0-9a-f]{40}$")

    def test_pin_refuses_incomplete(self):
        for rec in ({}, {"repository": "r", "tag": "t"}, {"repository": "r", "tag": "", "commit": "c"}, []):
            with self.subTest(rec=rec), self.assertRaises(InputError):
                dtfetch.pin(rec)

    def test_parse_paths(self):
        self.assertEqual(dtfetch.parse_paths("# c\n\ndts/common\n  include/x.h  \n"), ["dts/common", "include/x.h"])
        for bad in ("/abs", "a/../b", "-flag", "a//b", "# only\n"):
            with self.subTest(bad=bad), self.assertRaises(InputError):
                dtfetch.parse_paths(bad)

    def test_shipped_path_list(self):
        with open(dtfetch.PATHS_FILE, encoding="utf-8") as fh:
            paths = dtfetch.parse_paths(fh.read())
        self.assertIn("dts/arm/st/h7", paths)
        self.assertIn("include/zephyr/dt-bindings", paths)

    def test_commands(self):
        c = dtfetch.clone_command("u", "v1", "d")
        for f in ("--depth", "--filter=blob:none", "--sparse", "core.hooksPath=/dev/null"):
            self.assertIn(f, c)
        self.assertEqual(c[-4:], ["v1", "--", "u", "d"])
        self.assertEqual(dtfetch.sparse_command("d", ["a"])[-2:], ["--", "a"])
        self.assertEqual(dtfetch.head_command("d")[-2:], ["rev-parse", "HEAD"])

    def test_path_problems(self):
        lock = {"paths": ["a", "b"]}
        self.assertEqual(dtfetch.path_problems(lock, ["a", "b"]), [])
        got = dtfetch.path_problems(lock, ["a", "c"])
        self.assertEqual(len(got), 1)
        for part in ("only in the lock: b", "only in the list: c", "kb dt fetch <new folder>"):
            self.assertIn(part, got[0])
        self.assertEqual(len(dtfetch.path_problems({}, ["a"])), 1)

    def test_file_hashes_refuse_a_symbolic_link(self):
        with tempfile.TemporaryDirectory() as tmp:
            os.makedirs(os.path.join(tmp, "d"))
            with open(os.path.join(tmp, "target"), "w", encoding="utf-8") as fh:
                fh.write("x")
            os.symlink(os.path.join(tmp, "target"), os.path.join(tmp, "d", "link"))
            with self.assertRaises(InputError) as ctx:
                dtfetch.file_hashes(tmp, ["d"])
            self.assertIn("symbolic link", str(ctx.exception))

    def test_lock_problems(self):
        pin = {"repository": "r", "tag": "t", "commit": "c"}
        lock = dtfetch.lock_doc(pin, ["a"], {"a/x": "1", "a/y": "2"}, [])
        self.assertEqual(dtfetch.lock_problems(lock, {"a/x": "1", "a/y": "2"}, pin), [])
        got = dtfetch.lock_problems(lock, {"a/x": "9", "a/z": "3"}, dict(pin, commit="d"))
        self.assertEqual(got, ["lock commit c differs from the pin d", "a/x: changed", "a/y: missing",
                               "a/z: not in the lock"])


PATHS = ["dts/common", "dts/absent"]


@unittest.skipUnless(shutil.which("git"), "git is needed")
class FetchTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        up = os.path.join(self.tmp.name, "zephyr")
        os.makedirs(os.path.join(up, "dts", "common"))
        os.makedirs(os.path.join(up, "dts", "other"))
        with open(os.path.join(up, "dts", "common", "a.dtsi"), "w", encoding="utf-8") as fh:
            fh.write("/ { };\n")
        with open(os.path.join(up, "dts", "other", "b.dtsi"), "w", encoding="utf-8") as fh:
            fh.write("/ { };\n")
        gitfixture.git(up, "init", "-q", "-b", "main")
        gitfixture.git(up, "add", "-A")
        gitfixture.git(up, "commit", "-q", "-m", "one")
        gitfixture.git(up, "tag", "-a", "v9.9.9", "-m", "v9.9.9")
        self.commit = gitfixture.git(up, "rev-list", "-n", "1", "v9.9.9")
        self.pin = {"repository": "file://" + up, "tag": "v9.9.9", "commit": self.commit}
        self.dest = os.path.join(self.tmp.name, "out")

    def test_fetch_and_verify(self):
        lock = dtfetch.fetch(self.dest, self.pin, ["dts/common", "dts/absent"])
        self.assertEqual(lock["commit"], self.commit)
        self.assertEqual(lock["missing"], ["dts/absent"])
        self.assertEqual(list(lock["files"]), ["dts/common/a.dtsi"])
        self.assertFalse(os.path.exists(os.path.join(self.dest, "dts", "other", "b.dtsi")))
        with open(os.path.join(self.dest, dtfetch.LOCK_NAME), encoding="utf-8") as fh:
            self.assertEqual(json.load(fh), lock)
        self.assertEqual(dtfetch.verify(self.dest, self.pin, PATHS), [])
        with open(os.path.join(self.dest, "dts", "common", "a.dtsi"), "a", encoding="utf-8") as fh:
            fh.write("/* edited */\n")
        self.assertEqual(dtfetch.verify(self.dest, self.pin, PATHS), ["dts/common/a.dtsi: changed"])

    def test_verify_fails_when_the_path_list_changed_since_the_fetch(self):
        dtfetch.fetch(self.dest, self.pin, ["dts/common", "dts/absent"])
        got = dtfetch.verify(self.dest, self.pin, ["dts/common", "dts/absent", "dts/other"])
        self.assertEqual(len(got), 1)
        self.assertIn("only in the list: dts/other", got[0])
        self.assertIn("kb dt fetch", got[0])
        self.assertEqual(cli.main(["dt", "fetch", "--verify", self.dest]), cli.EXIT_RESOLVE)

    def test_moved_tag_refused(self):
        with self.assertRaises(InputError) as ctx:
            dtfetch.fetch(self.dest, dict(self.pin, commit="0" * 40), ["dts/common"])
        self.assertIn("refused", str(ctx.exception))
        self.assertFalse(os.path.exists(self.dest), "the refused clone is removed")

    def test_non_empty_folder_refused(self):
        os.makedirs(self.dest)
        with open(os.path.join(self.dest, "x"), "w", encoding="utf-8") as fh:
            fh.write("x")
        with self.assertRaises(InputError) as ctx:
            dtfetch.fetch(self.dest, self.pin, ["dts/common"])
        self.assertIn("is not empty", str(ctx.exception))
        self.assertTrue(os.path.exists(os.path.join(self.dest, "x")))

    def test_folder_that_is_a_file_is_input_error(self):
        with open(self.dest, "w", encoding="utf-8") as fh:
            fh.write("x")
        with self.assertRaises(InputError) as ctx:
            dtfetch.fetch(self.dest, self.pin, ["dts/common"])
        self.assertIn("is a file", str(ctx.exception))
        self.assertEqual(cli.main(["dt", "fetch", self.dest]), cli.EXIT_USAGE)

    def test_folder_inside_the_repository_refused(self):
        # A fresh name under the repository root: nothing there from an earlier run can make this pass.
        inside = os.path.join(dtfetch.ROOT, "build", "kb-dt-fetch-guard-" + os.path.basename(self.tmp.name))
        self.assertFalse(os.path.exists(inside))
        with self.assertRaises(InputError) as ctx:
            dtfetch.fetch(inside, self.pin, ["dts/common"])
        self.assertIn("inside the kb-core repository", str(ctx.exception))
        self.assertFalse(os.path.exists(inside))

    def test_folder_inside_the_repository_by_a_symbolic_link_refused(self):
        link = os.path.join(self.tmp.name, "link")
        os.symlink(dtfetch.ROOT, link)
        name = "kb-dt-fetch-guard-" + os.path.basename(self.tmp.name)
        real = os.path.join(dtfetch.ROOT, "build", name)
        self.assertFalse(os.path.exists(real))
        with self.assertRaises(InputError) as ctx:
            dtfetch.fetch(os.path.join(link, "build", name), self.pin, ["dts/common"])
        self.assertIn("inside the kb-core repository", str(ctx.exception))
        self.assertFalse(os.path.exists(real))

    def test_git_that_runs_too_long_is_stopped(self):
        original = dtfetch.subprocess.run

        def slow(cmd, **kw):
            raise subprocess.TimeoutExpired(cmd, kw["timeout"])

        dtfetch.subprocess.run = slow
        try:
            with self.assertRaises(InputError) as ctx:
                dtfetch.fetch(self.dest, self.pin, ["dts/common"])
        finally:
            dtfetch.subprocess.run = original
        self.assertIn("took longer than", str(ctx.exception))

    def test_unknown_tag_is_input_error(self):
        with self.assertRaises(InputError):
            dtfetch.fetch(self.dest, dict(self.pin, tag="v0.0.0"), ["dts/common"])

    def test_verify_without_lock(self):
        with self.assertRaises(InputError):
            dtfetch.verify(self.tmp.name, self.pin)

    def test_cli_verify_exit_codes(self):
        dtfetch.fetch(self.dest, self.pin, ["dts/common"])
        self.assertEqual(cli.main(["dt", "fetch", "--verify", self.dest]), cli.EXIT_RESOLVE)  # the real pin differs
        self.assertEqual(cli.main(["dt", "fetch", "--verify", self.tmp.name]), cli.EXIT_USAGE)


if __name__ == "__main__":
    unittest.main()
