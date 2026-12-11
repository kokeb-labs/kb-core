# Capabilities of a domain, derived from the merged devicetree and the data files of tools/kb/data/caps/, and the
# `kb::dt::caps` and `kb::dt::mem` sections of `kb_dt_<domain>.hpp` (design: app-architecture section 4.2). Pure: the
# same tree and data always give the same bytes. Nothing here parses on the target; the header is constexpr data.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""`derive(dt, domain, data) -> (caps, errors)` and `render(caps, inputs) -> str`."""

import os
import re

from . import yamlio

DATA_DIR = os.path.join(os.path.dirname(__file__), "data", "caps")

FPUS = ("none", "single", "double")
FPU_ENUM = {"none": "None", "single": "Single", "double": "Double"}
CPU_FPUS = FPUS + ("optional",)

# Engine classes in header order: (class, constant, kind). "count" is a number, "bool" a presence flag.
ENGINES = (
    ("can", "kCanControllers", "count"),
    ("crc", "kCrcEngine", "bool"),
    ("rng", "kRng", "bool"),
    ("hash", "kHashEngine", "bool"),
    ("aes", "kAesEngine", "bool"),
)
ENGINE_CLASSES = tuple(e[0] for e in ENGINES)

CACHE_ENUM = {"none": "None", "write-through": "WriteThrough", "write-back": "WriteBack", None: "Unspecified"}
# RAM nodes. arm,dtcm/arm,itcm: the Cortex-M7 tightly coupled memories; st,stm32-backup-sram: the retained backup
# SRAM (dts/arm/st/h7/stm32h7.dtsi of the pinned Zephyr tree).
MEMORY_COMPATIBLES = ("kb,memory-region", "mmio-sram", "arm,dtcm", "arm,itcm", "st,stm32-backup-sram")
FLASH_COMPATIBLE = "soc-nv-flash"

DOMAIN = re.compile(r"^[a-z][a-z0-9_]*$")
U32_MAX = 0xFFFFFFFF


class CapsError(Exception):
    """The data files are malformed."""


# ---- data files -------------------------------------------------------------------------------------------------


def merge_data(docs):
    """One data set from [(file name, document)]: {"cpus": {compatible: facts}, "engines": {compatible: class}}.
    Raises CapsError for a malformed entry or a compatible listed twice."""
    cpus, engines = {}, {}
    for name, doc in docs:
        if not isinstance(doc, dict) or doc.get("schema") != 1:
            raise CapsError(f"{name}: expected a mapping with schema: 1")
        for compat, facts in (doc.get("cpus") or {}).items():
            if compat in cpus:
                raise CapsError(f"{name}: cpu {compat} is listed twice")
            if not isinstance(facts, dict) or not isinstance(facts.get("kind"), str):
                raise CapsError(f"{name}: cpu {compat} needs a kind")
            if facts.get("fpu") not in CPU_FPUS:
                raise CapsError(f"{name}: cpu {compat}: fpu must be one of {', '.join(CPU_FPUS)}")
            cpus[compat] = {"kind": facts["kind"], "fpu": facts["fpu"]}
        for cls, compats in (doc.get("engines") or {}).items():
            if cls not in ENGINE_CLASSES:
                raise CapsError(f"{name}: unknown engine class {cls}")
            for item in compats or []:
                compat = item.get("compatible") if isinstance(item, dict) else item
                if not isinstance(compat, str):
                    raise CapsError(f"{name}: engine entry {item!r} needs a compatible")
                if compat in engines:
                    raise CapsError(f"{name}: engine {compat} is listed twice")
                engines[compat] = cls
    return {"cpus": cpus, "engines": engines}


def load_data(directory=None):
    """The data set of every *.yml under `directory` (default tools/kb/data/caps), in name order."""
    directory = directory or DATA_DIR
    names = sorted(n for n in os.listdir(directory) if n.endswith(".yml"))
    try:
        return merge_data([(n, yamlio.load(os.path.join(directory, n))) for n in names])
    except CapsError as exc:
        raise yamlio.InputError(f"{directory}: {exc}") from exc


# ---- tree access ------------------------------------------------------------------------------------------------


def where(node_or_prop):
    """`file:line` of a node or property, for messages."""
    return f"{node_or_prop.filename}:{node_or_prop.lineno}"


def string(node, name):
    """A string property, or None when absent."""
    prop = node.props.get(name)
    return prop.to_string() if prop is not None else None


def strings(node, name):
    """A string-array property, or [] when absent."""
    prop = node.props.get(name)
    return prop.to_strings() if prop is not None else []


def flag(node, name):
    """A boolean property: present means true."""
    return name in node.props


def number(node, name):
    """A one-cell integer property, or None when absent."""
    prop = node.props.get(name)
    return prop.to_num() if prop is not None else None


def enabled(node):
    """True unless `status` says otherwise ("okay" and "ok" enable, as the devicetree specification says)."""
    return string(node, "status") in (None, "okay", "ok")


def enabled_nodes(dt):
    """Every node whose own status and every ancestor's status enable it, in tree order."""
    out = []

    def walk(node):
        if not enabled(node):
            return
        out.append(node)
        for child in node.nodes.values():
            walk(child)

    walk(dt.root)
    return out


def owner(node):
    """The node's `kb,owner` domain, or None."""
    return string(node, "kb,owner")


def effective_owner(node):
    """The domain that owns a node (ADR-0034, amendment 2026-12-11): its own `kb,owner`, else the nearest ancestor's,
    so a bus or soc node owns its children unless a child names another domain. Two places never inherit: the cpu
    nodes under `/cpus` (a core needs its own `kb,owner`) and the nodes under `/chosen` (they only point at nodes).
    A disabled ancestor needs no rule here: `enabled_nodes` leaves its children out."""
    own = owner(node)
    if own is not None:
        return own
    top = node
    while top.parent is not None and top.parent.parent is not None:
        top = top.parent
    if top.parent is not None and top.name in ("cpus", "chosen"):
        return None
    walk = node.parent
    while walk is not None:
        value = owner(walk)
        if value is not None:
            return value
        walk = walk.parent
    return None


def domains(dt):
    """The domains the tree names in `kb,owner`, sorted."""
    return sorted({owner(n) for n in enabled_nodes(dt) if owner(n) is not None})


def cells(node, name, default):
    """`#address-cells` or `#size-cells` of a node (the spec's default when absent)."""
    value = number(node, name)
    return default if value is None else value


def first_reg(node):
    """(address, size) of the first `reg` entry, using the parent's cell counts; None when the node has no reg."""
    prop = node.props.get("reg")
    if prop is None or node.parent is None:
        return None
    ac, sc = cells(node.parent, "#address-cells", 2), cells(node.parent, "#size-cells", 1)
    nums = prop.to_nums()
    if len(nums) < ac + sc:
        return None
    addr = size = 0
    for c in nums[:ac]:
        addr = (addr << 32) | c
    for c in nums[ac:ac + sc]:
        size = (size << 32) | c
    return addr, size


def _join(nums):
    value = 0
    for c in nums:
        value = (value << 32) | c
    return value


def translate(node, addr):
    """`addr`, a bus address in `node`'s parent, as a CPU address: through each ancestor's `ranges` up to the root.
    Empty `ranges` maps one to one. None when an ancestor below the root has no `ranges` (not memory-mapped) or no
    entry covers the address."""
    bus = node.parent
    while bus is not None and bus.parent is not None:
        prop = bus.props.get("ranges")
        if prop is None:
            return None
        nums = prop.to_nums() if prop.value else []
        if nums:
            ca = cells(bus, "#address-cells", 2)
            pa = cells(bus.parent, "#address-cells", 2)
            sc = cells(bus, "#size-cells", 1)
            step = ca + pa + sc
            for i in range(0, len(nums) - step + 1, step):
                child, parent, size = (_join(nums[i:i + ca]), _join(nums[i + ca:i + ca + pa]),
                                       _join(nums[i + ca + pa:i + step]))
                if child <= addr < child + size:
                    addr = parent + (addr - child)
                    break
            else:
                return None
        bus = bus.parent
    return addr


def cpu_reg(node):
    """(CPU address, size) of a node's first reg, translated through `ranges`; None when it has no reg or cannot be
    translated."""
    reg = first_reg(node)
    if reg is None:
        return None
    addr = translate(node, reg[0])
    return None if addr is None else (addr, reg[1])


# ---- derivation -------------------------------------------------------------------------------------------------


def cpu_nodes(dt):
    """The `cpu` nodes under /cpus that are enabled, in tree order."""
    if "cpus" not in dt.root.nodes:
        return []
    return [n for n in dt.root.nodes["cpus"].nodes.values()
            if (string(n, "device_type") == "cpu" or n.name.split("@")[0] == "cpu") and enabled(n)]


def domain_cpus(cpus, domain, domain_count=1):
    """The cores of a domain: the cpu nodes it owns. When no cpu node names an owner, every cpu belongs to the domain
    only if the tree has a single domain (`domain_count` is 1 or 0); with several domains nobody can tell whose a
    cpu is, so the domain gets none (core_caps and kb dt check say why)."""
    if not any(owner(c) is not None for c in cpus) and domain_count <= 1:
        return list(cpus)
    return [c for c in cpus if owner(c) == domain]


def cpus_of(dt, domain):
    """The cores of `domain` in the tree `dt`."""
    return domain_cpus(cpu_nodes(dt), domain, len(domains(dt)))


def unowned_cpus_problem(dt, domain):
    """The message for a tree with several domains whose cpu nodes carry no `kb,owner`, else None."""
    cpus = cpu_nodes(dt)
    if cpus and len(domains(dt)) > 1 and not any(owner(c) is not None for c in cpus):
        return (f"domain {domain}: the tree has several domains but no cpu node has kb,owner ({where(cpus[0])}): "
                "set kb,owner on every cpu node")
    return None


def cpu_facts(node, data):
    """The data entry of a cpu node's first known compatible, or None."""
    for compat in strings(node, "compatible"):
        if compat in data["cpus"]:
            return data["cpus"][compat]
    return None


def isa_fpu(extensions):
    """The FPU a RISC-V core has by its `riscv,isa-extensions`: `d` double, `f` single, else none."""
    if "d" in extensions:
        return "double"
    return "single" if "f" in extensions else "none"


def cpu_fpu(node, data):
    """(fpu, error): `kb,fpu` on the node wins; then a RISC-V core's `riscv,isa-extensions`; otherwise the data
    file's value, which must not be `optional`."""
    facts = cpu_facts(node, data)
    stated = string(node, "kb,fpu")
    if stated is not None:
        if stated not in FPUS:
            return None, f"{where(node)}: {node.path}: kb,fpu must be one of {', '.join(FPUS)}"
        return stated, None
    if "riscv,isa-extensions" in node.props:
        return isa_fpu(strings(node, "riscv,isa-extensions")), None
    if facts is None:
        return None, f"{where(node)}: {node.path}: no compatible of this cpu is in tools/kb/data/caps"
    if facts["fpu"] == "optional":
        return None, f"{where(node)}: {node.path}: the FPU of this core is optional on the part: set kb,fpu"
    return facts["fpu"], None


def weakest_fpu(fpus):
    """The FPU every core of the domain has: the weakest one."""
    return min(fpus, key=FPUS.index) if fpus else "none"


def core_caps(dt, domain, data):
    """(cores, kind, fpu, errors) of a domain."""
    cores = cpus_of(dt, domain)
    errors = []
    if not cores:
        errors.append(unowned_cpus_problem(dt, domain) or f"domain {domain}: no cpu node under /cpus belongs to it")
    kinds, fpus = set(), []
    for c in cores:
        facts = cpu_facts(c, data)
        if facts is not None:
            kinds.add(facts["kind"])
        fpu, err = cpu_fpu(c, data)
        if err:
            errors.append(err)
        else:
            fpus.append(fpu)
    if len(kinds) > 1:
        errors.append(f"domain {domain}: cores of different kinds ({', '.join(sorted(kinds))}) in one domain")
    kind = next(iter(kinds)) if len(kinds) == 1 else ""
    return len(cores), kind, weakest_fpu(fpus), errors


def flash_node(dt, domain=None):
    """(node, error): the flash the domain's code runs from: the only enabled `soc-nv-flash` node the domain owns
    (`kb,owner` on it or inherited) (a dual-core part runs each core from its own bank), else `chosen { zephyr,flash }`, else the only
    enabled `soc-nv-flash` node. None without an error when the tree has none."""
    owned = [] if domain is None else [n for n in enabled_nodes(dt)
                                       if FLASH_COMPATIBLE in strings(n, "compatible")
                                       and effective_owner(n) == domain]
    if len(owned) == 1:
        return owned[0], None
    if len(owned) > 1:
        return None, f"domain {domain} owns more than one soc-nv-flash node (" + ", ".join(n.path for n in owned) + ")"
    chosen = dt.root.nodes.get("chosen")
    if chosen is not None and "zephyr,flash" in chosen.props:
        node = chosen.props["zephyr,flash"].to_path()
        if not any(n is node for n in enabled_nodes(dt)):
            return None, f"{where(node)}: {node.path}: chosen zephyr,flash is disabled"
        return node, None
    found = [n for n in enabled_nodes(dt) if FLASH_COMPATIBLE in strings(n, "compatible")]
    if len(found) > 1:
        return None, ("more than one soc-nv-flash node (" + ", ".join(n.path for n in found)
                      + "): set chosen { zephyr,flash = &...; }")
    return (found[0] if found else None), None


def flash_caps(dt, domain=None):
    """({known, bytes, erase, write}, errors). `bytes` is 0 when the flash node has no reg (the part's flash size is
    set by the module or board, as on the ESP32-C6)."""
    node, err = flash_node(dt, domain)
    if err:
        return {"known": False, "bytes": 0, "erase": 0, "write": 0}, [err]
    if node is None:
        return {"known": False, "bytes": 0, "erase": 0, "write": 0}, []
    reg = first_reg(node)
    erase, write = number(node, "erase-block-size"), number(node, "write-block-size")
    errors = [f"{where(node)}: {node.path}: soc-nv-flash needs {p}" for p, v in
              (("erase-block-size", erase), ("write-block-size", write)) if v is None]
    known = not errors
    return {"known": known, "bytes": reg[1] if reg and known else 0, "erase": erase or 0, "write": write or 0}, errors


def region_name(node):
    """kb,region-name, then zephyr,memory-region, then the first label, then the node name without the address."""
    return (string(node, "kb,region-name") or string(node, "zephyr,memory-region")
            or (node.labels[0] if node.labels else node.name.split("@")[0]))


def identifier(name):
    """`SRAM_1`, `sram-1` or `sram1` -> `kSram1`: the C++ constant of a region."""
    parts = [p for p in re.split(r"[^A-Za-z0-9]+", name) if p]
    return "k" + "".join(p[:1].upper() + p[1:].lower() for p in parts)


def region_of(node):
    """The region record of a memory node (CPU address), or None when it has no usable or translatable reg."""
    reg = cpu_reg(node)
    if reg is None:
        return None
    is_kb = "kb,memory-region" in strings(node, "compatible")
    return {
        "name": region_name(node),
        "base": reg[0],
        "size": reg[1],
        "cache": (string(node, "kb,cache") or "none") if is_kb else None,
        "dma": flag(node, "kb,dma-capable"),
        "retained": flag(node, "kb,retained"),
        "domains": strings(node, "kb,domains"),
        "where": where(node),
        "path": node.path,
    }


def memory_nodes(dt):
    """Enabled nodes that describe RAM: `kb,memory-region`, `mmio-sram`, or `device_type = "memory"`."""
    return [n for n in enabled_nodes(dt)
            if any(c in MEMORY_COMPATIBLES for c in strings(n, "compatible")) or string(n, "device_type") == "memory"]


def regions(dt, domain):
    """(regions the domain may use, sorted by base then name; errors). A region without kb,domains is shared."""
    out, errors = [], []
    for node in memory_nodes(dt):
        r = region_of(node)
        if r is None:
            errors.append(f"{where(node)}: {node.path}: a memory node needs a reg that maps to CPU addresses (ranges)")
            continue
        if r["cache"] not in CACHE_ENUM:
            errors.append(f"{r['where']}: {r['path']}: kb,cache must be none, write-through or write-back")
            continue
        if r["base"] > U32_MAX or r["base"] + r["size"] > U32_MAX + 1:
            errors.append(f"{r['where']}: {r['path']}: the region does not fit 32-bit addresses")
            continue
        if not r["domains"] or domain in r["domains"]:
            out.append(r)
    out.sort(key=lambda r: (r["base"], r["name"]))
    seen = {}
    for r in out:
        ident = identifier(r["name"])
        if ident in seen:
            errors.append(f"{r['where']}: {r['path']}: region name {r['name']} gives {ident}, as {seen[ident]} does")
        seen[ident] = r["path"]
    return out, errors


def engine_class(node, data):
    """The engine class of a node's first compatible the data knows, or None."""
    for compat in strings(node, "compatible"):
        if compat in data["engines"]:
            return data["engines"][compat]
    return None


def engine_nodes(dt, domain, data):
    """{class: [enabled nodes of that class the domain owns]}, in tree order."""
    found = {cls: [] for cls in ENGINE_CLASSES}
    for node in enabled_nodes(dt):
        cls = engine_class(node, data)
        if cls is not None and effective_owner(node) == domain:
            found[cls].append(node)
    return found


def engine_counts(dt, domain, data):
    """{class: number of enabled nodes of that class the domain owns}."""
    return {cls: len(nodes) for cls, nodes in engine_nodes(dt, domain, data).items()}


def derive(dt, domain, data):
    """(caps, errors) of one domain. `caps` is plain data; `errors` are messages with file:line."""
    errors = []
    if not DOMAIN.match(domain):
        errors.append(f"domain {domain!r}: lower case letters, digits and underscores, starting with a letter")
    cores, kind, fpu, errs = core_caps(dt, domain, data)
    errors += errs
    flash, errs = flash_caps(dt, domain)
    errors += errs
    regs, errs = regions(dt, domain)
    errors += errs
    parts, errs = partition_records(dt)
    errors += errs
    return {"domain": domain, "cores": cores, "kind": kind, "fpu": fpu, "flash": flash,
            "engines": engine_counts(dt, domain, data), "regions": regs, "partitions": parts}, errors


def partition_records(dt):
    """(partitions of the tree for the header, errors): a constant name used twice, or past 32-bit addresses. The
    layout itself (alignment, overlap, fit) is KB-DT-CAP-003 of kb dt check."""
    from . import dtmem  # dtmem builds on this module

    out, errors, seen = [], [], set()
    for p in dtmem.partitions(dt):
        ident = dtmem.partition_identifier(p["label"])
        if ident in seen:
            errors.append(f"{p['where']}: {p['path']}: partition label {p['label']} gives {ident} twice")
        elif p["base"] + p["size"] > U32_MAX + 1:
            errors.append(f"{p['where']}: {p['path']}: the partition does not fit 32-bit addresses")
        else:
            out.append(dict(p, ident=ident))
        seen.add(ident)
    return out, errors


# ---- rendering --------------------------------------------------------------------------------------------------


def header_name(domain):
    """The generated header of a domain."""
    return f"kb_dt_{domain}.hpp"


def _hex(n):
    return f"0x{n:08X}U"


def _engine_lines(engines):
    out = []
    for cls, const, kind in ENGINES:
        if kind == "count":
            out.append(f"inline constexpr std::uint32_t {const} = {engines[cls]}U;")
        else:
            out.append(f"inline constexpr bool {const} = {'true' if engines[cls] > 0 else 'false'};")
    return out


def _region_line(r):
    return (f"inline constexpr Region {identifier(r['name'])}{{{_hex(r['base'])}, {_hex(r['size'])}, "
            f"Cache::{CACHE_ENUM[r['cache']]}, {'true' if r['dma'] else 'false'}, "
            f"{'true' if r['retained'] else 'false'}}};")


def _partition_line(p):
    return (f"inline constexpr Partition {p['ident']}{{{_hex(p['base'])}, {_hex(p['offset'])}, {_hex(p['size'])}}};")


def render(caps, inputs):
    """`kb_dt_<domain>.hpp` text: the caps and mem sections. `inputs` are the layer file names (shown by base name,
    so the bytes do not depend on where the tree was checked out)."""
    domain = caps["domain"]
    guard = f"KB_DT_{domain.upper()}_HPP"
    names = ", ".join(os.path.basename(p) for p in inputs)
    fl = caps["flash"]
    out = [
        f"// generated by kb dt gen from {names} (domain {domain}) - do not edit",
        f"#ifndef {guard}",
        f"#define {guard}",
        "",
        "#include <array>",
        "#include <cstdint>",
        "#include <string_view>",
        "",
        "namespace kb::dt::caps {",
        "",
        "enum class Fpu : std::uint8_t { None, Single, Double };",
        "",
        "/// Cores of this domain, their kind and the FPU every one of them has.",
        f"inline constexpr std::uint32_t kCores = {caps['cores']}U;",
        f'inline constexpr std::string_view kCoreKind{{"{caps["kind"]}"}};',
        f"inline constexpr Fpu kFpu = Fpu::{FPU_ENUM[caps['fpu']]};",
        "",
        "/// Flash the code runs from (soc-nv-flash). All zero and kFlashKnown false when the tree has none; "
        "kFlashBytes",
        "/// is 0 when the size is set outside the tree (the module, as on the ESP32-C6).",
        f"inline constexpr bool kFlashKnown = {'true' if fl['known'] else 'false'};",
        f"inline constexpr std::uint32_t kFlashBytes = {_hex(fl['bytes'])};",
        f"inline constexpr std::uint32_t kFlashEraseBytes = {fl['erase']}U;",
        f"inline constexpr std::uint32_t kFlashWriteBytes = {fl['write']}U;",
        "",
        "/// Engines enabled in the tree and owned by this domain.",
        *_engine_lines(caps["engines"]),
        "",
        "} // namespace kb::dt::caps",
        "",
        "namespace kb::dt::mem {",
        "",
        "/// Cache policy of a region: Unspecified for a memory node that is not a kb,memory-region.",
        "enum class Cache : std::uint8_t { None, WriteThrough, WriteBack, Unspecified };",
        "",
        "struct Region {",
        "    std::uint32_t base;",
        "    std::uint32_t size;",
        "    Cache cache;",
        "    bool dma_capable;",
        "    bool retained;",
        "};",
        "",
        "/// RAM regions this domain may use, by base address.",
    ]
    out += [_region_line(r) for r in caps["regions"]]
    listed = ", ".join(identifier(r["name"]) for r in caps["regions"])
    out += [
        f"inline constexpr std::array<Region, {len(caps['regions'])}U> kRegions{{{{{listed}}}}};",
        "",
        "/// A flash partition (fixed-partitions): address, offset in its flash, size.",
        "struct Partition {",
        "    std::uint32_t address;",
        "    std::uint32_t offset;",
        "    std::uint32_t size;",
        "};",
        "",
        "/// Flash partitions of the tree, by address.",
    ]
    parts = caps.get("partitions", [])
    out += [_partition_line(p) for p in parts]
    plist = ", ".join(p["ident"] for p in parts)
    out += [
        f"inline constexpr std::array<Partition, {len(parts)}U> kPartitions{{{{{plist}}}}};",
        "",
        "} // namespace kb::dt::mem",
        "",
        f"#endif // {guard}",
        "",
    ]
    return "\n".join(out)


def generate(dt, inputs, data, only=None):
    """({file name: text}, errors) for every domain of the tree, or the domains in `only`."""
    files, errors = {}, []
    names = sorted(only) if only else domains(dt)
    if not names:
        errors.append("the tree names no domain (no kb,owner on an enabled node)")
    for d in names:
        caps, errs = derive(dt, d, data)
        errors += errs
        if not errs:
            files[header_name(d)] = render(caps, inputs)
    return files, errors
