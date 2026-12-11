# Image, lock and SBOM (schema 2)

Status: second slice. `kb resolve` reads a HAL's schema-2 `kb-image.yml` and writes the lock and `kb_image.cmake`;
`kb fetch` and `kb verify` tie them to the submodules; `kb sbom` writes the SBOM of the whole image, `kb sbom diff`
compares two, `kb export` writes a reproducible source archive and `kb scope` lists what a claim covers. Not built
yet: `kb upgrade` for schema 2, the second front end in `configurator/resolver.mjs` (so there is no JavaScript twin
or shared vector for schema 2 yet; the Python golden files in `tools/kb/tests/golden/` are the reference), the check
that a driver folder's `driver.yml` agrees with the lock, the image-level vulnerability scan and the release assets.
The tool commands are in [the kb tool](../kb-tool.md).

## What is stored and what is fetched

The HAL commits the description (`kb-image.yml`, written by hand), the lock (`kb-image.lock.yml`, generated) and
`kb_image.cmake` (generated), one set per board in `firmware/boards/<board>/`. Sources stay pinned submodules: the
lock names a commit for each, and `kb verify` compares them with the gitlinks. Nothing is copied in. All boards of a
HAL name the same kb-core, which is the submodule `firmware/kb-core`.

Drivers have one source of versions: kb-core's own `components/drivers/drivers.lock.yml`. An image lists the driver
names it uses and gets the tag and commit that kb-core pins. There is no per-HAL override: a different driver version
needs a kb-core release that pins it. The rule is checked, not only followed: a lock whose driver differs from
kb-core's pin, comes from anywhere but `kb-core`, or is not pinned at all fails `kb verify` (`KB-IMG-V06`) and
`kb export` (`KB-EXP-002`; there the pins are read from `drivers.lock.yml` at the lock's kb-core commit). The message
names the driver, both tags and both commits.

## The lock

`kb-image.lock.yml` is one comment line and canonical JSON (sorted keys, two-space indent, one final newline), which any
YAML parser reads. It has no timestamp and no absolute path. Lists are sorted by name, except `shields` and `overlays`,
whose order is the devicetree merge order and is kept.

| Field | Content | From |
| --- | --- | --- |
| `schema` | `2` | the image |
| `image`, `layout` | the image name (default: the board variant); `firmware` | the image; fixed |
| `board` | `bsp`, `version`, `tag`, `commit`, `variant`, `file` (inside the BSP), `path` | the image |
| `shields`, `overlays` | file paths relative to the board folder, in merge order | the image |
| `kb_core` | `version`, `tag`, `commit`, `kind` (`release`, `rc` or `dev`), `repo`, `path` | the checkout; the image names the repository and the commit it must be at |
| `drivers[]` | `name`, `version`, `tag`, `commit`, `kind`, `repo`, `path` (inside `firmware/kb-core`), `source: kb-core` | kb-core's `drivers.lock.yml`, for each name in the image |
| `ports[]` | `name`, `repo`, `version`, `tag`, `commit`, `path` (`firmware/ports/port-<name>`) | the image |
| `kb_boot` | as a port, `path` `firmware/kb-boot`; `null` when absent | the image |
| `rtos` | `name`, `version`, `commit`; ThreadX version and commit come from kb-core's pin; `null` when absent | the image and kb-core's gitlink |
| `sdk` | `name` and exact `version`, such as `esp-idf` `v5.5.1`; `null` when absent | the image |
| `toolchain` | a toolchain id such as `arm-none-eabi-gcc-13.2.1`; `null` when absent | the image |
| `config` | the board options of the image, sorted | the image |
| `catalog` | `sha256` of the catalogue file given with `--catalog`, else `null` | the file's bytes |

Versions are `X.Y.Z` or `X.Y.Z-rc.N` and commits are 40 lower-case hex digits; a placeholder such as `TODO` is an
error, so a draft image does not resolve until its pins exist. The BSP repository is `<owner of kb-core>/<bsp>`.

## Rules checked

1. The shape of the image (`KB-IMG-001` to `003`). Unknown fields are errors.
2. The kb-core checkout is at the image's `kb_core.commit` (`KB-IMG-010`).
3. Every listed driver is pinned by that kb-core, and listed once (`KB-IMG-011`, `012`).
4. `rtos: threadx` needs kb-core's `third_party/threadx` gitlink (`KB-IMG-013`).
5. A release candidate or an untagged kb-core revision is a warning (`KB-IMG-W01`).

## Example

An image of a board with two drivers, and the lock that comes from it (shortened to the parts that differ from an
empty image; the full pair is the golden test `tools/kb/tests/golden/image-v2.*`).

```yaml
schema: 2
board: {bsp: bsp-demo, version: 0.2.0, commit: bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb, variant: demo, file: boards/demo.dts}
kb_core: {repository: kokeb-labs/kb-core, commit: aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa}
drivers: [tmc9660, pcal9555]
rtos: threadx
```

```json
{
  "drivers": [
    {"commit": "<kb-core's pin>", "kind": "release", "name": "pcal9555", "path": "firmware/kb-core/components/drivers/driver-pcal9555",
     "repo": "kokeb-labs-drivers/driver-pcal9555", "source": "kb-core", "tag": "v0.1.0", "version": "0.1.0"}
  ],
  "kb_core": {"commit": "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", "kind": "rc", "path": "firmware/kb-core",
              "repo": "kokeb-labs/kb-core", "tag": "v0.1.0-rc.4", "version": "0.1.0-rc.4"},
  "layout": "firmware",
  "schema": 2
}
```

## CMake fragment

`kb_image.cmake` sits beside the lock and uses paths relative to `firmware/`: `KB_FIRMWARE_DIR`, `KB_BOARD_BSP`,
`KB_BOARD_VARIANT`, `KB_RTOS`, one `KB_CONFIG_<NAME>` per board option (booleans as `ON` and `OFF`), and for each driver
`KB_ENABLE_<NAME>` and `KB_DRIVER_<NAME>_DIR` inside `firmware/kb-core/components/drivers/`.

## Verify

`kb verify` is what a HAL's CI runs. It fails when the lock is missing, differs from a fresh resolve of the image
(`KB-IMG-V01`), `kb_image.cmake` differs (`V03`), a submodule is missing or not at the lock's commit (`V02`; nested
drivers are read from kb-core's own commit), or `.gitmodules` follows a branch (`V04`). The same checkout and the
same image give the same bytes, so a second run changes nothing. `V06` fails when a driver of the committed lock is
not kb-core's own pin of that driver (see above).

## SBOM of the image

`kb sbom <lock> -o sbom/<board>.cdx.json` writes a CycloneDX 1.6 document of the whole image, from the lock alone
(schema-2 locks are written as CycloneDX only; SPDX is not written). The same lock always gives the same bytes: the
serial number derives from the lock's SHA-256, components are in a fixed order and no clock is read (`--created` or
`SOURCE_DATE_EPOCH` adds a time stamp).

| `bom-ref` | Component | Version and pins |
| --- | --- | --- |
| `kb-core` | kb-core | tag, `kb:commit`, `kb:path`; licence MIT |
| `bsp:<name>` | the board support package | tag, commit; licence not asserted (the lock does not carry it) |
| `driver-<name>` | each driver, from kb-core's pin | tag, commit; MIT |
| `port-<name>` | each port | tag, commit; MIT |
| `kb-boot` | kb-boot, when present | tag, commit; MIT |
| `soup:<rtos>`, `soup:<sdk>` | RTOS and SDK as third-party software | exact version from the lock (ThreadX also its commit) |
| `toolchain:<name>` | the toolchain, split at its trailing version (`arm-none-eabi-gcc-13.2.1`) | version, or `unspecified` |

The image itself is `metadata.component` with `kb:lock-sha256` and, when the lock recorded one, `kb:catalog-sha256`.
Every component has a `purl` (`pkg:github/<repo>@<tag>`) and the git commit as a property: the SBOM carries version
and git identity, and the SHA-256 of the sources comes from `kb export`.

`kb sbom diff <old> <new>` compares two SBOMs (or two schema-2 locks, or one of each). Components are matched by
`bom-ref`; the report lists added, removed and changed components, and for a changed one each field that differs:
`version` (with `upgrade` or `downgrade`), `purl`, `licences` and every `kb:` property (`commit`, `tag`, `path`,
`role`). The output is text for a pull request description, or JSON with `--json`. Exit codes: 0 compared (even when
they differ), 3 with `--exit-code` when they differ, 2 for a file that cannot be read or is not an SBOM.

## Source archive

`kb export <lock> --archive <folder|file.tar.gz>` writes the sources the lock pins: kb-core, the drivers it lists,
the BSP, ports, kb-boot and the ThreadX source when the RTOS is ThreadX. A source is read from the git objects of its
pinned commit, so edits and untracked files in the working tree never enter, and a nested submodule of kb-core that
the lock does not list (the other drivers) is left out. The archive holds the paths of the HAL (`firmware/kb-core/...`)
under `<image>-sources/`, plus the lock and `kb-export.json` (the manifest without the archive's hash).

It is reproducible: members sorted by name, mtime 0, owner 0 with no names, mode 0644 or 0755, no `.git`, a gzip
header without a name or time. A folder target writes `<image>-sources.tar.gz` and `<image>-sources.manifest.json`;
a file target writes the manifest beside it (`x.tar.gz` gives `x.manifest.json`). The manifest lists the sources
(repository, tag, commit, file count), every file with its type, size and SHA-256, the SHA-256 of the lock, and the
archive's SHA-256, size and the SHA-256 of the uncompressed tar (which does not depend on the zlib build). A release
attaches the archive and the manifest to `SHA256SUMS`. Nothing is written when a source is missing or not at its
commit (`KB-EXP-001`; run `kb fetch`) or the driver-pin rule fails (`KB-EXP-002`).

## Scope

`kb scope <lock>` prints, from the lock only, which parts a safety, MISRA or coverage claim covers.

| Part | Scope |
| --- | --- |
| kb-core, each driver (by name), the BSP, each port, kb-boot | in scope: their sources are published by Kokeb Labs and their own release carries the evidence |
| the HAL (the image name) | in scope: the board's own code, versioned with the HAL; the lock has no version for it |
| RTOS, SDK | outside, SOUP with its own evidence |
| toolchain | outside, a tool |

Each row shows the version, the commit (12 digits), the pin kind (`release`, `rc` or `dev`) and, for an in-scope part
that is a release candidate or development revision, the note that it has no release evidence yet. `--json` gives the
rows, `--strict` exits 1 while an in-scope part is not a release. The table says what is in scope, not that the
evidence exists: the evidence is each part's own release.
