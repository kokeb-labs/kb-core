# ADR-0035: The BSP contract

Status: Accepted, provisional until the second BSP follows it (owner decision, 2026-12-05). Named changes at
acceptance: `generated/` is the tool's output byte for byte (point 1); `KB-BSP-008` may run in private CI (point 5);
points 4 and 5 are marked planned, not built. The number is provisional until the record is merged.

## Context

On STM32 and Renesas a vendor tool generates the start-up code, clocks, pins and peripheral set-up from its own
project file. We cannot control what the tool writes, and each tool works differently. Older BSPs mixed hand edits
into generated files, kept logic inside `USER CODE` blocks and patched output with unrecorded scripts, so nobody
could say which line came from the tool and which from us. What we can control is the same in every BSP: the tool's
input, the pinned versions, our patches, our own files and the checks. kb-core defines that once; each `bsp-*`
repository follows it. kb-core holds no board value (ADR-0034); this record defines only the shape.

## Decision

1. **Layout.** Every BSP repository has this tree. `bsp-template` is the starting copy.

   | Path | What it is |
   | --- | --- |
   | `bsp.yml` | Name, family, target (the SoC), part (the full part number), module, status, debug connector, domains, connectors, vendor tool and version, SDK version, variants, boards, hooks, interface package (`catalog/schemas/bsp.schema.json`). No SHA-256 values: those live only in `vendor.lock` |
   | `vendor.lock` | Every vendor download and every third-party tree kept in the repository, pinned: version, URL, SHA-256. The only place SHA-256 values live. A download is pinned by its own hash; a tree copied in (an SDK the tool copies, kind `source-tree` for other vendored source) by a per-file manifest (`sha256_of: manifest`, `manifest`, `covers`). JSON, written by the tool, reviewed as a diff (`catalog/schemas/vendor-lock.schema.json`) |
   | `variants/<v>/<v>.ioc` | The tool's input. The only place pins, clocks, labels, DMA streams and generated IRQ handlers are set. Renesas uses its FSP file in the same place |
   | `variants/<v>/generated/` | The pinned tool's output, byte for byte: no patch, no hand edit, ever. Patches are applied at build time into a build folder (for example `build/bsp-patched/`), never into `generated/` |
   | `variants/<v>/variant.dtsi` | Written by `kb bsp read-ioc` from the `.ioc`: enabled peripherals, pins, interrupts, DMA, clocks and the connector map from pin labels. Never edited by hand |
   | `patches/NNNN-<slug>.patch` | Changes to generated output, applied in name order at build time, last resort, each with the header of point 3. A patch for one variant only goes in `patches/<v>/` |
   | `overlay/` | Our own files: start-up, linker script, MPU table, early init, hook bodies. Never overwritten by the tool |
   | `boards/<board>.dts` | One board tree each (ADR-0034 point 3), including a variant's `variant.dtsi` |
   | `dts/bindings/` | Bindings of the module's own parts and connector family |
   | `tools/regen.sh` | Runs the pinned tool on each `.ioc` and writes `generated/`; `--check` compares a fresh run with `generated/`. The build applies the patches into its own folder and runs `kb bsp read-ioc` |

2. **Change order.** A change goes in the first place that can hold it:
   1. Configure it in the vendor tool (the `.ioc`).
   2. Add our own file in `overlay/`, called from a one-line hook in a `USER CODE` block, for example
      `kb_bsp_after_clocks();`. Hook names are listed in `bsp.yml` and start with `kb_bsp_`. A `USER CODE` block
      holds hook calls and comments only.
   3. Patch the generated output, only when 1 and 2 cannot do it.
3. **Patch header.** Every patch starts with these five fields, each non-empty, before the first diff line:

   ```text
   Why:        what goes wrong without it, in one or two sentences
   Tool:       the vendor tool and version the patch was made against
   Upstream:   the vendor ticket or forum link, or "none filed" with the reason
   Drop when:  the condition that makes it unnecessary; checked on every tool upgrade
   Instead of: the hook or tool setting that was tried and why it could not do it
   ```

4. **Board interface package** (*planned, not built*). The board's hardware facts come from its board repository as a
   released asset with `interface.yml` (connectors, nets, labels), `parts.yml` (fitted parts and lifecycle),
   `regmap.yml` (registers of programmable logic, if any), `power-up.yml` (rails, sequence, held-at-reset states) and
   `evidence.yml` (schematic revision and sheet for each fact). `bsp.yml` names it by repository and tag;
   `vendor.lock` pins the tag and the asset's SHA-256. `kb bsp check` compares the `.ioc` labels and the connector map
   with `interface.yml`.
5. **Commands** (*planned, not built*: until `kb bsp` exists, the checks live in
   `bsp-template/tools/contract`). `kb bsp read-ioc VARIANT` writes `variant.dtsi`. `kb bsp check` runs the
   `KB-BSP-*` rules. `kb bsp diff A B` reports the differences between two variants (pins, peripherals, clocks, DMA,
   IRQs) from their `variant.dtsi` files.

   | Rule | Check | Where it runs |
   | --- | --- | --- |
   | `KB-BSP-001` | `bsp.yml` and `vendor.lock` match their schemas; the tool, SDK and interface package of `bsp.yml` are pinned in the lock | public CI |
   | `KB-BSP-002` | Every variant, board file and `generated/` folder named in `bsp.yml` exists | public CI |
   | `KB-BSP-003` | Every patch has every header field and applies cleanly | public CI |
   | `KB-BSP-004` | `USER CODE` blocks contain only calls to hooks named in `bsp.yml` | public CI |
   | `KB-BSP-005` | `variant.dtsi` equals what `kb bsp read-ioc` makes from the `.ioc` | public CI |
   | `KB-BSP-006` | Each interrupt vector has one owner, the vendor code or the port (link map, ADR-0036) | public CI |
   | `KB-BSP-007` | `.ioc` labels and the connector map match the interface package | public CI |
   | `KB-BSP-008` | Regenerating with the pinned tool equals `generated/` byte for byte, and the patches apply cleanly to it | private CI with the organisation's generator image, or local preflight: the vendor tool cannot run in public CI |

   On a tool upgrade each patch is re-applied or dropped by its `Drop when` line, then the board goes back to the
   bench.

   `KB-BSP-001` also checks each manifest-pinned entry: the manifest's SHA-256 equals the lock, every file it lists
   has its hash, and every file under its `covers` folders is listed.

   `KB-BSP-004` details:
   - **Generator defaults are allowed.** A vendor tool writes some content into its own `USER CODE` blocks (CubeMX:
     `osDelay(1);` in the default task, `Appli_state = APPLICATION_...;` in the USB host code, `break;`). The
     checker keeps an allow-list per vendor tool, keyed by `vendor_tool` in `bsp.yml`; those statements pass.
   - **One finding per block.** A block with any other code is one finding, whatever the number of statements in
     it, so the count measures blocks still to move into `overlay/`.
   - **Baseline for imported BSPs.** A BSP imported with product code still in its blocks sets `status:
     import-baseline` and records its `KB-BSP-004` findings in a baseline file (`tools/contract/baseline.json`, one
     fingerprint per finding with a count). A finding in the baseline is reported but does not fail; any other
     finding fails. The baseline holds only `KB-BSP-004`, it may only shrink (the checker refuses to add entries to
     an existing baseline), and it must be empty for any other status. Reaching an empty baseline means the BSP
     meets the contract.
6. **Image and catalogue.** `kb-image.yml` schema 2 names a `board` (a catalogue BSP or board entry with an optional
   version and variant, or a local `.dts` file), `shields` (each with the connector label it sits on) and
   `overlays`. It has no `buses` list: buses, devices and thread models are in the tree. Schema 1 stays valid and
   unchanged. The catalogue gains three kinds built from tags like drivers: `bsp` (from `bsp.yml`), `board` and
   `shield` (devicetree files with their connectors), so a BSP version is pinned, upgradable and in the SBOM. The
   SBOM adds the vendor tool, the SDK and one modification record per patch.
7. **Status.** `bsp.yml` `status` is one of `import-baseline` (imported, with a baseline), `contract` (passes `kb bsp
   check` with no baseline; the default), `verified` (bench evidence for a board revision) or `released` (a tag
   with that evidence). The catalogue shows it; only `verified` and `released` BSPs are offered without a warning.
8. **ESP32.** There is no code generator. The board is a `.dts` plus `sdkconfig.defaults`, kept in the product HAL
   repository, with ESP-IDF pinned in the image lock. A separate board repository is made only when a second product
   uses the board.

## Consequences

- Every line of a BSP has one known origin: the tool, a hook, a patch with its reason, or our own file.
- A tool upgrade is a repeatable job with a list of patches to re-check, not a hunt.
- Public CI cannot prove regeneration; a local preflight with the pinned tool must, before every push that changes
  a `.ioc`, the tool pin or a patch.
- BSPs stay private until their board is released; the contract and its checks are public in kb-core.

## Alternatives considered

- Hand-maintained start-up code without the vendor tool: loses the vendor's pin and clock validation and every
  update the vendor ships.
- Commit the tool output with hand edits and no patch records: the state that motivated this record.
- One giant patch per variant: hides which change is for what and when it can go.
