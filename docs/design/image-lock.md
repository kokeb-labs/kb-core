# Image lock (schema 2)

Status: first slice. `kb resolve` reads a HAL's schema-2 `kb-image.yml` and writes the lock and `kb_image.cmake`;
`kb fetch` and `kb verify` tie them to the submodules. Not built yet: the SBOM of a schema-2 lock, `kb upgrade` for
schema 2, the second front end in `configurator/resolver.mjs`, the check that a driver folder's `driver.yml` agrees
with the lock, and the release assets. The tool commands are in [the kb tool](../kb-tool.md).

## What is stored and what is fetched

The HAL commits the description (`kb-image.yml`, written by hand), the lock (`kb-image.lock.yml`, generated) and
`kb_image.cmake` (generated), one set per board in `firmware/boards/<board>/`. Sources stay pinned submodules: the
lock names a commit for each, and `kb verify` compares them with the gitlinks. Nothing is copied in. All boards of a
HAL name the same kb-core, which is the submodule `firmware/kb-core`.

Drivers have one source of versions: kb-core's own `components/drivers/drivers.lock.yml`. An image lists the driver
names it uses and gets the tag and commit that kb-core pins. There is no per-HAL override: a different driver version
needs a kb-core release that pins it.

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
same image give the same bytes, so a second run changes nothing.
