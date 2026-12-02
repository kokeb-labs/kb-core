# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""prepush: the manifest agrees with CI, a stale tree is reported with its fix, a smoke failure stops the run."""

import io
import json
import os
import re
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import prepush  # noqa: E402

ROOT = prepush.ROOT


class ManifestTest(unittest.TestCase):
    def test_every_ci_command_is_a_run_line_of_its_workflow(self):
        for chk in prepush.load_manifest():
            if "ci" not in chk:
                continue
            text = (ROOT / chk["ci"]).read_text()
            # A run line may be folded onto its continuation; compare on single-spaced text.
            flat = re.sub(r"\s+", " ", text)
            want = " ".join(a for a in chk["run"] if "{" not in a)
            if "{drivers_root}" in " ".join(chk["run"]):
                want = " ".join(chk["run"][:2])
            self.assertIn(want, flat, f"{chk['id']}: `{want}` is not in {chk['ci']}")

    def test_ids_unique_and_stages_known(self):
        ids = [c["id"] for c in prepush.load_manifest()]
        self.assertEqual(len(ids), len(set(ids)))
        for c in prepush.load_manifest():
            self.assertIn(c["stage"], ("smoke", "full"))
            self.assertTrue(c.get("run") or c.get("builtin"), c["id"])

    def test_every_fix_names_an_existing_tool(self):
        for c in prepush.load_manifest():
            for step in c.get("fix", []):
                for a in step:
                    if a.endswith((".py", ".mjs")):
                        self.assertTrue((ROOT / a).is_file(), f"{c['id']}: {a}")


class EvidenceTest(unittest.TestCase):
    def test_missing_release_evidence_is_stale(self):
        with tempfile.TemporaryDirectory() as d:
            ev = Path(d) / "configurator" / "data" / "evidence"
            ev.mkdir(parents=True)
            (ev / "0.1.0-rc.1.json").write_text("{}")
            with mock.patch.object(prepush, "release_tags", return_value=["0.1.0-rc.1", "0.1.0-rc.2"]):
                ok, msg = prepush.check_evidence_releases(Path(d))
            self.assertFalse(ok)
            self.assertIn("0.1.0-rc.2", msg)
            self.assertNotIn("for 0.1.0-rc.1", msg)

    def test_all_present(self):
        with tempfile.TemporaryDirectory() as d:
            ev = Path(d) / "configurator" / "data" / "evidence"
            ev.mkdir(parents=True)
            (ev / "0.1.0.json").write_text("{}")
            with mock.patch.object(prepush, "release_tags", return_value=["0.1.0"]):
                self.assertTrue(prepush.check_evidence_releases(Path(d))[0])


class RunTest(unittest.TestCase):
    def manifest(self, d, checks):
        p = Path(d) / "m.json"
        p.write_text(json.dumps({"schema": "kb-prepush/1", "checks": checks}))
        return str(p)

    def go(self, args):
        out = io.StringIO()
        with redirect_stdout(out):
            code = prepush.main(args)
        return code, out.getvalue()

    def test_smoke_failure_stops_before_full_and_names_the_fix(self):
        with tempfile.TemporaryDirectory() as d:
            m = self.manifest(d, [
                {"id": "a", "stage": "smoke", "run": [sys.executable, "-c", "import sys; sys.exit(1)"],
                 "fix": [["echo", "regen-a"]], "stale": "thing a"},
                {"id": "b", "stage": "full", "run": [sys.executable, "-c", "print('B RAN')"], "stale": "b"}])
            code, out = self.go(["--manifest", m, "--drivers-root", d])
            self.assertEqual(code, 1)
            self.assertIn("fix: echo regen-a", out)
            self.assertNotIn("== full", out)
            self.assertIn("did not run", out)

    def test_clean_run_is_zero_and_reports_skips(self):
        with tempfile.TemporaryDirectory() as d:
            m = self.manifest(d, [
                {"id": "a", "stage": "smoke", "run": [sys.executable, "-c", "pass"], "stale": "a"},
                {"id": "c", "stage": "full", "needs": ["clones"], "run": [sys.executable, "-c", "pass"], "stale": "c"}])
            code, out = self.go(["--manifest", m, "--offline", "--drivers-root", d])
            self.assertEqual(code, 0)
            self.assertIn("NOT CHECKED: c (--offline)", out)

    def test_fix_derives_then_verifies(self):
        with tempfile.TemporaryDirectory() as d:
            flag = Path(d) / "flag"
            m = self.manifest(d, [
                {"id": "a", "stage": "smoke", "stale": "a",
                 "run": [sys.executable, "-c", f"import sys,os; sys.exit(0 if os.path.exists({str(flag)!r}) else 1)"],
                 "fix": [[sys.executable, "-c", f"open({str(flag)!r}, 'w').close()"]]}])
            self.assertEqual(self.go(["--manifest", m, "--smoke", "--drivers-root", d])[0], 1)
            self.assertEqual(self.go(["--manifest", m, "--smoke", "--fix", "--drivers-root", d])[0], 0)

    def test_clone_failure_is_a_failure_not_a_skip(self):
        with tempfile.TemporaryDirectory() as d:
            m = self.manifest(d, [{"id": "c", "stage": "full", "needs": ["clones"],
                                   "run": [sys.executable, "-c", "pass"], "stale": "c"}])
            with mock.patch.object(prepush, "fresh_clones", return_value=(False, "gh not signed in")):
                code, out = self.go(["--manifest", m, "--drivers-root", d])
            self.assertEqual(code, 1)
            self.assertIn("gh not signed in", out)


if __name__ == "__main__":
    unittest.main()
