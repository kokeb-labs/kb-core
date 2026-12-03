# Schemas of the release files

Official JSON schemas, unmodified, used by `tools/release/jsonschema_lite.py` to validate the release SBOM
:

| File | Source | Revision |
| --- | --- | --- |
| `spdx-2.3.schema.json` | <https://github.com/spdx/spdx-spec> `spdx-schema.json` of its schemas folder, branch `support/2.3` | `6f2cb47d13db19b12c23885573b22ef32ec1ada5` |
| `bom-1.6.schema.json`, `spdx.schema.json`, `jsf-0.82.schema.json` | <https://github.com/CycloneDX/specification> its schema folder, tag `1.6` | `55343ba19dee1785acf1ce9191540d5fd7b590db` |

`spdx.schema.json` and `jsf-0.82.schema.json` are the SPDX licence list and the signature schema that the CycloneDX
schema references; a CycloneDX licence id is checked against that list. The schemas keep their own licences (CycloneDX:
Apache-2.0; SPDX and OpenVEX: see their repositories).
