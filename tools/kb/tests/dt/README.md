# Devicetree fixtures of the kb tool tests

Inputs of `test_dtcaps.py`, `test_dtcheck.py` and `test_dtload.py` (`kb dt gen`, `kb dt check`, ADR-0034).

| File | What |
| --- | --- |
| `esp32c6_part.dtsi`, `stm32h747_part.dtsi` | Reduced part trees in the shape of the Zephyr SoC trees: cores, flash, RAM, CAN, CRC, RNG. Written for the tests from datasheet facts; they are not the pinned Zephyr tree and no board uses them |
| `one_domain.dts` | A test board on the ESP32-C6 part: one domain, `app` |
| `two_domains.dts`, `memory.overlay` | A test board on the STM32H747 part: domains `cm7` and `cm4`, and an overlay of `kb,memory-region` nodes and flash partitions |
| `requires_met.yaml`, `requires_unmet.yaml`, `images_shared_core.yml` | Inputs of the `KB-DT-CAP-001` and `-002` tests |
| `layout_bad.overlay` | Partition and RAM layout faults on the two-domain test board (`KB-DT-CAP-003`, `-004`) |
| `golden/` | The expected `kb_dt_<domain>.hpp`. After a deliberate change: `KB_DT_UPDATE_GOLDEN=1 python3 tools/kb/tests/run.py`, then review the diff |
