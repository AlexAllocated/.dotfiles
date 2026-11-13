#!/usr/bin/env python3
"""Patch the Linux bundled plugin copy, failing closed when vendor code changes."""

import pathlib
import re
import sys


# Match the inspected 26.930 / 26.1013 control flow and copy options. Minifier
# identifiers may change; an algorithm change still requires an explicit review.
BUNDLED_ROLE = re.compile(
    r"async function [\w$]+\([\w$]+,[\w$]+\)\{if\([\w$]+\.default\.platform===`darwin`\)\{"
    r"await [\w$]+\(`/usr/bin/ditto`,\[`--noqtn`,"
)
EXECUTOR_ROLE = re.compile(r"async function [\w$]+\(\{executorPluginRoot:")
BUNDLED = re.compile(
    r"""async[ ]function[ ](?P<copy>[\w$]+)\((?P<src>[\w$]+),(?P<dst>[\w$]+)\)\{
    if\((?P<platform>[\w$]+)\.default\.platform===`darwin`\)\{
    await[ ](?P<ditto>[\w$]+)\(`/usr/bin/ditto`,\[`--noqtn`,(?P=src),(?P=dst)\]\);return\}
    if\((?P=platform)\.default\.platform!==`win32`\)\{
    (?P<operation>await[ ](?P<filesystem>[\w$]+)\.default\.cp\(
    (?P=src),(?P=dst),\{recursive:!0,verbatimSymlinks:!0\}\);)return\}
    """,
    re.VERBOSE,
)
EXECUTOR = re.compile(
    r"""async[ ]function[ ](?P<executor>[\w$]+)\(\{
    executorPluginRoot:(?P<dst>[\w$]+),resourcesPath:(?P<resources>[\w$]+)\}\)\{
    let[ ](?P<descriptor>[\w$]+)=await[ ](?P<resolve>[\w$]+)\(\{
    useWsl:!1,resourcesPath:(?P=resources)\}\);return[ ](?P=descriptor)==null\?null:\(
    (?P<operation>await[ ](?P<filesystem>[\w$]+)\.default\.cp\(
    (?P=descriptor)\.cwd,(?P=dst),\{recursive:!0\}\)),
    process\.platform!==`win32`&&\((?P=descriptor)\.command=(?P<path>[\w$]+)\.default\.join\(
    (?P=dst),(?P=path)\.default\.relative\((?P=descriptor)\.cwd,(?P=descriptor)\.command\)\)\),
    (?P=descriptor)\.cwd=(?P=dst),(?P=descriptor)\.enabled=!0,
    (?P=descriptor)\.env=\{\.\.\.(?P=descriptor)\.env,CODEX_APP_TOOLS_CALLER_HOST_ID:[\w$]+\.[\w$]+\},
    await[ ](?P=filesystem)\.default\.writeFile\((?P=path)\.default\.join\((?P=dst),`\.mcp\.json`\),
    `\$\{JSON\.stringify\(\{mcpServers:\{codex_app:(?P=descriptor)\}\},null,2\)\}\\n`,`utf8`\),(?P=dst)\)\}
    """,
    re.VERBOSE,
)


def patch_legacy(source):
    bundled_matches = list(BUNDLED.finditer(source))
    if len(bundled_matches) != 1 or len(BUNDLED_ROLE.findall(source)) != 1:
        raise ValueError("Expected exactly one Linux bundled-plugin copy; review vendor update")
    executor_matches = list(EXECUTOR.finditer(source))
    if len(executor_matches) != 1 or len(EXECUTOR_ROLE.findall(source)) != 1:
        raise ValueError("Expected exactly one executor-plugin copy; review vendor update")
    bundled, executor = bundled_matches[0], executor_matches[0]
    filesystem = executor['filesystem']
    if filesystem != bundled['filesystem']:
        raise ValueError("Bundled and executor copies use different filesystems; review vendor update")
    destination, descriptor = executor['dst'], executor['descriptor']
    bundled_replacement = (
        bundled['operation']
        + f'await require("./bundled-copy.cjs").makeDirectoryWritable({bundled["dst"]});'
    )
    executor_replacement = (
        f'await {filesystem}.default.mkdir({destination},{{recursive:!0}}),'
        f'await require("./bundled-copy.cjs").makeDirectoryWritable({destination}),'
        f'await {filesystem}.default.cp({descriptor}.cwd,{destination},{{recursive:!0,verbatimSymlinks:!0}}),'
        f'await require("./bundled-copy.cjs").makeDirectoryWritable({destination})'
    )
    # Replace only the two reviewed operations, preserving every other byte.
    changes = [(bundled.span('operation'), bundled_replacement), (executor.span('operation'), executor_replacement)]
    for (start, end), replacement in sorted(changes, reverse=True):
        source = source[:start] + replacement + source[end:]
    return source


BUNDLED_CURRENT = re.compile(
    r'async function\((?P<src>[\w$]+),(?P<dst>[\w$]+)\)\{'
    r'if\("darwin"===(?P<platform>[\w$]+)\(\).platform\)return void await '
    r'[\w$]+\("/usr/bin/ditto",\["--noqtn",(?P=src),(?P=dst)\]\);'
    r'if\("win32"!==(?P=platform)\(\).platform\)return void '
    r'(?P<operation>await (?P<filesystem>[\w$]+\(\))\.cp\('
    r'(?P=src),(?P=dst),\{recursive:!0,verbatimSymlinks:!0\}\));'
)
EXECUTOR_CURRENT = re.compile(
    r'async function\(\{executorPluginRoot:(?P<dst>[\w$]+),resourcesPath:(?P<resources>[\w$]+)\}\)\{'
    r'let (?P<descriptor>[\w$]+)=await [\w$]+\(\{useWsl:!1,resourcesPath:(?P=resources)\}\);'
    r'return null==(?P=descriptor)\?null:\('
    r'(?P<operation>await (?P<filesystem>[\w$]+\(\))\.cp\((?P=descriptor)\.cwd,(?P=dst),\{recursive:!0\}\)),'
    r'"win32"!==process.platform&&\((?P=descriptor)\.command=(?P<path>[\w$]+)\(\)\.join\('
    r'(?P=dst),(?P=path)\(\)\.relative\((?P=descriptor)\.cwd,(?P=descriptor)\.command\)\)\),'
    r'(?P=descriptor)\.cwd=(?P=dst),(?P=descriptor)\.enabled=!0,'
    r'(?P=descriptor)\.env=\{\.\.\.(?P=descriptor)\.env,CODEX_APP_TOOLS_CALLER_HOST_ID:[\w$]+\.[\w$]+\},'
    r'await (?P=filesystem)\.writeFile\((?P=path)\(\)\.join\((?P=dst),"\.mcp\.json"\),'
    r'`\$\{JSON\.stringify\(\{mcpServers:\{codex_app:(?P=descriptor)\}\},null,2\)\}\n`,"utf8"\),(?P=dst)\)\}'
)


def patch(source):
    if not BUNDLED_CURRENT.search(source):
        return patch_legacy(source)
    bundled = list(BUNDLED_CURRENT.finditer(source))
    executors = list(EXECUTOR_CURRENT.finditer(source))
    if (len(bundled) != 1 or len(executors) != 1
            or source.count('async function({executorPluginRoot:') != 1
            or len(re.findall(r'async function\([\w$]+,[\w$]+\)\{if\("darwin"===[\w$]+\(\).platform\)return void await [\w$]+\("/usr/bin/ditto",\["--noqtn",', source)) != 1):
        raise ValueError("Expected exactly one copy of each plugin role; review vendor update")
    bundled, executor = bundled[0], executors[0]
    filesystem = executor['filesystem']
    if filesystem != bundled['filesystem']:
        raise ValueError("Bundled and executor copies use different filesystems; review vendor update")
    destination, descriptor = executor['dst'], executor['descriptor']
    changes = [
        (bundled.span('operation'), f'({bundled["operation"]},await require("./bundled-copy.cjs").makeDirectoryWritable({bundled["dst"]}))'),
        (executor.span('operation'),
         f'await {filesystem}.mkdir({destination},{{recursive:!0}}),'
         f'await require("./bundled-copy.cjs").makeDirectoryWritable({destination}),'
         f'await {filesystem}.cp({descriptor}.cwd,{destination},{{recursive:!0,verbatimSymlinks:!0}}),'
         f'await require("./bundled-copy.cjs").makeDirectoryWritable({destination})'),
    ]
    for (start, end), replacement in sorted(changes, reverse=True):
        source = source[:start] + replacement + source[end:]
    return source


if __name__ == "__main__":
    targets = [pathlib.Path(name) for name in sys.argv[1:]]
    targets = [target for target in targets if 'executorPluginRoot:' in target.read_text()]
    if len(targets) != 1:
        raise ValueError("Expected exactly one plugin-copy bundle; review vendor update")
    target = targets[0]
    target.write_text(patch(target.read_text()))
