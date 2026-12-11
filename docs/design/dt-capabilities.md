# Devicetree capabilities

Status: provisional. `kb dt gen` writes the capability and memory sections of `kb_dt_<domain>.hpp`; the other parts
of ADR-0034 point 8 (buses, devices, aliases, channels, runtime ranges) and the K7 v1 rules (`KB-DT-BND-*`,
`KB-DT-OWN-*`, `KB-DT-SAF-*`) are not built yet. The capability header and its data files amend ADR-0034 points 5, 8
and 10; that amendment is still to be written, so names may change before it is accepted.

## Why

A HAL or an application must not guess what the part gives: how many cores a domain runs on, whether it has an FPU
and of which precision, the flash erase and write units, which RAM a DMA master reaches or a reset keeps, and how
many CAN controllers or which crypto, CRC and RNG engines are there. These are facts of the merged devicetree. They
are derived from it, not written by hand a second time, and a HAL's needs are checked against them at build time.

## Inputs

1. The merged tree (ADR-0034 point 2): the layers in order, through the host C preprocessor with the flags of
   ADR-0034 point 6 except `-P` (line markers stay, so a finding names the file and line of a node), then the vendored
   `dtlib`. A layer's `/dts-v1/;` is blanked and stated once at the top, so a board file that names the header can
   follow the SoC layer.
2. `tools/kb/data/caps/*.yml`: which `cpu` compatible is which core kind and FPU, and which compatibles count as a
   CAN controller, CRC, RNG, hash or AES engine. Each string is marked `verified: false` until it is checked against
   the pinned Zephyr tree.

Only facts no standard binding carries get a `kb,` property: `kb,fpu` on a `cpu` node whose part makes the FPU
optional (`arm,cortex-m7`, `arm,cortex-m33`, `espressif,riscv`), and `kb,retained` on a `kb,memory-region` node.
Neither is in a binding yet; both go into the ADR-0034 amendment.

## Rules of the derivation

- **Domains**: every `kb,owner` value of an enabled node. A node is enabled when its own `status` and every
  ancestor's are absent, `okay` or `ok`.
- **Ownership** (ADR-0034, amendment 2026-12-11): `kb,owner` on a bus or soc node is inherited by every child
  below it. The nearest ancestor with `kb,owner` wins, and a child may name its own domain. A disabled ancestor
  disables its children, so they own nothing. Two places never inherit: `cpu` nodes under `/cpus` need their own
  `kb,owner` (the core rules below are unchanged), and `/chosen` only points at nodes: the
  node it points at keeps its own owner. Flash and engines use the inherited owner; memory regions still use
  `kb,domains`. The domain list itself is unchanged: the values named on enabled nodes.
- **Cores**: the enabled `cpu` nodes under `/cpus` with `kb,owner` equal to the domain; every `cpu` node when none
  names an owner and the tree has a single domain (a part with one domain). With several domains and no owned `cpu`
  the tree cannot say whose core is whose: the domain has no core, `kb dt gen` reports it and `kb dt check` shows it as
  a core count of 0, both asking for `kb,owner` on every `cpu` node. A domain with no core, or with cores of
  different kinds, is an error.
- **FPU**: `kb,fpu` on the node, else a RISC-V core's `riscv,isa-extensions` (`d` double, `f` single, else
  none), else the data file; `optional` in the data file without `kb,fpu` is an error. A
  domain's FPU is the weakest of its cores.
- **Flash**: the only enabled `soc-nv-flash` node the domain owns (`kb,owner`: a dual-core part runs each core from
  its own bank), else `chosen { zephyr,flash }` (a chosen node that is disabled is an error: it does not
  count), else the only enabled `soc-nv-flash` node; two or more without
  `chosen` is an error. `erase-block-size` and `write-block-size` are required on it. No flash node gives
  `kFlashKnown = false`; a flash node without `reg` (the ESP32-C6: the module sets the size) gives `kFlashBytes = 0`.
- **Engines**: enabled nodes owned by the domain, counted by the class of their first compatible the data lists.
- **RAM regions**: `kb,memory-region`, `mmio-sram`, `arm,dtcm`, `arm,itcm`, `st,stm32-backup-sram` and
  `device_type = "memory"` nodes, at CPU addresses (translated through every parent's `ranges`). The name is `kb,region-name`,
  else `zephyr,memory-region`, else the first label, else the node name; the constant is `k` plus the name in camel
  case. Two names with the same constant, a node without `reg` and a region past 32-bit addresses are errors.
  `kb,cache` applies only to `kb,memory-region` (default `none`, ADR-0032); other memory nodes are `Unspecified`.
  Regions are sorted by base address, then name.

## The header

`kb_dt_<domain>.hpp`, self-contained, `constexpr` data only, for the image of that domain (two domain headers in one
translation unit would declare the `kb::dt` types twice). The banner names the layers by base name so the bytes do not
depend on the checkout path. Reference: [the kb tool](../kb-tool.md).

## Needs and their checks

A HAL states what it needs per domain in `requires.yaml` (format and exit codes: [the kb tool](../kb-tool.md)).
`kb dt check` reports:

- `KB-DT-CAP-001`: a need the tree does not meet (fewer cores or CAN controllers, a weaker FPU, an absent engine,
  no flash geometry, no DMA-capable, non-cacheable or retained region the domain may use), or a needed domain that no
  enabled node owns. A flag need set to `false` is always met.
- `KB-DT-CAP-002`: a core that runs more domains, over all images of the deployment, than the HAL's
  `max_domains_per_core` (a HAL that has not shown two safety contexts on one core says 1).

The application's own needs are C++, not YAML (a `constexpr` struct checked by `static_assert` against
`kb::dt::caps` in each image entry); `kb dt check` does not read them. The `images:` list is the deployment shape of
the application architecture (`name`, `core`, `domains`); `kb-image.yml` schema 2 is not settled (ADR-0034, open at
acceptance), so only those keys are read.

## Partitions and the layout rules

Flash partitions use the standard `fixed-partitions` binding as a child of the `soc-nv-flash` node, with `label` and
`kb,slot` for update slots (application architecture 4.3). `kb dt gen` lists every enabled partition in
`kb::dt::mem::kPartitions`. `kb dt check` always runs:

- `KB-DT-CAP-003`: offset and size whole erase blocks of their flash, inside the flash, no overlap, size not 0, labels
  giving distinct constants.
- `KB-DT-CAP-004` (proposed, not in the application architecture list): RAM regions do not overlap, except a
  `kb,memory-region` carved wholly out of a plain memory node, and a node and its own child (a SoC tree that splits
  a RAM block into child regions).

Each finding prints as `file:line: error CODE [node]: message`. `KB-DT-CAP-001` takes file and line from the need in
`requires.yaml` and lists the tree nodes with their own `(file:line)`; `-003` and `-004` take them from the tree node
and show its path.

Not built: the image-fits-its-slot check (it needs the linker's size report) and the check that every image agrees on
shared regions, which holds by construction while every image is generated from one tree.

## Views: `kb dt export`

The memory map is also written as files other tools read, by `kb dt export` ([the kb tool](../kb-tool.md)): the
partitions as JSON (the bridge to kb-boot's `kbmap.py dt-regions`: it needs `label`, `flash`, `offset`, `size` and
`slot`, which the JSON carries under those names), the ESP-IDF `partitions.csv` (from `kb,esp-type` and
`kb,esp-subtype` on each partition, never guessed), a linker `MEMORY` fragment per domain and a memory-map table per
domain. Each is derived from the tree and the data of `kb dt gen`, nothing else.

## Per-core RAM

A plain SoC memory node (`mmio-sram`) says nothing about which core reaches it, so a dual-core part lists, for
example, the Cortex-M7 DTCM for the Cortex-M4 domain too. `kb dt gen` already honours `kb,domains` on any memory node;
the property is in the `kb,memory-region` binding only. The proposal (for the ADR-0034 amendment) is to allow it on
plain memory nodes as well, written in the HAL's memory overlay, never in kb-core.

## Evidence on real trees

Run on 2026-12-11 against the tree `kb dt fetch` pinned (Zephyr v4.5.0, commit
`41d10b59730406bbab4ca9f1fbbe9e96aafb4966`, 781 files, lock verified), from the root of that folder.

| Command | Result |
| --- | --- |
| `kb dt check dts/arm/st/h7/stm32h747Xi_m7.dtsi -I include -I dts/common -I dts/arm -I dts -I dts/arm/st/h7` | clean |
| the same for `stm32h747Xi_m4.dtsi` | clean |
| `kb dt check dts/riscv/espressif/esp32c6/esp32c6.dtsi` (and `esp32c6_common.dtsi`), include folders `include`, `dts/common`, `dts`, `dts/riscv`, `dts/riscv/espressif` | clean |
| `kb dt check dts/xtensa/espressif/esp32s3/esp32s3.dtsi` | clean after `dts/xtensa/xtensa.dtsi` joined `zephyr-paths.txt` (fetched again, 782 files, lock verified); before, the preprocessor stopped at that include, and then `ipmmem0` and `shm0` (plain `mmio-sram` nodes inside SRAM1) showed KB-DT-CAP-004 until plain nodes wholly inside a larger plain node counted as carve-outs |
| `kb dt gen` on the SoC file alone | refused, as designed: "the tree names no domain (no `kb,owner` on an enabled node)"; Zephyr trees carry no `kb,owner` |
| `kb dt gen` on `stm32h747Xi_m7.dtsi` plus an overlay naming `cpu0` and `flash0` `kb,owner = "cm7"` | refused until the overlay also gives `kb,fpu` (the Cortex-M7 FPU is optional on the part): the rule fires on the real tree |
| the same with `kb,fpu = "double"` | `kb_dt_cm7.hpp`: 1 core `cortex-m7`, FPU double, flash 0x100000 bytes, erase 131072, write 32 |
| `stm32h747Xi_m4.dtsi` plus an overlay naming `cpu1` and `flash1` `kb,owner = "cm4"` | `kb_dt_cm4.hpp`: 1 core `cortex-m4`, FPU single, flash 0x100000 bytes, erase 131072, write 32 |

The two H747 files are alternatives, not layers: each deletes the other core's `cpu` and flash node, so one merged
tree with both domains is made by the HAL's board layer, not by loading both files. Both generated headers report
zero CAN controllers and no CRC or RNG engine because the SoC file leaves those nodes disabled; a board layer enables
them. Overlays and generated headers were written to a scratch folder, not committed.

## What is not done yet

TrustZone and MPU region counts, the image-fits-its-slot check, pin-mux data (the `hal_stm32` and `hal_espressif`
modules are not fetched: no rule reads `pinctrl-0` yet), and the replacement of the reduced part trees of the tests
by the fetched SoC trees (the fetch itself, ADR-0034 point 6, is done: `kb dt fetch`).
