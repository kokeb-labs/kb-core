# Verify a release

A kb-core release holds a few files, a list of their checksums, and signed build provenance for each file. This page
shows how to check them, what each check proves, and what it does not. The commands need the GitHub CLI (`gh`,
logged in with `gh auth login`) and `jq`; the examples use `v0.1.0-rc.3`, so replace the version.

## The files

| File | What it is |
| --- | --- |
| `kb-core-<version>.tar.gz` | The tagged tree (`git archive`, fixed timestamps, so the same tag gives the same bytes) |
| `kb-port-sdk-<version>.tar.gz`, `kb-port-sdk-<version>.manifest.json` | The port SDK and its manifest ([Port SDK](../port-sdk.md)) |
| `kb-core-<version>.sbom.spdx.json` | The bill of materials in SPDX 2.3 |
| `kb-core-<version>.sbom.cdx.json` | The same bill of materials in CycloneDX 1.6 |
| `kb-core-<version>.openvex.json` | The reviewed advisories as OpenVEX statements (present when an advisory has been reviewed) |
| `SHA256SUMS` | The SHA-256 of every file above, in `sha256sum -c` format |

Releases up to `v0.1.0-rc.2` carry a thinner `kb-core-<version>.spdx.json` (no licences, no package URLs) and no
CycloneDX or OpenVEX file.

## 1. The checksums

```bash
gh release download v0.1.0-rc.3 -R kokeb-labs/kb-core
sha256sum -c SHA256SUMS            # macOS: shasum -a 256 -c SHA256SUMS
```

Every line must say `OK`. This shows that the files are the ones the list names. It does not show who made the list:
`SHA256SUMS` is not itself signed, so anyone who can replace the files can replace the list. The next step is what ties
the files to the release workflow.

## 2. The build provenance

Every file named in `SHA256SUMS` has a signed SLSA build provenance, made by the release workflow and recorded with
Sigstore. Check each file against it:

```bash
gh attestation verify kb-core-0.1.0-rc.3.tar.gz --repo kokeb-labs/kb-core \
  --signer-workflow kokeb-labs/ci-tools/.github/workflows/ru-attest-release.yml
```

Run it for every file you rely on (a loop over the names in `SHA256SUMS` does it). It succeeds only when the file's
SHA-256 has an attestation that was signed by that reusable workflow, for a build of the `kokeb-labs/kb-core`
repository. The attestation also names the workflow that ran (`.github/workflows/release.yml` of `kb-core`) and the
commit; add `--format json` to read them.

What this proves: the file was produced by the kb-core release workflow, not uploaded by hand, and has not changed
since. What it does not prove: that the source at that commit is sound (read the other pages of this folder for that),
or that the `v1` tag of the signing workflow in `ci-tools` is itself trustworthy; `--signer-workflow` pins the
workflow's path, not a commit of it.

The check needs the network (GitHub's attestation service). The release does not carry the signed bundles as files,
so there is no offline verification yet; that is a known gap, not a promise. The port SDK also has its own check that
needs nothing but the archive and its manifest: `python3 tools/release/port_sdk.py verify`.

## 3. The bill of materials

The SBOM lists kb-core, the drivers it pins, ThreadX, ESP-IDF and its vendored libraries, the toolchains, and the ESP32
port: the same components the [vulnerability scan](vulnerabilities.md) covers. Each has a package URL, the commit it was
pinned at and its licence. The licences are read from each package's own licence file, never guessed; the build stops
when one is missing. List them:

```bash
jq -r '.packages[] | [.name, .versionInfo, .licenseDeclared] | @tsv' kb-core-0.1.0-rc.3.sbom.spdx.json
jq -r '.components[] | [.name, .version, .purl] | @tsv' kb-core-0.1.0-rc.3.sbom.cdx.json
```

The two files describe the same components. Both are checked against the official SPDX 2.3 and CycloneDX 1.6 JSON
schemas before the release (`python3 tools/release/release_sbom.py check <file>` does it again). Read them as
what the scan covers, not as everything a product contains: a product has its own SBOM, and the scan's
[not-scanned list](vulnerabilities.md#not-scanned) says what is left out.

## 4. The advisories (OpenVEX)

`kb-core-<version>.openvex.json` states, for each advisory that has been reviewed against its primary source, that the
pinned version of the component is `fixed`, with the reviewer's reason and a link to the source. Advisories nobody has
reviewed have no statement, so a missing statement means undecided, not harmless: the open ones are on the
[vulnerabilities page](vulnerabilities.md). The products are named by the same package URLs as in the SBOM, so a tool
can join the two files. It is checked against the OpenVEX 0.2.0 schema.

```bash
jq -r '.statements[] | [.vulnerability.name, .status, .products[0].identifiers.purl] | @tsv' \
  kb-core-0.1.0-rc.3.openvex.json
```

The scan behind it is dated (`checked_at` in the data, and `tooling` in the file): an advisory published after that day
is not in the file, and the release is not rescanned afterwards. The current state is always on the vulnerabilities
page.

## Not provided yet

- Signed tags and immutable releases: not set up. The release tags are protected against moving and deletion by a
  repository ruleset, which is the practical guard today.
- Attestation bundles as release files (offline verification).
- A scan or lock file bound to each release.
