# The capability rules KB-DT-CAP-001 and -002 of `kb dt check` (design: app-architecture section 4.2). A HAL states
# what it needs in `requires.yaml`; the merged tree says what the part and board give (dtcaps.derive). Each unmet
# need is a finding with the file and line of the need and the tree node (with its file and line) it was checked
# against. Pure: findings are plain data, sorted, the same for the same inputs.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""`check_needs(...)`, `check_domains_per_core(...)` and the small readers they use."""

from . import dtcaps, yamlio

try:  # pragma: no cover - depends on the environment
    import yaml
except ImportError:  # pragma: no cover
    yaml = None

# Need key -> kind of value. "min" is an integer the tree must reach; "flag" is true when the HAL needs the thing.
NEEDS = {
    "cores": "min",
    "fpu": "fpu",
    "can": "min",
    "crc": "flag",
    "rng": "flag",
    "hash": "flag",
    "aes": "flag",
    "flash-geometry": "flag",
    "dma-region": "flag",
    "non-cacheable-region": "flag",
    "retained-region": "flag",
}


# ---- reading YAML with lines ------------------------------------------------------------------------------------


def key_lines(node, prefix=()):
    """{key path tuple: 1-based line} of every mapping key and sequence item under a composed YAML node."""
    out = {}
    if isinstance(node, yaml.MappingNode):
        for k, v in node.value:
            path = prefix + (k.value,)
            out[path] = k.start_mark.line + 1
            out.update(key_lines(v, path))
    elif isinstance(node, yaml.SequenceNode):
        for i, v in enumerate(node.value):
            out[prefix + (i,)] = v.start_mark.line + 1
            out.update(key_lines(v, prefix + (i,)))
    return out


def load_with_lines(path):
    """(document, {key path: line}) of a YAML file. Raises InputError when it cannot be read or parsed."""
    if yaml is None:
        raise yamlio.InputError("kb dt check: PyYAML is needed to read YAML (python3 -m pip install pyyaml)")
    try:
        with open(path, encoding="utf-8") as fh:
            text = fh.read()
        return yaml.safe_load(text), key_lines(yaml.compose(text))
    except OSError as exc:
        raise yamlio.InputError(f"{path}: {exc.strerror}") from exc
    except yaml.YAMLError as exc:
        raise yamlio.InputError(f"{path}: {exc}") from exc


# ---- requires.yaml ----------------------------------------------------------------------------------------------


def need_problem(key, value):
    """Why a need's value is malformed, or None."""
    kind = NEEDS.get(key)
    if kind is None:
        return f"unknown need {key} (known: {', '.join(sorted(NEEDS))})"
    if kind == "min" and (isinstance(value, bool) or not isinstance(value, int) or value < 0):
        return f"{key} must be a whole number of at least 0"
    if kind == "flag" and not isinstance(value, bool):
        return f"{key} must be true or false"
    if kind == "fpu" and value not in dtcaps.FPUS:
        return f"fpu must be one of {', '.join(dtcaps.FPUS)}"
    return None


def validate_requires(doc, path, lines):
    """Messages for a malformed requires.yaml (empty when it is well formed)."""
    if not isinstance(doc, dict) or doc.get("schema") != 1:
        return [f"{path}:1: expected a mapping with schema: 1"]
    out = []
    mdpc = doc.get("max_domains_per_core", 1)
    if isinstance(mdpc, bool) or not isinstance(mdpc, int) or mdpc < 1:
        out.append(f"{path}:{lines.get(('max_domains_per_core',), 1)}: max_domains_per_core must be 1 or more")
    needs = doc.get("needs") or {}
    if not isinstance(needs, dict):
        return out + [f"{path}:{lines.get(('needs',), 1)}: needs is a mapping of domain to needs"]
    for domain, entries in needs.items():
        if not isinstance(entries, dict):
            out.append(f"{path}:{lines.get(('needs', domain), 1)}: needs of {domain} must be a mapping")
            continue
        for key, value in entries.items():
            problem = need_problem(key, value)
            if problem:
                out.append(f"{path}:{lines.get(('needs', domain, key), 1)}: {problem}")
    return out


# ---- findings ---------------------------------------------------------------------------------------------------


def finding(code, path, line, subject, message):
    """One finding: where the need is written, the tree node it concerns, and why."""
    return {"code": code, "file": path, "line": line, "node": subject, "message": message}


def node_ref(node):
    """`/path (file:line)` of a tree node."""
    return f"{node.path} ({dtcaps.where(node)})"


def provided(dt, domain, data, key):
    """(what the tree gives for one need, the tree node(s) it comes from as text)."""
    if key in ("cores", "fpu"):
        cpus = dtcaps.cpus_of(dt, domain)
        nodes = ", ".join(node_ref(c) for c in cpus) or dtcaps.unowned_cpus_problem(dt, domain) or "no cpu node"
        if key == "cores":
            return len(cpus), nodes
        fpus = [f for f, err in (dtcaps.cpu_fpu(c, data) for c in cpus) if err is None]
        return (dtcaps.weakest_fpu(fpus) if len(fpus) == len(cpus) and cpus else None), nodes
    if key in dtcaps.ENGINE_CLASSES:
        found = dtcaps.engine_nodes(dt, domain, data)[key]
        return len(found), ", ".join(node_ref(n) for n in found) or f"no enabled {key} node owned by {domain}"
    if key == "flash-geometry":
        caps, _ = dtcaps.flash_caps(dt, domain)
        node, _ = dtcaps.flash_node(dt, domain)
        return caps["known"], node_ref(node) if node is not None else "no soc-nv-flash node"
    regs, _ = dtcaps.regions(dt, domain)
    test = {"dma-region": lambda r: r["dma"], "non-cacheable-region": lambda r: r["cache"] == "none",
            "retained-region": lambda r: r["retained"]}[key]
    hits = [r for r in regs if test(r)]
    return bool(hits), ", ".join(f"{r['path']} ({r['where']})" for r in hits) or f"no such region for {domain}"


def met(key, want, have):
    """True when what the tree gives satisfies the need."""
    kind = NEEDS[key]
    if kind == "min":
        return have >= want
    if kind == "flag":
        return have or not want
    return have is not None and dtcaps.FPUS.index(have) >= dtcaps.FPUS.index(want)


def shown(value):
    """A need or tree value as YAML writes it: true/false, numbers and names as they are, None as unknown."""
    if value is None:
        return "unknown"
    if isinstance(value, bool):
        return "true" if value else "false"
    return str(value)


def check_needs(dt, data, requires, path, lines):
    """KB-DT-CAP-001: every need of every domain in `requires` against the tree."""
    out = []
    tree_domains = set(dtcaps.domains(dt))
    for domain, entries in sorted((requires.get("needs") or {}).items()):
        if domain not in tree_domains:
            out.append(finding("KB-DT-CAP-001", path, lines.get(("needs", domain), 1), "/",
                               f"domain {domain} is needed, but no enabled node of the tree has "
                               f"kb,owner = \"{domain}\""))
            continue
        for key, want in sorted(entries.items()):
            have, source = provided(dt, domain, data, key)
            if NEEDS[key] == "flag":
                have = bool(have)
            if not met(key, want, have):
                out.append(finding("KB-DT-CAP-001", path, lines.get(("needs", domain, key), 1), source,
                                   f"domain {domain} needs {key}: {shown(want)}; the tree gives {shown(have)}"))
    return out


# ---- deployment -------------------------------------------------------------------------------------------------


def validate_images(doc, path, lines):
    """Messages for a malformed `images:` list (the deployment of kb-image.yml schema 2, app-architecture 4.3)."""
    images = doc.get("images") if isinstance(doc, dict) else None
    if not isinstance(images, list):
        return [f"{path}:1: expected images: a list of {{name, core, domains}}"]
    out = []
    for i, img in enumerate(images):
        ok = (isinstance(img, dict) and isinstance(img.get("core"), str) and isinstance(img.get("domains"), list)
              and all(isinstance(d, str) for d in img["domains"]))
        if not ok:
            out.append(f"{path}:{lines.get(('images', i), 1)}: an image needs core (a string) and domains (a list)")
    return out


def check_domains_per_core(images, limit, path, lines):
    """KB-DT-CAP-002: a core that runs more domains, over all images, than the HAL says it can share."""
    per_core, first_over = {}, {}
    for i, img in enumerate(images):
        doms = per_core.setdefault(img["core"], [])
        for d in img["domains"]:
            if d not in doms:
                doms.append(d)
        if len(doms) > limit and img["core"] not in first_over:
            first_over[img["core"]] = lines.get(("images", i, "domains"), lines.get(("images", i), 1))
    return [finding("KB-DT-CAP-002", path, first_over[core], core,
                    f"core {core} runs {len(per_core[core])} domains ({', '.join(per_core[core])}); "
                    f"the HAL allows {limit} per core (max_domains_per_core)")
            for core in sorted(first_over)]


def sort_findings(findings):
    """Findings in a stable order: file, line, code, message."""
    return sorted(findings, key=lambda f: (f["file"], f["line"], f["code"], f["message"]))


def format_finding(f):
    """One line: `file:line: error CODE [node]: message`."""
    return f"{f['file']}:{f['line']}: error {f['code']} [{f['node']}]: {f['message']}"
