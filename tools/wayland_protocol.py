#!/usr/bin/env python3
"""Generates C++ for Wayland protocols from their XML descriptions, as
wayland-scanner does for C (Docs/Wayland.md; the wire format and the types
used: Src/user/wayland/protocol/wire.h).

    tools/wayland_protocol.py OUT.h OUT.cpp PROTOCOL.xml...

For each interface, in namespace wayland::protocol::INTERFACE:
  - its enums (enum class, entries in capitals);
  - `interface`, its wire::Interface (the tables wire::decode reads);
  - requests::NAME(to, self, ...) and events::NAME(to, self, ...), which
    write one message into a wire::Output (false if it can't be sent);
  - RequestHandler and EventHandler, a pure virtual function per request or
    event, called with typed arguments by receive_request/receive_event.
The OUT.h is included as "protocol.h"."""

import pathlib
import sys
import xml.etree.ElementTree as ElementTree

CPP_KEYWORDS = {
    "alignas", "alignof", "and", "and_eq", "asm", "auto", "bitand", "bitor", "bool", "break", "case",
    "catch", "char", "char8_t", "char16_t", "char32_t", "class", "compl", "concept", "const",
    "consteval", "constexpr", "constinit", "const_cast", "continue", "co_await", "co_return",
    "co_yield", "decltype", "default", "delete", "do", "double", "dynamic_cast", "else", "enum",
    "explicit", "export", "extern", "false", "float", "for", "friend", "goto", "if", "inline", "int",
    "long", "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or",
    "or_eq", "private", "protected", "public", "register", "reinterpret_cast", "requires", "return",
    "short", "signed", "sizeof", "static", "static_assert", "static_cast", "struct", "switch",
    "template", "this", "thread_local", "throw", "true", "try", "typedef", "typeid", "typename",
    "union", "unsigned", "using", "virtual", "void", "volatile", "wchar_t", "while", "xor", "xor_eq",
}
# the generated functions' own parameters
RESERVED_PARAMETERS = {"to", "self", "arguments", "opcode", "writer"}

WIRE_TYPES = {
    "int": "INT", "uint": "UINT", "fixed": "FIXED", "string": "STRING",
    "object": "OBJECT", "new_id": "NEW_ID", "array": "ARRAY", "fd": "HANDLE",
}


def identifier(name, reserved=()):
    if name in CPP_KEYWORDS or name in reserved:
        return name + "_"
    return name


def camel(name):
    return "".join(part.capitalize() for part in name.split("_"))


def summary_of(element):
    description = element.find("description")
    if description is not None and description.get("summary"):
        return " ".join(description.get("summary").split())
    summary = element.get("summary")
    return " ".join(summary.split()) if summary else None


class Enum:
    def __init__(self, interface, element):
        self.interface = interface
        self.name = element.get("name")
        self.type_name = camel(self.name)
        self.is_bitfield = element.get("bitfield") == "true"
        self.summary = summary_of(element)
        self.entries = []
        for entry in element.findall("entry"):
            entry_name = entry.get("name").upper()
            if entry_name[0].isdigit():
                entry_name = self.name.upper() + "_" + entry_name
            self.entries.append((entry_name, int(entry.get("value"), 0), summary_of(entry)))

    def qualified(self):
        return f"{self.interface}::{self.type_name}"


class Argument:
    def __init__(self, element):
        self.name = identifier(element.get("name"), RESERVED_PARAMETERS)
        self.type = element.get("type")
        if self.type not in WIRE_TYPES:
            raise SystemExit(f"unknown argument type {self.type}")
        self.interface = element.get("interface")
        self.is_nullable = element.get("allow-null") == "true"
        self.enum_reference = element.get("enum")
        self.enum = None	# resolved later

    def is_untyped_new_id(self):
        return self.type == "new_id" and self.interface is None

    def parameter_type(self):
        if self.enum is not None and not self.enum.is_bitfield:
            return self.enum.qualified()
        if self.is_untyped_new_id():
            return "wire::NewObject"
        return {
            "int": "std::int32_t",
            "uint": "std::uint32_t",
            "fixed": "wire::Fixed",
            "string": "std::optional<std::string_view>" if self.is_nullable else "std::string_view",
            "object": "wire::ObjectId",
            "new_id": "wire::ObjectId",
            "array": "std::span<const std::byte>",
            "fd": "wire::Handle",
        }[self.type]

    def decoded(self, index):
        argument = f"arguments[{index}]"
        if self.enum is not None and not self.enum.is_bitfield:
            return f"static_cast<{self.enum.qualified()}>({argument}.value)"
        if self.is_untyped_new_id():
            return f"wire::NewObject{{{argument}.text, {argument}.version, wire::ObjectId{{{argument}.value}}}}"
        return {
            "int": f"static_cast<std::int32_t>({argument}.value)",
            "uint": f"{argument}.value",
            "fixed": f"wire::Fixed{{static_cast<std::int32_t>({argument}.value)}}",
            "string": (f"{argument}.is_null ? std::nullopt : std::optional<std::string_view>{{{argument}.text}}"
                       if self.is_nullable else f"{argument}.text"),
            "object": f"wire::ObjectId{{{argument}.value}}",
            "new_id": f"wire::ObjectId{{{argument}.value}}",
            "array": f"{argument}.array",
            "fd": f"wire::Handle{{{argument}.value}}",
        }[self.type]

    def written(self):
        if self.enum is not None and not self.enum.is_bitfield:
            put = "put_int" if self.type == "int" else "put_uint"
            cast = "std::int32_t" if self.type == "int" else "std::uint32_t"
            return f"writer.{put}(static_cast<{cast}>({self.name}));"
        if self.is_untyped_new_id():
            return f"writer.put_new_object({self.name});"
        put = {
            "int": "put_int", "uint": "put_uint", "fixed": "put_fixed", "string": "put_string",
            "object": "put_object", "new_id": "put_new_id", "array": "put_array", "fd": "put_handle",
        }[self.type]
        return f"writer.{put}({self.name});"

    def spec(self):
        interface = f"&{self.interface}::interface" if self.interface else "nullptr"
        nullable = "true" if self.is_nullable else "false"
        return f"{{wire::ArgumentType::{WIRE_TYPES[self.type]}, {nullable}, {interface}}}"


class Message:
    def __init__(self, element):
        self.name = element.get("name")
        self.function = identifier(self.name)
        self.since = int(element.get("since", "1"))
        self.is_destructor = element.get("type") == "destructor"
        self.summary = summary_of(element)
        self.arguments = [Argument(argument) for argument in element.findall("arg")]

    def parameters(self):
        return "".join(f", {argument.parameter_type()} {argument.name}" for argument in self.arguments)


class Interface:
    def __init__(self, element):
        self.name = element.get("name")
        self.version = int(element.get("version"))
        self.summary = summary_of(element)
        self.requests = [Message(request) for request in element.findall("request")]
        self.events = [Message(event) for event in element.findall("event")]
        self.enums = [Enum(self.name, enum) for enum in element.findall("enum")]


def read_protocols(paths):
    interfaces = []
    for path in paths:
        root = ElementTree.parse(path).getroot()
        interfaces += [Interface(element) for element in root.findall("interface")]
    by_name = {interface.name: interface for interface in interfaces}
    enums = {enum.interface + "." + enum.name: enum for interface in interfaces for enum in interface.enums}
    for interface in interfaces:
        for message in interface.requests + interface.events:
            for argument in message.arguments:
                if argument.interface is not None and argument.interface not in by_name:
                    raise SystemExit(f"{interface.name}.{message.name}: unknown interface {argument.interface}")
                if argument.enum_reference is not None:
                    reference = argument.enum_reference
                    if "." not in reference:
                        reference = interface.name + "." + reference
                    if reference not in enums:
                        raise SystemExit(f"{interface.name}.{message.name}: unknown enum {reference}")
                    argument.enum = enums[reference]
    return interfaces


def comment(text, indent):
    return f"{indent}// {text}\n" if text else ""


def header(interfaces, sources):
    most_arguments = max(len(message.arguments) for interface in interfaces
                         for message in interface.requests + interface.events)
    out = [f"// Generated by tools/wayland_protocol.py from {', '.join(sources)}: don't edit\n",
           "#pragma once\n\n#include \"wire.h\"\n\n#include <cstddef>\n#include <cstdint>\n#include <optional>\n"
           "#include <span>\n#include <string_view>\n\n",
           "namespace wayland::protocol {\n\n",
           "// The most arguments any message has\n",
           f"constexpr std::uint32_t MOST_ARGUMENTS = {most_arguments};\n\n"]
    for interface in interfaces:
        out.append(comment(interface.summary, ""))
        out.append(f"namespace {interface.name} {{\n\n")
        for enum in interface.enums:
            out.append(comment(((enum.summary or "") + (" (a bitfield)" if enum.is_bitfield else "")).strip(), ""))
            out.append(f"enum class {enum.type_name} : std::uint32_t {{\n")
            for name, value, entry_summary in enum.entries:
                out.append(f"\t{name} = {value:#x},{'	// ' + entry_summary if entry_summary else ''}\n")
            out.append("};\n\n")
        out.append("extern const wire::Interface interface;\n\n")
        out.append(f"}} // namespace {interface.name}\n\n")
    for interface in interfaces:
        out.append(f"namespace {interface.name} {{\n\n")
        for kind, messages in (("requests", interface.requests), ("events", interface.events)):
            if not messages:
                continue
            out.append(f"namespace {kind} {{\n")
            for message in messages:
                out.append(comment(message.summary, ""))
                out.append(f"[[nodiscard]] bool {message.function}(wire::Output &to, wire::ObjectId self{message.parameters()});\n")
            out.append(f"}} // namespace {kind}\n\n")
        for handler, receiver, receive, messages in (
                ("RequestHandler", "RequestReceiver", "receive_request", interface.requests),
                ("EventHandler", "EventReceiver", "receive_event", interface.events)):
            out.append(f"class {handler} : public wire::{receiver} {{\npublic:\n")
            out.append(f"\tvoid {receive}(wire::ObjectId self, std::uint16_t opcode, std::span<const wire::Argument> arguments) final;\n")
            if messages:
                out.append("\nprotected:\n")
            for message in messages:
                out.append(comment(message.summary, "\t"))
                out.append(f"\tvirtual void {message.function}(wire::ObjectId self{message.parameters()}) = 0;\n")
            out.append("};\n\n")
        out.append(f"}} // namespace {interface.name}\n\n")
    out.append("} // namespace wayland::protocol\n")
    return "".join(out)


def source(interfaces, sources):
    out = [f"// Generated by tools/wayland_protocol.py from {', '.join(sources)}: don't edit\n\n",
           "#include \"protocol.h\"\n\n",
           "namespace wayland::protocol::detail {\n\n"]
    for interface in interfaces:
        for kind, messages in (("request", interface.requests), ("event", interface.events)):
            for message in messages:
                if message.arguments:
                    specs = ", ".join(argument.spec() for argument in message.arguments)
                    out.append(f"constexpr wire::ArgumentSpec {interface.name}_{message.name}_{kind}[] = {{{specs}}};\n")
            if messages:
                out.append(f"constexpr wire::MessageSpec {interface.name}_{kind}s[] = {{\n")
                for message in messages:
                    arguments = f"{interface.name}_{message.name}_{kind}" if message.arguments else "{}"
                    destructor = "true" if message.is_destructor else "false"
                    out.append(f"\t{{\"{message.name}\", {message.since}, {destructor}, {arguments}}},\n")
                out.append("};\n")
        out.append("\n")
    out.append("} // namespace wayland::protocol::detail\n\n")
    out.append("namespace wayland::protocol {\n\n")
    for interface in interfaces:
        requests = f"detail::{interface.name}_requests" if interface.requests else "{}"
        events = f"detail::{interface.name}_events" if interface.events else "{}"
        out.append(f"constinit const wire::Interface {interface.name}::interface{{\"{interface.name}\", "
                   f"{interface.version}, {requests}, {events}}};\n")
    out.append("\n")
    for interface in interfaces:
        for kind, messages in (("requests", interface.requests), ("events", interface.events)):
            for opcode, message in enumerate(messages):
                out.append(f"bool {interface.name}::{kind}::{message.function}(wire::Output &to, "
                           f"const wire::ObjectId self{message.parameters()})\n{{\n")
                out.append(f"\twire::MessageWriter writer{{to, self, {opcode}}};\n")
                for argument in message.arguments:
                    out.append(f"\t{argument.written()}\n")
                out.append("\treturn writer.finish();\n}\n\n")
        for handler, receive, messages in (("RequestHandler", "receive_request", interface.requests),
                                           ("EventHandler", "receive_event", interface.events)):
            out.append(f"void {interface.name}::{handler}::{receive}([[maybe_unused]] const wire::ObjectId self, "
                       f"[[maybe_unused]] const std::uint16_t opcode,\n"
                       f"\t[[maybe_unused]] const std::span<const wire::Argument> arguments)\n{{\n")
            if messages:
                out.append("\tswitch (opcode) {\n")
                for opcode, message in enumerate(messages):
                    values = "".join(f", {argument.decoded(index)}" for index, argument in enumerate(message.arguments))
                    out.append(f"\tcase {opcode}:\n\t\t{message.function}(self{values});\n\t\treturn;\n")
                out.append("\tdefault:\n\t\treturn;\n\t}\n")
            out.append("}\n\n")
    out.append("} // namespace wayland::protocol\n")
    return "".join(out)


def write_if_changed(path, text):
    path = pathlib.Path(path)
    if not path.exists() or path.read_text() != text:
        path.write_text(text)


def main():
    if len(sys.argv) < 4:
        raise SystemExit("usage: wayland_protocol.py OUT.h OUT.cpp PROTOCOL.xml...")
    out_header, out_source, paths = sys.argv[1], sys.argv[2], sys.argv[3:]
    interfaces = read_protocols(paths)
    sources = [pathlib.Path(path).name for path in paths]
    write_if_changed(out_header, header(interfaces, sources))
    write_if_changed(out_source, source(interfaces, sources))


if __name__ == "__main__":
    main()
