#!/usr/bin/env python3
"""Avoid rewriting a correct Linux URI association; fail closed on vendor changes."""

import pathlib
import re
import sys


REGISTRATION = re.compile(
    r"function [\w$]+\(\)\{if\(process\.platform===`win32`\)return;"
    r"let (?P<scheme>[\w$]+)=[\w$]+\((?P<app>[\w$]+)\.isPackaged\);try\{"
    r"(?P<operation>(?P=app)\.setAsDefaultProtocolClient\((?P=scheme)\))"
    r"\|\|[\w$]+\.warning\(`Failed to register protocol handler`,"
)


def patch(source):
    matches = list(REGISTRATION.finditer(source))
    if len(matches) != 1 or source.count(".setAsDefaultProtocolClient(") != 1:
        raise ValueError("Expected exactly one protocol registration; review vendor update")
    match = matches[0]
    start, end = match.span("operation")
    replacement = (
        f'(process.platform===`linux`&&{match["app"]}.isDefaultProtocolClient({match["scheme"]}))'
        f'||{match["operation"]}'
    )
    return source[:start] + replacement + source[end:]


if __name__ == "__main__":
    if len(sys.argv) != 2:
        raise ValueError("Expected exactly one bootstrap bundle; review vendor update")
    target = pathlib.Path(sys.argv[1])
    target.write_text(patch(target.read_text()))
