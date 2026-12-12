# The kb tool

`kb` builds the catalogue, resolves a `kb-image.yml` into a lock and the files a build needs, lists and applies
upgrades to newer catalogued versions, and writes SBOMs from a lock. It implements the
[resolver specification](design/assembler.md) of [ADR-0014](adr/ADR-0014-kb-core-is-the-assembler.md); the
configurator site implements the same rules and passes the same vectors.

Python 3.10 or newer and the standard library; PyYAML only to read YAML files (JSON input, and a lock, which is
JSON after one comment line, need nothing else).

```bash
python3 tools/kb/kb.py --help          # from the kb-core root
cd tools && python3 -m kb --help       # or as a module
```

## Build a catalogue

```bash
# Offline, from local clones: a driver clone or a folder of driver-* clones, plus kb-core's own tags and pins
python3 tools/kb/kb.py catalog build --drivers-dir ../drivers --kb-core-dir . -o catalog.json

# The working revision of kb-core as an unreleased version (warned as KB-RES-W03 when used)
python3 tools/kb/kb.py catalog build --drivers-dir ../drivers --kb-core-dir . --include-head -o catalog.json

# Online, with gh (logged in): every driver-* repository of the organisation, or some of them
python3 tools/kb/kb.py catalog build --online --org kokeb-labs-drivers --repo driver-pcal9555 -o catalog.json

# Binding facts (requires_owner) from the configurator's platform file, until a kb-core release records them
python3 tools/kb/kb.py catalog build --drivers-dir ../drivers --platforms configurator/data/platforms.json -o catalog.json
```

Only `vX.Y.Z` and `vX.Y.Z-rc.N` tags are read. A `driver.yml` that disagrees with its tag (name, version) or has
an invalid field is reported and left out; the command then exits 1.

## Resolve an image

```bash
python3 tools/kb/kb.py resolve kb-image.yml --catalog catalog.json -o out/
```

| Exit | Meaning |
| --- | --- |
| 0 | Resolved; `out/` holds `kb-image.lock.yml`, `CMakePresets.json`, `kb_image.cmake`, `kb-fetch.sh` |
| 1 | The image does not resolve: one line per error, `error KB-RES-NNN <subject>: <message>` |
| 2 | Bad arguments, or a file that cannot be read or parsed |

Warnings (`warning KB-RES-WNN ...`) go to standard error and do not change the exit code. Without `-o` the lock is
written to standard output. Copy the files to the root of your project's git repository and run `sh kb-fetch.sh`:
it adds kb-core, the port and every driver as submodules under `external/` at their tags, checks each commit
against the lock and refuses a moved tag. `sh kb-fetch.sh --verify` (in CI, for example) only checks that every
submodule is still at its pinned commit. `kb_image.cmake` and the presets point each `KB_DRIVER_<NAME>_DIR` at
`external/drivers/`.

`--layout firmware` writes the paths of a HAL instead (ADR-0026): kb-core is the submodule `firmware/kb-core` that
already exists, so `kb-fetch.sh` only checks that it is at the lock's commit (it never adds or moves it); ports go to
`firmware/ports/port-<name>` and drivers to `firmware/drivers/<folder>`. Write the files at the root of the
repository. `kb upgrade` takes the same option. The default is the `external/` layout above.

## Resolve the image of a HAL board (schema 2)

A HAL commits one `kb-image.yml` per board in `firmware/boards/<board>/` (schema 2: board, shields, overlays, the
kb-core commit, optional drivers, ports, kb-boot, RTOS, SDK, toolchain and board options) and the lock that the tool
writes from it. The page [Image lock](design/image-lock.md) has the field table and an example.

```bash
K=firmware/kb-core/tools/kb/kb.py; B=firmware/boards/synapse_micro_h7
python3 $K resolve $B/kb-image.yml -o $B/                  # kb-image.lock.yml and kb_image.cmake
python3 $K resolve $B/kb-image.yml --catalog catalog.json  # also records the SHA-256 of the catalogue
python3 $K fetch $B/kb-image.yml                           # init exactly the submodules the lock lists
python3 $K verify $B/kb-image.yml                          # what CI runs
```

`resolve` needs no catalogue: kb-core's own pins (`drivers.lock.yml`) are the driver versions, and the kb-core checkout
the tool runs from (or `--kb-core DIR`) must be at the commit the image names (`KB-IMG-010`). The output has no
timestamp and is sorted: the same inputs give the same bytes. `fetch` runs `git submodule update --init` for kb-core, the
BSP, each listed nested driver (inside `firmware/kb-core`), each port and kb-boot, then checks every commit against the
lock and refuses a tag that moved. `verify` fails when the lock is missing or differs from a fresh resolve, when
`kb_image.cmake` differs, when a gitlink is not at the lock's commit, or when `.gitmodules` has a `branch` entry.

| Exit | `resolve` | `fetch` and `verify` |
| --- | --- | --- |
| 0 | Resolved | Nothing found |
| 1 | `error KB-IMG-NNN <subject>: <message>` | One line per finding, `error KB-IMG-VNN ...` |
| 2 | Bad arguments or unreadable file | The same, or not inside a git repository |

Codes: `KB-IMG-001` malformed, `002` unknown field, `003` not a version or commit (a `TODO` placeholder is refused),
`010` kb-core checkout is at another commit, `011` kb-core pins no such driver, `012` driver listed twice, `013`
no pin for the RTOS, `W01` kb-core is a release candidate or development revision (a warning); `V01` lock missing or
stale, `V02` a submodule is missing or at another commit, `V03` `kb_image.cmake` stale, `V04` a branch entry, `V05`
the catalogue is not the recorded one, `V06` a driver of the lock is not kb-core's pin of that driver. `kb export`
adds `KB-EXP-001` (a source is not at its pinned commit) and `KB-EXP-002` (the driver-pin rule).

## Find and apply upgrades

<!-- figure: update-path -->
<picture>
  <source media="(prefers-color-scheme: dark)" srcset="diagrams/update-path.dark.svg">
  <img src="diagrams/update-path.svg"
    alt="Five steps from reading the lock, catalogue and image through ordering, gating, one row per
    component and writing the new files, with failing versions held back and a final review, fetch,
    build and test by hand.">
</picture>
<!-- /figure -->

```bash
# What can move: one row per component (kb-core, an extracted port, each driver)
python3 tools/kb/kb.py outdated kb-image.yml --catalog catalog.json
python3 tools/kb/kb.py outdated kb-image.yml --catalog catalog.json --allow-rc --json

# Write the upgraded project: kb-image.yml, its lock, CMake files, kb-fetch.sh and kb-upgrade.md
python3 tools/kb/kb.py upgrade kb-image.yml --catalog catalog.json -o .
python3 tools/kb/kb.py upgrade kb-image.yml --catalog catalog.json --to kb-core=0.4.1 --to bmp581=0.2.0 -o .
```

`--catalog` takes kb's catalogue (`kb catalog build`, or a kb-core release's `catalog.json`) or the configurator's
`configurator/data/catalog.json`, which `kb` converts exactly as the page does, so both plan the same thing; any other
file is refused with exit 2. Both read the project's current versions from `kb-image.lock.yml` beside the image (or
`--lock FILE`; `--no-lock` ignores it): an image may leave versions out, and without its lock "current" would mean
today's newest. kb-core moves first, then an extracted port, then every driver to its newest **release** (`--allow-rc`
also takes release candidates) that passes the gates against the new kb-core: MCU family, `kb_core_min`, the owner-task
rule and the bus kind in use. A newer version that fails a gate is listed as *held back* with the gate's code.
`--to NAME=VERSION` (repeatable; `kb-core`, `port-<family>` or a driver) moves one component to exactly that version, a
release candidate or a kb-core development revision included; a downgrade is refused. A lock whose commit (or kind) for
a version differs from the catalogue's, such as a kb-core development revision whose version has since been tagged or a
moved tag, is shown as a change (`prerelease` or `commit`) and warned with `KB-UPG-W04`. The rules are the [upgrade
section](design/assembler.md#upgrades) of the resolver specification, and the configurator's *Open an existing project*
view applies the same rules and, given the same catalogue, writes the same bytes.

`kb-upgrade.md` lists each component's change (`major`, `minor`, `patch`, `prerelease`), whether it is breaking by
SemVer (a new major; before 1.0 a new minor; before 0.1 a new patch) with a link to the new tag's release page, the
held-back versions, the known vulnerabilities fixed and still present (from the catalogue's `osv` scans, or *not
scanned*), the warnings and the next steps. `-o .` rewrites the project's `kb-image.yml` in one fixed style (comments
and layout are not kept). Review the diff, run `sh kb-fetch.sh` to move every submodule, then build and test.

| Exit | `kb outdated` | `kb upgrade` |
| --- | --- | --- |
| 0 | every component is at its newest selectable version | the files are written (or the report printed) |
| 1 | the plan fails: `error KB-UPG-NNN` or `KB-RES-NNN` lines | the same |
| 2 | bad arguments, or a file that cannot be read | the same |
| 3 | at least one component can move | not used |

## Write an SBOM

```bash
python3 tools/kb/kb.py sbom out/kb-image.lock.yml --format cyclonedx -o image.cdx.json
python3 tools/kb/kb.py sbom out/kb-image.lock.yml --format spdx -o image.spdx.json
```

A schema-2 lock gives the SBOM of the whole image (kb-core, drivers, BSP, ports, kb-boot, RTOS, SDK, toolchain, each
with its pinned version and commit) as CycloneDX only; the component list is on the
[Image, lock and SBOM](design/image-lock.md#sbom-of-the-image) page.

```bash
python3 $K sbom $B/kb-image.lock.yml -o sbom/synapse_micro_h7.cdx.json
python3 $K sbom diff sbom/old.cdx.json sbom/synapse_micro_h7.cdx.json            # text, for the pull request
python3 $K sbom diff sbom/old.cdx.json sbom/synapse_micro_h7.cdx.json --json --exit-code
```

| Exit | `sbom diff` |
| --- | --- |
| 0 | Compared; differences, if any, are in the output (without `--exit-code`) |
| 3 | `--exit-code` and the two SBOMs differ |
| 2 | A file cannot be read, is not an SBOM or a lock, or the arguments are wrong |

## Export the sources and list the scope

```bash
python3 $K export $B/kb-image.lock.yml --archive out/          # out/<image>-sources.tar.gz and .manifest.json
python3 $K export $B/kb-image.lock.yml --archive out/hal-sources.tar.gz
python3 $K scope $B/kb-image.lock.yml [--json] [--strict]
```

The archive holds exactly the sources the lock pins, read from their pinned commits, with fixed order, time and owner,
so the same lock gives the same archive; the manifest has the SHA-256 of each file and of the archive. `kb scope`
prints the parts a safety, MISRA or coverage claim covers. Both are described on the
[Image, lock and SBOM](design/image-lock.md#source-archive) page. Exit codes: 0 done, 1 `export` found a source it
cannot read (or `scope --strict` found an in-scope part that is not a release), 2 bad arguments or a file that is not
a schema-2 lock.

The same lock always gives the same bytes: the CycloneDX serial number and the SPDX namespace derive from the
lock's SHA-256, and no clock is read. `--created` (or `SOURCE_DATE_EPOCH`) adds a creation time; SPDX, which
requires one, otherwise uses `1970-01-01T00:00:00Z`. The SDK and RTOS (ESP-IDF, FreeRTOS, ThreadX when selected)
are listed as SOUP. Every top-level component carries a `kb:osv` property (CycloneDX) or comment (SPDX) with its
known-vulnerability scan: from `--catalog catalog.json` when its versions carry scans, else `not scanned`.

## Check a board's DMA and generate its files

```bash
python3 tools/kb/kb.py image check examples/boards/stm32h743-dma/board.yml
python3 tools/kb/kb.py board gen examples/boards/stm32h743-dma/board.yml -o out/
python3 tools/kb/kb.py image check --selftest
```

`image check` runs the rules R1 to R15 of a `board.yml` against the routing data in `tools/kb/data/dma/`;
`board gen` writes `board_dma.hpp`, `board_dma.cpp`, `kb_dma.ld`, `board_mpu.hpp` and a report. Options: `--sdkconfig
FILE` (ESP-IDF options, R13), `--drivers FILE` (frame sizes by driver), `--json` (the result for tools), `--strict`
(warnings fail). `--selftest` runs the board vectors. `python3 tools/kb/dmadata.py --export-json OUT` writes the data
as one JSON bundle for the configurator. Reference: [Board DMA](design/board-dma.md).

| Exit | Meaning |
| --- | --- |
| 0 | The board checks (warnings go to standard error) |
| 1 | An error finding, or a warning with `--strict`: one line per finding, `error dma.<code> <subject>: <message>` |
| 2 | Bad arguments, or a file that cannot be read or parsed |

## Fetch the SoC devicetree sources

```sh
python3 tools/kb/kb.py dt fetch ../dt-fetch/zephyr-v4.5.0          # a new folder outside kb-core
python3 tools/kb/kb.py dt fetch --verify ../dt-fetch/zephyr-v4.5.0
```

`dt fetch` clones the Zephyr repository at the tag and commit that `third_party/python-devicetree/VENDOR.yml` pins
(shallow, without blobs, sparse), refuses the clone when the tag is at another commit, checks out only the paths of
`tools/kb/data/dt/zephyr-paths.txt` (SoC `.dtsi` trees and `dt-bindings` headers) and writes `kb-dt-fetch.lock.json`
(repository, tag, commit, paths, paths absent at that tag, SHA-256 of every file). Git runs with hooks off and no
credential prompt; nothing in the tree is built or run. `--verify` recomputes the hashes and compares the lock with
the current pin. The STM32 pin-mux labels (`&i2c1_scl_pb6`, ...) are not in the Zephyr repository: they come from the
`hal_stm32` module, which is not fetched yet. Nothing in `kb dt gen`, `export` or `check` needs them today (a
peripheral's `pinctrl-0` is not read), so the module fetch is left until a rule reads pins (ADR-0034 point 4).

The first fetch guarantees the commit pin only: the hashes in the lock are taken from what was just fetched, so they
let a later `--verify` detect a change, not prove the first copy genuine. `--verify` also fails when the lock's path
list differs from the current `zephyr-paths.txt` (a stale fetch): fetch again into a new folder. A clone that is
refused or fails after it was made is removed; a git command that runs longer than 15 minutes is stopped.

| Exit | Meaning |
| --- | --- |
| 0 | Fetched (absent paths are warnings), or `--verify` found nothing |
| 1 | `--verify`: a file changed, is missing or unlisted, or the lock is for another pin |
| 2 | A non-empty, file or in-repository folder (symbolic links are resolved), a git failure (network, login, unknown tag), a moved tag, no lock |

## Generate the capabilities of a devicetree

```sh
# Layers in merge order (ADR-0034 point 2): SoC .dtsi, board .dts, shields, overlays
python3 tools/kb/kb.py dt gen soc.dtsi boards/board.dts memory.overlay -o generated/
python3 tools/kb/kb.py dt gen soc.dtsi boards/board.dts memory.overlay -o generated/ --check
```

`dt gen` merges the layers (the host C preprocessor with the Zephyr flags, then the vendored `dtlib`) and writes one
`kb_dt_<domain>.hpp` per domain the tree names in `kb,owner`: `constexpr` data only, in two namespaces.

| Namespace | Constants | Source in the tree |
| --- | --- | --- |
| `kb::dt::caps` | `kCores`, `kCoreKind`, `kFpu` | `cpu` nodes under `/cpus` the domain owns (all of them only when no `cpu` names an owner and the tree has a single domain; with several domains and no owned `cpu` the domain has no core and the finding says to set `kb,owner`); kind and FPU from `tools/kb/data/caps/`, `kb,fpu` on the node when the part makes the FPU optional |
| `kb::dt::caps` | `kFlashKnown`, `kFlashBytes`, `kFlashEraseBytes`, `kFlashWriteBytes` | the only enabled `soc-nv-flash` node the domain owns (`kb,owner` on it or inherited from the nearest ancestor that has one), else `chosen { zephyr,flash }` (it must be enabled), else the only enabled `soc-nv-flash` node |
| `kb::dt::caps` | `kCanControllers`, `kCrcEngine`, `kRng`, `kHashEngine`, `kAesEngine` | enabled nodes the domain owns (`kb,owner` on the node or inherited from the nearest ancestor; `cpu` nodes never inherit) whose compatible `tools/kb/data/caps/` lists under `can`, `crc`, `rng`, `hash`, `aes` |
| `kb::dt::mem` | `Partition` records and `kPartitions` | `fixed-partitions` children: address (flash base plus offset), offset, size; the constant is `kPart` plus the label in camel case |
| `kb::dt::mem` | `Region` records and `kRegions` | `kb,memory-region`, `mmio-sram`, `arm,dtcm`, `arm,itcm`, `st,stm32-backup-sram` and `device_type = "memory"` nodes: base, size, `kb,cache` (`Unspecified` for a node that is not a `kb,memory-region`), `kb,dma-capable`, `kb,retained`; a node with `kb,domains` is listed only for those domains |

Options: `-I DIR` (include folder, repeatable), `--domain D` (only that domain), `--cpp CC` (the preprocessor; default
`$CC`, then `cc`, `gcc`, `clang`), `--data-dir DIR`. `--check` writes nothing and fails when a committed header is
stale. The bytes depend only on the tree and the data: the banner names the layers by base name. Design:
[application architecture, capabilities](design/dt-capabilities.md).

| Exit | Meaning |
| --- | --- |
| 0 | Headers written, or up to date with `--check` |
| 1 | The tree does not give a capability (`error: file:line: ...`), or a header is stale with `--check` |
| 2 | Bad arguments, a file that cannot be read, a preprocessor or parse error |

## Export the memory map of a devicetree

```sh
python3 tools/kb/kb.py dt export soc.dtsi boards/board.dts memory.overlay -o generated/
python3 tools/kb/kb.py dt export soc.dtsi boards/board.dts memory.overlay -o generated/ --check
```

`dt export` merges the tree as `dt gen` does and writes views of its memory map, byte for byte the same for the same
tree (the banner names the layers by base name):

| File | Content |
| --- | --- |
| `kb_dt_partitions.json` | every enabled `fixed-partitions` partition: `label`, `flash`, `base`, `offset`, `size`, `slot`, `path`. This is the input of kb-boot's `tools/kbmap.py dt-regions`, which reads `label`, `flash`, `offset`, `size` and `slot` |
| `partitions.csv` | the ESP-IDF partition table (`Name, Type, SubType, Offset, Size`), only when a partition names `kb,esp-type`; then every partition of the tree needs `kb,esp-type` and `kb,esp-subtype` (strings written as ESP-IDF spells them, for example `app` and `ota_0`) |
| `kb_dt_<domain>.ld` | a linker fragment per domain: a `MEMORY` block with `FLASH (rx)` and every RAM region the domain may use (`rwx`, name upper case), and `kb_part_<label>_base` / `_size` symbols for every partition |
| `kb_dt_<domain>_memmap.md` | the flash partitions and the RAM regions of the domain as tables, sorted by address |

Options as `dt gen`: `-I DIR`, `--domain D`, `--cpp CC`, `--data-dir DIR`, `--check`. Exits: 0 written or up to date, 1
a tree that does not give the domain's capabilities or a partition that lacks the ESP-IDF properties, or a stale file
with `--check`, 2 bad arguments or unreadable input.

## Check a devicetree's layout and a HAL's needs

```sh
python3 tools/kb/kb.py dt check soc.dtsi boards/board.dts memory.overlay --requires requires.yaml
python3 tools/kb/kb.py dt check soc.dtsi boards/board.dts memory.overlay --requires requires.yaml --image kb-image.yml
```

`dt check` merges the tree as `dt gen` does, always checks its memory layout (`KB-DT-CAP-003`, `-004`) and, with
`--requires`, checks a HAL's `requires.yaml` against it:

```yaml
schema: 1
max_domains_per_core: 1     # KB-DT-CAP-002 (default 1)
needs:                      # per domain, as kb,owner names it
  plant:
    cores: 1                # at least this many cores
    fpu: single             # none, single or double: at least this
    can: 1                  # at least this many CAN controllers owned by the domain
    crc: true               # crc, rng, hash, aes: an enabled engine owned by the domain
    flash-geometry: true    # soc-nv-flash with erase and write block sizes
    dma-region: true        # a RAM region with kb,dma-capable
    non-cacheable-region: true
    retained-region: true   # a region with kb,retained
```

| Rule | Finding |
| --- | --- |
| `KB-DT-CAP-001` | A need the tree does not meet, or a domain no enabled node owns. The finding names the line of the need and the tree nodes it was checked against, with their file and line |
| `KB-DT-CAP-002` | With `--image`: a core that runs more domains, over all `images:` (`core`, `domains`), than `max_domains_per_core` |
| `KB-DT-CAP-003` | A `fixed-partitions` partition whose offset or size is not a multiple of its flash's `erase-block-size`, that ends past the flash, has size 0 or no `reg`, overlaps another, or whose label gives the same constant as another; partitions outside a `soc-nv-flash` node; a flash with partitions and no `erase-block-size` |
| `KB-DT-CAP-004` | Two RAM regions that overlap, unless a `kb,memory-region` lies wholly inside a plain memory node (a carve-out), a plain node lies wholly inside a larger plain one (the shared memory Zephyr's ESP32-S3 tree cuts out of SRAM1), or one node is the parent of the other (a SoC tree that splits a RAM block into child regions) |

One line per finding on standard error, `file:line: error KB-DT-CAP-00N [node]: message`. For `-001` the file and
line are those of the need in `requires.yaml` and `node` lists the tree nodes it was checked against, each as
`path (file:line)`; for `-003` and `-004` they are those of the tree node and `node` is its path. `--json` prints
`{ok, findings}` instead. The check that an image fits its slot with margin needs the link size report and is not
built yet.

| Exit | Meaning |
| --- | --- |
| 0 | No finding |
| 1 | At least one finding |
| 2 | Bad arguments; a `requires.yaml` or image file that is malformed (each problem with its line); a preprocessor or parse error |

## Tests

```bash
python3 tools/kb/tests/run.py              # unit tests and every vector (exit 77 without PyYAML; 1 in CI)
node tests/resolver/run_js_vectors.mjs     # the same and the upgrade vectors through configurator/resolver.mjs
```

Both run under CTest with `-DKB_BUILD_TESTS=ON` (`kb_cli_unit`, `kb_resolver_js_vectors`).
