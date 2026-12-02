# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""The release OpenVEX file: one `fixed` statement per reviewed advisory, valid, deterministic, and honest."""
from __future__ import annotations

import contextlib
import copy
import io
import json
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
RELEASE = HERE.parent
ROOT = RELEASE.parent.parent
sys.path.insert(0, str(RELEASE))

import jsonschema_lite  # noqa: E402
import release_sbom as sbom  # noqa: E402
import release_vex as rv  # noqa: E402

TAG = "v0.1.0-rc.2"
SCHEMA = "openvex-0.2.0.schema.json"


def run(*argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = rv.main(list(map(str, argv)))
    return rc, out.getvalue()


class Vex(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.snapshot = json.loads((ROOT / sbom.SNAPSHOT).read_text())
        cls.aliases = rv.reviewed_aliases(ROOT)
        cls.doc = rv.document(cls.snapshot, cls.aliases, TAG, "2026-12-02T00:00:00Z")

    def reviewed(self):
        return [(c["name"], a) for c in self.snapshot["components"] for a in c["advisories"] if "review" in a]

    def test_valid_against_the_openvex_schema(self):
        self.assertEqual(jsonschema_lite.validate(self.doc, SCHEMA, sbom.SCHEMAS), [])
        self.assertEqual(rv.validate(self.doc), [])
        self.assertEqual(self.doc["@context"], "https://openvex.dev/ns/v0.2.0")

    def test_one_statement_per_reviewed_advisory_and_none_for_open_ones(self):
        reviewed = self.reviewed()
        self.assertGreaterEqual(len(reviewed), 8)
        self.assertEqual(len(self.doc["statements"]), len(reviewed))
        names = {s["vulnerability"]["name"] for s in self.doc["statements"]}
        self.assertEqual(names, {a["id"] for _, a in reviewed})
        open_ids = {a["id"] for c in self.snapshot["components"] for a in c["advisories"] if "review" not in a}
        self.assertFalse(names & open_ids)

    def test_statements_say_fixed_for_the_pinned_version_with_the_source(self):
        by = {s["vulnerability"]["name"]: s for s in self.doc["statements"]}
        s = by["CVE-2026-102709"]
        self.assertEqual(s["status"], "fixed")
        self.assertEqual(s["products"], [{"@id": "pkg:github/eclipse-threadx/threadx@v6.5.2.202603b_rel",
                                          "identifiers": {"purl": "pkg:github/eclipse-threadx/threadx@v6.5.2.202603b_rel"}}])
        self.assertEqual(s["vulnerability"]["aliases"], ["GHSA-ffg5-m7vh-vwrp"])
        self.assertEqual(s["vulnerability"]["@id"], "https://osv.dev/vulnerability/CVE-2026-102709")
        self.assertIn("Source: https://github.com/eclipse-threadx/threadx/security/advisories/GHSA-ffg5-m7vh-vwrp",
                      s["status_notes"])
        self.assertEqual(s["timestamp"], "2026-11-21T00:00:00Z")
        self.assertNotIn("justification", s)

    def test_products_are_components_of_the_sbom(self):
        built = sbom.assemble(self.snapshot, json.loads((ROOT / sbom.LICENCES).read_text())["components"],
                              sbom.driver_licences(ROOT), {"spdx": "MIT", "copyright": "c"}, TAG, "0" * 40,
                              "2026-12-02T00:00:00Z")
        purls = {c["purl"] for c in built["components"]}
        for s in self.doc["statements"]:
            for p in s["products"]:
                self.assertIn(p["identifiers"]["purl"], purls)

    def test_deterministic_and_built_from_the_checkout(self):
        with tempfile.TemporaryDirectory() as t:
            a, b = pathlib.Path(t) / "a", pathlib.Path(t) / "b"
            first = rv.build(ROOT, TAG, "HEAD", a).read_text()
            second = rv.build(ROOT, TAG, "HEAD", b).read_text()
            self.assertEqual(first, second)
            self.assertEqual(rv.build(ROOT, TAG, "HEAD", a).name, "kb-core-0.1.0-rc.2.openvex.json")
            rc, text = run("check", a / "kb-core-0.1.0-rc.2.openvex.json")
            self.assertEqual(rc, 0, text)

    def test_not_affected_without_a_justification_is_refused(self):
        snap = copy.deepcopy(self.snapshot)
        next(a for c in snap["components"] for a in c["advisories"] if "review" in a)["review"]["status"] = "not_affected"
        with self.assertRaises(sbom.SbomError):
            rv.statements(snap, self.aliases)

    def test_no_reviewed_advisory_means_no_file(self):
        snap = copy.deepcopy(self.snapshot)
        for c in snap["components"]:
            for a in c["advisories"]:
                a.pop("review", None)
        self.assertIsNone(rv.document(snap, self.aliases, TAG, "2026-12-02T00:00:00Z"))

    def test_a_stale_snapshot_or_a_bad_tag_stops_the_build(self):
        with self.assertRaises(sbom.SbomError):
            rv.build(ROOT, "0.1.0", "HEAD", pathlib.Path(tempfile.gettempdir()) / "vex-never")
        with self.assertRaises(sbom.SbomError):
            sbom.check_snapshot(self.snapshot, {"threadx": "0" * 40})

    def test_mutations_are_rejected(self):
        for mutate in (lambda d: d.pop("@context"), lambda d: d["statements"][0].update(status="mostly_fine"),
                       lambda d: d["statements"][0].pop("vulnerability"), lambda d: d.update(statements=[]),
                       lambda d: d.update(version=0), lambda d: d["statements"][0]["products"][0].update(identifiers={}),
                       lambda d: d["statements"][0].update(timestamp="2026-11-21")):
            d = copy.deepcopy(self.doc)
            mutate(d)
            self.assertTrue(rv.validate(d), mutate)

    def test_agrees_with_the_jsonschema_package_when_it_is_installed(self):
        try:
            import jsonschema
        except ImportError:
            self.skipTest("the jsonschema package is not installed")
        schema = json.loads((sbom.SCHEMAS / SCHEMA).read_text())
        check = jsonschema.Draft202012Validator(schema)
        self.assertEqual(list(check.iter_errors(self.doc)), [])
        for key in list(self.doc):
            d = copy.deepcopy(self.doc)
            d.pop(key)
            self.assertEqual(not rv.validate(d), not list(check.iter_errors(d)), key)


if __name__ == "__main__":
    unittest.main()
