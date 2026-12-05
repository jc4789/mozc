#!/usr/bin/env python3
# SPDX-FileCopyrightText: Nocturne contributors
#
# SPDX-License-Identifier: Apache-2.0

"""proto2 の記述子から C++ を吐く生成器。

入力は protoc が書いた FileDescriptorSet だけで、.proto の本文は読まない。
呼ぶ側（Mozc の組み）はこう使う:

    protoc -I src --descriptor_set_out=/tmp/mozc.desc --include_imports \
        src/protocol/commands.proto ...
    python3 tools/nproto_gen.py --descriptor_set /tmp/mozc.desc --output_dir /tmp/gen

出力は --output_dir の下に .proto と同じ道を作って置く:
    protocol/commands.proto -> protocol/commands.nproto.h, protocol/commands.nproto.cc

吐く形は nproto の runtime（src/nproto/）だけを使う。google::protobuf の名前も
.pb.h も出さない。xml も reflection も使わない。
"""

import argparse
import os
import posixpath
import sys
from dataclasses import dataclass, field as dataclass_field
from typing import Optional

# 純 Python による google.protobuf.FileDescriptorSet の最小ワイヤ復号器。
# ホストの google.protobuf パッケージに依存せず、Nocturne の CPython でも同じ結果を得る。


def _read_varint(buf: bytes, pos: int):
    result = 0
    shift = 0
    while True:
        b = buf[pos]
        pos += 1
        result |= (b & 0x7F) << shift
        if not (b & 0x80):
            return result, pos
        shift += 7


def _to_int32(val: int) -> int:
    val &= 0xFFFFFFFF
    return val - 0x100000000 if val >= 0x80000000 else val


def _iter_fields(buf: bytes):
    pos = 0
    end = len(buf)
    while pos < end:
        tag, pos = _read_varint(buf, pos)
        field_num = tag >> 3
        wire_type = tag & 7
        if wire_type == 0:
            val, pos = _read_varint(buf, pos)
            yield field_num, wire_type, val
        elif wire_type == 1:
            yield field_num, wire_type, buf[pos:pos + 8]
            pos += 8
        elif wire_type == 2:
            length, pos = _read_varint(buf, pos)
            yield field_num, wire_type, buf[pos:pos + length]
            pos += length
        elif wire_type == 5:
            yield field_num, wire_type, buf[pos:pos + 4]
            pos += 4
        else:
            raise GenError(f"unsupported wire type {wire_type} in FileDescriptorSet")


class _FieldType:
    TYPE_DOUBLE = 1
    TYPE_FLOAT = 2
    TYPE_INT64 = 3
    TYPE_UINT64 = 4
    TYPE_INT32 = 5
    TYPE_FIXED64 = 6
    TYPE_FIXED32 = 7
    TYPE_BOOL = 8
    TYPE_STRING = 9
    TYPE_GROUP = 10
    TYPE_MESSAGE = 11
    TYPE_BYTES = 12
    TYPE_UINT32 = 13
    TYPE_ENUM = 14
    TYPE_SFIXED32 = 15
    TYPE_SFIXED64 = 16
    TYPE_SINT32 = 17
    TYPE_SINT64 = 18


@dataclass
class _MessageOptions:
    map_entry: bool = False


@dataclass
class _FieldOptions:
    packed: bool = False


@dataclass
class _EnumValueDescriptorProto:
    name: str = ""
    number: int = 0


@dataclass
class _EnumDescriptorProto:
    name: str = ""
    value: list = dataclass_field(default_factory=list)


@dataclass
class _FieldDescriptorProto:
    name: str = ""
    number: int = 0
    label: int = 1
    type: int = 0
    type_name: str = ""
    default_value: str = ""
    options: _FieldOptions = dataclass_field(default_factory=_FieldOptions)
    _has_default_value: bool = False

    def HasField(self, name: str) -> bool:
        if name == "default_value":
            return self._has_default_value
        return False


@dataclass
class _DescriptorProto:
    name: str = ""
    field: list = dataclass_field(default_factory=list)
    nested_type: list = dataclass_field(default_factory=list)
    enum_type: list = dataclass_field(default_factory=list)
    options: _MessageOptions = dataclass_field(default_factory=_MessageOptions)


@dataclass
class _FileDescriptorProto:
    name: str = ""
    package: str = ""
    dependency: list = dataclass_field(default_factory=list)
    message_type: list = dataclass_field(default_factory=list)
    enum_type: list = dataclass_field(default_factory=list)


@dataclass
class _FileDescriptorSet:
    file: list = dataclass_field(default_factory=list)


def _decode_message_options(buf: bytes) -> _MessageOptions:
    out = _MessageOptions()
    for num, wt, val in _iter_fields(buf):
        if num == 7 and wt == 0:
            out.map_entry = bool(val)
    return out


def _decode_field_options(buf: bytes) -> _FieldOptions:
    out = _FieldOptions()
    for num, wt, val in _iter_fields(buf):
        if num == 2 and wt == 0:
            out.packed = bool(val)
    return out


def _decode_enum_value(buf: bytes) -> _EnumValueDescriptorProto:
    out = _EnumValueDescriptorProto()
    for num, wt, val in _iter_fields(buf):
        if num == 1 and wt == 2:
            out.name = val.decode("utf-8")
        elif num == 2 and wt == 0:
            out.number = _to_int32(val)
    return out


def _decode_enum(buf: bytes) -> _EnumDescriptorProto:
    out = _EnumDescriptorProto()
    for num, wt, val in _iter_fields(buf):
        if num == 1 and wt == 2:
            out.name = val.decode("utf-8")
        elif num == 2 and wt == 2:
            out.value.append(_decode_enum_value(val))
    return out


def _decode_field(buf: bytes) -> _FieldDescriptorProto:
    out = _FieldDescriptorProto()
    for num, wt, val in _iter_fields(buf):
        if num == 1 and wt == 2:
            out.name = val.decode("utf-8")
        elif num == 3 and wt == 0:
            out.number = _to_int32(val)
        elif num == 4 and wt == 0:
            out.label = val
        elif num == 5 and wt == 0:
            out.type = val
        elif num == 6 and wt == 2:
            out.type_name = val.decode("utf-8")
        elif num == 7 and wt == 2:
            out.default_value = val.decode("utf-8")
            out._has_default_value = True
        elif num == 8 and wt == 2:
            out.options = _decode_field_options(val)
    return out


def _decode_descriptor(buf: bytes) -> _DescriptorProto:
    out = _DescriptorProto()
    for num, wt, val in _iter_fields(buf):
        if num == 1 and wt == 2:
            out.name = val.decode("utf-8")
        elif num == 2 and wt == 2:
            out.field.append(_decode_field(val))
        elif num == 3 and wt == 2:
            out.nested_type.append(_decode_descriptor(val))
        elif num == 4 and wt == 2:
            out.enum_type.append(_decode_enum(val))
        elif num == 7 and wt == 2:
            out.options = _decode_message_options(val)
    return out


def _decode_file_descriptor(buf: bytes) -> _FileDescriptorProto:
    out = _FileDescriptorProto()
    for num, wt, val in _iter_fields(buf):
        if num == 1 and wt == 2:
            out.name = val.decode("utf-8")
        elif num == 2 and wt == 2:
            out.package = val.decode("utf-8")
        elif num == 3 and wt == 2:
            out.dependency.append(val.decode("utf-8"))
        elif num == 4 and wt == 2:
            out.message_type.append(_decode_descriptor(val))
        elif num == 5 and wt == 2:
            out.enum_type.append(_decode_enum(val))
    return out


def _decode_file_descriptor_set(buf: bytes) -> _FileDescriptorSet:
    out = _FileDescriptorSet()
    for num, wt, val in _iter_fields(buf):
        if num == 1 and wt == 2:
            out.file.append(_decode_file_descriptor(val))
    return out


SPDX = """// SPDX-FileCopyrightText: Nocturne contributors
//
// SPDX-License-Identifier: Apache-2.0
"""

T = _FieldType

# proto の型 -> (C++ の型の綴り, wire type)
SCALAR_TYPES = {
    T.TYPE_DOUBLE: ("double", "WIRETYPE_FIXED64"),
    T.TYPE_FLOAT: ("float", "WIRETYPE_FIXED32"),
    T.TYPE_INT64: ("int64_t", "WIRETYPE_VARINT"),
    T.TYPE_UINT64: ("uint64_t", "WIRETYPE_VARINT"),
    T.TYPE_INT32: ("int32_t", "WIRETYPE_VARINT"),
    T.TYPE_FIXED64: ("uint64_t", "WIRETYPE_FIXED64"),
    T.TYPE_FIXED32: ("uint32_t", "WIRETYPE_FIXED32"),
    T.TYPE_BOOL: ("bool", "WIRETYPE_VARINT"),
    T.TYPE_STRING: ("std::string", "WIRETYPE_LENGTH_DELIMITED"),
    T.TYPE_BYTES: ("std::string", "WIRETYPE_LENGTH_DELIMITED"),
    T.TYPE_UINT32: ("uint32_t", "WIRETYPE_VARINT"),
    T.TYPE_SFIXED32: ("int32_t", "WIRETYPE_FIXED32"),
    T.TYPE_SFIXED64: ("int64_t", "WIRETYPE_FIXED64"),
    T.TYPE_SINT32: ("int32_t", "WIRETYPE_VARINT"),
    T.TYPE_SINT64: ("int64_t", "WIRETYPE_VARINT"),
}

STRING_TYPES = (T.TYPE_STRING, T.TYPE_BYTES)
VARINT_TYPES = (T.TYPE_INT32, T.TYPE_INT64, T.TYPE_UINT32, T.TYPE_UINT64,
                T.TYPE_BOOL, T.TYPE_ENUM, T.TYPE_SINT32, T.TYPE_SINT64)
FIXED32_TYPES = (T.TYPE_FIXED32, T.TYPE_SFIXED32, T.TYPE_FLOAT)
FIXED64_TYPES = (T.TYPE_FIXED64, T.TYPE_SFIXED64, T.TYPE_DOUBLE)


class GenError(Exception):
    pass


# ------------------------------------------------------------------ 型の表


@dataclass
class EnumValue:
    name: str
    number: int


@dataclass
class EnumType:
    full_name: str
    cpp_name: str
    simple_name: str
    values: list
    file: object
    scope: str  # 属する message の C++ 名。file scope なら空。

    def value_names(self):
        return [v.name for v in self.values]


@dataclass
class MessageType:
    full_name: str
    cpp_name: str
    simple_name: str
    desc: object
    file: object
    parent: Optional["MessageType"]
    nested: list = dataclass_field(default_factory=list)
    enums: list = dataclass_field(default_factory=list)
    is_map_entry: bool = False

    def subtree(self):
        yield self
        for child in self.nested:
            yield from child.subtree()


@dataclass
class FieldModel:
    name: str
    number: int
    label: str
    proto_type: int
    type_name: str
    cpp_type: str
    kind: str  # scalar / string / enum / message / group / map
    enum_type: Optional[EnumType] = None
    message_type: Optional[MessageType] = None
    map_key: Optional["FieldModel"] = None
    map_value: Optional["FieldModel"] = None
    packed: bool = False
    default_value: Optional[str] = None
    default_expr: str = ""

    @property
    def is_repeated(self):
        return self.label == "repeated"

    @property
    def wire_type(self):
        if self.kind == "group":
            return "WIRETYPE_START_GROUP"
        if self.kind == "enum":
            return "WIRETYPE_VARINT"
        if self.kind == "message" or self.kind == "map":
            return "WIRETYPE_LENGTH_DELIMITED"
        return SCALAR_TYPES[self.proto_type][1]


class Registry:
    def __init__(self, fds):
        self.files = list(fds.file)
        self.messages = {}
        self.enums = {}
        self.by_file = {f.name: f for f in self.files}
        for f in self.files:
            for m in f.message_type:
                self._walk_message(f, m, None)
            for e in f.enum_type:
                self._add_enum(f, e, "")

    def _package_prefix(self, package):
        return "::" + package.replace(".", "::") + "::" if package else "::"

    def _walk_message(self, f, desc, parent):
        full = f"{f.package}.{desc.name}" if f.package else desc.name
        if parent is not None:
            full = f"{parent.full_name}.{desc.name}"
        cpp = parent.cpp_name + "::" + desc.name if parent else (
            self._package_prefix(f.package) + desc.name)
        model = MessageType(
            full_name=full, cpp_name=cpp, simple_name=desc.name, desc=desc,
            file=f, parent=parent, is_map_entry=bool(desc.options.map_entry))
        self.messages[full] = model
        if parent is not None:
            parent.nested.append(model)
        for nested in desc.nested_type:
            self._walk_message(f, nested, model)
        for e in desc.enum_type:
            model.enums.append(self._add_enum(f, e, cpp))
        return model

    def _add_enum(self, f, desc, scope):
        full = f"{f.package}.{desc.name}" if f.package else desc.name
        # scope は属する message の C++ 名。名前空間の enum は package の下に付く。
        if scope:
            full = f"{scope_full(scope)}.{desc.name}"
            cpp = scope + "::" + desc.name
        else:
            cpp = self._package_prefix(f.package) + desc.name
        values = [EnumValue(v.name, v.number) for v in desc.value]
        model = EnumType(full_name=full, cpp_name=cpp, simple_name=desc.name,
                         values=values, file=f, scope=scope)
        self.enums[full] = model
        return model

    def message(self, full):
        return self.messages[full]

    def enum(self, full):
        return self.enums[full]


def scope_full(cpp_name):
    """C++ 名から descriptor の完全名を作る（::mozc::a::B -> mozc.a.B）。"""
    return cpp_name.lstrip(":").replace("::", ".")


def strip_dot(name):
    return name[1:] if name.startswith(".") else name


# ------------------------------------------------------------ 名前の組み立て


def camel_upper(name):
    """field 名 -> 定数の綴り（a11y_description -> A11YDescription）。"""
    out = []
    upper = True
    for c in name:
        if c == "_":
            upper = True
        elif upper:
            out.append(c.upper())
            upper = False
        else:
            out.append(c)
    return "".join(out)


def camel_lower(name):
    upper = camel_upper(name)
    return upper[0].lower() + upper[1:] if upper else upper


def cpp_string_literal(data):
    if isinstance(data, str):
        data = data.encode("utf-8")
    out = []
    for b in data:
        if b == 0x22:
            out.append('\\"')
        elif b == 0x5C:
            out.append("\\\\")
        elif 0x20 <= b <= 0x7E:
            out.append(chr(b))
        else:
            # 8 進 3 桁。16 進だと後ろの文字と繋がるので使わない。
            out.append("\\%03o" % b)
    return '"' + "".join(out) + '"'


# ------------------------------------------------------------------ 生成器


class Generator:
    def __init__(self, registry):
        self.r = registry
        self.header_blocks = {}
        self.source_blocks = {}

    # ---- 型の走査

    def field_model(self, f, desc, depth=0):
        full_type = strip_dot(desc.type_name) if desc.type_name else ""
        kind = "scalar"
        enum_type = None
        message_type = None
        cpp_type = ""
        if desc.type == T.TYPE_ENUM:
            kind = "enum"
            enum_type = self.r.enum(full_type)
            cpp_type = enum_type.cpp_name
        elif desc.type == T.TYPE_GROUP:
            kind = "group"
            message_type = self.r.message(full_type)
            cpp_type = message_type.cpp_name
        elif desc.type == T.TYPE_MESSAGE:
            message_type = self.r.message(full_type)
            if message_type.is_map_entry:
                key = self.map_entry_field(message_type, 1)
                value = self.map_entry_field(message_type, 2)
                return FieldModel(
                    name=desc.name, number=desc.number,
                    label={1: "optional", 2: "required", 3: "repeated"}[desc.label],
                    proto_type=desc.type, type_name=full_type, cpp_type="",
                    kind="map", map_key=key, map_value=value,
                    packed=False, default_value=None)
            kind = "message"
            cpp_type = message_type.cpp_name
        else:
            cpp_type = SCALAR_TYPES[desc.type][0]
            if desc.type in STRING_TYPES:
                kind = "string"
        label = {1: "optional", 2: "required", 3: "repeated"}[desc.label]
        model = FieldModel(
            name=desc.name, number=desc.number, label=label,
            proto_type=desc.type, type_name=full_type, cpp_type=cpp_type,
            kind=kind, enum_type=enum_type, message_type=message_type,
            packed=bool(desc.options.packed),
            default_value=desc.default_value if desc.HasField("default_value") else None)
        if model.kind not in ("message", "group", "map") and not model.is_repeated:
            model.default_expr = self.default_expr(model)
        return model

    def map_entry_field(self, entry, number):
        for f in entry.desc.field:
            if f.number == number:
                return self.field_model(f, f)
        raise GenError(f"map entry {entry.full_name} lacks field {number}")

    def default_expr(self, f):
        """absent のときに返す値。"""
        if f.kind == "enum":
            values = f.enum_type.values
            if f.default_value is not None:
                name = f.default_value
                if name not in [v.name for v in values]:
                    raise GenError(f"unknown enum default {name}")
            else:
                name = values[0].name
            return f"{f.enum_type.cpp_name}::{name}" if f.enum_type.scope else name
        if f.kind == "string":
            if f.default_value is not None:
                return cpp_string_literal(f.default_value)
            return '""'
        if f.proto_type == T.TYPE_BOOL:
            return "true" if f.default_value == "true" else "false"
        if f.proto_type in (T.TYPE_FLOAT, T.TYPE_DOUBLE):
            text = f.default_value if f.default_value is not None else "0"
            if text in ("inf", "infinity"):
                return "std::numeric_limits<%s>::infinity()" % f.cpp_type
            if text in ("-inf", "-infinity"):
                return "-std::numeric_limits<%s>::infinity()" % f.cpp_type
            if text == "nan":
                return "std::numeric_limits<%s>::quiet_NaN()" % f.cpp_type
            if f.proto_type == T.TYPE_FLOAT:
                # 0f は 8 進の誤りになるので、小数点を必ず入れる。
                if "." not in text and "e" not in text and "E" not in text:
                    text += ".0"
                return f"{text}f"
            if "." not in text and "e" not in text and "E" not in text:
                text += ".0"
            return text
        if f.proto_type in (T.TYPE_INT64, T.TYPE_SINT64, T.TYPE_SFIXED64):
            return f"int64_t{{{(f.default_value or '0')}}}"
        if f.proto_type in (T.TYPE_UINT64, T.TYPE_FIXED64):
            return f"uint64_t{{{(f.default_value or '0')}}}"
        if f.proto_type in (T.TYPE_INT32, T.TYPE_SINT32, T.TYPE_SFIXED32):
            return f"int32_t{{{(f.default_value or '0')}}}"
        if f.proto_type in (T.TYPE_UINT32, T.TYPE_FIXED32):
            return f"uint32_t{{{(f.default_value or '0')}}}"
        raise GenError(f"no default rule for {f.proto_type}")

    # ---- 出力の骨

    def relative_include(self, from_proto, to_proto):
        """from の .h から to の .h への相対の道。

        -I を一つだけにして、生成物の置き場を問わずに組めるようにする。"""
        from_dir = os.path.dirname(self.out_name(from_proto).replace("\\", "/"))
        to_path = self.out_name(to_proto).replace("\\", "/") + ".h"
        if not from_dir:
            return to_path
        return posixpath.relpath(to_path, from_dir)

    def out_name(self, proto_name):
        base = proto_name[:-len(".proto")] if proto_name.endswith(".proto") else proto_name
        return base + ".nproto"

    def generate_file(self, f):
        header = []
        source = []
        header.append(SPDX)
        header.append(f"/* {f.name} から tools/nproto_gen.py が吐いた。手で直さない。 */")
        header.append("#pragma once")
        header.append("")
        header.append("#include <cstddef>")
        header.append("#include <cstdint>")
        header.append("#include <limits>")
        header.append("#include <memory>")
        header.append("#include <ostream>")
        header.append("#include <string>")
        header.append("#include <string_view>")
        header.append("#include <utility>")
        header.append("")
        header.append('#include "nproto/message.h"')
        header.append('#include "nproto/text_format.h"')
        header.append('#include "nproto/wire.h"')
        for dep in self.file_dependencies(f):
            header.append(f'#include "{self.relative_include(f.name, dep)}"')
        header.append("")

        source.append(SPDX)
        source.append(f"/* {f.name} から tools/nproto_gen.py が吐いた。手で直さない。 */")
        source.append(f'#include "{os.path.basename(self.out_name(f.name))}.h"')
        source.append("")
        source.append("#include <algorithm>")
        source.append("#include <limits>")
        source.append("#include <utility>")
        source.append("")

        package_parts = f.package.split(".") if f.package else []
        for part in package_parts:
            header.append(f"namespace {part} {{")
            source.append(f"namespace {part} {{")
        header.append("")
        source.append("")

        # 前方宣言。相互参照が無いことを確かめたうえで順に定義する。
        for m in f.message_type:
            model = self.r.message(f"{f.package}.{m.name}" if f.package else m.name)
            header.append(f"class {model.simple_name};")

        # file scope の enum
        for e in f.enum_type:
            full = f"{f.package}.{e.name}" if f.package else e.name
            enum_model = self.r.enum(full)
            header.append(self.emit_enum(enum_model, indent=""))
        header.append("")

        ordered = self.ordered_top_level(f)
        for model in ordered:
            header.append(self.emit_class_header(model))
            # 定義は top-level とその nested の全部について吐く。
            for sub in [model] + self.ordered_nested(model):
                if sub.is_map_entry:
                    continue
                source.append(self.emit_class_functions(sub))
        for model in ordered:
            for nested in model.subtree():
                if nested is model or nested.is_map_entry:
                    continue
                alias = self.flattened_name(nested)
                header.append(
                    f"using {alias} = {nested.cpp_name};")
        header.append("")
        # nested の enum は、protobuf と同じ平坦な名前でも呼べるようにする
        # （Mozc が user_dictionary::UserDictionary_PosType_IsValid のように呼ぶ）。
        for model in ordered:
            for m in model.subtree():
                for enum_model in m.enums:
                    header.append(self.emit_flattened_enum(enum_model))
        for model in ordered:
            for m in model.subtree():
                if m.is_map_entry:
                    continue
                header.append(self.emit_free_functions(m))

        for part in reversed(package_parts):
            header.append(f"}}  // namespace {part}")
            source.append(f"}}  // namespace {part}")
        header.append("")
        source.append("")
        return "\n".join(header) + "\n", "\n".join(source) + "\n"

    def flattened_name(self, model):
        """CandidateWindow::Candidate -> CandidateWindow_Candidate（protobuf と同じ綴り）。"""
        parts = model.cpp_name.split("::")[1:]
        # package の部分を落とす。package は file から引く。
        pkg = model.file.package.split(".") if model.file.package else []
        parts = parts[len(pkg):]
        return "_".join(parts)

    def file_dependencies(self, f):
        deps = []
        seen = set()
        for name in f.dependency:
            if name in seen:
                continue
            seen.add(name)
            deps.append(name)
        # 推移的に要る型（同じ file の中で閉じない場合）だけを足す。
        for m in f.message_type:
            model = self.r.message(f"{f.package}.{m.name}" if f.package else m.name)
            for t in model.subtree():
                for fd in t.desc.field:
                    if fd.type not in (T.TYPE_MESSAGE, T.TYPE_GROUP):
                        continue
                    target = self.r.message(strip_dot(fd.type_name))
                    if target.file.name != f.name and target.file.name not in seen:
                        seen.add(target.file.name)
                        deps.append(target.file.name)
        return deps

    def ordered_top_level(self, f):
        models = [self.r.message(f"{f.package}.{m.name}" if f.package else m.name)
                  for m in f.message_type]
        # top-level 同士の依存。subtree の中で閉じる参照は無視する。
        edges = {m.full_name: set() for m in models}
        top_of = {}
        for m in models:
            for t in m.subtree():
                top_of[t.full_name] = m.full_name
        for m in models:
            for t in m.subtree():
                for fd in t.desc.field:
                    if fd.type not in (T.TYPE_MESSAGE, T.TYPE_GROUP):
                        continue
                    target = self.r.message(strip_dot(fd.type_name))
                    if target.is_map_entry:
                        continue
                    owner = top_of.get(target.full_name)
                    if owner is None or owner == m.full_name:
                        continue
                    edges[m.full_name].add(owner)
        order = []
        state = {}

        def visit(name, stack):
            s = state.get(name, 0)
            if s == 1:
                raise GenError("message の依存が循環している: " + " -> ".join(stack + [name]))
            if s == 2:
                return
            state[name] = 1
            for dep in sorted(edges[name]):
                visit(dep, stack + [name])
            state[name] = 2
            order.append(name)

        for m in models:
            visit(m.full_name, [])
        return [self.r.message(name) for name in order]

    def ordered_nested(self, top):
        """1 つの top-level の中での nested の順。"""
        nodes = list(top.subtree())[1:]
        if not nodes:
            return []
        names = {n.full_name for n in nodes}
        edges = {n.full_name: set() for n in nodes}
        for n in nodes:
            for fd in n.desc.field:
                if fd.type not in (T.TYPE_MESSAGE, T.TYPE_GROUP):
                    continue
                target = self.r.message(strip_dot(fd.type_name))
                if target.is_map_entry or target.full_name not in names:
                    continue
                if target.full_name == n.full_name:
                    continue
                edges[n.full_name].add(target.full_name)
        order = []
        state = {}

        def visit(name, stack):
            s = state.get(name, 0)
            if s == 1:
                raise GenError("nested の依存が循環している: " + " -> ".join(stack + [name]))
            if s == 2:
                return
            state[name] = 1
            for dep in sorted(edges[name]):
                visit(dep, stack + [name])
            state[name] = 2
            order.append(name)

        for n in nodes:
            visit(n.full_name, [])
        return [self.r.message(name) for name in order]

    # ---- enum

    def emit_enum(self, enum_model, indent):
        lines = []
        name = enum_model.simple_name
        # class の中では static、名前空間では inline（ODR を満たすため）。
        prefix = "static constexpr" if indent else "inline constexpr"
        func_prefix = "static" if indent else "inline"
        lines.append(f"{indent}enum {name} : int {{")
        for v in enum_model.values:
            lines.append(f"{indent}  {v.name} = {v.number},")
        lines.append(f"{indent}}};")
        # 名前と値の対応。範囲外は "UNKNOWN" を返す（protobuf と同じ）。
        lines.append(f"{indent}{func_prefix} const char* {name}_Name(int value) {{")
        lines.append(f"{indent}  switch (value) {{")
        for v in enum_model.values:
            lines.append(f'{indent}    case {v.number}: return "{v.name}";')
        lines.append(f"{indent}    default: return \"UNKNOWN\";")
        lines.append(f"{indent}  }}")
        lines.append(f"{indent}}}")
        lo = min(v.number for v in enum_model.values)
        hi = max(v.number for v in enum_model.values)
        lines.append(f"{indent}{func_prefix} bool {name}_IsValid(int value) {{")
        # 連続していない場合に備えて、値の集合で判定する。
        conds = " || ".join(f"value == {v.number}" for v in enum_model.values)
        lines.append(f"{indent}  return {conds};")
        lines.append(f"{indent}}}")
        lines.append(
            f"{indent}{func_prefix} bool {name}_Parse(std::string_view text, {name}* out) {{")
        for v in enum_model.values:
            lines.append(f'{indent}  if (text == "{v.name}") {{ *out = {v.name}; return true; }}')
        lines.append(f"{indent}  int64_t number = 0;")
        lines.append(f"{indent}  if (!nproto::TextParseInt64(text, &number)) return false;")
        lines.append(f"{indent}  if (!{name}_IsValid(static_cast<int>(number))) return false;")
        lines.append(f"{indent}  *out = static_cast<{name}>(number);")
        lines.append(f"{indent}  return true;")
        lines.append(f"{indent}}}")
        lines.append(f"{indent}{prefix} {name} {name}_MIN = static_cast<{name}>({lo});")
        lines.append(f"{indent}{prefix} {name} {name}_MAX = static_cast<{name}>({hi});")
        lines.append(f"{indent}{prefix} int {name}_ARRAYSIZE = {hi} - ({lo}) + 1;")
        return "\n".join(lines)

    # ---- class 本体

    def emit_class_header(self, model):
        lines = []
        name = model.simple_name
        lines.append(f"class {name} final {{")
        lines.append(" public:")
        for enum_model in model.enums:
            lines.append(self.emit_enum(enum_model, indent="  "))
        for nested in self.ordered_nested(model):
            if nested.is_map_entry:
                continue
            lines.append(self.emit_class_header(nested))
        if model.enums or [n for n in self.ordered_nested(model) if not n.is_map_entry]:
            lines.append("")
        lines.append(f"  {name}();")
        lines.append(f"  {name}(const {name}& other);")
        lines.append(f"  {name}({name}&& other) noexcept;")
        lines.append(f"  ~{name}();")
        lines.append(f"  {name}& operator=(const {name}& other);")
        lines.append(f"  {name}& operator=({name}&& other) noexcept;")
        lines.append("")
        lines.append(f"  static const {name}& default_instance();")
        lines.append("")
        lines.append("  // field 番号。呼ぶ側が tag を組み立てるのに使う。")
        lines.append("  enum : int {")
        for fd in model.desc.field:
            lines.append(f"    k{camel_upper(fd.name)}FieldNumber = {fd.number},")
        lines.append("  };")
        lines.append("")

        fields = [self.field_model(fd, fd) for fd in model.desc.field]
        self.emit_members_and_accessors(model, fields, lines)
        return "\n".join(lines)

    def emit_members_and_accessors(self, model, fields, lines):
        name = model.simple_name
        private_lines = []
        for f in fields:
            lines.append(self.emit_accessors(model, f))
            private_lines.append(self.emit_member(model, f))
        lines.append("")
        lines.append("  // 全体の操作。")
        lines.append("  void Clear();")
        lines.append(f"  void Swap({name}* other) noexcept;")
        lines.append(f"  void CopyFrom(const {name}& other);")
        lines.append(f"  void MergeFrom(const {name}& other);")
        lines.append("  bool MergeFromCodedStream(nproto::CodedInputStream* input);")
        lines.append("  bool MergeFromCodedStreamUntilGroupEnd(nproto::CodedInputStream* input,")
        lines.append("                                         int group_field_number);")
        lines.append("  bool IsInitialized() const;")
        lines.append("  size_t ByteSizeLong() const;")
        lines.append("  void SerializePartialTo(std::string* output) const;")
        lines.append("  bool SerializeToString(std::string* output) const;")
        lines.append("  bool SerializePartialToString(std::string* output) const;")
        lines.append("  bool AppendToString(std::string* output) const;")
        lines.append("  std::string SerializeAsString() const;")
        lines.append("  std::string SerializePartialAsString() const;")
        lines.append("  std::string DebugString() const;")
        lines.append("  bool ParseFromString(std::string_view data);")
        lines.append("  bool ParsePartialFromString(std::string_view data);")
        lines.append("  bool ParseFromArray(const void* data, int size);")
        lines.append("  bool MergeFromString(std::string_view data);")
        lines.append("  bool MergePartialFromString(std::string_view data);")
        lines.append("  void TextFormatPrintTo(nproto::TextWriter* writer) const;")
        lines.append("  bool MergeFromText(nproto::TextScanner* scanner);")
        lines.append("")
        lines.append(" private:")
        lines.extend(private_lines)
        lines.append("};")
        lines.append("")

    def emit_member(self, model, f):
        n = f.name
        if f.kind == "map":
            kt = f.map_key.cpp_type
            vt = f.map_value.cpp_type
            return f"  nproto::Map<{kt}, {vt}> {n}_;"
        if f.is_repeated:
            if f.kind in ("message", "group"):
                return f"  nproto::RepeatedPtrField<{f.cpp_type}> {n}_;"
            if f.kind == "string":
                return "  nproto::RepeatedField<std::string> " + n + "_;"
            return f"  nproto::RepeatedField<{f.cpp_type}> {n}_;"
        if f.kind in ("message", "group"):
            return f"  std::unique_ptr<{f.cpp_type}> {n}_;"
        return f"  bool has_{n}_ = false;\n  {f.cpp_type} {n}_ = {f.default_expr};"

    def is_self_reference(self, model, f):
        return f.kind in ("message", "group") and f.message_type is not None and \
            f.message_type.full_name == model.full_name

    def emit_accessors(self, model, f):
        n = f.name
        t = f.cpp_type
        lines = []
        if f.kind == "map":
            kt = f.map_key.cpp_type
            vt = f.map_value.cpp_type
            lines.append(f"  // map<{kt}, {vt}> {n} = {f.number};")
            lines.append(f"  const nproto::Map<{kt}, {vt}>& {n}() const {{ return {n}_; }}")
            lines.append(f"  nproto::Map<{kt}, {vt}>* mutable_{n}() {{ return &{n}_; }}")
            lines.append(f"  int {n}_size() const {{ return {n}_.size(); }}")
            lines.append(f"  void clear_{n}() {{ {n}_.Clear(); }}")
            lines.append("")
            return "\n".join(lines)

        packing = " [packed]" if f.packed else ""
        label = {"optional": "optional", "required": "required",
                 "repeated": "repeated"}[f.label]
        type_text = f.kind
        lines.append(f"  // {label} {type_text} {n} = {f.number};{packing}")

        if f.is_repeated:
            if f.kind in ("message", "group"):
                lines.append(f"  int {n}_size() const {{ return {n}_.size(); }}")
                lines.append(f"  const {t}& {n}(int index) const {{ return {n}_.Get(index); }}")
                lines.append(f"  {t}* mutable_{n}(int index) {{ return {n}_.Mutable(index); }}")
                lines.append(f"  {t}* add_{n}() {{ return {n}_.Add(); }}")
                lines.append(f"  const nproto::RepeatedPtrField<{t}>& {n}() const {{ return {n}_; }}")
                lines.append(f"  nproto::RepeatedPtrField<{t}>* mutable_{n}() {{ return &{n}_; }}")
                lines.append(f"  void clear_{n}() {{ {n}_.Clear(); }}")
            elif f.kind == "string":
                lines.append(f"  int {n}_size() const {{ return {n}_.size(); }}")
                lines.append(f"  const std::string& {n}(int index) const {{ return {n}_.Get(index); }}")
                lines.append(f"  std::string* mutable_{n}(int index) {{ return {n}_.Mutable(index); }}")
                lines.append(f"  void set_{n}(int index, std::string value) {{ {n}_.Set(index, value); }}")
                lines.append(f"  std::string* add_{n}() {{ return &{n}_.Add(); }}")
                lines.append(f"  void add_{n}(std::string value) {{ {n}_.Add(std::move(value)); }}")
                lines.append(f"  const nproto::RepeatedField<std::string>& {n}() const {{ return {n}_; }}")
                lines.append(f"  nproto::RepeatedField<std::string>* mutable_{n}() {{ return &{n}_; }}")
                lines.append(f"  void clear_{n}() {{ {n}_.Clear(); }}")
            else:
                lines.append(f"  int {n}_size() const {{ return {n}_.size(); }}")
                lines.append(f"  {t} {n}(int index) const {{ return {n}_.Get(index); }}")
                lines.append(f"  void set_{n}(int index, {t} value) {{ {n}_.Set(index, value); }}")
                lines.append(f"  {t}* mutable_{n}(int index) {{ return {n}_.Mutable(index); }}")
                lines.append(f"  void add_{n}({t} value) {{ {n}_.Add(value); }}")
                lines.append(f"  const nproto::RepeatedField<{t}>& {n}() const {{ return {n}_; }}")
                lines.append(f"  nproto::RepeatedField<{t}>* mutable_{n}() {{ return &{n}_; }}")
                lines.append(f"  void clear_{n}() {{ {n}_.Clear(); }}")
            lines.append("")
            return "\n".join(lines)

        if f.kind in ("message", "group"):
            self_ref = self.is_self_reference(model, f)
            lines.append(f"  bool has_{n}() const {{ return {n}_ != nullptr; }}")
            lines.append(f"  const {t}& {n}() const {{")
            lines.append(f"    return {n}_ != nullptr ? *{n}_ : {t}::default_instance();")
            lines.append("  }")
            if self_ref:
                # 外側の class の中でまだ不完全なので、本体は .cc に置く。
                lines.append(f"  {t}* mutable_{n}();")
                lines.append(f"  void clear_{n}();")
                lines.append(f"  void set_allocated_{n}({t}* value);")
            else:
                lines.append(f"  {t}* mutable_{n}() {{")
                lines.append(f"    if ({n}_ == nullptr) {n}_ = std::make_unique<{t}>();")
                lines.append(f"    return {n}_.get();")
                lines.append("  }")
                lines.append(f"  void clear_{n}() {{ {n}_.reset(); }}")
                lines.append(f"  void set_allocated_{n}({t}* value) {{ {n}_.reset(value); }}")
            lines.append("")
            return "\n".join(lines)

        if f.kind == "string":
            lines.append(f"  bool has_{n}() const {{ return has_{n}_; }}")
            lines.append(f"  void clear_{n}() {{ has_{n}_ = false; {n}_ = {f.default_expr}; }}")
            lines.append(f"  const std::string& {n}() const {{ return {n}_; }}")
            lines.append(f"  void set_{n}(std::string value) {{ has_{n}_ = true; {n}_ = std::move(value); }}")
            lines.append(f"  std::string* mutable_{n}() {{ has_{n}_ = true; return &{n}_; }}")
            lines.append("")
            return "\n".join(lines)

        lines.append(f"  bool has_{n}() const {{ return has_{n}_; }}")
        lines.append(f"  void clear_{n}() {{ has_{n}_ = false; {n}_ = {f.default_expr}; }}")
        lines.append(f"  {t} {n}() const {{ return {n}_; }}")
        lines.append(f"  void set_{n}({t} value) {{ has_{n}_ = true; {n}_ = value; }}")
        lines.append("")
        return "\n".join(lines)

    # ---- class の関数（.cc）

    def emit_class_functions(self, model):
        body = []
        name = model.simple_name
        fields = [self.field_model(fd, fd) for fd in model.desc.field]
        body.append(f"{model.cpp_name}::{name}() = default;")
        body.append(f"{model.cpp_name}::{name}(const {name}& other) {{ CopyFrom(other); }}")
        body.append(f"{model.cpp_name}::{name}({name}&& other) noexcept {{ Swap(&other); }}")
        body.append(f"{model.cpp_name}::~{name}() = default;")
        body.append(f"{model.cpp_name}& {model.cpp_name}::operator=(const {name}& other) {{")
        body.append("  if (this != &other) CopyFrom(other);")
        body.append("  return *this;")
        body.append("}")
        body.append(f"{model.cpp_name}& {model.cpp_name}::operator=({name}&& other) noexcept {{")
        body.append("  if (this != &other) {")
        body.append("    Clear();")
        body.append("    Swap(&other);")
        body.append("  }")
        body.append("  return *this;")
        body.append("}")
        body.append(f"const {model.cpp_name}& {model.cpp_name}::default_instance() {{")
        body.append(f"  static const {name} instance;")
        body.append("  return instance;")
        body.append("}")

        # 自己参照の message field の accessor
        for f in fields:
            if f.kind in ("message", "group") and not f.is_repeated and \
                    self.is_self_reference(model, f):
                body.append(self.fn(model, f"{f.cpp_type}* {name}::mutable_{f.name}() {{"))
                body.append(f"  if ({f.name}_ == nullptr) {f.name}_ = std::make_unique<{f.cpp_type}>();")
                body.append(f"  return {f.name}_.get();")
                body.append("}")
                body.append(self.fn(model, f"void {name}::clear_{f.name}() {{ {f.name}_.reset(); }}"))
                body.append(self.fn(model, f"void {name}::set_allocated_{f.name}({f.cpp_type}* value) {{"))
                body.append(f"  {f.name}_.reset(value);")
                body.append("}")

        body.append(self.emit_clear(model, fields))
        body.append(self.emit_swap(model, fields))
        body.append(self.emit_copy_from(model, fields))
        body.append(self.emit_merge_from(model, fields))
        body.append(self.emit_size(model, fields))
        body.append(self.emit_serialize(model, fields))
        body.append(self.emit_is_initialized(model, fields))
        body.append(self.emit_parse(model, fields))
        body.append(self.emit_common_io(model, name))
        body.append(self.emit_text_print(model, fields))
        body.append(self.emit_text_parse(model, fields))
        return "\n".join(body)

    def fn(self, model, signature):
        """`Ret Name(args)` に class の完全名を付けて定義の頭を返す。

        cpp_name は `::mozc::a::B` の形なので、返り値の型と繋がないよう空白を挟む。"""
        paren = signature.find("(")
        if paren < 0:
            raise GenError("fn: " + signature)
        head = signature[:paren].rstrip()
        rest = signature[paren:]
        name = head.split(" ")[-1]
        method = name.split("::")[-1]
        ret = head[: len(head) - len(name)]
        return f"{ret}{model.cpp_name.lstrip(':')}::{method}{rest}"

    def emit_clear(self, model, fields):
        lines = [self.fn(model, f"void {model.simple_name}::Clear() {{")]
        for f in fields:
            n = f.name
            if f.kind == "map" or f.is_repeated:
                lines.append(f"  {n}_.Clear();")
            elif f.kind in ("message", "group"):
                lines.append(f"  {n}_.reset();")
            elif f.kind == "string":
                lines.append(f"  has_{n}_ = false;")
                lines.append(f"  {n}_ = {f.default_expr};")
            else:
                lines.append(f"  has_{n}_ = false;")
                lines.append(f"  {n}_ = {f.default_expr};")
        lines.append("}")
        return "\n".join(lines)

    def emit_swap(self, model, fields):
        lines = [self.fn(model, f"void {model.simple_name}::Swap({model.simple_name}* other) noexcept {{")]
        lines.append("  if (other == this) return;")
        for f in fields:
            n = f.name
            if f.kind in ("message", "group") and not f.is_repeated:
                lines.append(f"  {n}_.swap(other->{n}_);")
            else:
                lines.append(f"  std::swap({n}_, other->{n}_);")
        lines.append("}")
        return "\n".join(lines)

    def emit_copy_from(self, model, fields):
        lines = [self.fn(model, f"void {model.simple_name}::CopyFrom(const {model.simple_name}& other) {{")]
        lines.append("  if (&other == this) return;")
        lines.append("  Clear();")
        lines.append("  MergeFrom(other);")
        lines.append("}")
        return "\n".join(lines)

    def emit_merge_from(self, model, fields):
        lines = [self.fn(model, f"void {model.simple_name}::MergeFrom(const {model.simple_name}& other) {{")]
        for f in fields:
            n = f.name
            if f.kind == "map":
                vt = f.map_value.cpp_type
                if f.map_value.kind in ("message", "group"):
                    lines.append(f"  for (const auto& [key, value] : other.{n}_.values()) {{")
                    lines.append(f"    auto& target = (*{n}_.mutable_values())[key];")
                    lines.append(f"    target.MergeFrom(value);")
                    lines.append("  }")
                else:
                    lines.append(f"  for (const auto& [key, value] : other.{n}_.values()) {{")
                    lines.append(f"    (*{n}_.mutable_values())[key] = value;")
                    lines.append("  }")
                continue
            if f.is_repeated:
                if f.kind in ("message", "group"):
                    lines.append(f"  for (const auto& value : other.{n}_) {{")
                    lines.append(f"    {n}_.Add(value);")
                    lines.append("  }")
                else:
                    lines.append(f"  for (const auto& value : other.{n}_.values()) {{")
                    lines.append(f"    {n}_.Add(value);")
                    lines.append("  }")
                continue
            if f.kind in ("message", "group"):
                lines.append(f"  if (other.{n}_ != nullptr) {{")
                lines.append(f"    mutable_{n}()->MergeFrom(*other.{n}_);")
                lines.append("  }")
                continue
            lines.append(f"  if (other.has_{n}_) {{")
            lines.append(f"    has_{n}_ = true;")
            lines.append(f"    {n}_ = other.{n}_;")
            lines.append("  }")
        lines.append("}")
        return "\n".join(lines)

    # ---- 大きさ

    def size_expr(self, f, value, lines, indent):
        """value の本体（tag を除く）の大きさを求める式を返す。"""
        k = f.kind
        if k == "message":
            return f"nproto::LengthDelimitedSize({value}.ByteSizeLong())"
        if k == "group":
            tag = f"nproto::VarintSize(nproto::MakeTag({f.number}, nproto::WIRETYPE_START_GROUP))"
            return f"2 * {tag} + {value}.ByteSizeLong()"
        if k == "string":
            return f"nproto::LengthDelimitedSize({value}.size())"
        if k == "enum":
            return f"nproto::VarintSize(nproto::SignExtend(static_cast<int32_t>({value})))"
        pt = f.proto_type
        if pt == T.TYPE_INT32:
            return f"nproto::Int32Size({value})"
        if pt == T.TYPE_INT64:
            return f"nproto::Int64Size({value})"
        if pt == T.TYPE_UINT32:
            return f"nproto::UInt32Size({value})"
        if pt == T.TYPE_UINT64:
            return f"nproto::UInt64Size({value})"
        if pt == T.TYPE_SINT32:
            return f"nproto::SInt32Size({value})"
        if pt == T.TYPE_SINT64:
            return f"nproto::SInt64Size({value})"
        if pt == T.TYPE_BOOL:
            return "1"
        if pt in FIXED32_TYPES:
            return "nproto::Fixed32Size()"
        if pt in FIXED64_TYPES:
            return "nproto::Fixed64Size()"
        raise GenError(f"size: unknown type {pt}")

    def emit_size(self, model, fields):
        lines = [self.fn(model, f"size_t {model.simple_name}::ByteSizeLong() const {{")]
        lines.append("  size_t total = 0;")
        for f in fields:
            n = f.name
            wt = f.wire_type
            tag = f"nproto::VarintSize(nproto::MakeTag({f.number}, nproto::{wt}))"
            if f.kind == "map":
                kt, vt = f.map_key, f.map_value
                lines.append(f"  for (const auto& [key, value] : {n}_.values()) {{")
                lines.append("    size_t entry_size = 0;")
                lines.append(f"    entry_size += nproto::VarintSize(nproto::MakeTag(1, nproto::{kt.wire_type}));")
                lines.append(f"    entry_size += {self.size_expr(kt, 'key', lines, '    ')};")
                lines.append(f"    entry_size += nproto::VarintSize(nproto::MakeTag(2, nproto::{vt.wire_type}));")
                lines.append(f"    entry_size += {self.size_expr(vt, 'value', lines, '    ')};")
                lines.append(f"    total += {tag} + nproto::LengthDelimitedSize(entry_size);")
                lines.append("  }")
                continue
            if f.is_repeated:
                if f.packed:
                    lines.append(f"  if (!{n}_.empty()) {{")
                    lines.append("    size_t body = 0;")
                    expr = self.size_expr(f, "value", lines, "    ")
                    if "value" in expr:
                        lines.append(f"    for (const auto& value : {n}_.values()) body += {expr};")
                    else:
                        lines.append(f"    body += static_cast<size_t>({n}_.size()) * ({expr});")
                    lines.append(f"    total += {tag} + nproto::LengthDelimitedSize(body);")
                    lines.append("  }")
                elif f.kind in ("message", "group"):
                    lines.append(f"  for (const auto& value : {n}_) {{")
                    lines.append(f"    total += {tag} + {self.size_expr(f, 'value', lines, '  ')};")
                    lines.append("  }")
                else:
                    expr = self.size_expr(f, "value", lines, "  ")
                    if "value" in expr:
                        lines.append(f"  for (const auto& value : {n}_.values()) {{")
                        lines.append(f"    total += {tag} + {expr};")
                        lines.append("  }")
                    else:
                        lines.append(f"  total += static_cast<size_t>({n}_.size()) * ({tag} + {expr});")
                continue
            if f.kind in ("message", "group"):
                lines.append(f"  if ({n}_ != nullptr) {{")
                lines.append(f"    total += {tag} + {self.size_expr(f, f'(*{n}_)', lines, '  ')};")
                lines.append("  }")
            else:
                lines.append(f"  if (has_{n}_) {{")
                lines.append(f"    total += {tag} + {self.size_expr(f, f'{n}_', lines, '  ')};")
                lines.append("  }")
        lines.append("  return total;")
        lines.append("}")
        return "\n".join(lines)

    # ---- 書き出し

    def write_value(self, f, value, lines, indent):
        k = f.kind
        pt = f.proto_type
        if k == "string":
            return f"nproto::WriteLengthDelimited(output, {value});"
        if k == "enum":
            return f"nproto::WriteEnum(output, static_cast<int>({value}));"
        if pt == T.TYPE_INT32:
            return f"nproto::WriteInt32(output, {value});"
        if pt == T.TYPE_INT64:
            return f"nproto::WriteInt64(output, {value});"
        if pt == T.TYPE_UINT32:
            return f"nproto::WriteUInt32(output, {value});"
        if pt == T.TYPE_UINT64:
            return f"nproto::WriteUInt64(output, {value});"
        if pt == T.TYPE_SINT32:
            return f"nproto::WriteSInt32(output, {value});"
        if pt == T.TYPE_SINT64:
            return f"nproto::WriteSInt64(output, {value});"
        if pt == T.TYPE_BOOL:
            return f"nproto::WriteBool(output, {value});"
        if pt == T.TYPE_FIXED32:
            return f"nproto::WriteFixed32(output, {value});"
        if pt == T.TYPE_FIXED64:
            return f"nproto::WriteFixed64(output, {value});"
        if pt == T.TYPE_SFIXED32:
            return f"nproto::WriteFixed32Signed(output, {value});"
        if pt == T.TYPE_SFIXED64:
            return f"nproto::WriteFixed64Signed(output, {value});"
        if pt == T.TYPE_FLOAT:
            return f"nproto::WriteFloat(output, {value});"
        if pt == T.TYPE_DOUBLE:
            return f"nproto::WriteDouble(output, {value});"
        raise GenError(f"write: unknown type {pt}")

    def emit_serialize(self, model, fields):
        """field 番号の昇順に書く。"""
        lines = [self.fn(model, f"void {model.simple_name}::SerializePartialTo(std::string* output) const {{")]
        ordered = sorted(fields, key=lambda f: f.number)
        for f in ordered:
            n = f.name
            wt = f.wire_type
            tag = f"nproto::MakeTag({f.number}, nproto::{wt})"
            if f.kind == "map":
                kt, vt = f.map_key, f.map_value
                lines.append(f"  for (const auto& [key, value] : {n}_.values()) {{")
                lines.append("    std::string entry;")
                lines.append(f"    nproto::WriteTag(&entry, 1, nproto::{kt.wire_type});")
                lines.append(f"    {self.write_value(kt, 'key', lines, '    ').replace('output', '&entry')}")
                lines.append(f"    nproto::WriteTag(&entry, 2, nproto::{vt.wire_type});")
                lines.append(f"    {self.write_value(vt, 'value', lines, '    ').replace('output', '&entry')}")
                lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_LENGTH_DELIMITED);")
                lines.append("    nproto::WriteLengthDelimited(output, entry);")
                lines.append("  }")
                continue
            if f.is_repeated:
                if f.packed:
                    lines.append(f"  if (!{n}_.empty()) {{")
                    lines.append("    std::string body;")
                    lines.append(f"    for (const auto& value : {n}_.values()) {{")
                    lines.append(f"      {self.write_value(f, 'value', lines, '      ').replace('output', '&body')}")
                    lines.append("    }")
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_LENGTH_DELIMITED);")
                    lines.append("    nproto::WriteLengthDelimited(output, body);")
                    lines.append("  }")
                elif f.kind == "group":
                    lines.append(f"  for (const auto& value : {n}_) {{")
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_START_GROUP);")
                    lines.append("    value.SerializePartialTo(output);")
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_END_GROUP);")
                    lines.append("  }")
                elif f.kind == "message":
                    lines.append(f"  for (const auto& value : {n}_) {{")
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_LENGTH_DELIMITED);")
                    lines.append("    nproto::WriteLengthDelimited(output, value.SerializePartialAsString());")
                    lines.append("  }")
                else:
                    lines.append(f"  for (const auto& value : {n}_.values()) {{")
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::{wt});")
                    lines.append(f"    {self.write_value(f, 'value', lines, '    ')}")
                    lines.append("  }")
                continue
            if f.kind in ("message", "group"):
                lines.append(f"  if ({n}_ != nullptr) {{")
                if f.kind == "group":
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_START_GROUP);")
                    lines.append(f"    {n}_->SerializePartialTo(output);")
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_END_GROUP);")
                else:
                    lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::WIRETYPE_LENGTH_DELIMITED);")
                    lines.append(f"    nproto::WriteLengthDelimited(output, {n}_->SerializePartialAsString());")
                lines.append("  }")
            else:
                lines.append(f"  if (has_{n}_) {{")
                lines.append(f"    nproto::WriteTag(output, {f.number}, nproto::{wt});")
                lines.append(f"    {self.write_value(f, f'{n}_', lines, '    ')}")
                lines.append("  }")
        lines.append("}")
        return "\n".join(lines)

    # ---- IsInitialized

    def emit_is_initialized(self, model, fields):
        lines = [self.fn(model, f"bool {model.simple_name}::IsInitialized() const {{")]
        for f in fields:
            n = f.name
            if f.label == "required":
                if f.kind in ("message", "group"):
                    lines.append(f"  if ({n}_ == nullptr) return false;")
                else:
                    lines.append(f"  if (!has_{n}_) return false;")
            if f.kind == "map":
                continue
            if f.is_repeated:
                if f.kind in ("message", "group"):
                    lines.append(f"  for (const auto& value : {n}_) {{")
                    lines.append("    if (!value.IsInitialized()) return false;")
                    lines.append("  }")
                continue
            if f.kind in ("message", "group"):
                lines.append(f"  if ({n}_ != nullptr && !{n}_->IsInitialized()) return false;")
        lines.append("  return true;")
        lines.append("}")
        return "\n".join(lines)

    # ---- 読み取り

    def read_value(self, f, target, lines):
        """tag を読んだあとの本体。target は代入先の式。"""
        k = f.kind
        pt = f.proto_type
        if k == "string":
            return [f"if (!input->ReadString(&{target}, length)) return false;"]
        if k == "enum":
            return [
                "int enum_value = 0;",
                "if (!nproto::ReadEnumValue(input, &enum_value)) return false;",
                f"if ({f.enum_type.cpp_name}_IsValid(enum_value)) {{ {target} = static_cast<{f.enum_type.cpp_name}>(enum_value); }}",
            ]
        if pt in (T.TYPE_INT32, T.TYPE_UINT32, T.TYPE_INT64, T.TYPE_UINT64,
                  T.TYPE_BOOL, T.TYPE_SINT32, T.TYPE_SINT64):
            return [f"if (!input->ReadVarint(&wide)) return false;",
                    f"{target} = {self.convert_varint(f, 'wide')};"]
        if pt in (T.TYPE_FIXED32, T.TYPE_SFIXED32):
            return [f"if (!input->ReadLittleEndian32(&fixed32)) return false;",
                    f"{target} = {self.convert_fixed32(f, 'fixed32')};"]
        if pt in (T.TYPE_FIXED64, T.TYPE_SFIXED64):
            return [f"if (!input->ReadLittleEndian64(&fixed64)) return false;",
                    f"{target} = {self.convert_fixed64(f, 'fixed64')};"]
        if pt == T.TYPE_FLOAT:
            return [f"if (!input->ReadLittleEndian32(&fixed32)) return false;",
                    f"std::memcpy(&{target}, &fixed32, 4);"]
        if pt == T.TYPE_DOUBLE:
            return [f"if (!input->ReadLittleEndian64(&fixed64)) return false;",
                    f"std::memcpy(&{target}, &fixed64, 8);"]
        raise GenError(f"read: unknown type {pt}")

    def convert_varint(self, f, wide):
        pt = f.proto_type
        if pt in (T.TYPE_INT32, T.TYPE_INT64):
            return f"static_cast<{f.cpp_type}>({wide})"
        if pt in (T.TYPE_UINT32, T.TYPE_UINT64):
            return f"static_cast<{f.cpp_type}>({wide})"
        if pt == T.TYPE_BOOL:
            return f"({wide} != 0)"
        if pt == T.TYPE_SINT32:
            return f"static_cast<int32_t>(static_cast<uint32_t>({wide}) >> 1) ^ -static_cast<int32_t>(static_cast<uint32_t>({wide}) & 1)"
        if pt == T.TYPE_SINT64:
            return f"static_cast<int64_t>(({wide}) >> 1) ^ -static_cast<int64_t>(({wide}) & 1)"
        raise GenError(f"convert: {pt}")

    def convert_fixed32(self, f, fixed):
        if f.proto_type == T.TYPE_SFIXED32:
            return f"static_cast<int32_t>({fixed})"
        return fixed

    def convert_fixed64(self, f, fixed):
        if f.proto_type == T.TYPE_SFIXED64:
            return f"static_cast<int64_t>({fixed})"
        return fixed

    def emit_parse(self, model, fields):
        name = model.simple_name
        lines = []
        lines.append(self.fn(model, f"bool {name}::MergeFromCodedStream(nproto::CodedInputStream* input) {{"))
        lines.append("  return MergeFromCodedStreamUntilGroupEnd(input, 0);")
        lines.append("}")
        lines.append("")
        lines.append(self.fn(model,
                             f"bool {name}::MergeFromCodedStreamUntilGroupEnd(nproto::CodedInputStream* input,"))
        lines.append("                                        int group_field_number) {")
        lines.append("  uint64_t wide = 0;")
        lines.append("  uint32_t fixed32 = 0;")
        lines.append("  uint64_t fixed64 = 0;")
        lines.append("  uint32_t length = 0;")
        lines.append("  (void)wide;")
        lines.append("  (void)fixed32;")
        lines.append("  (void)fixed64;")
        lines.append("  (void)length;")
        lines.append("  for (;;) {")
        lines.append("    const uint32_t tag = input->ReadTag();")
        lines.append("    if (tag == 0) return !input->failed();")
        lines.append("    switch (tag) {")
        for f in sorted(fields, key=lambda x: x.number):
            n = f.name
            wt = f.wire_type
            if f.kind == "map":
                kt, vt = f.map_key, f.map_value
                lines.append(f"      case nproto::MakeTag({f.number}, nproto::WIRETYPE_LENGTH_DELIMITED): {{")
                lines.append("        if (!input->ReadVarint32(&length)) return false;")
                lines.append("        const auto limit = input->PushLimit(static_cast<int>(length));")
                lines.append(f"        {kt.cpp_type} key{{}};")
                lines.append(f"        {vt.cpp_type} value{{}};")
                lines.append("        while (!input->AtEnd()) {")
                lines.append("          const uint32_t entry_tag = input->ReadTag();")
                lines.append("          if (entry_tag == 0) return false;")
                lines.append("          switch (entry_tag) {")
                lines.append(f"            case nproto::MakeTag(1, nproto::{kt.wire_type}): {{")
                for line in self.read_value(kt, "key", lines):
                    lines.append("              " + line)
                lines.append("              break;")
                lines.append("            }")
                lines.append(f"            case nproto::MakeTag(2, nproto::{vt.wire_type}): {{")
                for line in self.read_value(vt, "value", lines):
                    lines.append("              " + line)
                lines.append("              break;")
                lines.append("            }")
                lines.append("            default:")
                lines.append("              if (!input->SkipField(entry_tag)) return false;")
                lines.append("              break;")
                lines.append("          }")
                lines.append("        }")
                lines.append(f"        if (!input->ConsumedEntireMessage()) return false;")
                lines.append("        input->PopLimit(limit);")
                lines.append(f"        (*{n}_.mutable_values())[key] = value;")
                lines.append("        break;")
                lines.append("      }")
                continue
            if f.is_repeated and f.kind in ("message", "group"):
                if f.kind == "group":
                    lines.append(f"      case nproto::MakeTag({f.number}, nproto::WIRETYPE_START_GROUP): {{")
                    lines.append(f"        {f.cpp_type}* item = {n}_.Add();")
                    lines.append(f"        if (!item->MergeFromCodedStreamUntilGroupEnd(input, {f.number})) return false;")
                    lines.append("        break;")
                    lines.append("      }")
                else:
                    lines.append(f"      case nproto::MakeTag({f.number}, nproto::WIRETYPE_LENGTH_DELIMITED): {{")
                    lines.append("        if (!input->ReadVarint32(&length)) return false;")
                    lines.append("        const auto limit = input->PushLimit(static_cast<int>(length));")
                    lines.append(f"        {f.cpp_type}* item = {n}_.Add();")
                    lines.append("        if (!item->MergeFromCodedStream(input)) return false;")
                    lines.append("        if (!input->ConsumedEntireMessage()) return false;")
                    lines.append("        input->PopLimit(limit);")
                    lines.append("        break;")
                    lines.append("      }")
                continue
            if f.is_repeated:
                # unpacked の形
                lines.append(f"      case nproto::MakeTag({f.number}, nproto::{wt}): {{")
                lines.append(f"        {f.cpp_type} value{{}};")
                for line in self.read_value(f, "value", lines):
                    lines.append("        " + line)
                lines.append(f"        {n}_.Add(value);")
                lines.append("        break;")
                lines.append("      }")
                # packed の形（宣言と逆でも受ける）
                if f.kind != "string":
                    lines.append(f"      case nproto::MakeTag({f.number}, nproto::WIRETYPE_LENGTH_DELIMITED): {{")
                    lines.append("        if (!input->ReadVarint32(&length)) return false;")
                    lines.append("        const auto limit = input->PushLimit(static_cast<int>(length));")
                    lines.append("        while (!input->AtEnd()) {")
                    lines.append(f"          {f.cpp_type} value{{}};")
                    for line in self.read_value(f, "value", lines):
                        lines.append("          " + line)
                    # 長さの無い型は AtEnd で止まるが、varint は読み過ぎないよう limit で守る。
                    lines.append(f"          {n}_.Add(value);")
                    lines.append("        }")
                    lines.append("        input->PopLimit(limit);")
                    lines.append("        break;")
                    lines.append("      }")
                continue
            if f.kind in ("message", "group"):
                if f.kind == "group":
                    lines.append(f"      case nproto::MakeTag({f.number}, nproto::WIRETYPE_START_GROUP): {{")
                    lines.append(f"        if (!mutable_{n}()->MergeFromCodedStreamUntilGroupEnd(input, {f.number})) return false;")
                    lines.append("        break;")
                    lines.append("      }")
                else:
                    lines.append(f"      case nproto::MakeTag({f.number}, nproto::WIRETYPE_LENGTH_DELIMITED): {{")
                    lines.append("        if (!input->ReadVarint32(&length)) return false;")
                    lines.append("        const auto limit = input->PushLimit(static_cast<int>(length));")
                    lines.append(f"        if (!mutable_{n}()->MergeFromCodedStream(input)) return false;")
                    lines.append("        if (!input->ConsumedEntireMessage()) return false;")
                    lines.append("        input->PopLimit(limit);")
                    lines.append("        break;")
                    lines.append("      }")
                continue
            lines.append(f"      case nproto::MakeTag({f.number}, nproto::{wt}): {{")
            if f.kind == "string":
                lines.append("        if (!input->ReadVarint32(&length)) return false;")
                lines.append(f"        has_{n}_ = true;")
                for line in self.read_value(f, f"{n}_", lines):
                    lines.append("        " + line)
            else:
                lines.append(f"        has_{n}_ = true;")
                for line in self.read_value(f, f"{n}_", lines):
                    lines.append("        " + line)
            lines.append("        break;")
            lines.append("      }")
        lines.append("      default: {")
        lines.append("        if (nproto::WireTypeOf(tag) == nproto::WIRETYPE_END_GROUP) {")
        lines.append("          return group_field_number != 0 &&")
        lines.append("                 nproto::FieldNumberOf(tag) == group_field_number;")
        lines.append("        }")
        lines.append("        if (!input->SkipField(tag)) return false;")
        lines.append("        break;")
        lines.append("      }")
        lines.append("    }")
        lines.append("  }")
        lines.append("}")
        return "\n".join(lines)

    # ---- 共通の入出力

    def emit_common_io(self, model, name):
        lines = []
        lines.append(self.fn(model, f"bool {name}::SerializeToString(std::string* output) const {{"))
        lines.append("  if (!IsInitialized()) return false;")
        lines.append("  output->clear();")
        lines.append("  SerializePartialTo(output);")
        lines.append("  return true;")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::SerializePartialToString(std::string* output) const {{"))
        lines.append("  output->clear();")
        lines.append("  SerializePartialTo(output);")
        lines.append("  return true;")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::AppendToString(std::string* output) const {{"))
        lines.append("  if (!IsInitialized()) return false;")
        lines.append("  SerializePartialTo(output);")
        lines.append("  return true;")
        lines.append("}")
        lines.append(self.fn(model, f"std::string {name}::SerializeAsString() const {{"))
        lines.append("  std::string output;")
        lines.append("  output.reserve(ByteSizeLong());")
        lines.append("  if (!SerializeToString(&output)) output.clear();")
        lines.append("  return output;")
        lines.append("}")
        lines.append(self.fn(model, f"std::string {name}::SerializePartialAsString() const {{"))
        lines.append("  std::string output;")
        lines.append("  output.reserve(ByteSizeLong());")
        lines.append("  SerializePartialTo(&output);")
        lines.append("  return output;")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::ParseFromString(std::string_view data) {{"))
        lines.append("  Clear();")
        lines.append("  nproto::CodedInputStream input(data);")
        lines.append("  if (!MergeFromCodedStream(&input)) return false;")
        lines.append("  if (!input.ConsumedEntireMessage()) return false;")
        lines.append("  return IsInitialized();")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::ParsePartialFromString(std::string_view data) {{"))
        lines.append("  Clear();")
        lines.append("  nproto::CodedInputStream input(data);")
        lines.append("  if (!MergeFromCodedStream(&input)) return false;")
        lines.append("  return input.ConsumedEntireMessage();")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::ParseFromArray(const void* data, int size) {{"))
        lines.append("  if (size < 0) return false;")
        lines.append("  return ParseFromString(std::string_view(static_cast<const char*>(data),")
        lines.append("                                        static_cast<size_t>(size)));")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::MergeFromString(std::string_view data) {{"))
        lines.append("  nproto::CodedInputStream input(data);")
        lines.append("  if (!MergeFromCodedStream(&input)) return false;")
        lines.append("  if (!input.ConsumedEntireMessage()) return false;")
        lines.append("  return IsInitialized();")
        lines.append("}")
        lines.append(self.fn(model, f"bool {name}::MergePartialFromString(std::string_view data) {{"))
        lines.append("  nproto::CodedInputStream input(data);")
        lines.append("  if (!MergeFromCodedStream(&input)) return false;")
        lines.append("  return input.ConsumedEntireMessage();")
        lines.append("}")
        lines.append(self.fn(model, f"std::string {name}::DebugString() const {{"))
        lines.append("  nproto::TextWriter writer;")
        lines.append("  TextFormatPrintTo(&writer);")
        lines.append("  return writer.Take();")
        lines.append("}")
        return "\n".join(lines)

    # ---- text format

    def text_print_value(self, f, value):
        k = f.kind
        pt = f.proto_type
        if k == "string":
            return f"nproto::TextQuote({value})"
        if k == "enum":
            return f"nproto::{f.enum_type.simple_name if False else ''}" and \
                f"{f.enum_type.cpp_name}_Name(static_cast<int>({value}))"
        if pt == T.TYPE_INT32 or pt == T.TYPE_SINT32 or pt == T.TYPE_SFIXED32:
            return f"nproto::TextInt32({value})"
        if pt == T.TYPE_INT64 or pt == T.TYPE_SINT64 or pt == T.TYPE_SFIXED64:
            return f"nproto::TextInt64({value})"
        if pt == T.TYPE_UINT32 or pt == T.TYPE_FIXED32:
            return f"nproto::TextUInt32({value})"
        if pt == T.TYPE_UINT64 or pt == T.TYPE_FIXED64:
            return f"nproto::TextUInt64({value})"
        if pt == T.TYPE_BOOL:
            return f"nproto::TextBool({value})"
        if pt == T.TYPE_FLOAT:
            return f"nproto::TextFloat({value})"
        if pt == T.TYPE_DOUBLE:
            return f"nproto::TextDouble({value})"
        raise GenError(f"text print: {pt}")

    def emit_text_print(self, model, fields):
        lines = [self.fn(model, f"void {model.simple_name}::TextFormatPrintTo(nproto::TextWriter* writer) const {{")]
        for f in sorted(fields, key=lambda x: x.number):
            n = f.name
            key = f.message_type.simple_name if f.kind == "group" else n
            if f.kind == "map":
                kt, vt = f.map_key, f.map_value
                lines.append(f"  for (const auto& [key, value] : {n}_.values()) {{")
                lines.append(f'    writer->BeginMessage("{n}");')
                lines.append(f'    writer->Field("key", {self.text_print_value(kt, "key")});')
                lines.append(f'    writer->Field("value", {self.text_print_value(vt, "value")});')
                lines.append("    writer->EndMessage();")
                lines.append("  }")
                continue
            if f.is_repeated:
                if f.kind == "message":
                    lines.append(f"  for (const auto& value : {n}_) {{")
                    lines.append(f'    writer->BeginMessage("{n}");')
                    lines.append("    value.TextFormatPrintTo(writer);")
                    lines.append("    writer->EndMessage();")
                    lines.append("  }")
                elif f.kind == "group":
                    lines.append(f"  for (const auto& value : {n}_) {{")
                    lines.append(f'    writer->BeginMessage("{key}");')
                    lines.append("    value.TextFormatPrintTo(writer);")
                    lines.append("    writer->EndMessage();")
                    lines.append("  }")
                else:
                    lines.append(f"  for (const auto& value : {n}_.values()) {{")
                    lines.append(f'    writer->Field("{n}", {self.text_print_value(f, "value")});')
                    lines.append("  }")
                continue
            if f.kind in ("message", "group"):
                lines.append(f"  if ({n}_ != nullptr) {{")
                lines.append(f'    writer->BeginMessage("{key}");')
                lines.append(f"    {n}_->TextFormatPrintTo(writer);")
                lines.append("    writer->EndMessage();")
                lines.append("  }")
            else:
                lines.append(f"  if (has_{n}_) {{")
                lines.append(f'    writer->Field("{n}", {self.text_print_value(f, f"{n}_")});')
                lines.append("  }")
        lines.append("}")
        return "\n".join(lines)

    def text_read_value(self, f, target):
        k = f.kind
        pt = f.proto_type
        if k == "string":
            return [f"if (!scanner->ReadQuoted(&{target})) return false;"]
        if k == "enum":
            # 名前で来る形と数で来る形の両方を受ける。名前として読めないときだけ
            # 数として読み直すので、scanner を二度食わない。
            return [
                "std::string_view enum_name;",
                f"if (scanner->NextName(&enum_name) && "
                f"{f.enum_type.cpp_name}_Parse(enum_name, &{target})) {{",
                "  // 名前で読めた。",
                "} else {",
                "  std::string enum_number;",
                "  if (!scanner->NextValueToken(&enum_number)) return false;",
                f"  if (!{f.enum_type.cpp_name}_Parse(enum_number, &{target})) return false;",
                "}",
            ]
        if pt in (T.TYPE_FLOAT, T.TYPE_DOUBLE):
            return [
                "std::string token;",
                "if (!scanner->NextValueToken(&token)) return false;",
                f"if (!nproto::{'TextParseFloat' if pt == T.TYPE_FLOAT else 'TextParseDouble'}(token, &{target})) return false;",
            ]
        if pt == T.TYPE_BOOL:
            return [
                "std::string token;",
                "if (!scanner->NextValueToken(&token)) return false;",
                f"if (!nproto::TextParseBool(token, &{target})) return false;",
            ]
        return [
            "std::string token;",
            "if (!scanner->NextValueToken(&token)) return false;",
            "int64_t number = 0;",
            "if (!nproto::TextParseInt64(token, &number)) return false;",
            f"{target} = static_cast<{f.cpp_type}>(number);",
        ]

    def emit_text_parse(self, model, fields):
        name = model.simple_name
        lines = [self.fn(model, f"bool {name}::MergeFromText(nproto::TextScanner* scanner) {{")]
        lines.append("  for (;;) {")
        lines.append("    if (scanner->TryConsume('}')) return true;")
        lines.append("    if (scanner->AtEnd()) return true;")
        lines.append("    std::string_view name;")
        lines.append("    if (!scanner->NextName(&name)) return false;")
        first = True
        for f in fields:
            n = f.name
            names = [n]
            if f.kind == "group":
                names.insert(0, f.message_type.simple_name)
            conds = " || ".join(f'name == "{x}"' for x in names)
            prefix = "    if (" if first else "    else if ("
            first = False
            lines.append(f"{prefix}{conds}) {{")
            for line in self.text_parse_field(f):
                lines.append("      " + line)
            lines.append("    }")
        lines.append("    else return false;")
        lines.append("  }")
        lines.append("}")
        return "\n".join(lines)

    def text_parse_field(self, f):
        """1 つの field を読む文を返す。読み終わったら外側の for を continue する。"""
        n = f.name
        lines = []
        if f.kind == "map":
            kt, vt = f.map_key, f.map_value
            lines.append("if (scanner->TryConsume(':')) {}")
            lines.append("if (!scanner->Consume('{')) return false;")
            lines.append(f"{kt.cpp_type} key{{}};")
            lines.append(f"{vt.cpp_type} value{{}};")
            lines.append("for (;;) {")
            lines.append("  if (scanner->TryConsume('}')) break;")
            lines.append("  if (scanner->AtEnd()) return false;")
            lines.append("  std::string_view entry_name;")
            lines.append("  if (!scanner->NextName(&entry_name)) return false;")
            lines.append("  if (!scanner->Consume(':')) return false;")
            lines.append('  if (entry_name == "key") {')
            for line in self.text_read_value(kt, "key"):
                lines.append("    " + line)
            lines.append('  } else if (entry_name == "value") {')
            for line in self.text_read_value(vt, "value"):
                lines.append("    " + line)
            lines.append("  } else {")
            lines.append("    return false;")
            lines.append("  }")
            lines.append("}")
            lines.append(f"(*{n}_.mutable_values())[key] = value;")
            lines.append("continue;")
            return lines

        if not f.is_repeated:
            if f.kind in ("message", "group"):
                lines.append("if (scanner->TryConsume(':')) {}")
                lines.append("if (!scanner->Consume('{')) return false;")
                lines.append(f"if (!mutable_{n}()->MergeFromText(scanner)) return false;")
                lines.append("continue;")
                return lines
            lines.append("if (!scanner->Consume(':')) return false;")
            lines.append(f"if (!has_{n}_) {{ has_{n}_ = true; {n}_ = {f.default_expr}; }}")
            for line in self.text_read_value(f, f"{n}_"):
                lines.append(line)
            lines.append("continue;")
            return lines

        # repeated。`field: v` の繰り返しと `field: [v, v]` の両方を受ける。
        lines.append("if (scanner->TryConsume(':')) {}")
        lines.append("const bool in_list = scanner->TryConsume('[');")
        lines.append("for (;;) {")
        if f.kind in ("message", "group"):
            lines.append("  if (!scanner->Consume('{')) return false;")
            lines.append(f"  if (!{n}_.Add()->MergeFromText(scanner)) return false;")
        else:
            lines.append(f"  {f.cpp_type} item_value{{}};")
            for line in self.text_read_value(f, "item_value"):
                lines.append("  " + line)
            lines.append(f"  {n}_.Add(item_value);")
        lines.append("  if (!in_list) break;")
        lines.append("  if (scanner->TryConsume(']')) break;")
        lines.append("  if (!scanner->TryConsume(',')) return false;")
        lines.append("}")
        lines.append("continue;")
        return lines

    # ---- 自由関数

    def emit_flattened_enum(self, enum_model):
        """class の中の enum を、平坦な名前でも使えるようにする。

        protobuf の C++ の生成物は `Outer_Inner` を頭に付けた別名をファイルの
        名前空間に置く。Mozc はそれを使っているので、同じ名前で出す。"""
        flat = "_".join(enum_model.cpp_name.lstrip(":").replace("::", "_").split("_"))
        # cpp_name は ::mozc::user_dictionary::UserDictionary::PosType の形。
        parts = enum_model.cpp_name.lstrip(":").split("::")
        pkg = enum_model.file.package.split(".") if enum_model.file.package else []
        parts = parts[len(pkg):]
        flat = "_".join(parts)
        name = enum_model.simple_name
        full_enum = enum_model.cpp_name.lstrip(":")
        lo = min(v.number for v in enum_model.values)
        hi = max(v.number for v in enum_model.values)
        lines = []
        # 名前空間の中なので、先頭の :: は落とす（`inline constexpr ::mozc::X` は通らない）。
        typed = enum_model.cpp_name
        lines.append(f"inline constexpr {typed} {flat}_{name}_MIN =")
        lines.append(f"    static_cast<{typed}>({lo});")
        lines.append(f"inline constexpr {typed} {flat}_{name}_MAX =")
        lines.append(f"    static_cast<{typed}>({hi});")
        lines.append(
            f"inline constexpr int {flat}_{name}_ARRAYSIZE = {hi} - ({lo}) + 1;")
        lines.append(f"inline bool {flat}_IsValid(int value) {{")
        lines.append(f"  return {full_enum}_IsValid(value);")
        lines.append("}")
        lines.append(f"inline const char* {flat}_Name(int value) {{")
        lines.append(f"  return {full_enum}_Name(value);")
        lines.append("}")
        lines.append(
            f"inline bool {flat}_Parse(std::string_view text, {full_enum}* out) {{")
        lines.append(f"  return {full_enum}_Parse(text, out);")
        lines.append("}")
        lines.append("")
        return "\n".join(lines)

    def emit_free_functions(self, model):
        name = model.cpp_name
        simple = model.simple_name
        lines = []
        lines.append(f"inline std::ostream& operator<<(std::ostream& os, const {name}& message) {{")
        lines.append("  os << message.DebugString();")
        lines.append("  return os;")
        lines.append("}")
        lines.append("")
        lines.append(f"inline std::string TextFormatPrint(const {name}& message) {{")
        lines.append("  return message.DebugString();")
        lines.append("}")
        lines.append("")
        lines.append(f"inline bool TextFormatParse(std::string_view text, {name}* message) {{")
        lines.append("  nproto::TextScanner scanner(text);")
        lines.append(f"  if (!message->MergeFromText(&scanner)) return false;")
        lines.append("  return scanner.AtEnd();")
        lines.append("}")
        lines.append("")
        fields = [self.field_model(fd, fd) for fd in model.desc.field]
        lines.append("template <typename Fn>")
        lines.append(f"void ForEachStringField({name}* message, Fn&& fn) {{")
        lines.append("  (void)message;")
        lines.append("  (void)fn;")
        for f in fields:
            n = f.name
            if f.kind == "map":
                continue
            if f.is_repeated:
                if f.kind == "string":
                    lines.append(f"  for (int i = 0; i < message->{n}_size(); ++i) {{")
                    lines.append(f"    fn(*message->mutable_{n}(i));")
                    lines.append("  }")
                elif f.kind in ("message", "group"):
                    lines.append(f"  for (int i = 0; i < message->{n}_size(); ++i) {{")
                    lines.append(f"    ForEachStringField(message->mutable_{n}(i), fn);")
                    lines.append("  }")
                continue
            if f.kind == "string":
                lines.append(f"  if (message->has_{n}()) fn(*message->mutable_{n}());")
            elif f.kind in ("message", "group"):
                lines.append(f"  if (message->has_{n}()) ForEachStringField(message->mutable_{n}(), fn);")
        lines.append("}")
        lines.append("")
        return "\n".join(lines)


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--descriptor_set", required=True)
    parser.add_argument("--output_dir", required=True)
    parser.add_argument("--only", default="", help="この .proto だけ吐く（道を含む）")
    args = parser.parse_args(argv)

    with open(args.descriptor_set, "rb") as handle:
        fds = _decode_file_descriptor_set(handle.read())
    registry = Registry(fds)
    generator = Generator(registry)
    for f in fds.file:
        if args.only and f.name != args.only:
            continue
        header, source = generator.generate_file(f)
        base = os.path.join(args.output_dir, generator.out_name(f.name))
        os.makedirs(os.path.dirname(base) or ".", exist_ok=True)
        with open(base + ".h", "w", encoding="utf-8") as handle:
            handle.write(header)
        with open(base + ".cc", "w", encoding="utf-8") as handle:
            handle.write(source)
        print(f"{f.name} -> {base}.h, {base}.cc")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))