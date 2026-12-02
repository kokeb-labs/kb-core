#!/usr/bin/env python3
# Runs the release tool tests: all of them, or the files matching the pattern given as the first argument
# (ctest: kb_port_sdk runs test_port_sdk.py, kb_release_sbom runs test_release_sbom.py).
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
import os
import sys
import unittest

here = os.path.dirname(os.path.abspath(__file__))
pattern = sys.argv[1] if len(sys.argv) > 1 else "test_*.py"
suite = unittest.defaultTestLoader.discover(here, pattern=pattern)
sys.exit(0 if unittest.TextTestRunner(verbosity=1).run(suite).wasSuccessful() else 1)
