#!/usr/bin/env python3
"""The source rule of ADR-0039: library code reaches an atomic read-modify-write only through kb/utils/atomic_rmw.hpp,
and holds no 64-bit atomic.

usage: python3 -I atomics_check.py [--root DIR] FILE...
exit 1 when a file breaks the rule, 0 otherwise.

Comments and string/char literals are blanked first. Reported:
  - a call of a std::atomic read-modify-write member (`.fetch_add(`, `->exchange(`, `.compare_exchange_weak(`, ...) or
    of the free function form (`std::atomic_fetch_or(`, ...): on Armv6-M it becomes an __atomic_* library call that
    arm-none-eabi does not ship. Call kb::utils::FetchAdd, Exchange, CompareExchange ... instead.
  - a std::atomic of a 64-bit type (`std::atomic<uint64_t>`, `std::atomic<double>`, `std::atomic_uint64_t`, ...): no
    32-bit core loads or stores it in one instruction (ADR-0039 point 2).
atomic_rmw.hpp itself is the one file allowed to call the members. The symbol gate (cmake/kb_atomic_gate.cmake) checks
the same on the compiled objects; this check names the line before anything is built, and catches code no probe
instantiates.
"""
from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

ALLOWED = "components/lib/utils/inc/kb/utils/atomic_rmw.hpp"
RMW = "fetch_add|fetch_sub|fetch_and|fetch_or|fetch_xor|exchange|compare_exchange_strong|compare_exchange_weak"
MEMBER = re.compile(r"(?:\.|->)\s*(" + RMW + r")\s*\(")
FREE = re.compile(r"\bstd\s*::\s*atomic_(" + RMW + r")(?:_explicit)?\s*\(")
WIDE = re.compile(r"\bstd\s*::\s*(?:atomic\s*<\s*(?:std\s*::\s*)?(?:u?int64_t|u?int_least64_t|u?int_fast64_t|"
                  r"(?:unsigned\s+|signed\s+)?long\s+long(?:\s+int)?|double|long\s+double)\s*>|"
                  r"(?:atomic_u?int(?:_least|_fast)?64_t|atomic_u?llong)\b)")


def blank(text: str) -> str:
    """Comments and literals become spaces, line breaks kept (so offsets still give line numbers)."""
    out = []
    i, n = 0, len(text)
    while i < n:
        c = text[i]
        if text.startswith("//", i):
            j = text.find("\n", i)
            j = n if j < 0 else j
            out.append(" " * (j - i))
            i = j
        elif text.startswith("/*", i):
            j = text.find("*/", i + 2)
            j = n if j < 0 else j + 2
            out.append(re.sub(r"[^\n]", " ", text[i:j]))
            i = j
        elif c in "\"'":
            # a digit separator (1'000) is not a char literal
            if c == "'" and i > 0 and text[i - 1].isalnum() and i + 1 < n and text[i + 1].isalnum():
                out.append(" ")
                i += 1
                continue
            j = i + 1
            while j < n and text[j] != c:
                j += 2 if text[j] == "\\" else 1
            j = min(j + 1, n)
            out.append(c + re.sub(r"[^\n]", " ", text[i + 1:j - 1]) + c)
            i = j
        else:
            out.append(c)
            i += 1
    return "".join(out)


def check(rel: str, text: str) -> list[str]:
    """The findings of one file, as `path:line: message`."""
    body = blank(text)
    found = []

    def line(offset: int) -> int:
        return body.count("\n", 0, offset) + 1

    if rel != ALLOWED:
        for m in MEMBER.finditer(body):
            found.append(f"{rel}:{line(m.start())}: std::atomic member {m.group(1)}(): use kb/utils/atomic_rmw.hpp "
                         "(ADR-0039 point 3)")
        for m in FREE.finditer(body):
            found.append(f"{rel}:{line(m.start())}: std::atomic_{m.group(1)}(): use kb/utils/atomic_rmw.hpp "
                         "(ADR-0039 point 3)")
    for m in WIDE.finditer(body):
        found.append(f"{rel}:{line(m.start())}: 64-bit atomic `{' '.join(m.group(0).split())}`: no 64-bit atomics "
                     "(ADR-0039 point 2)")
    return found


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n", 1)[0])
    parser.add_argument("--root", default=".", help="repository root; paths are reported relative to it")
    parser.add_argument("files", nargs="*")
    args = parser.parse_args()
    root = Path(args.root).resolve()
    findings = []
    for name in args.files:
        path = Path(name)
        path = path if path.is_absolute() else root / path
        try:
            rel = path.resolve().relative_to(root).as_posix()
        except ValueError:
            rel = path.as_posix()
        findings += check(rel, path.read_text(encoding="utf-8"))
    for f in findings:
        print(f)
    print(f"atomics_check: {len(args.files)} file(s), {len(findings)} finding(s)")
    return 1 if findings else 0


if __name__ == "__main__":
    sys.exit(main())
