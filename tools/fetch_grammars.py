#!/usr/bin/env python3
"""Downloads the tree-sitter grammars Wye compiles in, at pinned commits.

The generated parsers and their queries are vendored under third_party/ so the
build needs no network. Re-run after changing a commit below:

    python3 tools/fetch_grammars.py                      # all of them
    python3 tools/fetch_grammars.py tree-sitter-elixir   # only the ones named
"""
import sys
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent / "third_party"
HEADERS = ["src/tree_sitter/parser.h", "src/tree_sitter/alloc.h", "src/tree_sitter/array.h"]

GRAMMARS = {
    "tree-sitter-c": (
        "tree-sitter/tree-sitter-c", "b780e47fc780ddc8da13afa35a3f4ed5c157823d",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-json": (
        "tree-sitter/tree-sitter-json", "254c42a6476413b776221e03982ac8ae159eeb72",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-python": (
        "tree-sitter/tree-sitter-python", "26855eabccb19c6abf499fbc5b8dc7cc9ab8bc64",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-markdown": (
        "tree-sitter-grammars/tree-sitter-markdown", "41ff24a6c775492c543b09228aeb98d1cd2b3a0f",
        ["LICENSE"]
        + [f"{sub}/{f}" for sub in ("tree-sitter-markdown", "tree-sitter-markdown-inline")
           for f in ["src/parser.c", "src/scanner.c", "queries/highlights.scm",
                     "queries/injections.scm"] + HEADERS],
    ),
    "tree-sitter-cpp": (
        "tree-sitter/tree-sitter-cpp", "c009222808634c1014f82438d4883753516a2c24",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    "tree-sitter-rust": (
        "tree-sitter/tree-sitter-rust", "77a3747266f4d621d0757825e6b11edcbf991ca5",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    "tree-sitter-javascript": (
        "tree-sitter/tree-sitter-javascript", "58404d8cf191d69f2674a8fd507bd5776f46cb11",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    "tree-sitter-typescript": (
        "tree-sitter/tree-sitter-typescript", "75b3874edb2dc714fb1fd77a32013d0f8699989f",
        ["LICENSE", "typescript/src/parser.c", "typescript/src/scanner.c", "common/scanner.h",
         "queries/highlights.scm"] + ["typescript/" + h for h in HEADERS],
    ),
    "tree-sitter-bash": (
        "tree-sitter/tree-sitter-bash", "a06c2e4415e9bc0346c6b86d401879ffb44058f7",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-yaml": (
        "tree-sitter-grammars/tree-sitter-yaml", "a1c4812a73ec5e089de8e441fdea3a921e8d5079",
        ["LICENSE", "src/parser.c", "src/scanner.c", "src/schema.core.c",
         "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-toml": (
        "tree-sitter-grammars/tree-sitter-toml", "64b56832c2cffe41758f28e05c756a3a98d16f41",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-elixir": (
        "elixir-lang/tree-sitter-elixir", "549a016863d32733e3ec0e6d47a05d8f8076d2d6",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    "tree-sitter-erlang": (
        "WhatsApp/tree-sitter-erlang", "050f27b277519c217b370b25e1977f1fa5da3027",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
}


def main():
    failed = 0
    only = sys.argv[1:]  # folder names; none means all of them
    for name, (repo, commit, files) in GRAMMARS.items():
        if only and name not in only:
            continue
        for rel in files:
            url = f"https://raw.githubusercontent.com/{repo}/{commit}/{rel}"
            dest = ROOT / name / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            try:
                with urllib.request.urlopen(url, timeout=60) as r:
                    dest.write_bytes(r.read())
            except Exception as e:  # a missing optional header is reported, not fatal
                print(f"  missing {name}/{rel}: {e}")
                failed += 1
        (ROOT / name / "COMMIT").write_text(f"{repo} {commit}\n")
        print(f"{name}: {commit[:12]}")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
