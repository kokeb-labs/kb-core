# The memory map in the devicetree (design: app-architecture KB-0047): flash partitions from `fixed-partitions` nodes
# and the RAM regions of dtcaps, with the layout checks of `kb dt check`:
#   KB-DT-CAP-003  a partition not aligned to its flash's erase-block-size, outside its flash, or overlapping another
#   KB-DT-CAP-004  two RAM regions that overlap, unless one lies wholly inside a plain memory node (a carve-out), or
#                  a plain node lies wholly inside a larger plain one
# Pure: findings are plain data with the file and line of the node.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""`partitions(dt)`, `check_partitions(dt)`, `check_ram(dt)`."""

from . import dtcaps

FIXED = "fixed-partitions"


def flash_of(parts_node):
    """The soc-nv-flash node a `fixed-partitions` node belongs to (its parent), or None."""
    parent = parts_node.parent
    if parent is not None and dtcaps.FLASH_COMPATIBLE in dtcaps.strings(parent, "compatible"):
        return parent
    return None


def partition_nodes(dt):
    """(fixed-partitions node, [enabled partition children]) for every enabled fixed-partitions node, tree order."""
    return [(n, [c for c in n.nodes.values() if dtcaps.enabled(c)])
            for n in dtcaps.enabled_nodes(dt) if FIXED in dtcaps.strings(n, "compatible")]


def partition_label(node):
    """`label`, else the first node label, else the node name without the address."""
    return dtcaps.string(node, "label") or (node.labels[0] if node.labels else node.name.split("@")[0])


def partitions(dt):
    """[{label, flash path, base, offset, size, slot, where, path}] of every partition, sorted by address then label.
    `base` is the flash's address plus the offset (0 when the flash has no reg)."""
    out = []
    for parts, children in partition_nodes(dt):
        flash = flash_of(parts)
        flash_reg = dtcaps.cpu_reg(flash) if flash is not None else None
        base = flash_reg[0] if flash_reg else 0
        for c in children:
            reg = dtcaps.first_reg(c)
            if reg is None:
                continue
            out.append({"label": partition_label(c), "flash": flash.path if flash is not None else None,
                        "base": base + reg[0], "offset": reg[0], "size": reg[1], "slot": dtcaps.string(c, "kb,slot"),
                        "where": dtcaps.where(c), "path": c.path})
    out.sort(key=lambda p: (p["base"], p["label"]))
    return out


def finding(code, node_or_record, message):
    """A tree finding: file and line of the node, its path."""
    if isinstance(node_or_record, dict):
        where, path = node_or_record["where"], node_or_record["path"]
    else:
        where, path = dtcaps.where(node_or_record), node_or_record.path
    file, _, line = where.rpartition(":")
    return {"code": code, "file": file, "line": int(line), "node": path, "message": message}


def overlaps(a_start, a_size, b_start, b_size):
    """True when [a, a+size) and [b, b+size) share a byte."""
    return a_start < b_start + b_size and b_start < a_start + a_size


def inside(a_start, a_size, b_start, b_size):
    """True when [a, a+size) lies wholly in [b, b+size)."""
    return b_start <= a_start and a_start + a_size <= b_start + b_size


def misaligned(value, unit):
    return unit > 0 and value % unit != 0


def check_partition_set(parts, children):
    """KB-DT-CAP-003 findings of one fixed-partitions node."""
    out = []
    flash = flash_of(parts)
    if flash is None:
        return [finding("KB-DT-CAP-003", parts, "fixed-partitions is not a child of a soc-nv-flash node")]
    erase = dtcaps.number(flash, "erase-block-size")
    flash_reg = dtcaps.first_reg(flash)
    if erase is None:
        out.append(finding("KB-DT-CAP-003", flash, "the flash has partitions but no erase-block-size"))
    recs = []
    for c in children:
        reg = dtcaps.first_reg(c)
        if reg is None:
            out.append(finding("KB-DT-CAP-003", c, "a partition needs reg"))
            continue
        off, size = reg
        if size == 0:
            out.append(finding("KB-DT-CAP-003", c, "a partition of size 0"))
        for what, v in (("offset", off), ("size", size)):
            if erase is not None and misaligned(v, erase):
                out.append(finding("KB-DT-CAP-003", c, f"{what} 0x{v:X} is not a multiple of the erase block "
                                                       f"(0x{erase:X})"))
        if flash_reg is not None and off + size > flash_reg[1]:
            out.append(finding("KB-DT-CAP-003", c, f"ends at 0x{off + size:X}, past the flash size 0x{flash_reg[1]:X}"))
        recs.append((off, size, c))
    recs.sort(key=lambda r: (r[0], r[2].path))
    for i, (off, size, c) in enumerate(recs):
        for off2, size2, c2 in recs[i + 1:]:
            if overlaps(off, size, off2, size2):
                out.append(finding("KB-DT-CAP-003", c2, f"overlaps {c.path} ({partition_label(c)})"))
    return out


def check_partitions(dt):
    """KB-DT-CAP-003 findings of the whole tree, plus partition labels used twice."""
    out = []
    for parts, children in partition_nodes(dt):
        out += check_partition_set(parts, children)
    seen = {}
    for p in partitions(dt):
        ident = partition_identifier(p["label"])
        if ident in seen:
            out.append(finding("KB-DT-CAP-003", p, f"label {p['label']} gives {ident}, as {seen[ident]} does"))
        seen.setdefault(ident, p["path"])
    return out


def partition_identifier(label):
    """`slot-a` -> `kPartSlotA`."""
    return "kPart" + dtcaps.identifier(label)[1:]


def ram_records(dt):
    """Every enabled memory node with a usable reg: (record, is a kb,memory-region)."""
    out = []
    for node in dtcaps.memory_nodes(dt):
        r = dtcaps.region_of(node)
        if r is not None:
            out.append((r, "kb,memory-region" in dtcaps.strings(node, "compatible")))
    out.sort(key=lambda x: (x[0]["base"], x[0]["path"]))
    return out


def check_ram(dt):
    """KB-DT-CAP-004: two overlapping RAM regions. Allowed only when a kb,memory-region lies wholly inside a plain
    memory node (a carve-out of that RAM), when a plain memory node lies wholly inside a larger plain one (the shared
    memory that Zephyr's ESP32-S3 tree cuts out of SRAM1), or when one node is the parent of the other (a SoC tree that splits a RAM
    block into child regions). Otherwise two regions must not overlap; a partial overlap is always an error."""
    out = []
    recs = ram_records(dt)
    for i, (a, a_kb) in enumerate(recs):
        for b, b_kb in recs[i + 1:]:
            if not overlaps(a["base"], a["size"], b["base"], b["size"]):
                continue
            nested = b["path"].startswith(a["path"] + "/") or a["path"].startswith(b["path"] + "/")
            plain_in_plain = (not a_kb and not b_kb and a["size"] != b["size"]
                              and (inside(a["base"], a["size"], b["base"], b["size"])
                                   or inside(b["base"], b["size"], a["base"], a["size"])))
            carve = (nested or plain_in_plain
                     or (a_kb and not b_kb and inside(a["base"], a["size"], b["base"], b["size"]))
                     or (b_kb and not a_kb and inside(b["base"], b["size"], a["base"], a["size"])))
            if not carve:
                out.append(finding("KB-DT-CAP-004", b, f"overlaps {a['path']} ({a['where']})"))
    return out
