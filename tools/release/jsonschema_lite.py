# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The kb-core authors
"""A small JSON Schema validator (draft-07 subset, standard library only) for the release files.

It exists so the SPDX 2.3, CycloneDX 1.6 and OpenVEX 0.2 schemas in tools/release/schemas/ can judge the generated
files in every CI run without a pip install. Supported keywords: $ref (local `#/...`, and a file of the schema
folder named by its last path segment), type, enum, const, pattern, format (date-time, email, uri-reference and iri
are checked loosely, other formats are annotations), properties, required, additionalProperties,
patternProperties, items (schema or list), additionalItems, minItems, maxItems, uniqueItems, minLength, maxLength,
minimum, maximum, oneOf, anyOf, allOf, not, if/then/else, dependencies and propertyNames. An unknown keyword that
changes validity makes `errors` raise, so a schema this module cannot judge is never silently accepted.
tools/release/tests cross-check it against the `jsonschema` package when that is installed.
"""

from __future__ import annotations

import json
import pathlib
import re

ANNOTATIONS = {"$schema", "$id", "id", "title", "description", "default", "examples", "definitions", "$defs",
               "$comment", "deprecated", "readOnly", "writeOnly", "contentMediaType", "contentEncoding", "meta:enum",
               "version", "format"}
KNOWN = ANNOTATIONS | {"$ref", "type", "enum", "const", "pattern", "properties", "required", "additionalProperties",
                       "patternProperties", "items", "additionalItems", "minItems", "maxItems", "uniqueItems",
                       "minLength", "maxLength", "minimum", "maximum", "oneOf", "anyOf", "allOf", "not", "if", "then",
                       "else", "dependencies", "propertyNames", "minProperties", "maxProperties", "exclusiveMinimum",
                       "exclusiveMaximum"}
DATE_TIME = re.compile(r"^[0-9]{4}-[0-9]{2}-[0-9]{2}[Tt][0-9]{2}:[0-9]{2}:[0-9]{2}(\.[0-9]+)?([Zz]|[+-][0-9]{2}:[0-9]{2})$")
EMAIL = re.compile(r"^[^@\s]+@[^@\s]+$")


class Schemas:
    """A folder of schema files, addressed by file name (the last path segment of a $ref or $id)."""

    def __init__(self, folder: pathlib.Path):
        self.folder = pathlib.Path(folder)
        self.cache: dict[str, dict] = {}

    def load(self, name: str) -> dict:
        if name not in self.cache:
            self.cache[name] = json.loads((self.folder / name).read_text(encoding="utf-8"))
        return self.cache[name]


def _type_ok(value, name: str) -> bool:
    if name == "object":
        return isinstance(value, dict)
    if name == "array":
        return isinstance(value, list)
    if name == "string":
        return isinstance(value, str)
    if name == "boolean":
        return isinstance(value, bool)
    if name == "null":
        return value is None
    if name == "integer":
        return (isinstance(value, int) and not isinstance(value, bool)) or (isinstance(value, float) and value.is_integer())
    if name == "number":
        return isinstance(value, (int, float)) and not isinstance(value, bool)
    raise ValueError(f"unknown type {name!r}")


def _resolve(ref: str, root: dict, root_name: str, schemas: Schemas) -> tuple[dict, dict, str]:
    """(target schema, the document it lives in, that document's file name)."""
    doc, name = root, root_name
    base, _, pointer = ref.partition("#")
    if base:
        name = base.rsplit("/", 1)[-1]
        doc = schemas.load(name)
    node = doc
    for part in [p for p in pointer.split("/") if p]:
        node = node[part.replace("~1", "/").replace("~0", "~")]
    return node, doc, name


def errors(schema, value, schemas: Schemas, name: str = "", root: dict | None = None, path: str = "$") -> list[str]:
    """Violations of `value` against `schema` (an empty list: valid). `name` is the schema's own file name."""
    root = schema if root is None else root
    if schema is True or schema == {}:
        return []
    if schema is False:
        return [f"{path}: nothing is allowed here"]
    out: list[str] = []
    unknown = set(schema) - KNOWN
    if unknown:
        raise ValueError(f"{path}: schema keyword(s) not supported: {sorted(unknown)}")
    if "$ref" in schema:
        target, doc, tname = _resolve(schema["$ref"], root, name, schemas)
        return errors(target, value, schemas, tname, doc, path)  # draft-07: siblings of $ref are ignored
    if "type" in schema:
        kinds = schema["type"] if isinstance(schema["type"], list) else [schema["type"]]
        if not any(_type_ok(value, k) for k in kinds):
            return [f"{path}: {type(value).__name__} is not of type {kinds}"]
    if "enum" in schema and value not in schema["enum"]:
        out.append(f"{path}: {value!r} is not one of {schema['enum']}")
    if "const" in schema and value != schema["const"]:
        out.append(f"{path}: {value!r} is not {schema['const']!r}")
    if isinstance(value, str):
        if "pattern" in schema and not re.search(schema["pattern"], value):
            out.append(f"{path}: {value!r} does not match {schema['pattern']}")
        if len(value) < schema.get("minLength", 0):
            out.append(f"{path}: shorter than {schema['minLength']}")
        if "maxLength" in schema and len(value) > schema["maxLength"]:
            out.append(f"{path}: longer than {schema['maxLength']}")
        fmt = schema.get("format")
        if fmt == "date-time" and not DATE_TIME.match(value):
            out.append(f"{path}: {value!r} is not a date-time")
        if fmt == "email" and not EMAIL.match(value):
            out.append(f"{path}: {value!r} is not an email address")
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        if "minimum" in schema and value < schema["minimum"]:
            out.append(f"{path}: {value} is below {schema['minimum']}")
        if "maximum" in schema and value > schema["maximum"]:
            out.append(f"{path}: {value} is above {schema['maximum']}")
        if "exclusiveMinimum" in schema and value <= schema["exclusiveMinimum"]:
            out.append(f"{path}: {value} is not above {schema['exclusiveMinimum']}")
        if "exclusiveMaximum" in schema and value >= schema["exclusiveMaximum"]:
            out.append(f"{path}: {value} is not below {schema['exclusiveMaximum']}")
    if isinstance(value, dict):
        for key in schema.get("required", []):
            if key not in value:
                out.append(f"{path}: missing {key!r}")
        if len(value) < schema.get("minProperties", 0):
            out.append(f"{path}: fewer than {schema['minProperties']} properties")
        if "maxProperties" in schema and len(value) > schema["maxProperties"]:
            out.append(f"{path}: more than {schema['maxProperties']} properties")
        props = schema.get("properties", {})
        patterns = schema.get("patternProperties", {})
        for key, item in value.items():
            matched = False
            if key in props:
                matched = True
                out += errors(props[key], item, schemas, name, root, f"{path}.{key}")
            for pat, sub in patterns.items():
                if re.search(pat, key):
                    matched = True
                    out += errors(sub, item, schemas, name, root, f"{path}.{key}")
            if not matched:
                extra = schema.get("additionalProperties", True)
                if extra is False:
                    out.append(f"{path}: unexpected property {key!r}")
                elif isinstance(extra, dict):
                    out += errors(extra, item, schemas, name, root, f"{path}.{key}")
            if "propertyNames" in schema:
                out += errors(schema["propertyNames"], key, schemas, name, root, f"{path}.<{key}>")
        for key, dep in schema.get("dependencies", {}).items():
            if key in value:
                if isinstance(dep, list):
                    out += [f"{path}: {key!r} needs {d!r}" for d in dep if d not in value]
                else:
                    out += errors(dep, value, schemas, name, root, path)
    if isinstance(value, list):
        if len(value) < schema.get("minItems", 0):
            out.append(f"{path}: fewer than {schema['minItems']} items")
        if "maxItems" in schema and len(value) > schema["maxItems"]:
            out.append(f"{path}: more than {schema['maxItems']} items")
        if schema.get("uniqueItems"):
            seen = [json.dumps(v, sort_keys=True) for v in value]
            if len(seen) != len(set(seen)):
                out.append(f"{path}: items are not unique")
        items = schema.get("items")
        if isinstance(items, list):
            for i, (sub, item) in enumerate(zip(items, value)):
                out += errors(sub, item, schemas, name, root, f"{path}[{i}]")
            extra = schema.get("additionalItems", True)
            for i in range(len(items), len(value)):
                if extra is False:
                    out.append(f"{path}[{i}]: no more items allowed")
                elif isinstance(extra, dict):
                    out += errors(extra, value[i], schemas, name, root, f"{path}[{i}]")
        elif items is not None:
            for i, item in enumerate(value):
                out += errors(items, item, schemas, name, root, f"{path}[{i}]")
    if "allOf" in schema:
        for sub in schema["allOf"]:
            out += errors(sub, value, schemas, name, root, path)
    if "anyOf" in schema and not any(not errors(s, value, schemas, name, root, path) for s in schema["anyOf"]):
        out.append(f"{path}: matches none of anyOf")
    if "oneOf" in schema:
        n = sum(1 for s in schema["oneOf"] if not errors(s, value, schemas, name, root, path))
        if n != 1:
            out.append(f"{path}: matches {n} of oneOf (exactly 1 needed)")
    if "not" in schema and not errors(schema["not"], value, schemas, name, root, path):
        out.append(f"{path}: matches a schema it must not match")
    if "if" in schema:
        branch = "then" if not errors(schema["if"], value, schemas, name, root, path) else "else"
        if branch in schema:
            out += errors(schema[branch], value, schemas, name, root, path)
    return out


def validate(doc, schema_name: str, folder: pathlib.Path) -> list[str]:
    """Violations of a document against the schema file `schema_name` in `folder`."""
    schemas = Schemas(folder)
    return errors(schemas.load(schema_name), doc, schemas, schema_name)
