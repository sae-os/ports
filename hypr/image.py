#!/usr/bin/env python3
"""Write an image manifest for programs and the libraries they need.

usage: image.py [--base image.cpio]... [--replace library]... [--file source=target]... [--exec source=target]... <c++-stage> <sysroot> <out> [program]...

Libraries that a base image already has are left out, unless --replace names them.
"""
import argparse
import os
import re
import subprocess
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument("--base", type=Path, action="append", default=[])
parser.add_argument("--replace", action="append", default=[])
parser.add_argument("--file", action="append", default=[])
parser.add_argument("--exec", action="append", default=[])
parser.add_argument("stage", type=Path)
parser.add_argument("sysroot", type=Path)
parser.add_argument("out", type=Path)
parser.add_argument("programs", nargs="*")
args = parser.parse_args()


def cpio_names(path):
    """List a newc image, which can be several archives in a row."""
    data = path.read_bytes()
    offset = 0
    while (offset := data.find(b"07070", offset)) >= 0:
        size, name_size = (int(data[offset + at:offset + at + 8], 16) for at in (54, 94))
        name = data[offset + 110:offset + 109 + name_size].decode()
        offset = (offset + 110 + name_size + 3 & ~3) + size + 3 & ~3
        yield name.strip("/")


have = {name for base in args.base for name in cpio_names(base)}
have -= {"usr/lib/" + name for name in args.replace}

stripped = args.out / "stripped"
stripped.mkdir(parents=True, exist_ok=True)
manifest = []


def entry(source, target, mode):
    manifest.append(f"[[file]]\nsource='{source.resolve(strict=True)}'\ntarget='{target}'\nmode={mode:#o}\n")


def library(name):
    for directory in (args.sysroot / "usr/lib", args.stage / "lib"):
        if (directory / name).exists():
            return directory / name
    raise SystemExit(f"{name} is missing")


pending = [(args.sysroot / "usr/bin" / name, "usr/bin/" + name) for name in args.programs]
for item in args.exec:
    source, target = item.split("=", 1)
    pending.append((Path(source), target.strip("/")))
seen = set()
while pending:
    source, target = pending.pop()
    # The libc comes with the base system.
    if target in seen or target in have or source.name == "libc.so.1":
        continue
    seen.add(target)
    dynamic = subprocess.check_output(["readelf", "-d", source], text=True)
    copy = stripped / source.name
    subprocess.run([os.environ.get("SAEOS_STRIP", "llvm-strip"), "-o", copy, source], check=True)
    entry(copy, "/" + target, 0o755)
    for name in re.findall(r"\(NEEDED\).*?\[(.*?)\]", dynamic):
        if name != "libc.so.1":
            pending.append((library(name), "usr/lib/" + name))

for item in args.file:
    source, target = item.split("=", 1)
    entry(Path(source), target, 0o644)
notices = args.sysroot / "usr/share/licenses"
for notice in sorted(notices.rglob("*")):
    if notice.is_file():
        entry(notice, f"/usr/share/licenses/{notice.relative_to(notices)}", 0o644)
(args.out / "image.toml").write_text("\n".join(manifest))
