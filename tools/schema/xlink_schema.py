#!/usr/bin/env python3
"""Generate C11 codecs with an explicitly laid out little-endian payload."""
import argparse
import json
import re
from pathlib import Path
import shutil
import sys
import tempfile

WIDTHS = {f"{kind}{width}": width // 8 for kind in "iu" for width in (8, 16, 32, 64)}
NAME = re.compile(r"[A-Za-z][A-Za-z0-9_]{0,47}\Z")
C_KEYWORDS = frozenset(("auto break case char const continue default do double else enum extern float "
                        "for goto if inline int long register restrict return short signed sizeof "
                        "static struct switch typedef union unsigned void volatile while bool true "
                        "false nullptr alignas alignof static_assert thread_local typeof").split())


class Invalid(ValueError):
    pass


def require(ok, where, reason):
    if not ok:
        raise Invalid(f"{where}: {reason}")


def name(value, where):
    require(isinstance(value, str) and NAME.fullmatch(value) and value not in C_KEYWORDS,
            where, "expected a portable C name (1–48 letters, digits or underscores)")
    return value


def integer(value, low, high, where):
    require(type(value) is int and low <= value <= high, where, f"expected integer in [{low}, {high}]")
    return value


def flag(value, where):
    require(type(value) is bool, where, "expected true or false")
    return value


def fields(value, required, optional, where):
    require(isinstance(value, dict) and all(isinstance(key, str) for key in value),
            where, "expected an object with string keys")
    missing, extra = set(required) - value.keys(), value.keys() - set(required) - set(optional)
    require(not missing and not extra, where,
            f"missing fields {sorted(missing)}; unknown fields {sorted(extra)}")
    return value


def items(value, where, limit=255, minimum=0):
    require(isinstance(value, list) and minimum <= len(value) <= limit,
            where, f"expected a list of {minimum}–{limit} items")
    return value


def unique(table, key, value, where):
    require(key not in table, where, f"duplicate {key!r}")
    table[key] = value


def read_document(path):
    def pairs(entries):
        result = {}
        for key, value in entries:
            require(isinstance(key, str), path, "expected string keys")
            unique(result, key, value, path)
        return result

    with path.open("rb") as source:
        raw = source.read(1024 * 1024 + 1)
    require(len(raw) <= 1024 * 1024, path, "document exceeds 1 MiB")
    data = raw.decode("utf-8")
    if path.suffix.lower() == ".json":
        return json.loads(data, object_pairs_hook=pairs)
    require(path.suffix.lower() in (".yaml", ".yml"), path, "expected a .yaml, .yml or .json document")
    try:
        import yaml
    except ImportError as error:
        raise Invalid("YAML requires PyYAML 6.0.3 from dependencies/python-tools-linux-cp312.txt") from error

    class Loader(yaml.SafeLoader):
        def compose_node(self, parent, index):
            event = self.peek_event()
            require(not getattr(event, "anchor", None) and not getattr(event, "tag", None),
                    path, "anchors, aliases and explicit tags are unsupported")
            return super().compose_node(parent, index)

        def construct_mapping(self, node, deep=False):
            return pairs((self.construct_object(a, deep=deep), self.construct_object(b, deep=deep))
                         for a, b in node.value)

    try:
        return yaml.load(data, Loader=Loader)
    except yaml.YAMLError as error:
        raise Invalid(f"{path}: {error}") from error


def schemas(rows):
    result = {}
    ledger = set()
    # The Canonical representation permits larger records, but this tool keeps
    # generated C structs and the Studio schema view within a fixed envelope.
    for index, entry in enumerate(items(rows, "schemas", minimum=1)):
        where = f"schemas[{index}]"
        fields(entry, ("name", "id", "version", "fields"), (), where)
        key = name(entry["name"], f"{where}.name")
        schema_id = integer(entry["id"], 1, 65535, f"{where}.id")
        version = integer(entry["version"], 1, 65535, f"{where}.version")
        require(schema_id not in ledger, where, "schema ID reused in one deployment")
        ledger.add(schema_id)
        seen, offset, rows = set(), 0, []
        for field_index, field in enumerate(items(entry["fields"], f"{where}.fields", minimum=1)):
            field_where = f"{where}.fields[{field_index}]"
            fields(field, ("name", "type"), ("count", "unit"), field_where)
            member = name(field["name"], f"{field_where}.name")
            require(member not in seen, field_where, "duplicate field name")
            seen.add(member)
            require(isinstance(field["type"], str) and field["type"] in WIDTHS,
                    field_where, "expected i/u8, i/u16, i/u32 or i/u64")
            count = integer(field.get("count", 1), 1, 4096, f"{field_where}.count")
            unit = field.get("unit", "")
            require(isinstance(unit, str) and len(unit) <= 64, field_where, "invalid unit")
            rows.append({"name": member, "type": field["type"], "count": count,
                         "offset": offset, "unit": unit})
            offset += WIDTHS[field["type"]] * count
        require(offset <= 4096, where, "payload exceeds 4096 bytes")
        unique(result, key, {"name": key, "id": schema_id, "version": version,
                             "size": offset, "fields": rows}, where)
    return result


def render_type(schema):
    key = schema["name"]
    base = "xlink_schema_" + key
    width_macro = base.upper() + "_BYTES"
    header = [f"#define {width_macro} {schema['size']}U", "typedef struct {"]
    impl = []
    for field in schema["fields"]:
        kind, member, count = field["type"], field["name"], field["count"]
        prefix = "" if kind[0] == "i" else "u"
        decl = f"{prefix}int{kind[1:]}_t {member}"
        header.append(f"    {decl}{f'[{count}]' if count > 1 else ''};")
    header.extend(["} " + base + "_t;", ""])
    for op in ("encode", "decode"):
        encode = op == "encode"
        prototype = (f"xlink_status_t {base}_{op}(uint8_t* wire, size_t capacity, const {base}_t* value)"
                     if encode else
                     f"xlink_status_t {base}_{op}(const uint8_t* wire, size_t size, {base}_t* value)")
        header.append(prototype + ";")
        impl.extend([prototype + " {", "    if (!wire || !value) {", "        return XLINK_INVALID;",
                     "    }", (f"    if (capacity < {width_macro}) {{" if encode else
                               f"    if (size != {width_macro}) {{"),
                     ("        return XLINK_NO_SPACE;" if encode else "        return XLINK_CORRUPT;"), "    }"])
        for field in schema["fields"]:
            kind, member, count = field["type"], field["name"], field["count"]
            width = WIDTHS[kind]
            offset = str(field["offset"]) + "U"
            access = f"value->{member}"
            pad = "    "
            if count > 1:
                impl.append(f"    for (size_t i = 0; i < {count}U; ++i) {{")
                access += "[i]"
                offset += f" + i * {width}U"
                pad *= 2
            elif not encode:
                impl.append("    {")
                pad *= 2
            out = f"wire + {offset}"
            bits = kind[1:]
            utype = f"uint{bits}_t"
            if encode:
                impl.append(f"{pad}put{bits}({out}, ({utype}){access});")
            else:
                impl.append(f"{pad}{utype} raw = get{bits}({out});")
                if kind[0] == "i":
                    impl.append(f"{pad}{access} = raw <= INT{bits}_MAX ? (int{bits}_t)raw :")
                    impl.append(f"{pad}    (int{bits}_t)(-1 - (int{bits}_t)(UINT{bits}_MAX - raw));")
                else:
                    impl.append(f"{pad}{access} = raw;")
            if count > 1 or not encode:
                impl.append("    }")
        impl.extend(["    return XLINK_OK;", "}", ""])
    return header, impl


def render(entries):
    header = [
        "/**", " * \\file            xlink_schema.h",
        " * \\brief           Generated fixed-width payload declarations",
        " * \\author          X-Gen Lab",
        " */", "#ifndef XLINK_GENERATED_SCHEMA_H", "#define XLINK_GENERATED_SCHEMA_H",
        "", "#include <stddef.h>", "#include <stdint.h>", "#include <xlink/base/status.h>", "",
        "#ifdef __cplusplus", 'extern "C" {', "#endif", "",
        "/* Inputs and outputs are disjoint. Encode needs at least the declared",
        " * bytes; decode accepts exactly that size. Failure leaves output intact. */",
    ]
    impl = [
        "/**", " * \\file            xlink_schema.c",
        " * \\brief           Generated little-endian payload codecs",
        " * \\author          X-Gen Lab",
        " */", '#include "xlink_schema.h"', "",
    ]
    for width in sorted({WIDTHS[f["type"]] for schema in entries.values() for f in schema["fields"]}):
        bits = width * 8
        utype = f"uint{bits}_t"
        read = " | ".join(f"(({utype})in[{i}] << {8 * i}U)" for i in range(width))
        impl.extend((f"static inline void put{bits}(uint8_t* out, {utype} value) {{",
                     *(f"    out[{i}] = (uint8_t)(value >> {8 * i}U);" for i in range(width)),
                     "}", "", f"static inline {utype} get{bits}(const uint8_t* in) {{",
                     f"    return ({utype})({read});", "}", ""))
    exported = set()
    for schema in entries.values():
        folded = schema["name"].upper()
        require(folded not in exported, "schema names", f"duplicate C name {folded}")
        exported.add(folded)
        declaration, definition = render_type(schema)
        header.extend((*declaration, ""))
        impl.extend(definition)
    header.extend(("#ifdef __cplusplus", "}", "#endif", "", "#endif /* XLINK_GENERATED_SCHEMA_H */", ""))
    return {"xlink_schema.h": "\n".join(header), "xlink_schema.c": "\n".join(impl)}


def publish(destination, output):
    destination = destination.absolute()
    require(not destination.is_symlink(), destination, "output may not be a symlink")
    require(not destination.exists() or (destination.is_dir() and not any(destination.iterdir())),
            destination, "output directory must be new or empty")
    destination.parent.mkdir(parents=True, exist_ok=True)
    # Stage every file before any generated artifact becomes visible.
    staging = Path(tempfile.mkdtemp(prefix=".xlink-", dir=destination.parent))
    try:
        for filename, content in output.items():
            (staging / filename).write_text(content, encoding="utf-8", newline="\n")
        staging.replace(destination)
    finally:
        if staging.exists():
            shutil.rmtree(staging)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        source = fields(read_document(args.input), ("format", "schemas"), (), args.input)
        require(type(source["format"]) is int and source["format"] == 1, args.input,
                "unsupported schema format")
        publish(args.output, render(schemas(source["schemas"])))
    except (OSError, ValueError, RecursionError) as error:
        parser.exit(1, f"xlink-schema: {error}\n")


if __name__ == "__main__":
    main()
