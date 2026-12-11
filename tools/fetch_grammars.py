#!/usr/bin/env python3
"""Downloads the tree-sitter grammars Wye compiles in, at pinned commits.

The generated parsers and their queries are vendored under third_party/ so the
build needs no network. Re-run after changing a commit below:

    python3 tools/fetch_grammars.py                      # all of them
    python3 tools/fetch_grammars.py tree-sitter-elixir   # only the ones named
"""
import base64
import hashlib
import io
import sys
import tarfile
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
        ["LICENSE", "common/scanner.h", "queries/highlights.scm"]
        + [f"{sub}/{f}" for sub in ("typescript", "tsx")
           for f in ["src/parser.c", "src/scanner.c"] + HEADERS],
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
    "tree-sitter-lua": (
        "tree-sitter-grammars/tree-sitter-lua", "10fe0054734eec83049514ea2e718b2a56acd0c9",
        ["LICENSE.md", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-haskell": (
        "tree-sitter/tree-sitter-haskell", "97288e585b0bd44199720280d067fa35bacd81ff",
        ["LICENSE", "src/parser.c", "src/scanner.c", "src/unicode.h",
         "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-ocaml": (
        "tree-sitter/tree-sitter-ocaml", "a1c562e73ab787dcc69fdc2e5510c53bbce5364f",
        ["LICENSE", "common/scanner.h", "queries/highlights.scm"]
        + [f"grammars/{sub}/{f}" for sub in ("ocaml", "interface")
           for f in ["src/parser.c", "src/scanner.c"] + HEADERS],
    ),
    "tree-sitter-lean": (
        "Julian/tree-sitter-lean", "eb87b4b1387e7962652075f5d1506119a8dfdea4",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-clojure": (
        "sogaiu/tree-sitter-clojure", "56a4c9de7940d18bad086cce0815544e0ac2b7f6",
        ["COPYING.txt", "src/parser.c"] + HEADERS[:1],
    ),
    "tree-sitter-gleam": (
        "gleam-lang/tree-sitter-gleam", "fa6d0d94804f1b342e175865a3dbeb316ee5115e",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-r": (
        "r-lib/tree-sitter-r", "58a22794466c0fc15b0d3b40531db751593721e8",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-roc": (
        "faldor20/tree-sitter-roc", "19cc6243c82b2f706810ea71fb8d89000b68b335",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-ruby": (
        "tree-sitter/tree-sitter-ruby", "ad907a69da0c8a4f7a943a7fe012712208da6dee",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-zig": (
        "tree-sitter-grammars/tree-sitter-zig", "6479aa13f32f701c383083d8b28360ebd682fb7d",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-go": (
        "tree-sitter/tree-sitter-go", "2346a3ab1bb3857b48b29d779a1ef9799a248cd7",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-go-mod": (
        "camdencheek/tree-sitter-go-mod", "2e886870578eeba1927a2dc4bd2e2b3f598c5f9a",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-dockerfile": (
        "camdencheek/tree-sitter-dockerfile", "971acdd908568b4531b0ba28a445bf0bb720aba5",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-make": (
        "tree-sitter-grammars/tree-sitter-make", "70613f3d812cbabbd7f38d104d60a409c4008b43",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-css": (
        "tree-sitter/tree-sitter-css", "dda5cfc5722c429eaba1c910ca32c2c0c5bb1a3f",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-scss": (
        "tree-sitter-grammars/tree-sitter-scss", "5da5ba71a558b007b352c505bfcd9095ae337022",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-less": (
        "jimliang/tree-sitter-less", "e5ae6245f841b5778c79ac93b28fa4f56b679c5d",
        ["LICENSE.md", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-html": (
        "tree-sitter/tree-sitter-html", "73a3947324f6efddf9e17c0ea58d454843590cc0",
        ["LICENSE", "src/parser.c", "src/scanner.c", "src/tag.h", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    # v0.7.2. Wye's queries are its own, in queries/awk/.
    "tree-sitter-awk": (
        "Beaglefoot/tree-sitter-awk", "34bbdc7cce8e803096f47b625979e34c1be38127",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # v0.25.0. The upstream highlight query is written for another editor (#lua-match?, #any-of? on
    # long lists); Wye's queries are its own, in queries/racket/.
    "tree-sitter-racket": (
        "6cdh/tree-sitter-racket", "b3cbbde75ce2de3079e33c7fe90bd41b1d45be48",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # v0.7.0: XML and DTD, two grammars sharing one scanner header. Wye's queries are its
    # own, in queries/xml/ and queries/dtd/.
    "tree-sitter-xml": (
        "tree-sitter-grammars/tree-sitter-xml", "4b64dd3a03ec002258d6268d712fd93716d6ab57",
        ["LICENSE", "common/scanner.h"]
        + [f"{sub}/{f}" for sub in ("xml", "dtd")
           for f in ["src/parser.c", "src/scanner.c"] + HEADERS],
    ),
    # After v0.3.0, regenerated for ABI 15. The upstream highlight query matches long lists of
    # builtins with #match? and #is-not? local; Wye's queries are its own, in queries/nix/.
    "tree-sitter-nix": (
        "nix-community/tree-sitter-nix", "5c5a01a977ff641f8a239fa543a0e1ef2b0c5511",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # v0.8.0: tree-sitter's own query language, the .scm files. The upstream highlight query
    # is written for another editor (#lua-match?); Wye's queries are its own, in queries/query/.
    "tree-sitter-query": (
        "tree-sitter-grammars/tree-sitter-query", "a225e21d81201be77da58de614e2b7851735677a",
        ["LICENSE", "src/parser.c"] + HEADERS,
    ),
}

# Grammars whose repository does not hold the generated parser: taken from the package
# the authors publish, pinned by its SHA-512 as npm states it. The commit is the one the
# package was built from.
PACKAGES = {
    # v0.6.0. Wye's queries are its own, in queries/latex/.
    "tree-sitter-latex": (
        "latex-lsp/tree-sitter-latex", "7e0ecdc02926c7b9b2e0c76003d4fe7b0944f957",
        "https://registry.npmjs.org/@pfoerster/tree-sitter-latex/-/tree-sitter-latex-0.6.0.tgz",
        "j9V0Zh5bFoEu6ZLqbLAB+2+NWm/gsPkoKgtOf2Gbn6mikuJ5MyxMmKgwQvPIxPYC57tHcIj9oKaT4jBdN86R1Q==",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # v0.3.13. The scanner reads PostgreSQL's dollar-quoted strings. Wye's folds, indents,
    # outline and a few colors added to the highlight query are in queries/sql/.
    "tree-sitter-sql": (
        "DerekStride/tree-sitter-sql", "4cd7224bfcf1fee23227c4d626760341c9b26772",
        "https://registry.npmjs.org/@derekstride/tree-sitter-sql/-/tree-sitter-sql-0.3.13.tgz",
        "pjZ1JVLiVHE6NNKSDE9B/rYpSG4Bou30/S790ECPNNnbphbOd/y0gk9EfAMLCakqfU/bJIRGe2a2Mm1/ksBQew==",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
}


def fetch_package(name, repo, commit, url, sha512, files):
    """Unpacks the named files of an npm tarball; returns how many could not be had."""
    try:
        with urllib.request.urlopen(url, timeout=300) as r:
            data = r.read()
    except Exception as e:
        print(f"  missing {name}: {e}")
        return len(files)
    if base64.b64encode(hashlib.sha512(data).digest()).decode() != sha512:
        print(f"  {name}: the package does not match its checksum")
        return len(files)
    failed = 0
    with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tar:
        for rel in files:
            member = tar.extractfile("package/" + rel)
            if member is None:
                print(f"  missing {name}/{rel}")
                failed += 1
                continue
            dest = ROOT / name / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(member.read())
    (ROOT / name / "COMMIT").write_text(f"{repo} {commit}\n")
    print(f"{name}: {commit[:12]}")
    return failed


def main():
    failed = 0
    only = sys.argv[1:]  # folder names; none means all of them
    for name, (repo, commit, url, sha512, files) in PACKAGES.items():
        if only and name not in only:
            continue
        failed += fetch_package(name, repo, commit, url, sha512, files)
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
