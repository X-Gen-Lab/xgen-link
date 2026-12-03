"""Generate fixed-width C11 and Python codecs from a versioned JSON schema."""

import builtins
from dataclasses import dataclass
import json
import keyword
from pathlib import Path
import re


_C_RESERVED = frozenset('''alignas alignof auto bool break case char class const constexpr continue
    default do double else enum extern false float for goto if inline int long namespace nullptr
    register restrict return short signed sizeof static static_assert struct switch thread_local
    true typedef union unsigned void volatile while wchar_t asm catch concept delete export friend
    new operator private protected public requires template this throw try typename using virtual
    and and_eq bitand bitor char8_t char16_t char32_t compl const_cast consteval constinit co_await
    co_return co_yield decltype dynamic_cast explicit mutable noexcept not not_eq or or_eq
    reinterpret_cast static_cast typeid xor xor_eq final override import module transaction_safe
    transaction_safe_dynamic'''.split())
_RESERVED_FIELDS = _C_RESERVED | frozenset(keyword.kwlist) | {"encode", "decode"}
_TYPES = {"uint8": "B", "int8": "b", "uint16": "H", "int16": "h",
          "uint32": "I", "int32": "i", "uint64": "Q", "int64": "q"}


def _pairs(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f"duplicate schema key {key!r}")
        result[key] = value
    return result


@dataclass(frozen=True, slots=True)
class Field:
    name: str
    type: str
    count: int

    @property
    def width(self):
        return int(self.type.split("int")[1]) // 8


@dataclass(frozen=True, slots=True)
class Schema:
    name: str
    port: int
    version: int
    fields: tuple[Field, ...]
    size: int

    @property
    def stem(self):
        return re.sub(r"([a-z0-9])([A-Z])", r"\1_\2",
                      re.sub(r"(.)([A-Z][a-z]+)", r"\1_\2", self.name)).lower()


def _read(path):
    data = json.loads(path.read_text(encoding="utf-8"), object_pairs_hook=_pairs)
    if not isinstance(data, dict) or set(data) != {"name", "port_id", "version", "fields"}:
        raise ValueError("schema requires name, port_id, version and fields")
    name, port, version = data["name"], data["port_id"], data["version"]
    if (not isinstance(name, str) or not re.fullmatch(r"[A-Z][A-Za-z0-9]*", name) or
            keyword.iskeyword(name) or hasattr(builtins, name) or name in {"PORT", "VERSION"} or
            name.lower() in _C_RESERVED):
        raise ValueError("schema name must be a CamelCase identifier")
    if type(port) is not int or not 0 <= port <= 65535 or type(version) is not int or not 1 <= version <= 65535:
        raise ValueError("port and version must fit uint16; version starts at one")
    if not isinstance(data["fields"], list) or not data["fields"]:
        raise ValueError("a non-empty field list is required")
    fields = []
    names = set()
    size = 0
    for item in data["fields"]:
        if not isinstance(item, dict) or set(item) not in ({"name", "type"}, {"name", "type", "count"}):
            raise ValueError("a field requires name, type and an optional fixed count")
        field = Field(item["name"], item["type"], item.get("count", 1))
        if (not isinstance(field.name, str) or not re.fullmatch(r"[a-z][a-z0-9_]*", field.name) or
                field.name in names or field.name in _RESERVED_FIELDS or "__" in field.name):
            raise ValueError(f"invalid or duplicate field name {field.name!r}")
        if not isinstance(field.type, str) or field.type not in _TYPES:
            raise ValueError(f"unsupported field type {field.type!r}")
        if type(field.count) is not int or not 1 <= field.count <= 65535:
            raise ValueError("array count must be in the range 1..65535")
        size += field.width * field.count
        if size > 65535:
            raise ValueError("schema exceeds the v1 payload length")
        fields.append(field)
        names.add(field.name)
    return Schema(name, port, version, tuple(fields), size)


def _c_codec(schema):
    stem, prefix = schema.stem, schema.stem.upper()
    lines = ["/**", f" * \\file            {stem}.h",
             f" * \\brief           Generated codec for {schema.name}, schema {schema.version}",
             " * \\author          X-Gen Lab", " */", f"#ifndef XLINK_SCHEMA_{prefix}_H",
             f"#define XLINK_SCHEMA_{prefix}_H", "", "#include <stdbool.h>", "#include <stddef.h>",
             "#include <stdint.h>", "", f"#define {prefix}_PORT {schema.port}U",
             f"#define {prefix}_VERSION {schema.version}U", f"#define {prefix}_SIZE {schema.size}U", "",
             "/** \\brief           Host fields in canonical declaration order. */", "typedef struct {"]
    for field in schema.fields:
        dims = f"[{field.count}]" if field.count != 1 else ""
        lines.append(f"    {field.type}_t {field.name}{dims};")
    lines += [f"}} {stem}_t;", ""]
    for width in sorted({f.width for f in schema.fields}):
        bits = width * 8
        lines += [f"static inline uint{bits}_t {stem}_read{bits}(const uint8_t* src) {{"]
        if width == 1:
            lines.append("    return src[0];")
        else:
            lines += [f"    uint{bits}_t value = 0U;", f"    for (size_t i = 0; i < {width}U; ++i) {{",
                      f"        value |= (uint{bits}_t)((uint{bits}_t)src[i] << (i * 8U));", "    }",
                      "    return value;"]
        lines += ["}", "", f"static inline void {stem}_write{bits}(uint8_t* dst, uint{bits}_t value) {{"]
        if width == 1:
            lines.append("    dst[0] = value;")
        else:
            lines += [f"    for (size_t i = 0; i < {width}U; ++i) {{",
                      "        dst[i] = (uint8_t)(value >> (i * 8U));", "    }"]
        lines += ["}", ""]
        if any(f.type == f"int{bits}" for f in schema.fields):
            lines += [f"static inline int{bits}_t {stem}_signed{bits}(uint{bits}_t raw) {{",
                      f"    if (raw <= INT{bits}_MAX) {{", f"        return (int{bits}_t)raw;", "    }",
                      f"    return (int{bits}_t)(-1 - (int{bits}_t)(UINT{bits}_MAX - raw));", "}", ""]
    for writing in (True, False):
        if writing:
            lines += ["/** \\brief           Write one complete payload to caller storage. */",
                      f"static inline bool {stem}_encode(uint8_t* dst, size_t capacity,",
                      f"                                       const {stem}_t* value) {{",
                      f"    if (dst == NULL || value == NULL || capacity < {prefix}_SIZE) {{"]
        else:
            lines += ["/** \\brief           Decode an exact payload into caller storage. */",
                      f"static inline bool {stem}_decode({stem}_t* value, const uint8_t* src,",
                       "                                       size_t length) {",
                      f"    if (src == NULL || value == NULL || length != {prefix}_SIZE) {{"]
        lines += ["        return false;", "    }"]
        offset = 0
        for field in schema.fields:
            bits = field.width * 8
            pos, target, indent = f"{offset}U", f"value->{field.name}", "    "
            if field.count != 1:
                lines.append(f"    for (size_t i = 0; i < {field.count}U; ++i) {{")
                pos += f" + i * {field.width}U"
                target += "[i]"
                indent += "    "
            if writing:
                lines.append(f"{indent}{stem}_write{bits}(dst + {pos}, (uint{bits}_t){target});")
            else:
                expression = f"{stem}_read{bits}(src + {pos})"
                if field.type.startswith("int"):
                    expression = f"{stem}_signed{bits}({expression})"
                lines.append(f"{indent}{target} = {expression};")
            if field.count != 1:
                lines.append("    }")
            offset += field.width * field.count
        lines += ["    return true;", "}", ""]
    lines += [f"#endif /* XLINK_SCHEMA_{prefix}_H */", ""]
    return "\n".join(lines)


def _python_codec(schema):
    form = "<" + "".join((str(f.count) if f.count > 1 else "") + _TYPES[f.type] for f in schema.fields)
    lines = [f'"""Generated {schema.name} codec, schema {schema.version}."""', "",
             "from dataclasses import dataclass", "import struct", "", f"PORT = {schema.port}",
             f"VERSION = {schema.version}", f'_BODY = struct.Struct("{form}")', "", "",
             "@dataclass(frozen=True, slots=True)", f"class {schema.name}:"]
    for field in schema.fields:
        lines.append(f"    {field.name}: " + ("int" if field.count == 1 else "tuple[int, ...]"))
    lines += ["", "    def encode(self) -> bytes:", "        values = []"]
    for field in schema.fields:
        name = f"self.{field.name}"
        if field.count == 1:
            lines += [f"        if type({name}) is not int:",
                      f'            raise ValueError("{field.name} must be an integer")',
                      f"        values.append({name})"]
        else:
            lines += [f"        if (not isinstance({name}, tuple) or len({name}) != {field.count}",
                      f"                or any(type(v) is not int for v in {name})):",
                      f'            raise ValueError("{field.name} must contain {field.count} integers")',
                      f"        values.extend({name})"]
    lines += ["        try:", "            return _BODY.pack(*values)", "        except struct.error as exc:",
              "            raise ValueError(str(exc)) from exc", "", "    @classmethod",
              "    def decode(cls, payload: bytes):", "        if len(payload) != _BODY.size:",
              '            raise ValueError("invalid payload length")', "        values = _BODY.unpack(payload)",
              "        return cls("]
    index = 0
    for field in schema.fields:
        pos = str(index) if field.count == 1 else f"{index}:{index + field.count}"
        lines.append(f"            values[{pos}],")
        index += field.count
    return "\n".join(lines + ["        )", ""])


def generate(path: Path, output: Path):
    """Validate the complete schema before writing deterministic C and Python files."""
    schema = _read(Path(path))
    files = {"h": _c_codec(schema), "py": _python_codec(schema)}
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    for suffix, contents in files.items():
        (output / f"{schema.stem}.{suffix}").write_text(contents, encoding="utf-8", newline="\n")
