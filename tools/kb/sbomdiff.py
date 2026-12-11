# `kb sbom diff`: what changed between two SBOMs of an image (pure). Components are matched by their CycloneDX
# `bom-ref`; a component present in one SBOM only is added or removed; one present in both is changed when its
# version, package URL, licences or any `kb:*` property (commit, tag, path, role) differs.
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""Difference of two CycloneDX documents written by `kb sbom`."""

from . import semver


class NotAnSbom(ValueError):
    """The document is not a CycloneDX SBOM."""


def flatten(doc):
    """``{bom-ref: component}`` of every component of a CycloneDX document, nested ones included."""
    if not isinstance(doc, dict) or doc.get("bomFormat") != "CycloneDX" or not isinstance(doc.get("components"), list):
        raise NotAnSbom("not a CycloneDX SBOM (no bomFormat CycloneDX and components list)")
    out = {}

    def walk(items):
        for comp in items:
            if not isinstance(comp, dict) or not isinstance(comp.get("bom-ref"), str):
                raise NotAnSbom("a component has no bom-ref")
            out[comp["bom-ref"]] = comp
            walk(comp.get("components") or [])

    walk(doc["components"])
    return out


def _licences(comp):
    ids = []
    for item in comp.get("licenses") or []:
        lic = item.get("license") or {}
        ids.append(lic.get("id") or lic.get("name") or item.get("expression") or "?")
    return sorted(ids)


def _facts(comp):
    """The compared fields of a component, as ``{field: value}``."""
    facts = {"version": comp.get("version"), "purl": comp.get("purl"), "licences": _licences(comp)}
    for prop in comp.get("properties") or []:
        name = prop.get("name", "")
        if name.startswith("kb:"):
            facts[name[3:]] = prop.get("value")
    return facts


def _summary(comp):
    return {"ref": comp["bom-ref"], "name": comp.get("name"), "version": comp.get("version")}


def _direction(old, new):
    """``upgrade``, ``downgrade`` or None for two version strings of the form X.Y.Z or X.Y.Z-rc.N (a leading v is dropped)."""
    a, b = (semver.parse_version((v or "").lstrip("v")) for v in (old, new))
    if a is None or b is None or a == b:
        return None
    return "upgrade" if b > a else "downgrade"


def diff(old_doc, new_doc):
    """``{"added", "removed", "changed", "unchanged"}``: lists sorted by ref and the number of identical components."""
    old, new = flatten(old_doc), flatten(new_doc)
    added = [_summary(new[r]) for r in sorted(set(new) - set(old))]
    removed = [_summary(old[r]) for r in sorted(set(old) - set(new))]
    changed, same = [], 0
    for ref in sorted(set(old) & set(new)):
        a, b = _facts(old[ref]), _facts(new[ref])
        fields = {k: {"old": a.get(k), "new": b.get(k)} for k in sorted(set(a) | set(b)) if a.get(k) != b.get(k)}
        if not fields:
            same += 1
            continue
        entry = {"ref": ref, "name": new[ref].get("name"), "fields": fields}
        if "version" in fields:
            entry["direction"] = _direction(fields["version"]["old"], fields["version"]["new"])
        changed.append(entry)
    return {"added": added, "removed": removed, "changed": changed, "unchanged": same}


def different(result):
    return bool(result["added"] or result["removed"] or result["changed"])


def _show(value):
    if value is None:
        return "-"
    if isinstance(value, list):
        return ", ".join(value) or "-"
    return str(value)


def text(result):
    """The human-readable report (one line per component, one indented line per changed field)."""
    lines = []
    for c in result["added"]:
        lines.append(f"+ {c['ref']} {c['version']} (added)")
    for c in result["removed"]:
        lines.append(f"- {c['ref']} {c['version']} (removed)")
    for c in result["changed"]:
        fields = c["fields"]
        head = f"~ {c['ref']}"
        if "version" in fields:
            note = f", {c['direction']}" if c.get("direction") else ""
            head += f" {_show(fields['version']['old'])} -> {_show(fields['version']['new'])} (changed{note})"
        else:
            head += " (changed)"
        lines.append(head)
        for name, pair in fields.items():
            if name != "version":
                lines.append(f"    {name}: {_show(pair['old'])} -> {_show(pair['new'])}")
    n = len(result["added"]), len(result["removed"]), len(result["changed"])
    lines.append(f"{n[0]} added, {n[1]} removed, {n[2]} changed, {result['unchanged']} unchanged")
    return "\n".join(lines) + "\n"
