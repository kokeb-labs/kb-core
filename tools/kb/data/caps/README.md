# tools/kb/data/caps/

What a compatible says about the part, for `kb dt gen` (the `kb::dt::caps` section of `kb_dt_<domain>.hpp`) and
`kb dt check` (`KB-DT-CAP-*`). Plain YAML, one file per family, read in name order; a compatible listed twice is an
error. Written by hand. `verified: true` with `source:` means the compatible string was found on a node of the pinned
Zephyr tree (`kb dt fetch`, ADR-0034 point 6) in that file; `verified: false` means it lies outside the fetched paths
and is unchecked. FPU values come from the core names and vendor documentation, not from a datasheet in this
repository. No board or product value lives here.

| Key | What |
| --- | --- |
| `cpus.<compatible>.kind` | Core kind written to `kCoreKind` |
| `cpus.<compatible>.fpu` | `none`, `single`, `double`, or `optional`: the part decides, so the `cpu` node must carry `kb,fpu` |
| `engines.<class>` | Entries (`compatible`, `verified`, `source`) whose compatibles count as one engine of the class when enabled and owned by the domain. Classes: `can`, `crc`, `rng`, `hash`, `aes` |

Adding a part with a known core and known engines needs no change here. A new core compatible is one `cpus` entry; a
new engine compatible is one line under its class.
