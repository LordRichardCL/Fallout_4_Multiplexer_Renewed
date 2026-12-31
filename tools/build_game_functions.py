#!/usr/bin/env python3
"""Builds resources/Fallout4_1_10_163_functions.bin: the names of the game's own functions.

Source: the f4_decomp project (https://github.com/momusdigital/f4_decomp, CC0 1.0), which matches the
functions of Fallout4.exe 1.10.163 one by one. Its build/units/*.json list every function's address, size
and (mangled) symbol; no code of it is used, only addresses, sizes and names. Left out: functions without a
name (FUN_...), names made from an address, compiler-made start-up and shut-down helpers, and the project's
own placeholders. Some names are the project's guesses: whatever shows them must say so.

Format (little-endian): a header, then a zlib stream.
  header:  b"FO4FUNC\\0", u32 version (1), u32 payload size, u32 compressed size
  payload: u32 function count, u32 name count, u32 text size; the names, sorted, each NUL-terminated;
           per function by address, three varints: start less the previous start (offsets into the program),
           size in bytes, number of the name
Needs llvm-undname (Debian/Ubuntu package llvm).
Run: python3 -I tools/build_game_functions.py <f4_decomp>/build/units resources/Fallout4_1_10_163_functions.bin
"""
import json
import pathlib
import re
import struct
import subprocess
import sys
import zlib

BASE = 0x140000000
ADDRESS = re.compile(r"(?<![0-9a-zA-Z])_?[0-9a-fA-F]{8,}(?![0-9a-zA-Z])|(?<=_)[0-9a-fA-F]{8,}(?![0-9a-zA-Z])|14[0-9a-f]{7}")
PLACEHOLDER = re.compile(r"Unknown|Stand[iI]n|\bRt1|Scrap|FUN_|lambda_|_Move$|^Destroy(INI)?Setting")


def functions(folder):
    found = {}

    def walk(node):
        if isinstance(node, dict):
            if "address" in node and node.get("symbol"):
                found[int(node["address"], 16)] = (node["symbol"], node.get("size") or 0)
            for value in node.values():
                walk(value)
        elif isinstance(node, list):
            for value in node:
                walk(value)

    for path in sorted(pathlib.Path(folder).glob("*.json")):
        walk(json.loads(path.read_text(encoding="utf-8")))
    return found


def undecorated(symbols):
    run = subprocess.run(
        ["llvm-undname", "--no-access-specifier", "--no-calling-convention", "--no-member-type", "--no-return-type",
         "--no-variable-type"],
        input="\n".join(symbols) + "\n", capture_output=True, text=True)
    out, current = {}, None
    for line in run.stdout.split("\n"):
        if line.startswith("?"):
            current = line
        elif line and current:
            out[current] = line
            current = None
    return out


def readable(name):
    """The qualified name alone: no parameters, template arguments as <>, no helper namespaces; "" for none."""
    if "`dynamic " in name:
        return ""
    name = re.sub(r"\bf4m_[0-9a-f]+::|`[^']*'::", "", name)
    name = re.sub(r"\b(?:class|struct|enum|union) ", "", name)
    out, depth, i = "", 0, 0
    while i < len(name):
        if depth == 0:
            op = re.match(r"operator(?:\(\)|<<=?|>>=?|<=>|<=?|>=?|->\*?)", name[i:])
            if op:
                out += op[0]
                i += len(op[0])
                continue
        c = name[i]
        if c == "<":
            out += "<>" if depth == 0 else ""
            depth += 1
        elif c == ">" and depth:
            depth -= 1
        elif c == "(" and depth == 0:
            break
        elif depth == 0:
            out += c
        i += 1
    out = out.strip()
    if ADDRESS.search(out) or PLACEHOLDER.search(out):
        return ""
    if "::" not in out and not re.fullmatch(r"[A-Za-z]\w{5,}", out):
        return ""
    return out if len(out) <= 120 and out.isascii() else ""


def varint(value):
    out = bytearray()
    while value >= 0x80:
        out.append(value & 0x7F | 0x80)
        value >>= 7
    out.append(value)
    return bytes(out)


def main(folder, target):
    found = {a: v for a, v in functions(folder).items() if "FUN_" not in v[0] and v[1] > 0}
    names = undecorated([s for s, _ in found.values() if s.startswith("?")])
    rows = []
    for address, (symbol, size) in sorted(found.items()):
        name = readable(names.get(symbol, "" if symbol.startswith("?") else symbol))
        if name:
            rows.append((address - BASE, size, name))
    text = sorted({name for _, _, name in rows})
    number = {name: i for i, name in enumerate(text)}
    blob = b"".join(name.encode() + b"\0" for name in text)
    payload = bytearray(struct.pack("<III", len(rows), len(text), len(blob)) + blob)
    last = 0
    for start, size, name in rows:
        payload += varint(start - last) + varint(size) + varint(number[name])
        last = start
    packed = zlib.compress(bytes(payload), 9)
    with open(target, "wb") as f:
        f.write(b"FO4FUNC\0" + struct.pack("<III", 1, len(payload), len(packed)) + packed)
    print(f"{len(rows)} functions, {len(text)} names, {len(packed) + 20} bytes")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(sys.argv[1], sys.argv[2])
