# The schema-2 image lock: shape and rules (pure), the golden lock, and fetch and verify on real git repositories.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.image2, kb.lock2, kb.kbtree and kb.imagecmd."""

import copy
import os
import shutil
import tempfile
import unittest
from unittest import mock

from kb import cli, emit, imagecmd, kbtree, lock2, yamlio

from . import common, gitfixture

GOLDEN = os.path.join(os.path.dirname(os.path.abspath(__file__)), "golden")
KB_COMMIT = "a" * 40
FACTS = {
    "commit": KB_COMMIT, "tag": "v0.1.0-rc.4", "version": "0.1.0-rc.4",
    "drivers": [
        {"name": "tmc9660", "repo": "kokeb-labs-drivers/driver-tmc9660", "tag": "v0.1.0-rc.3", "commit": "1" * 40, "kind": "rc"},
        {"name": "pcal9555", "repo": "kokeb-labs-drivers/driver-pcal9555", "tag": "v0.1.0", "commit": "2" * 40, "kind": "release"},
        {"name": "ntc_thermistor", "repo": "kokeb-labs-drivers/driver-ntc-thermistor", "tag": "v0.1.0-rc.1", "commit": "3" * 40,
         "kind": "rc"},
    ],
    "third_party": {"threadx": "4" * 40, "canopennode": "5" * 40},
}


def image():
    return yamlio.load(os.path.join(GOLDEN, "image-v2.yml"))


def codes(result):
    return [e["code"] for e in result["errors"]]


class LockRulesTest(unittest.TestCase):
    def test_golden_lock_and_cmake(self):
        res = lock2.build(image(), FACTS, "f" * 64)
        self.assertTrue(res["ok"], res["errors"])
        for name, text in (("image-v2.lock.yml", lock2.lock_text(res["lock"])),
                           ("image-v2.kb_image.cmake", lock2.cmake_text(res["lock"]))):
            with open(os.path.join(GOLDEN, name), encoding="utf-8") as fh:
                self.assertEqual(fh.read(), text, name)

    def test_drivers_come_from_kb_cores_own_pins(self):
        lock = lock2.build(image(), FACTS)["lock"]
        got = [(d["name"], d["version"], d["commit"]) for d in lock["drivers"]]
        self.assertEqual(got, [("pcal9555", "0.1.0", "2" * 40), ("tmc9660", "0.1.0-rc.3", "1" * 40)])
        self.assertEqual(lock["drivers"][0]["path"], "firmware/kb-core/components/drivers/driver-pcal9555")

    def test_records_every_pin(self):
        lock = lock2.build(image(), FACTS)["lock"]
        self.assertEqual(lock["kb_core"]["commit"], KB_COMMIT)
        self.assertEqual(lock["kb_core"]["version"], "0.1.0-rc.4")
        self.assertEqual(lock["rtos"]["commit"], "4" * 40)
        self.assertRegex(lock["rtos"]["version"], r"^v\d")
        self.assertEqual(lock["sdk"], {"name": "stm32cube-h7", "version": "v1.11.2"})
        self.assertEqual(lock["toolchain"], "arm-none-eabi-gcc-13.2.1")
        self.assertEqual(lock["kb_boot"]["commit"], "d" * 40)
        self.assertEqual(lock["ports"][0]["path"], "firmware/ports/port-stm32")
        self.assertEqual(lock["catalog"], {"sha256": None})

    def test_output_does_not_depend_on_input_order_or_the_clock(self):
        other = image()
        other["drivers"] = ["pcal9555", "tmc9660"]
        other["config"] = {"ship": False, "compressor_drive": "runtime-detect"}
        facts = copy.deepcopy(FACTS)
        facts["drivers"].reverse()
        self.assertEqual(lock2.lock_text(lock2.build(image(), FACTS)["lock"]),
                         lock2.lock_text(lock2.build(other, facts)["lock"]))

    def test_the_checkout_must_be_at_the_images_commit(self):
        res = lock2.build(image(), dict(FACTS, commit="9" * 40))
        self.assertEqual(codes(res), ["KB-IMG-010"])
        self.assertIsNone(res["lock"])

    def test_unknown_and_repeated_drivers(self):
        img = image()
        img["drivers"] = ["pcal9555", "pcal9555", "nosuch"]
        self.assertEqual(codes(lock2.build(img, FACTS)), ["KB-IMG-011", "KB-IMG-012"])

    def test_placeholders_and_unknown_fields_are_refused(self):
        for mutate, code in ((lambda i: i["board"].update(version="TODO"), "KB-IMG-003"),
                             (lambda i: i["kb_core"].update(commit="3237f1e"), "KB-IMG-003"),
                             (lambda i: i.update(shield=[]), "KB-IMG-002"),
                             (lambda i: i.update(schema=1), "KB-IMG-001"),
                             (lambda i: i["board"].pop("commit"), "KB-IMG-003"),
                             (lambda i: i.update(toolchain="GCC 13"), "KB-IMG-001")):
            img = image()
            mutate(img)
            self.assertIn(code, codes(lock2.build(img, FACTS)), code)

    def test_rc_is_warned(self):
        res = lock2.build(image(), FACTS)
        self.assertEqual([w["code"] for w in res["warnings"]], ["KB-IMG-W01"])
        self.assertEqual(lock2.build(image(), dict(FACTS, tag="v0.1.0", version="0.1.0"))["warnings"], [])


FILE_PROTOCOL = {"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "protocol.file.allow", "GIT_CONFIG_VALUE_0": "always"}


@unittest.skipUnless(shutil.which("git"), "git is needed")
class GitTest(unittest.TestCase):
    """A HAL repository with firmware/kb-core (a nested driver in it) and a BSP, all local repositories."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        for env in (os.environ, gitfixture.ENV):   # local repositories stand in for GitHub
            patcher = mock.patch.dict(env, FILE_PROTOCOL)
            patcher.start()
            self.addCleanup(patcher.stop)
        root = self.tmp.name
        self.drv = gitfixture.driver_repo(os.path.join(root, "driver-chip"), "chip", [("v0.1.0", "0.1.0", "[i2c]")])
        self.drv_commit = gitfixture.git(self.drv, "rev-parse", "HEAD")
        self.bsp = gitfixture.driver_repo(os.path.join(root, "bsp-demo"), "bsp", [("v0.2.0", "0.2.0", "[i2c]")])
        self.bsp_commit = gitfixture.git(self.bsp, "rev-parse", "HEAD")
        kb = os.path.join(root, "kb-core")
        os.makedirs(os.path.join(kb, "cmake"))
        os.makedirs(os.path.join(kb, "tools", "layout"))
        shutil.copy(os.path.join(common.ROOT, "tools", "layout", "paths.yml"), os.path.join(kb, "tools", "layout"))
        with open(os.path.join(kb, "cmake", "kb_version.cmake"), "w", encoding="utf-8") as fh:
            fh.write("set(KB_VERSION_MAJOR 0)\nset(KB_VERSION_MINOR 1)\nset(KB_VERSION_PATCH 0)\n")
        gitfixture.git(kb, "init", "-q", "-b", "main")
        gitfixture.git(kb, "submodule", "add", "-q", self.drv, "components/drivers/driver-chip")
        os.makedirs(os.path.join(kb, "components", "drivers"), exist_ok=True)
        with open(os.path.join(kb, "components", "drivers", "drivers.lock.yml"), "w", encoding="utf-8") as fh:
            fh.write(f"drivers:\n  - name: chip\n    repo: kokeb-labs-drivers/driver-chip\n    tag: v0.1.0\n"
                     f"    commit: {self.drv_commit}\n    kind: release\n")
        gitfixture.git(kb, "add", "-A")
        gitfixture.git(kb, "commit", "-q", "-m", "kb-core")
        gitfixture.git(kb, "tag", "-a", "v0.1.0-rc.1", "-m", "rc")
        self.kb = kb
        self.kb_commit = gitfixture.git(kb, "rev-parse", "HEAD")
        self.hal = os.path.join(root, "hal")
        os.makedirs(os.path.join(self.hal, "firmware", "boards", "demo"))
        gitfixture.git(self.hal, "init", "-q", "-b", "main")
        gitfixture.git(self.hal, "submodule", "add", "-q", kb, "firmware/kb-core")
        gitfixture.git(self.hal, "submodule", "add", "-q", self.bsp, "firmware/bsp/bsp-demo")
        gitfixture.git(os.path.join(self.hal, "firmware", "kb-core"), "submodule", "update", "--init", "-q")
        self.image = os.path.join(self.hal, "firmware", "boards", "demo", "kb-image.yml")
        with open(self.image, "w", encoding="utf-8") as fh:
            fh.write(f"schema: 2\nboard: {{bsp: bsp-demo, version: 0.2.0, commit: {self.bsp_commit}, variant: demo, "
                     f"file: boards/demo.dts}}\nkb_core: {{repository: kokeb-labs/kb-core, commit: {self.kb_commit}}}\n"
                     f"drivers: [chip]\n")
        self.kb_dir = os.path.join(self.hal, "firmware", "kb-core")
        self.folder = os.path.dirname(self.image)

    def resolve_into_board_folder(self):
        res = imagecmd.resolve(self.image, self.kb_dir)
        self.assertTrue(res["ok"], res["errors"])
        for name, text in lock2.files(res["lock"]).items():
            with open(os.path.join(self.folder, name), "w", encoding="utf-8") as fh:
                fh.write(text)
        return res["lock"]

    def verify(self):
        return imagecmd.verify(self.image, self.hal, self.kb_dir)

    def test_facts_read_the_checkout(self):
        facts = kbtree.facts(self.kb_dir)
        self.assertEqual((facts["commit"], facts["tag"], facts["version"]), (self.kb_commit, "v0.1.0-rc.1", "0.1.0-rc.1"))
        self.assertEqual([d["name"] for d in facts["drivers"]], ["chip"])

    def test_verify_passes_on_a_fresh_resolve_and_is_repeatable(self):
        self.resolve_into_board_folder()
        self.assertEqual(self.verify(), [])
        self.assertEqual(self.verify(), [])

    def test_verify_finds_a_missing_stale_or_edited_lock(self):
        self.assertEqual([f["code"] for f in self.verify()], ["KB-IMG-V01"])
        self.resolve_into_board_folder()
        lock_path = os.path.join(self.folder, emit.LOCK_FILE)
        with open(lock_path, encoding="utf-8") as fh:
            text = fh.read()
        with open(lock_path, "w", encoding="utf-8") as fh:
            fh.write(text + " ")
        self.assertEqual([f["code"] for f in self.verify()], ["KB-IMG-V01"])
        os.remove(os.path.join(self.folder, emit.CMAKE_FILE))
        self.assertIn("KB-IMG-V03", [f["code"] for f in self.verify()])

    def test_verify_finds_a_driver_pin_the_gitlink_does_not_back(self):
        pins = os.path.join(self.kb_dir, "components", "drivers", "drivers.lock.yml")
        with open(pins, encoding="utf-8") as fh:
            text = fh.read()
        with open(pins, "w", encoding="utf-8") as fh:
            fh.write(text.replace(self.drv_commit, "e" * 40))
        self.resolve_into_board_folder()
        found = self.verify()
        self.assertEqual([f["code"] for f in found], ["KB-IMG-V02"])
        self.assertEqual(found[0]["subject"], "firmware/kb-core/components/drivers/driver-chip")

    def test_verify_finds_a_driver_that_is_not_kb_cores_pin(self):
        self.resolve_into_board_folder()
        lock_path = os.path.join(self.folder, emit.LOCK_FILE)
        with open(lock_path, encoding="utf-8") as fh:
            lock = yamlio.loads(fh.read(), lock_path)
        lock["drivers"][0].update({"tag": "v0.2.0", "version": "0.2.0", "commit": "e" * 40})
        with open(lock_path, "w", encoding="utf-8") as fh:
            fh.write(lock2.lock_text(lock))
        found = [f for f in self.verify() if f["code"] == "KB-IMG-V06"]
        self.assertEqual([f["subject"] for f in found], ["drivers.chip"])
        self.assertIn("drivers follow kb-core's pins", found[0]["message"])
        self.assertIn("v0.2.0", found[0]["message"])

    def test_verify_finds_kb_core_moved_without_a_new_lock(self):
        self.resolve_into_board_folder()
        gitfixture.git(self.drv, "commit", "-q", "--allow-empty", "-m", "later")
        gitfixture.git(self.kb_dir, "fetch", "-q", "origin")
        gitfixture.git(self.kb_dir, "commit", "-q", "--allow-empty", "-m", "newer kb-core")
        gitfixture.git(self.hal, "add", "firmware/kb-core")
        self.assertEqual([f["code"] for f in self.verify()], ["KB-IMG-010"])

    def test_verify_finds_a_bsp_gitlink_that_differs(self):
        self.resolve_into_board_folder()
        gitfixture.git(self.bsp, "commit", "-q", "--allow-empty", "-m", "later")
        bsp = os.path.join(self.hal, "firmware", "bsp", "bsp-demo")
        gitfixture.git(bsp, "fetch", "-q", "origin")
        gitfixture.git(bsp, "checkout", "-q", "FETCH_HEAD")
        gitfixture.git(self.hal, "add", "firmware/bsp/bsp-demo")
        self.assertEqual([f["subject"] for f in self.verify()], ["firmware/bsp/bsp-demo"])

    def test_verify_refuses_a_branch_pin(self):
        self.resolve_into_board_folder()
        gitfixture.git(self.hal, "config", "-f", ".gitmodules", "submodule.firmware/bsp/bsp-demo.branch", "main")
        self.assertEqual([f["code"] for f in self.verify()], ["KB-IMG-V04"])

    def test_fetch_initialises_only_what_the_lock_lists(self):
        lock = self.resolve_into_board_folder()
        gitfixture.git(self.hal, "add", "-A")
        gitfixture.git(self.hal, "commit", "-q", "-m", "hal")
        clone = os.path.join(self.tmp.name, "clone")
        gitfixture.git(self.tmp.name, "clone", "-q", self.hal, clone)
        self.assertEqual(imagecmd.fetch(lock, clone), [])
        self.assertEqual(gitfixture.git(os.path.join(clone, "firmware", "kb-core", "components", "drivers", "driver-chip"),
                                        "rev-parse", "HEAD"), self.drv_commit)
        self.assertEqual(imagecmd.verify(os.path.join(clone, "firmware", "boards", "demo", "kb-image.yml"), clone,
                                         os.path.join(clone, "firmware", "kb-core")), [])

    def test_fetch_refuses_a_tag_that_moved(self):
        lock = self.resolve_into_board_folder()
        gitfixture.git(self.drv, "commit", "-q", "--allow-empty", "-m", "later")
        gitfixture.git(self.drv, "tag", "-f", "-a", "v0.1.0", "-m", "moved")
        found = imagecmd.fetch(lock, self.hal)
        self.assertEqual([f["code"] for f in found], ["KB-IMG-V02"])
        self.assertIn("moved", found[0]["message"])

    def test_cli_resolve_verify_fetch(self):
        out = os.path.join(self.tmp.name, "out.txt")
        with open(out, "w", encoding="utf-8") as sink, open(os.devnull, "w", encoding="utf-8") as null, \
                mock.patch("sys.stdout", sink), mock.patch("sys.stderr", null):
            self.assertEqual(cli.main(["resolve", self.image, "--kb-core", self.kb_dir, "-o", self.folder]), 0)
            self.assertEqual(cli.main(["verify", self.image, "--kb-core", self.kb_dir]), 0)
            self.assertEqual(cli.main(["fetch", self.image]), 0)
            os.remove(os.path.join(self.folder, emit.LOCK_FILE))
            self.assertEqual(cli.main(["verify", self.image, "--kb-core", self.kb_dir]), 1)


class DriverPinRuleTest(unittest.TestCase):
    """The driver-pin rule: a lock's drivers equal kb-core's drivers.lock.yml (pure)."""

    def lock(self):
        return lock2.build(image(), FACTS)["lock"]

    def test_the_lock_of_a_resolve_follows_the_pins(self):
        self.assertEqual(lock2.driver_pin_findings(self.lock(), FACTS["drivers"]), [])

    def test_a_driver_with_another_tag_or_commit(self):
        lock = self.lock()
        lock["drivers"][0]["commit"] = "9" * 40
        lock["drivers"][1]["tag"] = "v0.1.0-rc.4"
        found = lock2.driver_pin_findings(lock, FACTS["drivers"])
        self.assertEqual([(f["code"], f["subject"]) for f in found],
                         [("KB-IMG-V06", "drivers.pcal9555"), ("KB-IMG-V06", "drivers.tmc9660")])
        self.assertIn("kb-core pins v0.1.0 (" + "2" * 40 + ")", found[0]["message"])

    def test_a_driver_kb_core_does_not_pin_and_an_override(self):
        lock = self.lock()
        lock["drivers"][0]["name"] = "ghost"
        lock["drivers"][1]["source"] = "hal"
        found = lock2.driver_pin_findings(lock, FACTS["drivers"], "KB-EXP-002")
        self.assertEqual([f["code"] for f in found], ["KB-EXP-002", "KB-EXP-002"])
        self.assertIn("not pinned by kb-core", found[0]["message"])
        self.assertIn("comes from 'hal'", found[1]["message"])


class FirmwareLayoutTest(unittest.TestCase):
    """`--layout firmware` for a schema-1 lock: kb-core is the existing submodule, the rest sits under firmware/."""

    LOCK = {"image": "x", "kb_core": {"version": "0.4.0", "repo": "kokeb-labs/kb-core", "tag": "v0.4.0", "commit": "a" * 40},
            "ports": [{"name": "esp32", "in_tree": False, "repo": "kokeb-labs/port-esp32", "version": "0.1.0",
                       "tag": "v0.1.0", "commit": "b" * 40}],
            "drivers": [{"name": "chip", "version": "0.1.0", "repo": "kokeb-labs-drivers/driver-chip",
                         "folder": "driver-chip", "tag": "v0.1.0", "commit": "c" * 40}],
            "mcu": {"family": "esp32", "target": "esp32c6"}, "rtos": "freertos", "parts": ["utils"],
            "cmake": {"KB_MCU": "ESP32", "KB_RTOS": "FREERTOS", "KB_PARTS": "utils"}}

    def test_paths(self):
        paths = [p["path"] for p in emit.layout(self.LOCK, emit.FIRMWARE)]
        self.assertEqual(paths, ["firmware/kb-core", "firmware/ports/port-esp32", "firmware/drivers/driver-chip"])

    def test_kb_core_is_checked_not_added(self):
        text = emit.fetch_text(self.LOCK, emit.FIRMWARE)
        self.assertIn(f"existing 'firmware/kb-core' '{'a' * 40}'", text)
        self.assertNotIn("pin 'firmware/kb-core'", text)
        self.assertIn("pin 'firmware/drivers/driver-chip'", text)

    def test_default_layout_is_unchanged(self):
        self.assertEqual(emit.fetch_text(self.LOCK), emit.fetch_text(self.LOCK, emit.EXTERNAL))
        self.assertNotIn("existing", emit.fetch_text(self.LOCK))
        self.assertIn("external/drivers/driver-chip", emit.cmake_text(self.LOCK))
        self.assertIn("firmware/drivers/driver-chip", emit.cmake_text(self.LOCK, emit.FIRMWARE))


if __name__ == "__main__":
    unittest.main()
