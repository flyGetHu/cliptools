#!/usr/bin/env python3
"""Compare cliptools' Platform service with the C/Objective-C files Blood links.

This reads the project's declaration syntax, not preprocessed headers or binaries.
"""
from collections import defaultdict
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parents[4]
SCALARS = {"u32": "uint32_t", "i32": "int32_t", "u64": "uint64_t", "i64": "int64_t", "f32": "float"}
BINDING = re.compile(r'fn\s+\w+\s*\(([^()]*)\)\s*(?:->\s*(\w+))?\s*=\s*"(ct_\w+)"')
DEFINITION = re.compile(r"^[ \t]*(\w+)\s+(ct_\w+)\s*\(([^(){};]*)\)\s*\{", re.MULTILINE)


def read_source(path):
    text = (ROOT / path).read_text(encoding="utf-8")
    # Preserve quoted literals such as URLs while removing comments.
    return re.sub(r'("(?:\\.|[^"\\])*")|//[^\n]*|/\*.*?\*/', lambda m: m[1] or " ", text, flags=re.S)


def expected_signatures():
    body = read_source("platform.blood").split("extern service Platform {", 1)[-1].split("}", 1)[0]
    declarations = BINDING.findall(body)
    if not declarations or len(declarations) != len(re.findall(r"\bfn\s+", body)):
        raise ValueError("cannot read all Platform declarations in platform.blood")
    expected = {}
    for params, result, symbol in declarations:
        if symbol in expected:
            raise ValueError(f"duplicate Platform symbol {symbol}")
        args = []
        for param in filter(str.strip, params.split(",")):
            name, kind = map(str.strip, param.split(":"))
            if kind == "[u8]":
                pointer = "uint8_t*" if name.startswith("mut ") else "const uint8_t*"
                args.extend([pointer, "uint64_t"])
            else:
                args.append(SCALARS[kind])
        expected[symbol] = (SCALARS[result] if result else "void", args)
    return expected


def native_type(param):
    # Linux also uses unnamed parameters for unsupported services.
    if param.strip() in SCALARS.values():
        return param.strip()
    kind = re.sub(r"\b\w+\s*$", "", param).strip()
    kind = re.sub(r"\s*\*\s*", "*", " ".join(kind.split()))
    return "int32_t" if kind == "int" else kind


def linked_definitions(package, platform, expected):
    block = re.search(rf"\b{platform}:\s*Link\s*\{{[^}}]*?\bc_sources:\s*\[([^]]*)\]", package)
    if not block:
        raise ValueError(f"missing {platform} Link.c_sources in package.blood")
    files = re.findall(r'"([^"]+)"', block[1])
    definitions = defaultdict(list)
    for path in files:
        for result, symbol, params in DEFINITION.findall(read_source(path)):
            if symbol not in expected:
                continue
            args = [] if params.strip() == "void" else [native_type(p) for p in params.split(",")]
            definitions[symbol].append((path, (result, args)))
    return definitions


def main():
    expected = expected_signatures()
    package = read_source("package.blood")
    errors = []
    for platform in ("macos", "windows", "linux"):
        found = linked_definitions(package, platform, expected)
        for symbol, signature in expected.items():
            matches = found[symbol]
            if len(matches) != 1:
                paths = [path for path, _ in matches]
                errors.append(f"{platform} {symbol}: expected 1 definition, found {len(paths)} {paths}")
            elif matches[0][1] != signature:
                path, actual = matches[0]
                errors.append(f"{path} {symbol}: expected {signature}, found {actual}")
    if errors:
        sys.exit("\n".join(errors))
    print(f"OK: {len(expected)} Platform signatures match macos, windows and linux sources (static only)")


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, KeyError) as error:
        sys.exit(f"Cannot check Platform: {error}")
