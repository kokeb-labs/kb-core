# tools/kb/data/caps/

What a compatible says about the part, for `kb dt gen` (the `kb::dt::caps` section of `kb_dt_<domain>.hpp`) and
`kb dt check` (`KB-DT-CAP-*`). Plain YAML, one file per family, read in name order; a compatible listed twice is an
error. Written by hand; `verified: false` marks a string not yet checked against the pinned Zephyr tree
(ADR-0034 point 6). No board or product value lives here.

| Key | What |
| --- | --- |
| `cpus.<compatible>.kind` | Core kind written to `kCoreKind` |
| `cpus.<compatible>.fpu` | `none`, `single`, `double`, or `optional`: the part decides, so the `cpu` node must carry `kb,fpu` |
| `engines.<class>` | Compatibles that count as one engine of the class when enabled and owned by the domain. Classes: `can`, `crc`, `rng`, `hash`, `aes` |

Adding a part with a known core and known engines needs no change here. A new core compatible is one `cpus` entry; a
new engine compatible is one line under its class.
