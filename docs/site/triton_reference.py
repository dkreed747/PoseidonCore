"""The API reference, as reStructuredText made from `triton.proto` and its comments.

A comment that begins with a key, such as `tree/edit: changes a ...`, describes that operation, or
those operations. Any other describes the message, enum or field that it stands above or behind.
"""

import importlib
import re
import subprocess
import sys

from google.protobuf import descriptor_pb2

FILE = "poseidon/triton/v1/triton.proto"
# What a Core publishes. Its key is in a comment only: just a request carries one in the file.
PUBLISHED = {"status/summary": "Summary", "status/events": "ChangeEventBatch"}
KEYS = re.compile(r"((?:[a-z]+/[a-z]+(?:, )?)+)(?::|\n|$)")
NONE_YET = "*No description yet.*"


def compiled(proto, out):
    """The file's descriptor, with its comments, and its generated module."""
    out.mkdir(parents=True, exist_ok=True)
    described = out / "triton.pb"
    subprocess.run(
        ["protoc", f"-I{proto}", "--include_source_info", f"-o{described}"]
        + [f"--python_out={out}", FILE],
        check=True,
    )
    sys.path.insert(0, str(out))
    module = importlib.import_module("poseidon.triton.v1.triton_pb2")
    files = descriptor_pb2.FileDescriptorSet.FromString(described.read_bytes())
    return files.file[0], module, (proto / FILE).read_text(encoding="utf-8").splitlines()


class Reference:
    def __init__(self, file, module, source):
        self.source = source
        self.places = {tuple(place.path): place for place in file.source_code_info.location}
        self.intro = self.places[(file.SYNTAX_FIELD_NUMBER,)].leading_comments
        # Every message and enum by name, in the file's order, with its path in the descriptor.
        found = [((4, i), entry) for i, entry in enumerate(file.message_type)]
        found += [((5, i), entry) for i, entry in enumerate(file.enum_type)]
        found.sort(key=lambda one: self.places[one[0]].span[0])
        self.entries = {entry.name: (path, entry) for path, entry in found}
        self.operations = {}  # a key: its request's name, and the most it and its reply may have
        for name, (path, entry) in self.entries.items():
            if path[0] == 4 and entry.options.HasExtension(module.operation):
                label = entry.options.Extensions[module.operation]
                self.operations[label.key] = (name, label.request_max, label.reply_max)
        self.groups = []  # keys that one comment describes, and its text
        self.group_of = {}  # the entry which that comment stands above: its group's keys
        for name, (path, _) in self.entries.items():
            if match := KEYS.match(self.comment(path)):
                keys = match[1].split(", ")
                self.groups.append((keys, self.comment(path)[match.end() :].strip()))
                self.group_of[name] = keys
        described = [key for keys, _ in self.groups for key in keys]
        for key in {*described, *self.operations, *PUBLISHED}:
            if key not in self.operations and key not in PUBLISHED:
                raise ValueError(f"{FILE}: a comment describes '{key}', which is no operation")
            if described.count(key) != 1:
                raise ValueError(
                    f"{FILE}: '{key}' needs one comment that begins with its key, and has "
                    f"{described.count(key)}"
                )

    def comment(self, path):
        place = self.places[path]
        text = place.leading_comments + place.trailing_comments
        if place.trailing_comments:  # protoc gives its first line only
            line = place.span[0]
            while "//" not in self.source[line]:
                line += 1
            column = self.source[line].index("//")
            for more in self.source[line + 1 :]:
                if more[:column].strip() or not more[column:].startswith("//"):
                    break
                text += more[column + 2 :] + "\n"
        return "\n".join(line.removeprefix(" ") for line in text.splitlines()).strip()

    def rst(self, text):
        """A comment as reStructuredText: its code as code, and its names as links."""

        def mark(match):
            code, word = match.groups()
            if code is not None:
                return self.link(code) if code in self.operations else f"``{code}``"
            if word in self.entries or word in self.operations or word in PUBLISHED:
                return self.link(word)
            return re.sub(r"([\\*_|<>])", r"\\\1", word)

        if text.partition(" ")[0] not in self.operations:  # a key stays as it is written
            text = text[:1].upper() + text[1:]
        return re.sub(r"`([^`]+)`|([\w/*|\\<>]+)", mark, text)

    def link(self, name):
        return f":ref:`{name} <triton-{name.replace('/', '-').lower()}>`"

    def anchored(self, names, title, underline):
        for name in names:
            yield f".. _triton-{name.replace('/', '-').lower()}:"
        yield from ("", title, underline * len(title), "")

    def type_of(self, field):
        name = field.type_name.rpartition(".")[2]
        kind = field.Type.Name(field.type).removeprefix("TYPE_").lower()
        shown = self.link(name) if name else f"``{kind}``"
        return f"list of {shown}" if field.label == field.LABEL_REPEATED else shown

    def entry(self, name, underline):
        """The entry of a message or an enum: its comment, and a table of what it holds."""
        path, entry = self.entries[name]
        yield from self.anchored([name], name, underline)
        requests = [request for request, *_ in self.operations.values()]
        if name in self.group_of:
            if name not in requests:
                yield "See " + ", ".join(map(self.link, self.group_of[name])) + "."
        elif text := self.comment(path):
            yield self.rst(text)
        elif name not in requests and name.removesuffix("Reply") + "Request" not in requests:
            yield NONE_YET
        yield ""
        message = path[0] == 4
        rows = [("Field", "No.", "Type", "Meaning") if message else ("Value", "No.", "Meaning")]
        for i, part in enumerate(entry.field if message else entry.value):
            text = self.rst(self.comment((*path, 2, i)))
            if message and part.HasField("oneof_index") and not part.proto3_optional:
                choice = part.oneof_index
                note = self.rst(self.comment((*path, 8, choice)))
                notes = (f"One of ``{entry.oneof_decl[choice].name}``", note, text)
                text = ". ".join(filter(None, notes))
            cells = (part.number, self.type_of(part)) if message else (part.number,)
            rows.append((f"``{part.name}``", *cells, text.replace("\n", " ")))
        if not any(row[-1] for row in rows[1:]):
            rows = [row[:-1] for row in rows]
        yield from self.table(rows)

    def table(self, rows):
        yield from (".. list-table::", "   :header-rows: 1", "")
        for row in rows:
            for i, cell in enumerate(row):
                yield f"   {'* -' if i == 0 else '  -'} {cell}".rstrip()
        yield ""

    def lines(self):
        yield from (self.rst(self.intro.replace("\n ", "\n").strip()), "")
        yield from ("Operations", "----------", "")
        rows = [("Key", "Request", "At most", "Reply", "At most")]
        for key, (request, most, reply_most) in self.operations.items():
            reply = self.link(request.removesuffix("Request") + "Reply")
            sizes = f"{most} bytes", f"{reply_most} bytes"
            rows.append((self.link(key), self.link(request), sizes[0], reply, sizes[1]))
        yield from self.table(rows)
        placed = set()
        for keys, text in self.groups:
            yield from self.anchored(keys, ", ".join(keys), "^")
            yield from (self.rst(text) or NONE_YET, "")
            for key in keys:
                if key in PUBLISHED:
                    names = [PUBLISHED[key]]
                else:
                    request = self.operations[key][0]
                    names = [request, request.removesuffix("Request") + "Reply"]
                for name in names:
                    yield from self.entry(name, "~")
                placed.update(names)
        yield from ("Messages and enums", "------------------", "")
        yield from ("What the messages above hold, in the order of the file.", "")
        for name in self.entries:
            if name not in placed:
                yield from self.entry(name, "^")


def reference(proto, out):
    return "\n".join(Reference(*compiled(proto, out)).lines()) + "\n"
