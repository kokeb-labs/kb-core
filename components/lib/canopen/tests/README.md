# components/lib/canopen/tests/

Host tests of `kb::canopen`.

| File | Pieces |
| --- | --- |
| `test_cia402.cpp` | Controlword decoding over every 16-bit word against a bit-by-bit reference; every (state, trigger, quick stop option) pair against the transition list written out again in the test; transitions 0 to 16 all reached; the statusword of every state and flag combination and its way back; every option code and every refused code; abort connection; modes |

The tests kill every generated and catalogue mutant of the part (`ci-mutation.yml`); the three that cannot change
behaviour are listed with their reasons in `docs/assurance/equivalent-mutants.yml`.
