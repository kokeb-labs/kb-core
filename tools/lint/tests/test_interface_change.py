# The interface-change check (tools/lint/interface_change.py, ADR-0040).
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
from interface_change import check  # noqa: E402

CONTRACT = "components/lib/interfaces/inc/kb/interfaces/i2c.hpp"
VOCAB = "components/lib/utils/inc/kb/utils/status.hpp"
HELPER = "components/lib/utils/inc/kb/utils/ring_buffer.hpp"
ADRS = {"0006", "0040"}


class InterfaceChange(unittest.TestCase):
    def test_outside_the_interface_needs_nothing(self):
        self.assertEqual(check([HELPER, "docs/index.md"], [], ADRS), [])

    def test_contract_change_without_entry_fails(self):
        self.assertEqual(len(check([CONTRACT], ["- something else"], ADRS)), 1)

    def test_vocabulary_header_counts(self):
        self.assertEqual(len(check([VOCAB], [], ADRS)), 1)

    def test_entry_with_existing_adr_passes(self):
        self.assertEqual(check([CONTRACT], ["- **Interface change**: `I2cBus` gains a probe (ADR-0040)."], ADRS), [])

    def test_adr_may_be_on_another_added_line(self):
        added = ["- **Interface change**: `Status::Busy` added,", "  see ADR-0006."]
        self.assertEqual(check([VOCAB], added, ADRS), [])

    def test_entry_without_adr_fails(self):
        self.assertEqual(len(check([CONTRACT], ["- **Interface change**: a new member."], ADRS)), 1)

    def test_unknown_adr_fails(self):
        self.assertEqual(len(check([CONTRACT], ["- **Interface change**: see ADR-9999."], ADRS)), 1)

    def test_editorial_needs_no_adr(self):
        self.assertEqual(check([CONTRACT], ["- **Interface change (editorial)**: comment wording."], ADRS), [])

    def test_interface_host_port_is_not_the_contract(self):
        self.assertEqual(check(["components/lib/interfaces/host/inc/kb/interfaces/host/fake_i2c.hpp"], [], ADRS), [])


if __name__ == "__main__":
    unittest.main()
