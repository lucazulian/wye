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
        "elixir-lang/tree-sitter-elixir", "2dbaf8faffd060ae5adf5d7bddcdcd66597b7093",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    "tree-sitter-erlang": (
        "WhatsApp/tree-sitter-erlang", "4719fbf419c55d2487899c4f44e50b61a1b3989d",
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
        "faldor20/tree-sitter-roc", "dbff3e8d78c7c2defd727188466fc91d4ee61ca8",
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
    # Caddy's configuration file, from the Caddy project's own grammar.
    "tree-sitter-caddyfile": (
        "caddyserver/tree-sitter-caddyfile", "2cf2bf529928e4b3dd1f43d80504cf5635eb6a41",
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
    # After v0.25.0. The upstream highlight query is written for another editor (#lua-match?,
    # #any-of? on long lists); Wye's queries are its own, in queries/racket/.
    "tree-sitter-racket": (
        "6cdh/tree-sitter-racket", "530640107e733f2fcac6ba63c505331d886b45d4",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # After v0.7.0: XML and DTD, two grammars sharing one scanner header. Wye's queries are its
    # own, in queries/xml/ and queries/dtd/.
    "tree-sitter-xml": (
        "tree-sitter-grammars/tree-sitter-xml", "5000ae8f22d11fbe93939b05c1e37cf21117162d",
        ["LICENSE", "common/scanner.h"]
        + [f"{sub}/{f}" for sub in ("xml", "dtd")
           for f in ["src/parser.c", "src/scanner.c"] + HEADERS],
    ),
    # After v0.24.0: assembly of several architectures (x86 in AT&T and Intel syntax, ARM,
    # AArch64, RISC-V) in one loose grammar, without a scanner. The upstream highlight query
    # uses captures of another editor; Wye's queries are its own, in queries/asm/.
    "tree-sitter-asm": (
        "RubixDev/tree-sitter-asm", "839741fef4dab5128952334624905c82b40c7133",
        ["LICENSE", "src/parser.c"] + HEADERS,
    ),
    # After v0.4.1. Built on tree-sitter-clojure's reader, with Common Lisp's own shapes (defun,
    # loop, format directives). There is no upstream highlight query; Wye's queries are its own,
    # in queries/commonlisp/.
    "tree-sitter-commonlisp": (
        "theHamsta/tree-sitter-commonlisp", "32323509b3d9fe96607d151c2da2c9009eb13a2f",
        ["LICENSE.md", "src/parser.c"] + HEADERS,
    ),
    # After 1.7.2 (ABI 15). Its highlight query is used as it is; folds, indents and the
    # outline are Wye's, in queries/elisp/.
    "tree-sitter-elisp": (
        "Wilfred/tree-sitter-elisp", "0cbf0906d9ee707c8c109422fba9cdd17ae13dcf",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    # After v0.25.0 (ABI 15): Scheme's reader, which reads the s-expressions of most Lisps.
    # Wye uses it for the dialects without a grammar of their own (language "lisp"); the
    # upstream highlight query is Scheme's alone, Wye's queries are in queries/lisp/.
    "tree-sitter-scheme": (
        "6cdh/tree-sitter-scheme", "45c72463ac4260ef6e07d1c0642ed43d4e9957b4",
        ["LICENSE", "src/parser.c"] + HEADERS,
    ),
    # v0.25.2: PHP inside HTML (the php grammar, not php_only), with a scanner header shared by
    # the two. Its highlight query is used as it is; injections (HTML around the code, heredocs),
    # folds, indents and the outline are Wye's, in queries/php/.
    "tree-sitter-php": (
        "tree-sitter/tree-sitter-php", "c1e13490bd656b8869cd47e6f74997ed46750a08",
        ["LICENSE", "common/scanner.h", "queries/highlights.scm"]
        + [f"php/{f}" for f in ["src/parser.c", "src/scanner.c"] + HEADERS],
    ),
    # Objective-C, built on tree-sitter-c. The highlight query adds to C's; Wye's copy, in
    # queries/objc/, drops a pattern that needs #has-ancestor?, which Wye does not have.
    "tree-sitter-objc": (
        "tree-sitter-grammars/tree-sitter-objc", "181a81b8f23a2d593e7ab4259981f50122909fda",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    # F# source files (fsharp) and signature files, .fsi (fsharp_signature). A scanner header
    # is shared by the two.
    "tree-sitter-fsharp": (
        "ionide/tree-sitter-fsharp", "2e040feeae1044d9b763b592d83f829de5b4ec82",
        ["LICENSE", "common/scanner.h", "queries/highlights.scm"]
        + [f"{sub}/{f}" for sub in ("fsharp", "fsharp_signature")
           for f in ["src/parser.c", "src/scanner.c"] + HEADERS],
    ),
    # v0.25.0.
    "tree-sitter-julia": (
        "tree-sitter/tree-sitter-julia", "e0f9dcd180fdcfcfa8d79a3531e11d99e79321d3",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-nim": (
        "alaviss/tree-sitter-nim", "ac72ba30d16edf0be021588a9301ede4accd6cf4",
        ["LICENSE.txt", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-elm": (
        "elm-tooling/tree-sitter-elm", "e1e8fea161a1e66f3997855d316be2a43e4e956f",
        ["LICENSE.md", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    # 0.6.1: Protocol Buffers.
    "tree-sitter-proto": (
        "coder3101/tree-sitter-proto", "68a898a1715f1b0fce0d21ae6d1f4e24c60fcb2c",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-ada": (
        "briot/tree-sitter-ada", "b1d2035a83c43c0c66bf249ef8188ddfd12b9ca0",
        ["LICENSE.txt", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-ini": (
        "justinmk/tree-sitter-ini", "e4018b5176132b4f3c5d6e61cea383f42288d0f5",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    # Gettext's PO files.
    "tree-sitter-po": (
        "tree-sitter-grammars/tree-sitter-po", "bd860a0f57f697162bf28e576674be9c1500db5e",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    # v0.2.0.
    "tree-sitter-diff": (
        "the-mikedavis/tree-sitter-diff", "ada384ac7bfc1307f32de474620120add29998fb",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-gitcommit": (
        "gbprod/tree-sitter-gitcommit", "55a265cf763ec15d6e2d96bb206e3f5e30d82bae",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    # CSV and TSV, two grammars of the same repository, without queries.
    "tree-sitter-csv": (
        "tree-sitter-grammars/tree-sitter-csv", "f6bf6e35eb0b95fbadea4bb39cb9709507fcb181",
        ["LICENSE"] + [f"{sub}/{f}" for sub in ("csv", "tsv") for f in ["src/parser.c"] + HEADERS],
    ),
    "tree-sitter-java": (
        "tree-sitter/tree-sitter-java", "e10607b45ff745f5f876bfa3e94fbcc6b44bdc11",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    "tree-sitter-kotlin": (
        "fwcd/tree-sitter-kotlin", "d6af96d2e23ef0a8ff5ab512864378cf08fba311",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    # v0.25.0.
    "tree-sitter-c-sharp": (
        "tree-sitter/tree-sitter-c-sharp", "3db5b2b504ca9d7d2122d7b6867427960285e30b",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    # Prolog, ISO and SWI-Prolog's syntax, without queries.
    "tree-sitter-prolog": (
        "Rukiza/tree-sitter-prolog", "c246cf2bf36590a3cb4de380205376d3c46208e8",
        ["LICENSE.md", "src/parser.c"] + HEADERS[:1],
    ),
    # v2.1.4, at the commit of the release branch made from it: the master branch does not
    # hold the generated parser. The scanner includes its tables as headers. Wye's queries are
    # its own, in queries/perl/: upstream's highlights are written for Neovim's captures.
    "tree-sitter-perl": (
        "tree-sitter-perl/tree-sitter-perl", "4324d1a3cd07a9e234484a26bdf977061830b62c",
        ["LICENSE", "src/parser.c", "src/scanner.c", "src/bsearch.h"]
        + [f"src/tsp_{h}.h" for h in ("intuit_keywords", "intuit_more", "intuit_readline",
                                      "keywords", "quote_closer", "unicode")] + HEADERS,
    ),
    # After v0.26.15.
    "tree-sitter-scala": (
        "tree-sitter/tree-sitter-scala", "f1a92e8da826ef8125bc20bd89cecd284d467195",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    # Generated with an older tree-sitter (ABI 13), which the runtime still reads.
    "tree-sitter-graphql": (
        "bkegley/tree-sitter-graphql", "5e66e961eee421786bdda8495ed1db045e06b5fe",
        ["LICENSE", "src/parser.c", "queries/graphql/highlights.scm"] + HEADERS[:1],
    ),
    # HCL, and Terraform's files with it: the repository's terraform dialect is the same grammar
    # under another name. No queries upstream; Wye's are in queries/hcl/.
    "tree-sitter-hcl": (
        "tree-sitter-grammars/tree-sitter-hcl", "64ad62785d442eb4d45df3a1764962dafd5bc98b",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # After v0.7.1.
    "tree-sitter-openscad": (
        "openscad/tree-sitter-openscad", "27329e1905a346131d6beb6e2a32fed8cd7e2816",
        ["LICENSE", "src/parser.c", "queries/highlights.scm"] + HEADERS,
    ),
    # 0.7.4, at the tag 0.7.4-with-generated-files: the main branch does not hold the
    # generated parser, this tag does, and npm has nothing newer than 0.7.1.
    "tree-sitter-swift": (
        "alex-pinkus/tree-sitter-swift", "82bb3a533e0801fd2bbaa11dc49676e10bf41948",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm"] + HEADERS,
    ),
    # The PIO assembly of the RP2040 and RP2350 (Raspberry Pi Pico), as pioasm reads it.
    "tree-sitter-pio": (
        "nmetschke/tree-sitter-pio", "0049414f3a0d1e72b063328ef743ebd1463114fa",
        ["LICENSE", "src/parser.c", "src/scanner.c", "queries/highlights.scm",
         "queries/injections.scm"] + HEADERS,
    ),
    # 0.1.0: the files of ISO 10303-21, which STEP models (.step, .stp) and IFC buildings
    # (.ifc) are both written in. Wye's queries are its own, in queries/step/.
    "tree-sitter-ifc": (
        "NepomukWolf/tree-sitter-ifc", "168e01eba32896cfbdacea38fdb068343d43073c",
        ["LICENSE", "src/parser.c"] + HEADERS,
    ),
    # After v0.3.0, regenerated for ABI 15. The upstream highlight query matches long lists of
    # builtins with #match? and #is-not? local; Wye's queries are its own, in queries/nix/.
    "tree-sitter-nix": (
        "nix-community/tree-sitter-nix", "527c06cdd967fd5ad89204057ce9c1b1839b7645",
        ["LICENSE", "src/parser.c", "src/scanner.c"] + HEADERS,
    ),
    # After v0.8.0: tree-sitter's own query language, the .scm files. The upstream highlight query
    # is written for another editor (#lua-match?); Wye's queries are its own, in queries/query/.
    "tree-sitter-query": (
        "tree-sitter-grammars/tree-sitter-query", "8e9e223812ff30854fbc912adbec696ba5f0e023",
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
