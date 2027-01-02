#!/usr/bin/env python3
"""Collect the licenses of a package and of every crate that is linked into it.

usage: cargo metadata ... | licenses.py <package> <out>
"""

import json
from pathlib import Path
import shutil
import sys

NAMES = ("LICENSE", "LICENCE", "COPYING", "COPYRIGHT", "UNLICENSE", "NOTICE")

name, out = sys.argv[1], Path(sys.argv[2])
metadata = json.load(sys.stdin)
packages = {package["id"]: package for package in metadata["packages"]}
nodes = {node["id"]: node for node in metadata["resolve"]["nodes"]}
waiting = [key for key, package in packages.items() if package["name"] == name]
linked = set()
while waiting:
    key = waiting.pop()
    if key in linked:
        continue
    linked.add(key)
    for dependency in nodes[key]["deps"]:
        # The others are only for the build and for tests.
        if any(kind["kind"] is None for kind in dependency["dep_kinds"]):
            waiting.append(dependency["pkg"])

for key in sorted(linked):
    package = packages[key]
    directory = out / f"{package['name']}-{package['version']}"
    directory.mkdir(parents=True)
    source = Path(package["manifest_path"]).parent
    for path in sorted(source.iterdir()):
        if path.is_file() and path.name.upper().startswith(NAMES):
            shutil.copyfile(path, directory / path.name)
    lines = [package["license"] or "see the files here", *package["authors"]]
    lines.append(package["repository"] or "")
    (directory / "PACKAGE").write_text("\n".join(lines).strip() + "\n")
