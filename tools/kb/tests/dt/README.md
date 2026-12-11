# Devicetree fixtures of the kb tool tests

Inputs of `test_dtcaps.py` and `test_dtload.py` (`kb dt gen`, ADR-0034).

| File | What |
| --- | --- |
| `esp32c6_part.dtsi`, `stm32h747_part.dtsi` | Reduced part trees in the shape of the Zephyr SoC trees: cores, flash, RAM, CAN, CRC, RNG. Written for the tests from datasheet facts; they are not the pinned Zephyr tree and no board uses them |
| `one_domain.dts` | A test board on the ESP32-C6 part: one domain, `app` |
| `two_domains.dts`, `memory.overlay` | A test board on the STM32H747 part: domains `cm7` and `cm4`, and an overlay of `kb,memory-region` nodes |
| `golden/` | The expected `kb_dt_<domain>.hpp`. After a deliberate change: `KB_DT_UPDATE_GOLDEN=1 python3 tools/kb/tests/run.py`, then review the diff |
