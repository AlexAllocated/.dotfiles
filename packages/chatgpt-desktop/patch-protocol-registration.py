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


CURRENT = re.compile(
    r'registerProtocolClient:function\(\)\{if\("win32"===process.platform\)return;'
    r'let (?P<scheme>[\w$]+)=[\w$]+\((?P<app>[\w$]+)\.isPackaged\);try\{'
    r'(?P<operation>(?P=app)\.setAsDefaultProtocolClient\((?P=scheme)\))'
    r'\|\|[\w$]+\.warning\("Failed to register protocol handler",'
)


def patch(source):
    matches = list(REGISTRATION.finditer(source)) + list(CURRENT.finditer(source))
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
    targets = [pathlib.Path(name) for name in sys.argv[1:]]
    targets = [target for target in targets if '.setAsDefaultProtocolClient(' in target.read_text()]
    if len(targets) != 1:
        raise ValueError("Expected exactly one bootstrap bundle; review vendor update")
    target = targets[0]
    target.write_text(patch(target.read_text()))
