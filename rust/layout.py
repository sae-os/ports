#!/usr/bin/env python3
"""Compare the SaeOS module of the libc crate with the C headers.

usage: layout.py <libc-crate> <rustc> <c-sdk> <work>

Every constant, and the size, alignment and field offsets of every struct, go
into one table that Rust and C each compile. Both tables have to be equal.
"""
from pathlib import Path
import re
import struct
import subprocess
import sys

crate, rustc, sdk, work = (Path(arg).resolve() for arg in sys.argv[1:])
work.mkdir(parents=True, exist_ok=True)
text = (crate / "src/unix/saeos/mod.rs").read_text()

# What C spells in another way, or does not have at all.
C_NAMES = {"__sa_handler": "sa_handler", "st_atime": "st_atim.tv_sec", "st_mtime": "st_mtim.tv_sec",
           "st_ctime": "st_ctim.tv_sec", "st_atime_nsec": "st_atim.tv_nsec",
           "st_mtime_nsec": "st_mtim.tv_nsec", "st_ctime_nsec": "st_ctim.tv_nsec"}
NOT_IN_C = {"pthread_rwlockattr_t", "sem_t", "fsblkcnt_t", "fsfilcnt_t", "id_t", "useconds_t"}
typedefs = set(re.findall(r"typedef struct[^{;]*\{[^}]*\}\s*(\w+);",
                          "".join(p.read_text() for p in (sdk / "include").rglob("*.h"))))

text = re.sub(r"^// Names from here.*?^// End of the list\.$", "", text, flags=re.M | re.S)

rows = []  # (what, Rust expression, C expression, preprocessor condition)
for name, kind in re.findall(r"^pub const (\w+): ([^=]+?) =", text, re.M):
    if kind.startswith("*const") or kind.startswith("&"):
        continue
    value = f"unsafe {{ core::mem::transmute(libc::{name}) }}" if kind.startswith("*") else f"libc::{name} as i64 as u64"
    narrow = "(int)" if kind == "c_int" else ""
    rows.append((name, value, f"(unsigned long){narrow}({name})", name))
for name, body in re.findall(r"pub struct (\w+) \{\n(.*?)\n\s*\}", text, re.S):
    ctype = name if name in typedefs else f"struct {name}"
    rows.append((f"size of {name}", f"size_of::<libc::{name}>() as u64", f"sizeof({ctype})", None))
    rows.append((f"alignment of {name}", f"align_of::<libc::{name}>() as u64", f"_Alignof({ctype})", None))
    for field in re.findall(r"^\s*pub (\w+):", body, re.M):
        rows.append((f"{name}.{field}", f"core::mem::offset_of!(libc::{name}, {field}) as u64",
                     f"offsetof({ctype}, {C_NAMES.get(field, field)})", None))
for name in re.findall(r"^pub type (\w+) =", text, re.M):
    if name not in NOT_IN_C:
        rows.append((f"size of {name}", f"size_of::<libc::{name}>() as u64", f"sizeof({name})", None))

MISSING = 0x6d697373696e6721
rust = "#![no_std]\n#![allow(deprecated)]\n#[unsafe(no_mangle)]\npub static TABLE: [u64; %d] = [\n%s];\n" % (
    len(rows), "".join(f"    {row[1]},\n" for row in rows))
c = "#define _GNU_SOURCE\n"
c += "".join(f"#include <{p.relative_to(sdk / 'include')}>\n" for p in sorted((sdk / "include").rglob("*.h")))
c += "const unsigned long TABLE[] = {\n"
for _, _, value, condition in rows:
    c += f"#ifdef {condition}\n{value},\n#else\n{MISSING:#x}UL,\n#endif\n" if condition else f"{value},\n"
c += "};\n"
(work / "layout.rs").write_text(rust)
(work / "layout.c").write_text(c)

target = ["--target", "x86_64-unknown-saeos"]
subprocess.run([rustc, *target, "--edition", "2021", "--crate-type", "rlib", "--crate-name", "libc", "--cap-lints",
                "allow", "--check-cfg", "cfg()", "-Cpanic=abort", "-o", work / "liblibc.rlib", crate / "src/lib.rs"], check=True)
subprocess.run([rustc, *target, "--edition", "2024", "--crate-type", "lib", "--emit", "obj", "-Cpanic=abort",
                "--extern", f"libc={work / 'liblibc.rlib'}", "-o", work / "rust.o", work / "layout.rs"], check=True)
subprocess.run([sdk / "saeos-cc", "-w", "-c", work / "layout.c", "-o", work / "c.o"], check=True)


def table(path):
    """The bytes of TABLE, from the symbol table of the object."""
    symbols = subprocess.run(["llvm-readelf", "-sW", path], check=True, capture_output=True, text=True).stdout
    section, size = next((line.split()[6], int(line.split()[2])) for line in symbols.splitlines()
                         if line.split()[-1:] == ["TABLE"])
    sections = subprocess.run(["llvm-readelf", "-SW", path], check=True, capture_output=True, text=True).stdout
    line = next(line for line in sections.splitlines() if re.match(rf"\s*\[\s*{section}\]", line))
    offset = int(line.split("]")[1].split()[3], 16)
    return struct.unpack(f"<{size // 8}Q", path.read_bytes()[offset:offset + size])


failed = 0
for row, ours, theirs in zip(rows, table(work / "rust.o"), table(work / "c.o"), strict=True):
    if ours != theirs:
        failed += 1
        print(f"layout: {row[0]}: {ours:#x} in Rust, {'nothing' if theirs == MISSING else hex(theirs)} in C")
if failed:
    sys.exit(f"layout: {failed} of {len(rows)} values differ")
print(f"layout: {len(rows)} values of the libc crate match the C headers")
