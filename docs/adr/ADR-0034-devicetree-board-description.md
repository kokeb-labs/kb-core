# ADR-0034: Devicetree is the board description

Status: Accepted, provisional until K7 v1 (owner decision, 2026-12-05). Points 1-6 are settled; point 10 is cut to K7
v1; the rest is built when a bench bug asks. The number is provisional until the record is merged.

## Context

Board facts live in three places today: `board.yml` holds DMA regions, buffers and streams (ADR-0033); `kb-image.yml`
schema 1 holds a bus and a thread model per driver, placed by hand (ADR-0009, ADR-0014); and the configurator guesses
pin budgets from rough counts in `platforms.json`. None of them knows which pins a board really routes, which
connector a carrier plugs into, or which core owns a peripheral. The site checks `CFG-BUS-*`, `CFG-THR-*` and
`CFG-GPIO-*` work on estimates.

Devicetree is the standard format for this. Linux and Zephyr use it, it has a compiler (`dtc`), a Python library
(Zephyr's `python-devicetree`), a binding format, and agents already know it. kb-core must still hold no board or
product value: it may hold the tools, the rules and the generic bindings, never a board.

## Decision

1. **Format.** A board is described in devicetree source (`.dts`, `.dtsi`, `.overlay`) checked against
   Zephyr-style YAML bindings. We use the format and the Python library, not the Zephyr RTOS or its build system.
2. **Layers.** The merged tree is built in a fixed order: SoC `.dtsi` (from the pinned Zephyr tree), the board
   `.dts` (from a BSP or board repository, ADR-0035), shields in the order the image lists them, then the image's
   overlays in order. A shield names only connector nodes and their labels, never an MCU pin (`KB-DT-SHD-001`), so
   a carrier moves to any module with the same connector.
3. **One tree per board.** Cores are domains, not separate trees. Each bus and peripheral node carries
   `kb,owner = "<domain>"`; every output is produced per domain. One tree keeps one truth, and the checker refuses
   double claims (`KB-DT-OWN-*`).
4. **Bindings and the `kb,` prefix.** Our compatibles and properties use the `kb,` vendor prefix. Zephyr's own
   bindings are reused where they fit, fetched from the pinned Zephyr commit with their notices. Where a binding
   lives:

   | Binding | Lives in |
   | --- | --- |
   | Generic ones: `kb-device.yaml` (`kb,owner`, `kb,evidence`, `kb,dedicated-pins`), connector, memory region, `kb,gpio-pins`, `kb,middleware`, bus, channel | kb-core `dts/bindings/` |
   | A chip, with its `kb,probe` identity read | the driver repository |
   | A connector family of one module or board | that BSP or board repository |
   | A product connector | the product repository |

   kb-core never holds a binding whose name or content is a board or product.
5. **Properties, schema version 1.** `kb,owner`, `kb,thread-model` (`owner` or `guarded`, on a bus; replaces
   `buses.<id>.model` of image schema 1), `kb,evidence`, `kb,probe`, `kb,safe-state`, `kb,held-at-reset`,
   `kb,pullups`, `kb,runtime-*` ranges, `kb,firmware-only`, `kb,extension`, and the memory and DMA properties of
   point 9. Every pin of the part appears once: in a peripheral's `pinctrl-0`, in `kb,dedicated-pins` (pins the part
   fixes, with no pin-mux entry), or as a child of the `kb,gpio-pins` node (plain GPIOs, and signals of a peripheral
   the variant leaves off, with `kb,label`, `kb,signal` and `kb,owner`). Middleware the vendor tool sets up (RTOS,
   network and USB stacks, inter-core frameworks) is a `kb,middleware` node with `kb,owner`, so ownership is
   checked like a peripheral's. A connector of several physical parts lists them in `kb,parts`; pin n of part i is
   number i * `kb,part-stride` + n and is written `<part>-<n>` (`J2-45`). An unknown `kb,` property is an error
   (`KB-DT-BND-002`), so a misspelt safety property never passes silently. A fact the bindings do not have yet goes
   under `kb,extension`; promoting it to a binding property raises the binding schema version.
6. **Pinned tools.** Nothing is installed from a package index at build time.

   | Tool | Pin | How it reaches a build | Licence |
   | --- | --- | --- | --- |
   | `python-devicetree` (`dtlib`, `edtlib`) | Zephyr `v4.5.0`, commit `41d10b59730406bbab4ca9f1fbbe9e96aafb4966`, path `scripts/dts/python-devicetree/src/devicetree` | Vendored under `third_party/python-devicetree/` with its licence and a `VENDOR.yml` (repository, tag, commit, upstream path, SHA-256 of every file); a unit test recomputes the hashes. The notices go in a root `NOTICE` file. Listed as SOUP in `docs/assurance/soup.md`, in the vulnerability scan scope and in the release SBOM | Apache-2.0 (`__init__.py`, `grutils.py`) and BSD-3-Clause (`dtlib.py`, `edtlib.py`, `_private.py`), per each file's SPDX header |
   | SoC `.dtsi` files and `dt-bindings` headers | the same Zephyr commit | Sparse checkout of a path list (`tools/kb/data/dt/zephyr-paths.txt`) into a cache outside the repository; the fetch refuses any other commit | Apache-2.0 |
   | `dtc` | `v1.7.2`, commit `2d10aa2afe35527728db30b35ec491ecb6959e5c` | Not vendored. A fetch script clones the tag, checks the commit and builds it into a cache outside the repository; CI caches the build by commit. Used only as a second check (`dtc -W` warnings, merged tree to `.dtb`) | GPL-2.0-or-later, a build tool only: never linked, never shipped |
   | C preprocessor | the host compiler's | `-E -P -x assembler-with-cpp -nostdinc -undef -D__DTS__`, the same flags Zephyr uses; the compiler and version go in the board report | n/a |

   PyYAML, which the kb tool already uses, reads the bindings. A missing `dtc` on a workstation is a reported skip
   (`KB-DT-W02`); in CI it is an error. The commits above are the pins; the per-file SHA-256 manifest is
   `third_party/python-devicetree/VENDOR.yml`, checked by `tools/kb/tests/test_vendor_devicetree.py`.
7. **Commands.** `kb dt gen -o DIR` writes the outputs from `kb-image.yml` schema 2 and its lock. `kb dt gen --check`
   fails when a committed output is stale. `kb dt check` runs the `KB-DT-*` rules on the merged tree (exit 0 clean,
   1 findings, 2 bad input, like `kb resolve`). `kb dt show [--domain D] [--json]` prints the merged tree; it never
   writes one. Same inputs give the same bytes.
8. **Outputs, per domain.**

   | Output | Content |
   | --- | --- |
   | `kb_final_<domain>.dts` | The merged tree as that domain sees it, for review |
   | `kb_dt_<domain>.hpp` | `constexpr` data only: buses with owner and thread model; devices with bus, chip select, mode, clock and timing; aliases; channels; `kb,runtime-*` ranges. No code, no vendor types, no parsing on the target. The record types are defined in the generator (`tools/kb`, Python); each header is self-contained and declares the plain structs it uses, so no kb-core C++ part depends on it |
   | `kb_drivers.cmake` | The drivers and handler bindings to compile for the domain, from the compatibles it owns (`KB_ENABLE_<DRIVER>`), checked against the lock |
   | `board_dma.*`, `kb_dma.ld`, `board_mpu.hpp` | As today (ADR-0033), fed from memory and DMA nodes |
   | `kb-board-report.md` | Every `native()` use, every `kb,firmware-only` node, every runtime-configurable item, every `kb,extension` property, the tool versions and inputs with their hashes, and what was not checked |
   | `sdkconfig.kb` | ESP-IDF only: options the tree implies. Never overrides a value the product set |

9. **DMA from memory nodes.** A memory region is a `kb,memory-region` node: `reg`, `kb,region-name`, `kb,cache`
   (default `none`, ADR-0032), `kb,dma-capable`, `kb,dma-masters`, `kb,domains` and `kb,source` (the reference
   manual table the reach comes from). Devices use the standard `dmas` and `dma-names`. Rules R1 to R15 and their
   vectors stay unchanged: the generator turns the tree into the model they already check. This amends ADR-0033
   point 1: once the example boards move, `board.yml` is no longer an input.
10. **Checks.** `kb dt check` replaces the site's bus, thread and pin checks with exact ones on the merged tree.
    Each rule gets a pass and a fail vector under `tests/dt/vectors/`.

    **K7 v1 scope (decided 2026-12-05).** Only these are built first: the merge of the layers (point 2), binding
    validation (`KB-DT-BND-*`), ownership (`KB-DT-OWN-*`), `KB-DT-SAF-002` and `-003`, and the per-domain header and
    shared section of point 8. Every other rule family in the table below (BUS, THR, PIN, SHD, ALS, I2C, the IRQ, timer
    and channel rules of ADR-0036, DMA R rules) is "added when a bench bug asks": the table says where each rule
    will go, not that it exists. None of `kb dt gen`, `check` or `show` exists yet.

    | Today | Becomes |
    | --- | --- |
    | `CFG-BUS-001` bus kind the driver supports | `KB-DT-BUS-001`: the device's parent bus matches its binding's `on-bus` |
    | `CFG-BUS-002` bus name pattern | retired: names are node labels |
    | `CFG-BUS-003` bus index exists | `KB-DT-BUS-003`: the bus node exists in the SoC tree and has `status = "okay"` |
    | `CFG-BUS-004`, `-005` point to point, one protocol | `KB-DT-BUS-004`, `KB-DT-BUS-005` |
    | `CFG-BUS-008` model on an unused bus | `KB-DT-BUS-008` (warning): an enabled bus with no device and no use |
    | `CFG-BUS-010` I2C addresses can each be set apart | `KB-DT-BUS-010`: two devices with the same `reg` on one bus |
    | `CFG-BUS-011` example address assignment | retired: addresses are fixed in the tree, nothing to suggest |
    | `CFG-BUS-012` device without a known address | retired: `reg` is required by the I2C device binding |
    | `CFG-BUS-013` ADC channels fit | `KB-DT-BUS-013`: an ADC channel used twice or absent on its instance |
    | `CFG-THR-001` to `-003` | `KB-DT-THR-001` to `-003` on `kb,thread-model` |
    | `CFG-GPIO-001` bus pins fit the free GPIO | `KB-DT-PIN-001`: one pin claimed by two functions |
    | `CFG-GPIO-002` optional control pins may not fit | retired: every pin in the tree is a real claim, checked by `KB-DT-PIN-001` |
    | `CFG-GPIO-003` board's free GPIO unknown | retired: there is no estimate to make |
    | new | `KB-DT-SHD-001` shield uses an MCU pin; `KB-DT-OWN-001` bus without exactly one owner, `-002` device owned by another domain than its bus; `KB-DT-ALS-001` alias a HAL requires is missing; `KB-DT-SAF-001` safety output without `kb,safe-state` or `kb,held-at-reset`; `KB-DT-I2C-001` I2C bus without `kb,pullups`; `KB-DT-BND-001` node or property its binding does not allow; `KB-DT-BND-002` unknown `kb,` property; IRQ, timer and channel rules of ADR-0036; `KB-DT-DMA-R01` to `-R15`, the R rules under this prefix |

    The site keeps `CFG-BUS/THR/GPIO` for schema 1 images until it moves to schema 2 (configurator phase).

## Open at acceptance

- Three properties named by no record yet (`kb,stop-kind`, `kb,owner-context`, `kb,transport-of`): `kb,stop-kind` is
  added by ADR-0037 §8; the other two are deferred by name (`kb,owner` already gives the owner domain; the context is
  a HAL table fact).
- `kb-image.yml` schema 2 and coexistence with a Zephyr SDK install are not settled.

## Not in scope

- The Zephyr RTOS, its CMake build, and `west` as a required tool.
- A devicetree blob or any tree parsing on the target; overlays applied at run time.
- Generated driver instantiation code. The board binding file that creates port objects stays written by people
  or agents and is counted by the checker; per-compatible macros may come after a third board.
- Pin muxing on STM32 and Renesas: the vendor tool owns pins there (ADR-0035). The tree is the pin authority only on
  ESP32 and on host.
- `dtc` or the vendor tools in the browser configurator, and a visual editor that writes trees.
- Linux `dt-schema` (JSON Schema) bindings.

## Consequences

- One description per board; buses, addresses and pins are checked exactly instead of estimated.
- `kb-image.yml` schema 2 (board, shields, overlays) replaces the per-driver bus list; schema 1 keeps working.
- kb-core gains a vendored Apache-2.0 parser and a GPL build tool used outside the product; both are pinned and
  listed.
- Every driver needs a binding and a `kb,probe` before a board can use it through the tree.

## Alternatives considered

- Extend `board.yml`: our own format, our own tools, no layering, nothing agents already know.
- Adopt Zephyr fully: replaces the RTOS and build choices of ADR-0015 and the ports for one description format.
- Linux `dt-schema`: a heavier toolchain, and its bindings do not carry our ownership and safety properties.
- The vendor tool's project file as the description: vendor-specific, absent on ESP32 and host, a second truth.

## Amendment 2026-12-11: `kb,owner` is inherited

Decision (owner, 2026-12-11): the `kb,owner` of a bus or soc node is inherited by all nodes below it. The nearest
ancestor with `kb,owner` wins, and a child may override it with its own `kb,owner`. A disabled ancestor still disables
its children. The `cpu` nodes under `/cpus` keep needing an explicit `kb,owner`, because a core is the thing a domain
is defined by and the derivation must not guess it. Nodes under `/chosen` do not inherit:
they point at other nodes, and the pointed-at node keeps its own owner. Rules KB-DT-CAP-001 to 004 are unchanged;
only the question "which domain owns this node" now looks up the tree.

Rationale: a peripheral bus belongs to one core in nearly every real part, so naming the owner on each child repeats
one fact many times and a forgotten child silently drops a CAN controller or engine from its domain. Inheritance
states the fact once, matches how `status` already flows down, and the nearest-wins override keeps the exception (one
peripheral given to the other core) a single line. The result is deterministic: it depends only on the tree.
