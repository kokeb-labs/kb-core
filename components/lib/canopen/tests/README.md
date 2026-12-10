# components/lib/canopen/tests/

Host tests of `kb::canopen`.

| File | Pieces |
| --- | --- |
| `test_glue.cpp` | The driver layer without the node (a listed boundary file, it includes the stack's headers): a frame without a free slot queued and sent later, a send over a waiting frame as overflow, re-initialising a waiting transmit object, which frames "clear pending SYNC PDOs" drops and reports as late, and the receive object match on identifier, mask, remote bit and 29-bit frames |
| `test_device_node.cpp` | The device node on `FakeCanController`: Start checks, the boot-up message, the heartbeat at the 0x1017 period (and none for period 0, then a master's SDO write of 0x1017), expedited SDO upload of 0x1000 and 0x1018, an unknown object abort, 0x2000 through the bound object with its three kinds of refusal as aborts, a wrong-size download, NMT start, stop, pre-operational and an NMT command for another node, a full receive ring counted and not waited for, a controller with one transmit slot (the frame stays queued and goes out later), one node at a time, stop and restart, no allocation after the constructor (a counting `operator new`), reset node and reset communication, bus-off (EMCY, back to pre-operational, the queue drains after recovery), the receive-overflow EMCY, a 29-bit and a remote frame on the SDO identifier, a ring of more than 64 frames, `Step` called from inside the stack, a failed `Start`, frames left in the ring over a stop and start |
| `compile_fail/` | A binding without `Write`, a ring without `Pop`, a copy of the node: each must fail to compile |
| `test_types.cpp` | The plain types of the node's headers, with no stack: the NMT values of the CiA 301 heartbeat, and the zero start value of every field of the configuration, the status and the identity |
| `test_cia402.cpp` | Controlword decoding over every 16-bit word against a bit-by-bit reference; every (state, trigger, quick stop option) pair against the transition list written out again in the test; transitions 0 to 16 all reached; the statusword of every state and flag combination and its way back; every option code and every refused code; abort connection; modes |

`test_device_node.cpp` runs CANopenNode: it is built everywhere but runs in the build container and on the CI runners
only (`KB_RUN_CANOPEN_NODE_TESTS`, on by default when `KOKEB_CI_CONTAINER=1` or `GITHUB_ACTIONS=true`;
`tools/preflight.sh` sets the first for its container), never on a development host. `test_glue.cpp` follows the same
rule.

The tests kill every generated and catalogue mutant of the part (`ci-mutation.yml`); the four that cannot change
behaviour are listed with their reasons in `docs/assurance/equivalent-mutants.yml`.
