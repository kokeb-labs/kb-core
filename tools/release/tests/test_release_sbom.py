# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""The release SBOM: content, licences, determinism, the pins check, and the schema validator itself."""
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
import release_sbom as rs  # noqa: E402

TAG = "v0.1.0-rc.2"
SCHEMAS = RELEASE / "schemas"


def run(*argv):
    out = io.StringIO()
    with contextlib.redirect_stdout(out):
        rc = rs.main(list(map(str, argv)))
    return rc, out.getvalue()


class Sbom(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.doc = rs.gather(ROOT, TAG, "HEAD")
        cls.spdx = rs.spdx(cls.doc)
        cls.cdx = rs.cyclonedx(cls.doc)
        cls.snapshot = json.loads((ROOT / rs.SNAPSHOT).read_text())

    def test_both_files_are_valid_against_the_official_schemas(self):
        self.assertEqual(jsonschema_lite.validate(self.spdx, "spdx-2.3.schema.json", SCHEMAS), [])
        self.assertEqual(jsonschema_lite.validate(self.cdx, "bom-1.6.schema.json", SCHEMAS), [])
        self.assertEqual(rs.validate(self.spdx), [])
        self.assertEqual(rs.validate(self.cdx), [])

    def test_every_component_has_a_licence_and_a_purl(self):
        pkgs = self.spdx["packages"]
        self.assertGreaterEqual(len(pkgs), 30)
        for p in pkgs:
            self.assertNotIn(p["licenseDeclared"], ("NOASSERTION", ""), p["name"])
            self.assertEqual(p["licenseConcluded"], p["licenseDeclared"])
            refs = [r for r in p["externalRefs"] if r["referenceType"] == "purl"]
            self.assertEqual(len(refs), 1, p["name"])
            self.assertTrue(refs[0]["referenceLocator"].startswith("pkg:github/"), p["name"])
            self.assertRegex(p["sourceInfo"], r"commit [0-9a-f]{40}")
        for c in [self.cdx["metadata"]["component"], *self.cdx["components"]]:
            self.assertTrue(c["licenses"], c["name"])
            self.assertEqual(c["purl"], c["bom-ref"])

    def test_the_components_are_the_scanned_ones(self):
        want = {c["name"] for c in self.snapshot["components"]} - {"kb-core"}
        self.assertEqual({c["name"] for c in self.doc["components"]}, want)
        self.assertEqual({p["name"] for p in self.spdx["packages"]}, want | {"kb-core"})
        self.assertEqual({c["name"] for c in self.cdx["components"]}, want)
        main = self.spdx["packages"][0]
        self.assertEqual((main["name"], main["versionInfo"], main["licenseDeclared"]), ("kb-core", "0.1.0-rc.2", "MIT"))
        self.assertEqual(self.cdx["metadata"]["component"]["purl"], "pkg:github/kokeb-labs/kb-core@v0.1.0-rc.2")

    def test_licences_come_from_their_sources(self):
        by = {p["name"]: p for p in self.spdx["packages"]}
        self.assertEqual(by["mbedtls"]["licenseDeclared"], "Apache-2.0 OR GPL-2.0-or-later")
        self.assertEqual(by["llvm-project"]["licenseDeclared"], "Apache-2.0 WITH LLVM-exception")
        self.assertEqual(by["driver-se05x"]["licenseDeclared"], "MIT")
        self.assertEqual(by["threadx"]["licenseDeclared"], "MIT")
        self.assertEqual(by["esp-idf"]["licenseDeclared"], "Apache-2.0")
        cdx = {c["name"]: c for c in self.cdx["components"]}
        self.assertEqual(cdx["mbedtls"]["licenses"], [{"expression": "Apache-2.0 OR GPL-2.0-or-later"}])
        self.assertEqual(cdx["threadx"]["licenses"], [{"license": {"id": "MIT"}}])
        licences = json.loads((ROOT / rs.LICENCES).read_text())["components"]
        for name, e in licences.items():
            self.assertTrue(e["source"].startswith("https://raw.githubusercontent.com/"), name)

    def test_purls_are_encoded_and_unique(self):
        purls = [p["externalRefs"][0]["referenceLocator"] for p in self.spdx["packages"]]
        self.assertEqual(len(purls), len(set(purls)))
        self.assertIn("pkg:github/gcc-mirror/gcc@releases%2Fgcc-14.2.0", purls)
        self.assertTrue(all("/" not in p.split("@", 1)[1] for p in purls))

    def test_relationships(self):
        rel = {(r["spdxElementId"], r["relationshipType"], r["relatedSpdxElement"]) for r in self.spdx["relationships"]}
        sid = rs.spdx_id
        self.assertIn(("SPDXRef-DOCUMENT", "DESCRIBES", sid("kb-core")), rel)
        self.assertIn((sid("kb-core"), "DEPENDS_ON", sid("driver-se05x")), rel)
        self.assertIn((sid("cmake"), "BUILD_TOOL_OF", sid("kb-core")), rel)
        self.assertIn((sid("esp-idf"), "CONTAINS", sid("mbedtls")), rel)
        self.assertIn((sid("port-esp32"), "DEPENDS_ON", sid("kb-core")), rel)
        ids = {p["SPDXID"] for p in self.spdx["packages"]} | {"SPDXRef-DOCUMENT"}
        self.assertTrue(all(a in ids and b in ids for a, _, b in rel))
        refs = {c["bom-ref"] for c in [self.cdx["metadata"]["component"], *self.cdx["components"]]}
        self.assertEqual({d["ref"] for d in self.cdx["dependencies"]}, refs)
        main_deps = next(d for d in self.cdx["dependencies"] if d["ref"] == self.cdx["metadata"]["component"]["bom-ref"])
        self.assertIn("pkg:github/kokeb-labs-drivers/driver-se05x@v0.1.0-rc.2", main_deps["dependsOn"])

    def test_output_is_deterministic_and_the_clock_is_the_commit(self):
        with tempfile.TemporaryDirectory() as t:
            a, b = pathlib.Path(t) / "a", pathlib.Path(t) / "b"
            first = [p.read_text() for p in rs.build(ROOT, TAG, "HEAD", a)]
            second = [p.read_text() for p in rs.build(ROOT, TAG, "HEAD", b)]
            self.assertEqual(first, second)
            self.assertEqual([p.name for p in sorted(a.iterdir())],
                             ["kb-core-0.1.0-rc.2.sbom.cdx.json", "kb-core-0.1.0-rc.2.sbom.spdx.json"])
        self.assertRegex(self.spdx["creationInfo"]["created"], r"^\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ$")
        self.assertEqual(self.spdx["creationInfo"]["created"], self.cdx["metadata"]["timestamp"])

    def test_a_snapshot_that_does_not_match_the_pins_is_refused(self):
        links = rs.gitlinks(ROOT, "HEAD")
        self.assertIn("driver-se05x", links)
        self.assertIn("threadx", links)
        rs.check_snapshot(self.snapshot, links)
        with self.assertRaises(rs.SbomError) as cm:
            rs.check_snapshot(self.snapshot, {**links, "driver-se05x": "0" * 40})
        self.assertIn("driver-se05x", str(cm.exception))
        with self.assertRaises(rs.SbomError):
            rs.check_snapshot(self.snapshot, {**links, "driver-new": "1" * 40})

    def test_a_component_without_a_licence_stops_the_build(self):
        own = json.loads((ROOT / rs.LICENCES).read_text())["components"]
        drivers = rs.driver_licences(ROOT)
        main = {"spdx": "MIT", "copyright": "Copyright (c) 2026 The kb-core authors"}
        args = (self.snapshot, own, drivers, main, TAG, "0" * 40, "2026-12-02T00:00:00Z")
        self.assertEqual(rs.assemble(*args)["main"]["licence"], "MIT")
        for broken in ({**own, "mbedtls": None}, {k: v for k, v in own.items() if k != "mbedtls"}):
            with self.assertRaises(rs.SbomError) as cm:
                rs.assemble(self.snapshot, broken, drivers, main, TAG, "0" * 40, "2026-12-02T00:00:00Z")
            self.assertIn("mbedtls", str(cm.exception))
        with self.assertRaises(rs.SbomError) as cm:
            rs.assemble(self.snapshot, own, {k: v for k, v in drivers.items() if k != "driver-se05x"}, main, TAG,
                        "0" * 40, "2026-12-02T00:00:00Z")
        self.assertIn("driver-se05x", str(cm.exception))

    def test_bad_tag_is_refused(self):
        for bad in ("0.1.0", "v1", "main", "v0.1.0-beta"):
            with self.assertRaises(rs.SbomError):
                rs.gather(ROOT, bad, "HEAD")

    def test_check_command(self):
        with tempfile.TemporaryDirectory() as t:
            rc, _ = run("build", "--tag", TAG, "--out", t)
            self.assertEqual(rc, 0)
            files = sorted(pathlib.Path(t).iterdir())
            rc, text = run("check", *files)
            self.assertEqual(rc, 0, text)
            bad = json.loads(files[0].read_text())
            bad.pop("specVersion", None)
            bad.pop("spdxVersion", None)
            p = pathlib.Path(t) / "bad.json"
            p.write_text(json.dumps(bad))
            self.assertEqual(run("check", p)[0], 1)


class Validator(unittest.TestCase):
    """The schema validator is not a rubber stamp: it rejects what the schemas reject."""

    @classmethod
    def setUpClass(cls):
        d = rs.gather(ROOT, TAG, "HEAD")
        cls.spdx, cls.cdx = rs.spdx(d), rs.cyclonedx(d)

    def reject(self, doc, name):
        self.assertTrue(jsonschema_lite.validate(doc, name, SCHEMAS))

    def test_spdx_mutations_are_rejected(self):
        for mutate in (lambda d: d.pop("spdxVersion"), lambda d: d["packages"][0].pop("SPDXID"),
                       lambda d: d["packages"][0].update(primaryPackagePurpose="OPERATING_SYSTEM"),
                       lambda d: d["packages"][1].update(filesAnalyzed="no"),
                       lambda d: d["creationInfo"].update(created="yesterday"),
                       lambda d: d["relationships"][0].update(relationshipType="CONTAINING")):
            d = copy.deepcopy(self.spdx)
            mutate(d)
            self.reject(d, "spdx-2.3.schema.json")

    def test_cyclonedx_mutations_are_rejected(self):
        for mutate in (lambda d: d.pop("bomFormat"), lambda d: d["components"][0].pop("name"),
                       lambda d: d["components"][0].update(type="driver"),
                       lambda d: d.update(serialNumber="not-a-uuid"),
                       lambda d: d["components"][0].update(licenses=[{"license": {"id": "NOT-A-LICENCE-ID"}}]),
                       lambda d: d["dependencies"][0].update(dependsOn="x")):
            d = copy.deepcopy(self.cdx)
            mutate(d)
            self.reject(d, "bom-1.6.schema.json")

    def test_agrees_with_the_jsonschema_package_when_it_is_installed(self):
        try:
            import jsonschema
            from jsonschema import RefResolver
        except ImportError:
            self.skipTest("the jsonschema package is not installed")
        store = {}
        for f in SCHEMAS.glob("*.json"):
            s = json.loads(f.read_text())
            store[s.get("$id", f.name)] = s
            store[f.name] = s

        def reference(doc, name):
            s = json.loads((SCHEMAS / name).read_text())
            cls = jsonschema.Draft7Validator if "draft-07" in s["$schema"] else jsonschema.Draft201909Validator
            return not list(cls(s, resolver=RefResolver.from_schema(s, store=store)).iter_errors(doc))

        for base, name in ((self.spdx, "spdx-2.3.schema.json"), (self.cdx, "bom-1.6.schema.json")):
            for key in list(base)[:12]:
                d = copy.deepcopy(base)
                d.pop(key)
                self.assertEqual(not jsonschema_lite.validate(d, name, SCHEMAS), reference(d, name), (name, key))
            self.assertTrue(reference(base, name))

    def test_unknown_keywords_are_not_silently_accepted(self):
        schemas = jsonschema_lite.Schemas(SCHEMAS)
        with self.assertRaises(ValueError):
            jsonschema_lite.errors({"type": "object", "unevaluatedProperties": False}, {}, schemas)


if __name__ == "__main__":
    unittest.main()
