# `kb export --archive`: reproducible source archive and manifest, read from the pinned commits.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Tests of kb.export on throw-away git repositories."""

import gzip
import hashlib
import io
import json
import os
import shutil
import tarfile
import tempfile
import unittest

from kb import export, lock2

from .gitfixture import git
from .test_sbom2 import golden_lock, run


def make_source(path, files, link=None):
    os.makedirs(path, exist_ok=True)
    git(path, "init", "-q", "-b", "main")
    for name, text in files.items():
        full = os.path.join(path, name)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "w", encoding="utf-8", newline="\n") as fh:
            fh.write(text)
    if "run.sh" in files:
        os.chmod(os.path.join(path, "run.sh"), 0o755)
    if link:
        os.symlink(link, os.path.join(path, "latest"))
    git(path, "add", "-A")
    git(path, "commit", "-q", "-m", "x")
    return git(path, "rev-parse", "HEAD")


def build_hal(top):
    """A HAL checkout under ``top`` where every source of the golden lock is a git repository; returns its lock."""
    lock = golden_lock()
    lock["kb_core"]["commit"] = make_source(os.path.join(top, lock["kb_core"]["path"]),
                                            {"README.md": "kb-core\n", "run.sh": "#!/bin/sh\n", "src/a.hpp": "// a\n"},
                                            link="README.md")
    lock["board"]["commit"] = make_source(os.path.join(top, lock["board"]["path"]), {"boards/demo.dts": "/ {};\n"})
    for drv in lock["drivers"]:
        drv["commit"] = make_source(os.path.join(top, drv["path"]), {"include/x.hpp": drv["name"] + "\n"})
    for port in lock["ports"]:
        port["commit"] = make_source(os.path.join(top, port["path"]), {"port.cpp": "// port\n"})
    lock["kb_boot"]["commit"] = make_source(os.path.join(top, lock["kb_boot"]["path"]), {"boot.cpp": "// boot\n"})
    lock["rtos"]["commit"] = make_source(os.path.join(top, lock["kb_core"]["path"], "third_party", "threadx"),
                                         {"common/tx.c": "/* tx */\n"})
    git(top, "init", "-q", "-b", "main")
    return lock


class ExportTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.top = os.path.join(self.tmp, "hal")
        self.lock = build_hal(self.top)

    def out(self, name):
        return os.path.join(self.tmp, name)

    def test_archive_and_manifest(self):
        result, findings = export.export(self.lock, self.top, self.out("a"))
        self.assertEqual(findings, [])
        self.assertTrue(result["archive"].endswith("demo-sources.tar.gz"))
        with open(result["manifest"], encoding="utf-8") as fh:
            man = json.load(fh)
        with open(result["archive"], "rb") as fh:
            blob = fh.read()
        self.assertEqual(man["archive"]["sha256"], hashlib.sha256(blob).hexdigest())
        self.assertEqual(man["archive"]["tar_sha256"], hashlib.sha256(gzip.decompress(blob)).hexdigest())
        with tarfile.open(fileobj=io.BytesIO(blob)) as tar:
            members = {m.name: m for m in tar.getmembers()}
            names = [m.name for m in tar.getmembers()]
            self.assertEqual(names, sorted(names))
            self.assertTrue(all(m.mtime == 0 and m.uid == 0 and m.gid == 0 and m.uname == "" for m in members.values()))
            self.assertFalse([n for n in names if "/.git/" in n or n.endswith("/.git")])
            root = "demo-sources/"
            self.assertIn(root + "firmware/kb-core/src/a.hpp", members)
            self.assertIn(root + "firmware/kb-core/third_party/threadx/common/tx.c", members)
            self.assertIn(root + "firmware/kb-core/components/drivers/driver-tmc9660/include/x.hpp", members)
            self.assertIn(root + "kb-image.lock.yml", members)
            self.assertEqual(members[root + "firmware/kb-core/run.sh"].mode, 0o755)
            self.assertEqual(members[root + "firmware/kb-core/src/a.hpp"].mode, 0o644)
            self.assertTrue(members[root + "firmware/kb-core/latest"].issym())
            inner = json.load(tar.extractfile(members[root + export.INNER_MANIFEST]))
            for entry in man["files"]:
                member = members[root + entry["path"]]
                if entry["type"] != "symlink":
                    self.assertEqual(hashlib.sha256(tar.extractfile(member).read()).hexdigest(), entry["sha256"])
        self.assertNotIn("archive", inner)
        self.assertEqual({k: v for k, v in man.items() if k != "archive"}, inner)
        self.assertEqual([f["path"] for f in man["files"]], sorted(f["path"] for f in man["files"]))
        self.assertEqual([s["commit"] for s in man["sources"]][0], self.lock["kb_core"]["commit"])
        self.assertEqual(sum(s["files"] for s in man["sources"]) + 1, len(man["files"]))
        self.assertEqual(man["lock_sha256"], hashlib.sha256(lock2.lock_text(self.lock).encode()).hexdigest())

    def test_same_bytes_from_another_folder_and_with_local_changes(self):
        a, _ = export.export(self.lock, self.top, self.out("a"))
        with open(os.path.join(self.top, "firmware/kb-core/src/a.hpp"), "w", encoding="utf-8") as fh:
            fh.write("// edited, uncommitted\n")
        with open(os.path.join(self.top, "firmware/kb-core/untracked.txt"), "w", encoding="utf-8") as fh:
            fh.write("x\n")
        other = self.out("b/c.tar.gz")
        b, _ = export.export(self.lock, self.top, other)
        self.assertEqual(a["sha256"], b["sha256"])
        self.assertEqual(b["manifest"], self.out("b/c.manifest.json"))
        with open(a["archive"], "rb") as fa, open(b["archive"], "rb") as fb:
            self.assertEqual(fa.read(), fb.read())

    def test_a_source_that_is_not_there(self):
        shutil.rmtree(os.path.join(self.top, "firmware/ports/port-stm32"))
        self.lock["drivers"][0]["commit"] = "0" * 40   # a commit the checkout does not have
        result, findings = export.export(self.lock, self.top, self.out("a"))
        self.assertIsNone(result)
        self.assertEqual(sorted(f["subject"] for f in findings),
                         ["firmware/kb-core/components/drivers/driver-pcal9555", "firmware/ports/port-stm32"])
        self.assertEqual({f["code"] for f in findings}, {"KB-EXP-001"})
        self.assertFalse(os.path.exists(self.out("a")))

    def test_a_driver_that_is_not_kb_cores_pin_is_refused(self):
        pins = [{"name": d["name"], "repo": d["repo"], "tag": d["tag"], "commit": d["commit"]} for d in self.lock["drivers"]]
        pins[0]["commit"] = "9" * 40
        text = "drivers:\n" + "".join(
            f"  - {{name: {p['name']}, repo: {p['repo']}, tag: {p['tag']}, commit: '{p['commit']}'}}\n" for p in pins)
        path = os.path.join(self.top, "firmware/kb-core/components/drivers/drivers.lock.yml")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(text)
        git(os.path.join(self.top, "firmware/kb-core"), "add", "-A")
        git(os.path.join(self.top, "firmware/kb-core"), "commit", "-q", "-m", "pins")
        self.lock["kb_core"]["commit"] = git(os.path.join(self.top, "firmware/kb-core"), "rev-parse", "HEAD")
        result, findings = export.export(self.lock, self.top, self.out("a"))
        self.assertIsNone(result)
        self.assertEqual([(f["code"], f["subject"]) for f in findings], [("KB-EXP-002", "drivers.pcal9555")])
        self.assertFalse(os.path.exists(self.out("a")))

    def test_paths_for(self):
        self.assertEqual(export.paths_for("x/y.tar.gz", "demo"), ("x/y.tar.gz", "x/y.manifest.json"))
        self.assertEqual(export.paths_for("x/y.tgz", "demo"), ("x/y.tgz", "x/y.manifest.json"))
        self.assertEqual(export.paths_for("x", "demo"), ("x/demo-sources.tar.gz", "x/demo-sources.manifest.json"))

    def test_command(self):
        lock_path = os.path.join(self.top, "firmware", "boards", "demo", "kb-image.lock.yml")
        os.makedirs(os.path.dirname(lock_path))
        with open(lock_path, "w", encoding="utf-8") as fh:
            fh.write(lock2.lock_text(self.lock))
        code, text, _ = run("export", lock_path, "--archive", self.out("cmd"))
        self.assertEqual(code, 0)
        self.assertIn("files in", text)
        self.assertTrue(os.path.isfile(self.out("cmd/demo-sources.tar.gz")))
        shutil.rmtree(os.path.join(self.top, "firmware/kb-boot"))
        code, _, err = run("export", lock_path, "--archive", self.out("cmd2"))
        self.assertEqual(code, 1)
        self.assertIn("KB-EXP-001", err)
        self.assertEqual(run("export", os.path.join(self.tmp, "none.yml"), "--archive", self.out("x"))[0], 2)


if __name__ == "__main__":
    unittest.main()
