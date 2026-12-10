# components/lib/canopen/tests/

Host tests of `kb::canopen`.

| File | Pieces |
| --- | --- |
| `test_device_node.cpp` | The device node on `FakeCanController`: Start checks, the boot-up message, the heartbeat at the 0x1017 period (and none for period 0, then a master's SDO write of 0x1017), expedited SDO upload of 0x1000 and 0x1018, an unknown object abort, 0x2000 through the bound object with its three kinds of refusal as aborts, a wrong-size download, NMT start, stop, pre-operational and an NMT command for another node, a full receive ring counted and not waited for, a controller with one transmit slot (the frame stays queued and goes out later), one node at a time, stop and restart, no allocation after the constructor (a counting `operator new`), reset node and reset communication |
| `compile_fail/` | A binding without `Write`, a ring without `Pop`, a copy of the node: each must fail to compile |
| `test_cia402.cpp` | Controlword decoding over every 16-bit word against a bit-by-bit reference; every (state, trigger, quick stop option) pair against the transition list written out again in the test; transitions 0 to 16 all reached; the statusword of every state and flag combination and its way back; every option code and every refused code; abort connection; modes |

`test_device_node.cpp` runs CANopenNode: it is built everywhere but runs on Linux only (the build container and the
CI runners; `KB_RUN_CANOPEN_NODE_TESTS`), never on a development host.

The tests kill every generated and catalogue mutant of the part (`ci-mutation.yml`); the three that cannot change
behaviour are listed with their reasons in `docs/assurance/equivalent-mutants.yml`.
