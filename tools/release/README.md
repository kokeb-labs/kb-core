# tools/release/

`port_sdk.py` builds and checks the port SDK asset of a release ([Port SDK](../../docs/port-sdk.md)).
`release_sbom.py` writes the SBOM of a release in SPDX 2.3 and CycloneDX 1.6 (below).

```bash
python3 tools/release/port_sdk.py build --out dist --version 0.1.0-rc.2     # from the checkout (any version text)
python3 tools/release/port_sdk.py build --out dist --tag v0.1.0-rc.2        # the release job: the tag must match cmake/kb_version.cmake
python3 tools/release/port_sdk.py verify dist/kb-port-sdk-0.1.0-rc.2.tar.gz --manifest dist/kb-port-sdk-0.1.0-rc.2.manifest.json
python3 tools/release/tests/run.py                                           # the tests (ctest: kb_port_sdk)
```

The test builds a minimal port (`tests/port_sdk/minimal_port/`) from the extracted archive with CMake, which needs a
C++20 compiler.

## The release SBOM

```bash
python3 tools/release/release_sbom.py build --tag v0.1.0-rc.2 --commit HEAD --out dist   # writes .sbom.spdx.json and .sbom.cdx.json
python3 tools/release/release_sbom.py check dist/*.json                                  # validate against the schemas
python3 tools/release/tests/run.py test_release_sbom.py                                  # the tests (ctest: kb_release_sbom)
```

The components are those of the vulnerability scan (`configurator/data/vulnerabilities.json`): the pinned drivers,
ThreadX, ESP-IDF and the libraries and toolchains in `tools/vuln/scope.json`, and the ESP32 port. Each has a package URL,
the commit it was pinned at, and a licence. Licences are read, never guessed: a driver's from the catalogue (its own
LICENSE file), kb-core's from its LICENSE at the released commit, every other from `licences.json` (the package's own
licence file, linked). A component without a licence stops the build, and so does a snapshot that does not match the
gitlinks of the commit. The file is deterministic (the creation time is the commit's).

The `schemas` folder holds the official JSON schemas (SPDX 2.3 from spdx/spdx-spec branch `support/2.3`, CycloneDX 1.6
with the two files it references from CycloneDX/specification tag 1.6), and `jsonschema_lite.py` is the
standard-library validator that applies them in every test run. The tests cross-check it against the `jsonschema`
package when that is installed (they were: it agreed on every document and every mutation tried; it is stricter on
`date-time`, which `jsonschema` leaves unchecked by default).

In a release, the unprivileged CI (`ci-port-sdk.yml`) builds the files on the tag and uploads them as the artifact
`kb-release-evidence`; `release.yml` publishes them and puts them in `SHA256SUMS`, so the build provenance covers them.
