#!/usr/bin/env python3
"""Makes a MkDocs project of QOS's documentation in Output/mkdocs: a
reference of its interfaces generated from the sources (the system calls,
qos/abi/syscall.h, and which of them stay on the caller's core:
stays_on_caller in Src/cpp/kernel/syscalls/syscall.cpp; every module's
exports, qos/modules/NAME.h for the declarations and their comments, the
export table in NAME_module.cpp for who may call them, and what it adds to
/dev or as disks), a page per module, and the documents of Docs/ as they
are.

    python3 -I tools/make_api_docs.py              write Output/mkdocs
    python3 -I tools/make_api_docs.py --self-test  test the parsing pieces
    mkdocs serve -f Output/mkdocs/mkdocs.yml       browse it
    mkdocs build -f Output/mkdocs/mkdocs.yml       Output/mkdocs/site

Only first sentences are taken: the headers stay the reference. An export
whose declaration can't be found in the header is marked, not guessed."""

import os
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUTPUT = "Output/mkdocs"	# the MkDocs project: mkdocs.yml, docs/
SYSCALL_HEADER = "Src/cpp/include/qos/abi/syscall.h"
SYSCALL_SOURCE = "Src/cpp/kernel/syscalls/syscall.cpp"
MODULE_HEADERS = "Src/cpp/include/qos/modules"
PROGRAMS_HEADER = MODULE_HEADERS + "/programs.h"
BUILD_LIB = "tools/build_lib.sh"
COMMAND = "python3 -I tools/make_api_docs.py"
SUMMARY_LIMIT = 240


# ---------------------------------------------------------------- text


def collapse(text):
    return re.sub(r"\s+", " ", text).strip()


def first_sentence(text, limit=SUMMARY_LIMIT):
    """The text up to its first full stop that ends a sentence (followed by
    a capital or the end, not inside brackets), cut at a word if longer than
    limit."""
    text = collapse(text)
    depth = 0
    end = len(text)
    for index, char in enumerate(text):
        if char in "([{":
            depth += 1
        elif char in ")]}":
            depth = max(0, depth - 1)
        elif char == ";" and depth == 0 and re.match(r"\s+(?:[a-z_]\w*::\w+\(|\w+\([^()]*\)\s*->)", text[index + 1:]):
            end = index  # "a(x) -> ...; b(y) -> ...": another call's description follows
            break
        elif char == "." and depth == 0 and text[index - 1:index] != "." and text[index + 1:index + 2] != ".":
            rest = text[index + 1:]
            if rest == "" or re.match(r"\s+(?:[A-Z(\"`]|[a-z_]\w*::\w+\()", rest):
                if not re.search(r"\b(e\.g|i\.e|etc|cf)$", text[:index]):
                    end = index + 1
                    break
    sentence = text[:end]
    if len(sentence) > limit:
        cut = sentence.rfind(" ", 0, limit)
        sentence = sentence[: cut if cut > 0 else limit].rstrip(",;:") + " ..."
    return sentence


def skip_brackets(text, start, opening, closing):
    """Index behind the bracket that closes text[start] (an opening one)."""
    depth = 0
    for index in range(start, len(text)):
        if text[index] == opening:
            depth += 1
        elif text[index] == closing:
            depth -= 1
            if depth == 0:
                return index + 1
    raise ValueError("unbalanced %s in %r" % (opening, text[start:start + 80]))


def split_top_level(text, separator=","):
    """text split at separator outside (), <>, [] and {}."""
    parts, depth, current = [], 0, []
    for char in text:
        if char in "(<[{":
            depth += 1
        elif char in ")>]}":
            depth -= 1
        if char == separator and depth == 0:
            parts.append("".join(current))
            current = []
        else:
            current.append(char)
    if "".join(current).strip():
        parts.append("".join(current))
    return [part.strip() for part in parts]


def table_cell(text):
    return text.replace("|", "\\|")


# ---------------------------------------------------------------- C++ headers


def strip_line_comment(line):
    """The code of a line without its // comment (string literals kept)."""
    quote = None
    index = 0
    while index < len(line):
        char = line[index]
        if quote:
            if char == "\\":
                index += 1
            elif char == quote:
                quote = None
        elif char in "\"'":
            quote = char
        elif line.startswith("//", index):
            return line[:index], line[index + 2:].strip()
        index += 1
    return line, ""


def brace_change(code):
    """How much code opens { minus closes }, outside literals."""
    quote, change, index = None, 0, 0
    while index < len(code):
        char = code[index]
        if quote:
            if char == "\\":
                index += 1
            elif char == quote:
                quote = None
        elif char in "\"'":
            quote = char
        elif char == "{":
            change += 1
        elif char == "}":
            change -= 1
        index += 1
    return change


TYPE_START = re.compile(r"^(?:template\s*<.*?>\s*)?(struct|class|union|enum(?:\s+class|\s+struct)?)\b")


class Statement:
    def __init__(self, text, comment, trailing, namespace, line):
        self.text = collapse(text)
        self.comment = comment  # the comment lines of its paragraph, latest block last
        self.trailing = trailing  # the // comment on its first line
        self.namespace = namespace
        self.line = line


def scan_header(source):
    """The header's top comment, its statements (declarations, definitions,
    types and constants, one line each, with their comments) and all its
    comment blocks."""
    lines = source.splitlines()
    top_comment = []
    statements = []
    blocks = []
    namespaces = []
    paragraph = []  # comment blocks since the last blank line
    in_comment_block = False
    pending, pending_line, pending_trailing, pending_adjacent, depth = [], 0, "", [], 0
    seen_code = False
    continued_directive = False
    for number, raw in enumerate(lines, 1):
        stripped = raw.strip()
        if continued_directive or (not pending and stripped.startswith("#")) or (pending and stripped.startswith("#")):
            continued_directive = stripped.endswith("\\")
            continue
        if not pending:
            if stripped == "":
                paragraph, in_comment_block = [], False
                continue
            if stripped.startswith("//"):
                text = stripped[2:].strip()
                if not in_comment_block:
                    paragraph.append([])
                    blocks.append(paragraph[-1])
                    in_comment_block = True
                if re.match(r"^//(?:\t|   )", stripped):
                    continue  # an indented line: an example or a list, not prose
                if not seen_code and not namespaces and not statements:
                    top_comment.append(text)
                paragraph[-1].append(text)
                continue
        code, trailing = strip_line_comment(raw)
        if not code.strip():
            continue
        seen_code = True
        was_in_comment_block, in_comment_block = in_comment_block, False
        if not pending:
            if re.match(r"^\s*}", code) and depth == 0 and namespaces and code.strip().rstrip(";") == "}":
                namespaces.pop()
                continue
            opened = re.match(r"^\s*namespace\s+([\w:]+)\s*{\s*$", code)
            if opened:
                namespaces.append(opened.group(1))
                paragraph = []
                continue
            pending_line, pending_trailing = number, trailing
            pending_adjacent = list(paragraph[-1]) if was_in_comment_block and paragraph else []
        pending.append(code)
        depth += brace_change(code)
        text = collapse(" ".join(pending))
        ends = False
        if depth == 0:
            if text.endswith(";"):
                ends = True
            elif text.endswith("}") and not TYPE_START.match(text) and not text.startswith("using "):
                ends = True
        if ends:
            comment = [line for block in paragraph[-1:] for line in block]
            statements.append(Statement(text, comment, pending_trailing, "::".join(namespaces), pending_line))
            statements[-1].paragraph = [list(block) for block in paragraph]
            statements[-1].adjacent = pending_adjacent
            pending, depth = [], 0
    return top_comment, statements, blocks


def top_level_index(text, wanted):
    """Index of the first wanted outside parentheses, -1 if none."""
    depth = 0
    for index, char in enumerate(text):
        if char == "(":
            depth += 1
        elif char == ")":
            depth -= 1
        elif char == wanted and depth == 0:
            return index
    return -1


def function_parts(text):
    """(name, parameters text, has a body) of a function statement, or None."""
    head = text
    body = False
    brace = top_level_index(text, "{")
    if brace >= 0:
        head = text[:brace]
        body = True
    head = head.rstrip().rstrip(";").rstrip()
    head = re.sub(r"\[\[[^\]]*\]\]", "", head)
    match = None
    for candidate in re.finditer(r"(~?[A-Za-z_]\w*|operator\s*\S+?)\s*\(", head):
        name = candidate.group(1)
        if name in ("alignas", "decltype", "noexcept", "requires", "sizeof", "static_cast"):
            continue
        match = candidate
        break
    if match is None:
        return None
    before = head[: match.start()]
    if "=" in before:
        return None  # a variable whose initialiser calls something
    end = skip_brackets(head, match.end() - 1, "(", ")")
    return match.group(1), head[match.end(): end - 1], body


def parameter_type(parameter):
    """A parameter's type without its name and default value."""
    parameter = split_top_level(parameter, "=")[0].strip()
    if parameter in ("", "void", "..."):
        return parameter
    match = re.match(r"^(.*?[\w>\*&\s])\s*\b([A-Za-z_]\w*)$", parameter)
    if match and match.group(1).strip() not in ("", "const", "unsigned", "signed", "volatile", "struct", "enum"):
        # "std::uint32_t" alone has no name: its last word is part of the type
        type_text = match.group(1).strip()
        if not re.search(r"[\w>\*&]$", type_text):
            return parameter
        return type_text
    return parameter


def normalized_type(type_text):
    type_text = re.sub(r"\bconst\b|\bvolatile\b", "", type_text)
    type_text = re.sub(r"(?:\b\w+)?::", "", type_text)
    return re.sub(r"\s+", "", type_text)


def parameter_types(parameters):
    types = [normalized_type(parameter_type(parameter)) for parameter in split_top_level(parameters)]
    return [t for t in types if t not in ("", "void")]


class Header:
    def __init__(self, name, top_comment, statements, blocks=()):
        self.name = name
        self.blocks = blocks
        self.top_comment = top_comment
        self.declarations = []  # (name, text, types, statement)
        self.inline_functions = []
        self.types = []  # (name, kind, comment)
        self.constants = []
        for statement in statements:
            classify(self, statement)


def statement_comment(statement):
    if statement.trailing:
        return first_sentence(statement.trailing)
    if statement.adjacent:
        return first_sentence(" ".join(statement.adjacent))
    return ""


def nested_name(header, statement, name):
    """name qualified by the namespaces below the module's own
    (keyboard::key::A -> "key::A")."""
    parts = statement.namespace.split("::") if statement.namespace else []
    if parts and parts[0] == header.name:
        parts = parts[1:]
    return "::".join(parts + [name])


def classify(header, statement):
    text = statement.text
    if text.startswith(("static_assert", "#", "extern \"C\"")):
        return
    alias = re.match(r"^using\s+(\w+)\s*=", text)
    if alias:
        header.types.append((alias.group(1), "alias", statement_comment(statement)))
        return
    if text.startswith("using "):
        return
    kind = TYPE_START.match(text)
    if kind:
        rest = text[kind.end():]
        rest = re.sub(r"\balignas\s*\([^)]*\)", "", rest)
        name = re.match(r"\s*(\w+)", rest)
        if name and not re.match(r"^\s*\w+\s*;$", rest) or (name and kind.group(1).startswith("enum")):
            header.types.append((name.group(1), kind.group(1).split()[0], statement_comment(statement)))
        return
    if text.startswith("template"):
        parts = function_parts(re.sub(r"^template\s*<.*?>\s*", "", text))
        if parts:
            header.inline_functions.append(parts[0])
        return
    function = function_parts(text)
    if function is None:
        constant = re.match(r"^(?:inline\s+)?(?:constexpr|const|constinit)\b.*?\b(\w+)\s*(?:\[[^\]]*\])?\s*(?:=|{|;)", text)
        if constant:
            header.constants.append(nested_name(header, statement, constant.group(1)))
        return
    name, parameters, has_body = function
    if has_body or re.match(r"^(?:\[\[[^\]]*\]\]\s*)?(?:inline|constexpr|consteval)\b", text):
        header.inline_functions.append(name)
        return
    declaration = text.rstrip(";").strip()
    header.declarations.append((name, declaration, parameter_types(parameters), statement))


def function_summary(name, module, statement, blocks=()):
    """The sentence of the comments that describes the call: one that starts
    with "module::name(...) ->" (or ":"), "name(...) ->" in its own
    paragraph, or "module::name(" (the headers' "fs::read(path, ...) ->
    ..."), else the first sentence of the comment just above it."""
    qualified = re.compile(r"\b%s::%s\(" % (re.escape(module), re.escape(name)))
    unqualified = re.compile(r"(?<![\w:])%s\(" % re.escape(name))
    paragraph = list(reversed(getattr(statement, "paragraph", [])))
    found = (best_mention(paragraph, qualified, True) or best_mention(paragraph, unqualified, True)
        or best_mention(blocks, qualified, True) or best_mention(paragraph, qualified, False)
        or best_mention(blocks, qualified, False))
    if found is not None:
        return first_sentence(found)
    if statement.comment:
        return first_sentence(" ".join(statement.comment))
    return ""


def best_mention(blocks, pattern, needs_result):
    """The text from the first mention of pattern in blocks that starts a
    sentence (or follows a colon), followed by "->" or ":" (what the call
    gives) if needs_result; None without one."""
    for block in blocks:
        text = collapse(" ".join(block))
        for match in pattern.finditer(text):
            before = text[:match.start()].rstrip()
            if before and not before.endswith((".", ":", ";")):
                continue
            if needs_result:
                try:
                    after = text[skip_brackets(text, match.end() - 1, "(", ")"):]
                except ValueError:
                    continue
                if not re.match(r"^\s*(?:->|:)", after):
                    continue
            return text[match.start():]
    return None


def module_purpose(top_comment, module):
    text = collapse(" ".join(top_comment))
    match = re.match(r"^(?:DRAFT\b.*?:.*?\.\s+)?The interface of (?:the )?(?:ring 0 )?(?:QKernel's )?(?:own )?module %s\b\s*" % re.escape(module), text)
    if match:
        rest = text[match.end():]
        if rest.startswith("("):
            rest = rest[skip_brackets(rest, 0, "(", ")"):]
        rest = rest.lstrip(" :,")
        if rest:
            text = rest[0].upper() + rest[1:]
    return first_sentence(text, 400)


# ---------------------------------------------------------------- export tables


class Export:
    def __init__(self, name, function, signature, flags):
        self.name = name
        self.function = function  # the C++ name, last component
        self.signature = signature  # parameter types of a static_cast, or None
        self.flags = flags


def strip_comments(source):
    source = re.sub(r"/\*.*?\*/", " ", source, flags=re.S)
    return "\n".join(strip_line_comment(line)[0] for line in source.splitlines())


def parse_exports(source):
    """Every export_function<FUNCTION>("name"[, FLAGS]) of a module source."""
    code = strip_comments(source)
    exports = []
    for found in re.finditer(r"export_function\s*<", code):
        open_angle = found.end() - 1
        close = skip_angles(code, open_angle)
        expression = collapse(code[open_angle + 1: close - 1])
        call = re.match(r"\s*\(\s*\"([^\"]*)\"", code[close:])
        if not call:
            continue
        paren = code.index("(", close)
        end = skip_brackets(code, paren, "(", ")")
        arguments = split_top_level(code[paren + 1: end - 1])
        flags = collapse(arguments[1]) if len(arguments) > 1 else ""
        signature = None
        cast = re.match(r"^static_cast\s*<(.*)>\s*\((.*)\)$", expression)
        if cast:
            type_text, function = cast.group(1), cast.group(2)
            pointer = re.search(r"\(\s*\*\s*\)\s*\(", type_text)
            if pointer:
                start = pointer.end() - 1
                signature = parameter_types(type_text[start + 1: skip_brackets(type_text, start, "(", ")") - 1])
        else:
            function = expression
        exports.append(Export(call.group(1), collapse(function).split("::")[-1], signature, flags))
    return exports


def skip_angles(code, start):
    """Index behind the > that closes code[start] (a <), parentheses inside
    counted so that a (*)(...) type's parts don't confuse it."""
    depth = 0
    for index in range(start, len(code)):
        char = code[index]
        if char in "<(":
            depth += 1
        elif char in ">)":
            depth -= 1
            if depth == 0:
                return index + 1
    raise ValueError("unbalanced < in %r" % code[start:start + 80])


def group_names(programs_header):
    groups = {}
    for name, value in re.findall(r"constexpr\s+std::uint32_t\s+(GROUP_\w+)\s*=\s*(\d+)\s*;", programs_header):
        if not name.endswith(("_SHIFT", "_BITS")):
            groups[name] = int(value)
    return groups


def who_may_call(flags, source, groups):
    """Text for an export's flags: every program, modules only, or the
    groups whose programs may call it."""
    if flags in ("", "0"):
        return "all programs"
    texts = []
    for part in split_top_level(flags, "|"):
        part = part.strip()
        last = part.split("::")[-1]
        if last == "MODULES_ONLY":
            texts.append("modules only")
            continue
        group = re.search(r"up_to_group\s*\(\s*(?:::)?(?:programs::)?(\w+)\s*\)", part)
        if group:
            value = groups.get(group.group(1))
            texts.append("groups 0-%s" % value if value is not None else "?" + part)
            continue
        named = re.search(r"\b%s\s*=\s*([^;]+);" % re.escape(last), strip_comments(source))
        if named:
            texts.append(who_may_call(collapse(named.group(1)), "", groups))
            continue
        texts.append("? `%s`" % part)
    return ", ".join(texts)


def match_export(export, header):
    """The header's declaration of an export, or None."""
    candidates = [d for d in header.declarations if d[0] == export.function]
    if len(candidates) > 1 and export.signature is not None:
        candidates = [d for d in candidates if d[2] == export.signature]
    elif len(candidates) == 1 and export.signature is not None and candidates[0][2] != export.signature:
        if len(candidates[0][2]) != len(export.signature):
            return None
    return candidates[0] if len(candidates) == 1 else None


# ---------------------------------------------------------------- system calls


def parse_syscalls(header, source):
    """(number, name, arguments, result, runs on) of every system call."""
    numbers = {}
    first = int(re.search(r"constexpr\s+std::uint32_t\s+FIRST\s*=\s*(0x[0-9A-Fa-f]+|\d+)", header).group(1), 0)
    debug_first = None
    enum = re.search(r"enum\s+Number\b[^{]*{(.*?)};", header, re.S).group(1)
    previous = None
    for entry in split_top_level(strip_comments(enum)):
        match = re.match(r"^(\w+)(?:\s*=\s*(.+))?$", collapse(entry))
        if not match:
            continue
        name, value = match.group(1), match.group(2)
        if value is None:
            number = previous + 1
        else:
            value = collapse(value)
            plus = re.match(r"^FIRST(?:\s*\+\s*(\d+))?$", value)
            if plus:
                number = first + int(plus.group(1) or 0)
            elif value in numbers:
                number = numbers[value]
            else:
                number = int(value, 0)
        numbers[name] = number
        previous = number
        if name == "DEBUG_FIRST":
            debug_first = number
    descriptions = {}
    current = None
    for line in header.splitlines():
        if not line.startswith("//"):
            if line.strip() and not line.startswith("#"):
                break  # the top comment ends at the first code
            continue
        entry = re.match(r"^//   ([A-Z][A-Z_]+)\b(.*)$", line)
        if entry and entry.group(1) in numbers:
            current = entry.group(1)
            descriptions[current] = entry.group(2)
        elif current and re.match(r"^//\s{6,}\S", line):
            descriptions[current] += " " + line[2:]
        else:
            current = None
    on_caller = set()
    function = re.search(r"stays_on_caller\s*\([^)]*\)\s*{(.*?)}", source, re.S)
    if function:
        on_caller = set(re.findall(r"number\s*==\s*(\w+)", function.group(1)))
    calls = []
    for name, number in numbers.items():
        if name in ("DEBUG_FIRST",) or name not in descriptions and name.endswith("_FIRST"):
            continue
        text = collapse(descriptions.get(name, ""))
        if "->" in text:
            arguments, result = text.split("->", 1)
        elif ":" in text:
            arguments, result = text.split(":", 1)  # "EBX = exit code: end the calling program"
        else:
            arguments, result = "", text
        arguments = arguments.strip().rstrip(":").strip()
        arguments = re.sub(r"\s*->\s*$", "", arguments)
        calls.append((number, name, arguments or "-", first_sentence(result.strip(), 200) or "?",
            "caller's core" if name in on_caller else "boot processor",
            debug_first is not None and number >= debug_first))
    return first, calls


# ---------------------------------------------------------------- the document


def module_lists(build_lib):
    lists = {}
    for name in ("KERNEL_MODULES", "MODULES", "UNPLACED_MODULES"):
        match = re.search(r"^%s=\"([^\"]*)\"" % name, build_lib, re.M)
        lists[name] = match.group(1).split() if match else []
    return lists


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def loadable_module_source(module):
    """The file of a loadable module with its export table: NAME_module.cpp,
    else the one with QOS_MODULE (testmod's test_module.cpp)."""
    directory = "Src/modules/%s" % module
    usual = "%s/%s_module.cpp" % (directory, module)
    if (ROOT / usual).exists():
        return usual
    for path in sorted((ROOT / directory).glob("*.cpp")):
        if "QOS_MODULE(" in path.read_text(encoding="utf-8"):
            return path.relative_to(ROOT).as_posix()
    return usual


ADD_DEVICE_CALL = "fs::add_device("
DEVICE_LITERAL = re.compile(r'^"([^"]*)"(?:sv)?$')


def device_names(code):
    """The first argument of every fs::add_device call: (literal name, None)
    or (None, the expression), found by counting brackets"""
    names = []
    at = code.find(ADD_DEVICE_CALL)
    while at >= 0:
        start = at + len(ADD_DEVICE_CALL)
        depth = 0
        end = start
        while end < len(code):
            c = code[end]
            if c in "([{":
                depth += 1
            elif c in ")]}":
                if depth == 0:
                    break
                depth -= 1
            elif c == "," and depth == 0:
                break
            end += 1
        argument = code[start:end].strip()
        literal = DEVICE_LITERAL.match(argument)
        names.append((literal.group(1), None) if literal else (None, argument))
        at = code.find(ADD_DEVICE_CALL, end)
    return names
ADD_DISK = re.compile(r"fs::add_disk\(")
BUILT_IN_DEVICE = re.compile(r'\{\s*"([^"]+)"sv\s*,\s*Device::')


def devices_of(module, kind):
    """What a loadable module puts where programs find it: /dev devices
    (fs::add_device: a name, or "computed" when it isn't a literal), disks
    at /NAME (fs::add_disk), each with the file that does it; for fs its
    own built-in devices (the table in layers/device_layer.cpp)."""
    if kind == "QKernel":
        return [], [], []
    directory = ROOT / "Src/modules" / module
    devices, disks, built_in = [], [], []
    for path in sorted(directory.rglob("*.cpp")):
        if module == "fs" and path.name == "fs_module.cpp":
            continue    # its own definition of add_device and add_disk
        code = strip_comments(path.read_text(encoding="utf-8"))
        where = path.relative_to(directory).as_posix()
        for literal, expression in device_names(code):
            devices.append((literal if literal is not None else "(computed: %s)" % expression, where))
        if ADD_DISK.search(code):
            disks.append(where)
    if module == "fs":
        layer = directory / "layers/device_layer.cpp"
        if layer.exists():
            built_in = BUILT_IN_DEVICE.findall(strip_comments(layer.read_text(encoding="utf-8")))
    return devices, disks, built_in


def devices_lines(module, kind):
    devices, disks, built_in = devices_of(module, kind)
    lines = []
    if built_in:
        lines.append("Devices of its own in /dev: %s." % ", ".join("`/dev/%s`" % name for name in built_in))
    if devices:
        lines.append("Adds to /dev (fs::add_device: written by programs): %s." % ", ".join(
            "`/dev/%s` (%s)" % (name, where) if not name.startswith("(") else "a device %s (%s)" % (name, where)
            for name, where in devices))
    if disks:
        lines.append("Adds disks whose medium comes and goes, at `/NAME` for every program (fs::add_disk: %s)." % ", ".join(disks))
    return lines + [""] if lines else []


def module_section(module, kind, groups, problems):
    lines = []
    header_path = "%s/%s.h" % (MODULE_HEADERS, module)
    if kind == "QKernel":
        source_path = "Src/cpp/kernel/modules/%s_module.cpp" % module
    else:
        source_path = loadable_module_source(module)
    lines.append("### Module %s" % module)
    lines.append("")
    if not (ROOT / header_path).exists():
        problems.append("%s: no header %s" % (module, header_path))
        lines += ["No interface header.", ""]
        return lines
    top_comment, statements, blocks = scan_header(read(header_path))
    header = Header(module, top_comment, statements, blocks)
    lines.append("%s `qos/modules/%s.h`, `%s`." % (module_purpose(top_comment, module), module, source_path))
    lines.append("")
    lines += devices_lines(module, kind)
    source = read(source_path) if (ROOT / source_path).exists() else ""
    if not source:
        problems.append("%s: no export table %s" % (module, source_path))
    exports = parse_exports(source)
    used = set()
    if exports:
        lines.append("| Export | Declaration | Callers | Summary |")
        lines.append("|---|---|---|---|")
        for export in exports:
            declaration = match_export(export, header)
            callers = who_may_call(export.flags, source, groups)
            if "?" in callers:
                problems.append("%s::%s: flags not understood: %s" % (module, export.name, export.flags))
            if declaration is None:
                problems.append("%s::%s: no declaration of %s found in %s" % (module, export.name, export.function, header_path))
                lines.append("| `%s` | (not found in the header) | %s | |" % (export.name, callers))
                continue
            used.add(declaration[0])
            summary = function_summary(declaration[0], module, declaration[3], header.blocks)
            lines.append("| `%s` | `%s` | %s | %s |" % (export.name, table_cell(declaration[1]), callers, table_cell(summary)))
        lines.append("")
    else:
        lines += ["No exports.", ""]
    unexported = sorted({d[0] for d in header.declarations if d[0] not in used})
    if unexported:
        lines.append("Declared, not in the export table: %s." % ", ".join("`%s`" % name for name in unexported))
        lines.append("")
    if header.types:
        seen = set()
        lines.append("Types:")
        lines.append("")
        for name, type_kind, comment in header.types:
            if name in seen:
                continue
            seen.add(name)
            lines.append("- `%s` (%s)%s" % (name, type_kind, ": " + comment if comment else ""))
        lines.append("")
    if header.constants:
        names = list(dict.fromkeys(header.constants))
        own = [name for name in names if "::" not in name]
        nested = {}
        for name in names:
            if "::" in name:
                nested.setdefault(name.rsplit("::", 1)[0], []).append(name)
        texts = ["`%s`" % name for name in own]
        texts += ["`%s::...` (%d)" % (space, len(members)) for space, members in nested.items()]
        lines.append("Constants: %s." % ", ".join(texts))
        lines.append("")
    return lines


def title_of(text, fallback):
    """A document's title: its first "# " heading"""
    for line in text.splitlines():
        if line.startswith("# "):
            return line[2:].strip()
    return fallback


def yaml_text(text):
    return '"%s"' % text.replace("\\", "\\\\").replace('"', '\\"')


REPOSITORY_FILES = os.environ.get("QOS_REPOSITORY_FILES", "https://github.com/partouf/QOS/blob/extend-features/")
REPOSITORY_LINK = re.compile(r"\]\((\.\./[^)\s]+|references/[^)\s]+)\)")


def with_repository_links(text):
    """A document's links into the repository (../Src/..., references/...),
    which aren't pages of the site, as links to the files on GitHub
    (QOS_REPOSITORY_FILES), line anchors kept"""
    def to_repository(match):
        target = match.group(1)
        path = target[len("../"):] if target.startswith("../") else "Docs/" + target
        return "](%s%s)" % (REPOSITORY_FILES, path)
    return REPOSITORY_LINK.sub(to_repository, text)


PLAN_LABEL = re.compile(r"^(plan|investigation|research|draft):|^the [\w ]*?plan\b", re.IGNORECASE)


def plan_documents(claude_md):
    """The names of the documents CLAUDE.md's table describes as a plan,
    investigation, research or draft ("plan: ...", "the plan for ...")"""
    names = set()
    for line in claude_md.splitlines():
        cells = line.split(" | ")
        if not line.startswith("| `Docs/") or len(cells) < 2:
            continue
        if PLAN_LABEL.search(cells[1].strip()):
            names.update(re.findall(r"`Docs/([^`/]+\.md)`", cells[0]))
    return names


def make_site():
    """The project's files: {path below OUTPUT: content}, and the problems
    met"""
    problems = []
    files = {}
    syscall_header = read(SYSCALL_HEADER)
    first, calls = parse_syscalls(syscall_header, read(SYSCALL_SOURCE))
    groups = group_names(read(PROGRAMS_HEADER))
    lists = module_lists(read(BUILD_LIB))
    kernel_modules = lists["KERNEL_MODULES"]
    loadable = lists["MODULES"] + lists["UNPLACED_MODULES"]
    headers = sorted(path.stem for path in (ROOT / MODULE_HEADERS).glob("*.h"))
    without_module = [name for name in headers if name not in kernel_modules + loadable]

    # the system calls
    page = ["# System calls", ""]
    page.append("INT 0x80 (`qos/abi/syscall.h`): EAX = number, arguments in EBX, ECX, EDX (64-bit: RDI, RSI, RDX), the "
        "result in EAX; `ERROR` is 0xFFFFFFFF. A call runs on the boot processor (handed over from the program's "
        "core, which waits) unless it stays on the caller's core (`stays_on_caller`, StartingPrograms). "
        "QOS's numbers start at `FIRST` (0x%X); numbers below it are Linux's, passed to the program's `LINUX_ENTRY` "
        "(bin/linux's matter, LinuxPrograms)." % first)
    page.append("")
    page.append("| Number | Name | Arguments | Result | Runs on |")
    page.append("|---|---|---|---|---|")
    for number, name, arguments, result, runs_on, is_debug in calls:
        page.append("| 0x%X | `%s`%s | %s | %s | %s |" % (number, name, " (debug)" if is_debug else "",
            table_cell(arguments), table_cell(result), runs_on))
    files["docs/api/syscalls.md"] = "\n".join(page) + "\n"

    # a page per module, and their overview
    callers = ("Exports are called like functions through the module's header `qos/modules/NAME.h` (Modules). "
        "Callers: \"all programs\": every program and module; \"modules only\": modules and QKernel (`MODULES_ONLY`); "
        "\"groups 0-N\": programs of groups 0 to N and modules (`up_to_group`; groups: %s)." % ", ".join(
            "%d %s" % (value, name[len("GROUP_"):].lower()) for name, value in sorted(groups.items(), key=lambda item: item[1])))
    overview = ["# Modules", "", callers, ""]
    if without_module:
        overview += ["Headers there without a module of their own: %s." % ", ".join("`%s.h`" % name for name in without_module), ""]
    for kind, modules, heading in (("QKernel", kernel_modules, "QKernel's own"), ("loadable", loadable, "Loadable")):
        overview += ["## " + heading, ""]
        for module in modules:
            lines = module_section(module, kind, groups, problems)
            lines[0] = "# Module " + module
            while lines and lines[-1] == "":
                lines.pop()
            files["docs/api/modules/%s.md" % module] = "\n".join(lines) + "\n"
            purpose = lines[2] if len(lines) > 2 else ""
            overview.append("- [%s](%s.md): %s" % (module, module, purpose.split(" `qos/modules/")[0]))
        overview.append("")
    files["docs/api/modules/index.md"] = "\n".join(overview).rstrip("\n") + "\n"

    # the documents of Docs/ (not references/, not .txt), in two groups by
    # the labels of CLAUDE.md's table: plans, investigations, research and
    # drafts apart from how what's built works
    plans = plan_documents(read("CLAUDE.md"))
    documents = {"How it works": [], "Plans and investigations": []}
    for path in sorted((ROOT / "Docs").glob("*.md")):
        text = path.read_text(encoding="utf-8")
        files["docs/documents/" + path.name] = with_repository_links(text)
        group = "Plans and investigations" if path.name in plans else "How it works"
        documents[group].append((path.name, title_of(text, path.stem)))

    files["docs/index.md"] = "\n".join([
        "# QOS",
        "",
        "A hobby x86 operating system: QKernel, its modules and programs (README.md in the repository).",
        "",
        "- [API reference](api/syscalls.md): the system calls, and every [module](api/modules/index.md) with "
        "its exports and who may call them, generated from the sources.",
        "- Documents: the design and plans, as in the repository's Docs/ (see the navigation).",
    ]) + "\n"

    nav = ["nav:", "  - Home: index.md", "  - API reference:", "      - System calls: api/syscalls.md",
        "      - Modules:", "          - Overview: api/modules/index.md"]
    for heading, modules in (("QKernel's own", kernel_modules), ("Loadable", loadable)):
        nav.append("          - %s:" % yaml_text(heading))
        nav += ["              - %s: api/modules/%s.md" % (module, module) for module in modules]
    nav.append("  - Documents:")
    for group, entries in documents.items():
        if entries:
            nav.append("      - %s:" % yaml_text(group))
            nav += ["          - %s: documents/%s" % (yaml_text(title), name) for name, title in entries]
    files["mkdocs.yml"] = "\n".join([
        "# Generated by tools/make_api_docs.py: regenerate it, don't edit it",
        "site_name: QOS",
    ] + (["site_url: %s" % os.environ["QOS_SITE_URL"]] if os.environ.get("QOS_SITE_URL") else []) + [
        "docs_dir: docs",
        "site_dir: site",
        "theme:",
        "  name: material    # Material for MkDocs: tabs on top, sections in the sidebar",
        "  features:",
        "    - navigation.tabs",
        "    - navigation.sections",
        "    - navigation.expand",
        "    - navigation.top",
        "    - search.suggest",
        "    - search.highlight",
        "    - content.code.copy",
        "  palette:    # the system's light or dark, and a switch in the header",
        "    - media: \"(prefers-color-scheme: light)\"",
        "      scheme: default",
        "      primary: indigo",
        "      accent: indigo",
        "      toggle:",
        "        icon: material/brightness-7",
        "        name: Switch to dark mode",
        "    - media: \"(prefers-color-scheme: dark)\"",
        "      scheme: slate",
        "      primary: indigo",
        "      accent: indigo",
        "      toggle:",
        "        icon: material/brightness-4",
        "        name: Switch to light mode",
        "markdown_extensions:",
        "  - tables",
        "  - admonition",
        "  - pymdownx.superfences:    # ```mermaid blocks drawn as diagrams (Material draws them)",
        "      custom_fences:",
        "        - name: mermaid",
        "          class: mermaid",
        "          format: !!python/name:pymdownx.superfences.fence_code_format",
        "  - toc:",
        "      permalink: true",
    ] + nav) + "\n"
    return files, problems


# ---------------------------------------------------------------- self-test


def self_test():
    checks = failed = 0

    def check(name, got, expected):
        nonlocal checks, failed
        checks += 1
        if got != expected:
            failed += 1
            print("FAIL %s: %r, expected %r" % (name, got, expected))

    check("sentence", first_sentence("fs::size(path) -> the size, e.g. 4. More."), "fs::size(path) -> the size, e.g. 4.")
    check("sentence brackets", first_sentence("a (b. C) d. E"), "a (b. C) d.")
    check("sentence end", first_sentence("no stop"), "no stop")
    devices_code = 'x = fs::add_device("fb0", reinterpret_cast<std::uintptr_t>(&w)); y = fs::add_device(name_of(n), f);'
    check("add_device literal and computed", device_names(devices_code), [("fb0", None), (None, "name_of(n)")])
    check("repository links", with_repository_links("[a](../Src/x.cpp#L5), [b](Kernel.md), [c](references/e.md)"),
        "[a](%sSrc/x.cpp#L5), [b](Kernel.md), [c](%sDocs/references/e.md)" % (REPOSITORY_FILES, REPOSITORY_FILES))
    check("built-in devices", BUILT_IN_DEVICE.findall('{"null"sv, Device::NULL_DEVICE},\n\t{"zero"sv, Device::ZERO},'), ["null", "zero"])
    check("sentence call", first_sentence("a -> b. fs::c(x) -> d."), "a -> b.")
    check("sentence clause", first_sentence("a -> b; fs::c(x) -> d."), "a -> b")
    check("sentence clause unqualified", first_sentence("a() -> b; c(x) -> d."), "a() -> b")
    check("sentence range", first_sentence("A disk, 0 .. 15. More."), "A disk, 0 .. 15.")
    check("sentence cut", first_sentence("word " * 100, 20).endswith(" ..."), True)
    check("split", split_top_level("std::span<char, 4> a, b(c, d), e"), ["std::span<char, 4> a", "b(c, d)", "e"])
    check("parameter", parameter_type("const std::span<const char> out"), "const std::span<const char>")
    check("parameter unnamed", parameter_type("std::uint32_t"), "std::uint32_t")
    check("parameter default", parameter_type("const Redirect &redirect = {}"), "const Redirect &")
    check("parameter pointer", parameter_type("const char *name"), "const char *")
    check("types", parameter_types("Disk disk, std::uint32_t index, std::span<char> out"), ["Disk", "uint32_t", "span<char>"])
    check("types cast", parameter_types("channels::Channel, std::span<const char>"), ["Channel", "span<char>"])
    check("function", function_parts("[[nodiscard]] bool info(std::span<char> out);"), ("info", "std::span<char> out", False))
    check("function body", function_parts("inline bool info(Info &info) { return x(y); }")[2], True)
    check("function default", function_parts("inline int run(const R &r = {}) { return 1; }")[:2], ("run", "const R &r = {}"))
    check("not a function", function_parts("constexpr std::uint32_t X = f(2);"), None)
    header = """#pragma once
// The interface of the module demo (Src/modules/demo/): things. More.
#include <span>
#if __STDC_HOSTED__
#include <string>
#endif
namespace demo {

// What it is
enum class Kind : std::uint32_t {
	A = 1,	// a
};
constexpr std::uint32_t LIMIT = 4;	// the most
struct alignas(8) Thing {
	std::uint32_t a;	// {
};
static_assert(sizeof(Thing) == 8);

// demo::get(index, out) -> fills out. Call the overload below.
// demo::put(x): the other one.
[[nodiscard]] bool get(std::uint32_t index, std::span<char> out);
void put(std::uint32_t x);
[[nodiscard]] inline bool get(const std::uint32_t index, Thing &thing)
{
	return demo::get(index, std::span<char>{reinterpret_cast<char *>(&thing), sizeof(thing)});
}
template <typename T>
T twice(T value)
{
	return value * 2;
}
#if __STDC_HOSTED__
std::string name(std::uint32_t index);
#endif
using Handler = void (*)(std::uintptr_t argument);

} // namespace demo
"""
    top, statements, _ = scan_header(header)
    parsed = Header("demo", top, statements)
    check("purpose", module_purpose(top, "demo"), "Things.")
    check("declarations", [d[0] for d in parsed.declarations], ["get", "put", "name"])
    check("inline", parsed.inline_functions, ["get", "twice"])
    check("types", [(t[0], t[1], t[2]) for t in parsed.types],
        [("Kind", "enum", "What it is"), ("Thing", "struct", ""), ("Handler", "alias", "")])
    check("constants", parsed.constants, ["LIMIT"])
    check("summary", function_summary("get", "demo", parsed.declarations[0][3]), "demo::get(index, out) -> fills out.")
    check("summary second", function_summary("put", "demo", parsed.declarations[1][3]), "demo::put(x): the other one.")
    exports = parse_exports("""
namespace demo::detail {
constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_group(programs::GROUP_DAEMONS);
constexpr qos::module_api::Export EXPORTS[] = {
	qos::module_api::export_function<static_cast<bool (*)(std::uint32_t, std::span<char>)>(demo::get)>(
		"get"),	// a comment with export_function<x>("y")
	qos::module_api::export_function<demo::put>("put", qos::module_api::MODULES_ONLY),
	qos::module_api::export_function<demo::name>("name", DAEMONS_AND_UP),
};
}""")
    check("exports", [(e.name, e.function, e.signature, e.flags) for e in exports], [
        ("get", "get", ["uint32_t", "span<char>"], ""),
        ("put", "put", None, "qos::module_api::MODULES_ONLY"),
        ("name", "name", None, "DAEMONS_AND_UP")])
    source = "constexpr std::uint32_t DAEMONS_AND_UP = qos::module_api::up_to_group(programs::GROUP_DAEMONS);"
    groups = {"GROUP_DAEMONS": 2}
    check("callers", who_may_call("", source, groups), "all programs")
    check("callers modules", who_may_call("qos::module_api::MODULES_ONLY", source, groups), "modules only")
    check("callers named", who_may_call("detail::DAEMONS_AND_UP", source, groups), "groups 0-2")
    check("callers direct", who_may_call("qos::module_api::up_to_group(::programs::GROUP_DAEMONS)", "", groups), "groups 0-2")
    check("match", match_export(exports[0], parsed)[0], "get")
    syscall_header = """// Calls:
//
//   EXIT         EBX = exit code: end the program. More.
//   PROGRAM      -> EAX = the number
//                (getpid)
//
constexpr std::uint32_t FIRST = 0x10000;
enum Number : std::uint32_t {
	EXIT = FIRST,
	PROGRAM = FIRST + 1,
	DEBUG_FIRST = 0xDEB00000,	// from here
	DEBUG_PRINT = DEBUG_FIRST,
	DEBUG_PAGES,
};"""
    _, calls = parse_syscalls(syscall_header, "bool stays_on_caller(n) { return number == EXIT; }")
    check("syscalls", [(c[0], c[1], c[2], c[3], c[4]) for c in calls], [
        (0x10000, "EXIT", "EBX = exit code", "end the program.", "caller's core"),
        (0x10001, "PROGRAM", "-", "EAX = the number (getpid)", "boot processor"),
        (0xDEB00000, "DEBUG_PRINT", "-", "?", "boot processor"),
        (0xDEB00001, "DEBUG_PAGES", "-", "?", "boot processor")])
    print("make_api_docs: %d checks, %d failed" % (checks, failed))
    return failed


def main(arguments):
    if arguments == ["--self-test"]:
        return 1 if self_test() else 0
    if arguments:
        print(__doc__, file=sys.stderr)
        return 2
    files, problems = make_site()
    for problem in problems:
        print("note: " + problem, file=sys.stderr)
    output = ROOT / OUTPUT
    docs = output / "docs"
    if docs.exists():
        import shutil
        shutil.rmtree(docs)    # generated whole: no page of a removed module stays
    for relative, content in files.items():
        path = output / relative
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(content, encoding="utf-8")
    print("wrote %s: %d files (mkdocs serve -f %s/mkdocs.yml)" % (OUTPUT, len(files), OUTPUT))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
