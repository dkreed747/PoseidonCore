"""Doxygen's input filter: a header's plain `//` comments, as the doc comments Doxygen reads.

A comment above a declaration, or behind one on its line, documents it. A comment above
`namespace` documents the file. Lines indented inside a comment are code, unless they carry on a
list item.
"""

import re
import sys


def above(comment):
    """The comment lines above a declaration, given without their `//`."""
    in_list = in_code = False
    for text in comment:
        if not text.startswith("  "):
            if in_list and not text.startswith("- "):
                yield ""  # or Markdown reads this line as more of the item
            in_list = text.startswith("- ")
        code = text.startswith("  ") and not in_list
        if code != in_code:
            yield "@code{.cpp}" if code else "@endcode"
        in_code = code
        yield text
    if in_code:
        yield "@endcode"


def declares_nothing(line):
    return re.match(r"\s*(static_assert\b|using enum\b|inline \w+::\w+\()", line)


def convert(lines):
    comment = []
    for line in lines:
        text = re.match(r"\s*//(?! ?(?:NOLINT|---)) ?(.*)", line)
        if text:
            comment.append(text[1])
            continue
        if comment and line.startswith("namespace "):
            comment.insert(0, "@file")
        if declares_nothing(line):  # or Doxygen gives its comment to what comes next
            comment = []
            yield re.sub(r"//.*", "", line)
            continue
        yield from (f"/// {text}" for text in above(comment))
        comment = []
        # Only behind something that ends there: behind `{` or `>` it is about what follows.
        yield re.sub(r"^(.*[\w;,]\s+)// (?!NOLINT)", r"\1///< ", line)


if __name__ == "__main__":
    with open(sys.argv[1], encoding="utf-8") as header:
        print("\n".join(convert(header.read().splitlines())))
