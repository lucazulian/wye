#!/usr/bin/env python3
"""Mutation testing for Wye's C sources.

Makes small deliberate bugs (mutants) in one or more source files, one at a time, rebuilds the
tests with each and runs them. A mutant the tests notice (a failure, a crash, a sanitizer report,
a hang) is killed; one they do not notice has survived, and shows a behaviour no test pins down.

    python3 tools/mutate.py src/text/rope.c --filter rope_
    python3 tools/mutate.py src/base/json.c --filter json --function 'json_write_*'
    python3 tools/mutate.py src/text/diff.c --filter diff --diff main --jobs 4
    python3 tools/mutate.py src/base/utf8.c --list
    python3 tools/mutate.py --self-test

The source tree is never written. Mutants are written under the build folder (default
build/mutate, configured like the sanopt preset: optimised, ASan and UBSan, headless) and compiled
with the file's own command from compile_commands.json into its object file; ninja then relinks
only what depends on it. At the end the mutated objects are deleted and rebuilt from the real
sources, so the build folder is left as it was.

Lines containing `mutate: ignore` are not mutated (for mutants known to be equivalent: say why in
the same comment). Assertions (ASSERT, DASSERT, static_assert), sizeof, preprocessor lines and
code outside function bodies are not mutated either.
"""

import argparse
import concurrent.futures
import fnmatch
import json
import os
import re
import shlex
import shutil
import signal
import subprocess
import sys
import threading
import time
import unittest
from dataclasses import dataclass, field, asdict
from typing import Dict, List, Optional, Tuple

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# --- Tokenizer ------------------------------------------------------------------------------

PUNCTUATORS = sorted(
    """<<= >>= ... -> ++ -- << >> <= >= == != && || += -= *= /= %= &= ^= |= ## [ ] ( ) { } . &
    * + - ~ ! / % < > ^ | ? : ; = , #""".split(),
    key=len,
    reverse=True,
)


@dataclass
class Token:
    kind: str  # ident, number, string, char, punct
    text: str
    start: int  # byte offset in the source
    line: int  # 1-based


def tokenize(src: str) -> List[Token]:
    """C tokens outside comments and preprocessor lines, with their offsets."""
    toks: List[Token] = []
    i, n, line = 0, len(src), 1
    at_line_start = True
    while i < n:
        c = src[i]
        if c == "\n":
            line += 1
            i += 1
            at_line_start = True
            continue
        if c in " \t\r\f\v":
            i += 1
            continue
        if c == "\\" and i + 1 < n and src[i + 1] == "\n":
            i += 2
            line += 1
            continue
        if src.startswith("//", i):
            while i < n and src[i] != "\n":
                # A comment may be continued by a backslash too.
                if src[i] == "\\" and i + 1 < n and src[i + 1] == "\n":
                    i += 1
                    line += 1
                i += 1
            continue
        if src.startswith("/*", i):
            end = src.find("*/", i + 2)
            end = n if end < 0 else end + 2
            line += src.count("\n", i, end)
            i = end
            continue
        if c == "#" and at_line_start:
            # A preprocessor line, with its continuations and comments.
            while i < n and src[i] != "\n":
                if src[i] == "\\" and i + 1 < n and src[i + 1] == "\n":
                    i += 2
                    line += 1
                    continue
                if src.startswith("/*", i):
                    end = src.find("*/", i + 2)
                    end = n if end < 0 else end + 2
                    line += src.count("\n", i, end)
                    i = end
                    continue
                i += 1
            continue
        at_line_start = False
        if c.isalpha() or c == "_":
            j = i + 1
            while j < n and (src[j].isalnum() or src[j] == "_"):
                j += 1
            # String and character prefixes: u8"", L'', U"", u"".
            if j < n and src[j] in "\"'" and src[i:j] in ("u8", "u", "U", "L"):
                i0 = i
                i = j
                kind, j = _quoted(src, i)
                line += src.count("\n", i0, j)
                toks.append(Token(kind, src[i0:j], i0, line))
                i = j
                continue
            toks.append(Token("ident", src[i:j], i, line))
            i = j
            continue
        if c.isdigit() or (c == "." and i + 1 < n and src[i + 1].isdigit()):
            j = i + 1
            hexadecimal = src.startswith(("0x", "0X"), i)
            while j < n:
                ch = src[j]
                if ch.isalnum() or ch in "._'":
                    j += 1
                elif ch in "+-" and (src[j - 1] in "pP" or
                                     (src[j - 1] in "eE" and not hexadecimal)):
                    j += 1  # an exponent's sign
                else:
                    break
            toks.append(Token("number", src[i:j], i, line))
            i = j
            continue
        if c in "\"'":
            kind, j = _quoted(src, i)
            toks.append(Token(kind, src[i:j], i, line))
            line += src.count("\n", i, j)
            i = j
            continue
        for p in PUNCTUATORS:
            if src.startswith(p, i):
                toks.append(Token("punct", p, i, line))
                i += len(p)
                break
        else:
            toks.append(Token("punct", c, i, line))  # stray character; kept as is
            i += 1
    return toks


def _quoted(src: str, i: int) -> Tuple[str, int]:
    quote = src[i]
    j = i + 1
    while j < len(src) and src[j] != quote and src[j] != "\n":
        j += 2 if src[j] == "\\" else 1
    return ("string" if quote == '"' else "char"), min(j + 1, len(src))


# --- Scopes ---------------------------------------------------------------------------------

SKIP_CALLS = {"ASSERT", "DASSERT", "UNUSED", "static_assert", "_Static_assert", "sizeof",
              "_Alignof", "alignof", "offsetof", "ARRAY_LEN", "STR_ARG", "S"}


@dataclass
class Scope:
    function: List[Optional[str]]  # per token: name of the enclosing function, or None
    skipped: List[bool]  # per token: inside an assertion, sizeof...


def match_brackets(toks: List[Token]) -> Dict[int, int]:
    pairs, stack = {}, []
    for k, t in enumerate(toks):
        if t.kind != "punct":
            continue
        if t.text in "([{":
            stack.append(k)
        elif t.text in ")]}" and stack:
            o = stack.pop()
            pairs[o] = k
            pairs[k] = o
    return pairs


def scopes(toks: List[Token], pairs: Dict[int, int]) -> Scope:
    function: List[Optional[str]] = [None] * len(toks)
    skipped = [False] * len(toks)
    k = 0
    while k < len(toks):
        t = toks[k]
        # A function body: `name ( ... ) {` at file scope.
        if t.kind == "punct" and t.text == "{" and k in pairs and k > 0 and \
                toks[k - 1].text == ")" and (k - 1) in pairs:
            open_paren = pairs[k - 1]
            name = toks[open_paren - 1].text if open_paren > 0 and \
                toks[open_paren - 1].kind == "ident" else None
            if name:
                close = pairs[k]
                for m in range(k + 1, close):
                    function[m] = name
                k = close + 1
                continue
        if t.kind == "punct" and t.text in "({[" and k in pairs:
            k = pairs[k] + 1  # file-scope initialisers and declarations: not code
            continue
        k += 1
    for k, t in enumerate(toks):
        if t.kind == "ident" and t.text in SKIP_CALLS and k + 1 < len(toks) and \
                toks[k + 1].text == "(" and (k + 1) in pairs:
            for m in range(k, pairs[k + 1] + 1):
                skipped[m] = True
    return Scope(function, skipped)


# --- Mutation operators ---------------------------------------------------------------------

OPERATORS = {
    "ror": "relational operator: < <= > >= == != moved to a neighbour",
    "aor": "arithmetic operator: + - * / % swapped",
    "asg": "compound assignment: += -= *= /= |= &= swapped",
    "inc": "increment and decrement swapped",
    "lcr": "logical connector: && and || swapped",
    "bit": "bitwise operator: & | ^ << >> swapped",
    "not": "logical not removed",
    "neg": "condition of an if or while negated",
    "con": "integer constant changed: 0 and 1 swapped, n to n+1 and n-1",
    "bool": "true and false swapped",
    "mnx": "MIN and MAX swapped",
    "del": "a statement deleted (call, assignment, increment, break, continue)",
    "ret": "a return value replaced by 0 (functions returning a number, a pointer or a bool)",
}

REPLACE = {
    "ror": {"<": ["<="], "<=": ["<"], ">": [">="], ">=": [">"], "==": ["!="], "!=": ["=="]},
    "aor": {"+": ["-"], "-": ["+"], "*": ["/"], "/": ["*"], "%": ["*"]},
    "asg": {"+=": ["-="], "-=": ["+="], "*=": ["/="], "/=": ["*="], "|=": ["&="], "&=": ["|="],
            "<<=": [">>="], ">>=": ["<<="]},
    "inc": {"++": ["--"], "--": ["++"]},
    "lcr": {"&&": ["||"], "||": ["&&"]},
    "bit": {"&": ["|"], "|": ["&"], "^": ["|"], "<<": [">>"], ">>": ["<<"]},
    "bool": {"true": ["false"], "false": ["true"]},
    "mnx": {"MIN": ["MAX"], "MAX": ["MIN"]},
}

BINARY_ONLY = {"+", "-", "*", "&", "/", "%", "|", "^", "<<", ">>"}
TYPE_WORDS = {"const", "static", "struct", "enum", "union", "unsigned", "signed", "int", "char",
              "long", "short", "float", "double", "void", "bool", "volatile", "register",
              "extern", "inline", "typedef", "_Atomic", "_Bool", "u8", "u16", "u32", "u64", "i8",
              "i16", "i32", "i64", "usize", "f32", "f64", "size_t"}
STATEMENT_FOLLOW = {"(", "=", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "<<=", ">>=", "++",
                    "--", "->", ".", "["}
RETURN_ZERO_TYPES = {"bool", "int", "u8", "u16", "u32", "u64", "i8", "i16", "i32", "i64", "usize",
                     "size_t", "f32", "f64", "char", "long", "unsigned", "double", "float"}


@dataclass
class Mutant:
    id: int
    file: str  # relative to the repository
    line: int
    function: str
    operator: str
    start: int  # byte range replaced in the source
    end: int
    original: str
    replacement: str
    source_line: str = ""
    status: str = "pending"  # killed, survived, timeout, invalid, skipped
    detail: str = ""
    seconds: float = 0.0

    def describe(self) -> str:
        orig = " ".join(self.original.split())
        repl = " ".join(self.replacement.split())
        if len(orig) > 60:
            orig = orig[:57] + "..."
        if len(repl) > 60:
            repl = repl[:57] + "..."
        return f"{self.operator}: `{orig}` -> `{repl}`"


def _is_operand_end(t: Token) -> bool:
    return t.kind in ("ident", "number", "string", "char") or t.text in (")", "]", "++", "--")


def _int_value(text: str) -> Optional[Tuple[int, str, int]]:
    m = re.fullmatch(r"(0[xX][0-9a-fA-F]+|[0-9]+)([uUlL]*)", text)
    if not m:
        return None
    digits, suffix = m.group(1), m.group(2)
    if digits.lower().startswith("0x"):
        return int(digits, 16), suffix, 16
    if len(digits) > 1 and digits.startswith("0"):
        return None  # octal: rare, and easy to get wrong
    return int(digits), suffix, 10


def _fmt_int(v: int, suffix: str, base: int) -> str:
    return (hex(v) if base == 16 else str(v)) + suffix


def _function_return_types(toks: List[Token], pairs: Dict[int, int]) -> Dict[str, List[str]]:
    """The words before each function definition's name: its return type, roughly."""
    out: Dict[str, List[str]] = {}
    for k, t in enumerate(toks):
        if t.text == "{" and k > 0 and toks[k - 1].text == ")" and (k - 1) in pairs:
            o = pairs[k - 1]
            if o > 0 and toks[o - 1].kind == "ident":
                words, m = [], o - 2
                while m >= 0 and (toks[m].kind == "ident" or toks[m].text == "*"):
                    words.insert(0, toks[m].text)
                    m -= 1
                out[toks[o - 1].text] = words
    return out


def find_mutants(src: str, rel: str, operators: List[str]) -> List[Mutant]:
    toks = tokenize(src)
    pairs = match_brackets(toks)
    scope = scopes(toks, pairs)
    lines = src.split("\n")
    rtypes = _function_return_types(toks, pairs)
    out: List[Mutant] = []

    def ignored(t: Token) -> bool:
        return "mutate: ignore" in lines[t.line - 1]

    def add(op: str, k: int, start: int, end: int, repl: str):
        t = toks[k]
        out.append(Mutant(0, rel, t.line, scope.function[k] or "", op, start, end,
                          src[start:end], repl, lines[t.line - 1].strip()))

    for k, t in enumerate(toks):
        fn = scope.function[k]
        if fn is None or scope.skipped[k] or ignored(t):
            continue
        prev = toks[k - 1] if k > 0 else None
        nxt = toks[k + 1] if k + 1 < len(toks) else None
        for op in operators:
            table = REPLACE.get(op)
            if table and t.text in table and t.kind in ("punct", "ident"):
                if t.text in BINARY_ONLY and not (prev and _is_operand_end(prev)):
                    continue  # unary minus, a dereference, an address-of
                if t.text == "*" and _pointer_star(toks, k):
                    continue  # a declaration or a cast, not a product
                if op == "ror" and t.text in ("<", ">") and prev and prev.text == "#":
                    continue
                for r in table[t.text]:
                    add(op, k, t.start, t.start + len(t.text), r)
            if op == "not" and t.text == "!" and nxt is not None:
                add(op, k, t.start, t.start + 1, "")
            if op == "con" and t.kind == "number":
                parsed = _int_value(t.text)
                if parsed is None or (prev and prev.text == "[" and _declares_array(toks, k - 1)):
                    continue  # array sizes give equivalent or non-compiling mutants
                if prev and prev.text == "case":
                    continue  # duplicate case labels do not compile
                v, suffix, base = parsed
                cands = [1] if v == 0 else [0] if v == 1 else [v + 1, v - 1]
                for c in cands:
                    add(op, k, t.start, t.start + len(t.text), _fmt_int(c, suffix, base))
            if op == "neg" and t.kind == "ident" and t.text in ("if", "while") and \
                    nxt is not None and nxt.text == "(" and (k + 1) in pairs:
                close = pairs[k + 1]
                inner_start = toks[k + 2].start if k + 2 < close else None
                if inner_start is None:
                    continue
                inner = src[inner_start:toks[close].start]
                add(op, k, inner_start, toks[close].start, "!(" + inner + ")")
            if op == "del" and _statement_start(toks, k):
                end = _statement_end(toks, pairs, k)
                if end is not None and not scope.skipped[k]:
                    add(op, k, t.start, toks[end].start + 1, ";")
            if op == "ret" and t.text == "return" and nxt is not None and nxt.text != ";":
                words = rtypes.get(fn, [])
                pointer = "*" in words
                if not pointer and not (set(words) & RETURN_ZERO_TYPES):
                    continue
                end = _statement_end(toks, pairs, k)
                if end is None:
                    continue
                expr = src[nxt.start:toks[end].start]
                if expr.strip() in ("0", "NULL", "false", "0.0"):
                    continue
                zero = "NULL" if pointer else "false" if "bool" in words else "0"
                add(op, k, nxt.start, toks[end].start, zero)
    # Equal edits at the same place are one mutant.
    seen, unique = set(), []
    for m in out:
        key = (m.start, m.end, m.replacement)
        if key not in seen:
            seen.add(key)
            unique.append(m)
    unique.sort(key=lambda m: (m.start, m.operator, m.replacement))
    for i, m in enumerate(unique):
        m.id = i + 1
    return unique


def _statement_start(toks: List[Token], k: int) -> bool:
    t = toks[k]
    if k == 0:
        return False
    prev = toks[k - 1]
    if prev.text not in (";", "{", "}", ")", "else", ":"):
        return False
    if prev.text == ")":
        return False  # the body of an if or a for without braces: deleting it changes little
    if prev.text == ":":
        # After a case or default label, not in a ternary.
        m = k - 2
        while m >= 0 and toks[m].text not in (";", "{", "}", "?", "case", "default"):
            m -= 1
        if m < 0 or toks[m].text not in ("case", "default"):
            return False
    if t.kind == "ident" and t.text in ("break", "continue"):
        return k + 1 < len(toks) and toks[k + 1].text == ";"
    if t.kind != "ident" or t.text in TYPE_WORDS or t.text in (
            "return", "if", "for", "while", "do", "switch", "case", "default", "goto", "else"):
        return False
    nxt = toks[k + 1] if k + 1 < len(toks) else None
    return nxt is not None and nxt.text in STATEMENT_FOLLOW


def _pointer_star(toks: List[Token], k: int) -> bool:
    nxt = toks[k + 1] if k + 1 < len(toks) else None
    if nxt is not None and nxt.text in (")", "*", "const"):
        return True  # (Foo *)x, Foo **p, Foo *const p
    before = toks[k - 2] if k >= 2 else None
    # `Type *name` at the start of a statement, or after const, struct...
    return before is not None and (before.text in (";", "{", "}") or before.text in TYPE_WORDS)


def _declares_array(toks: List[Token], bracket: int) -> bool:
    # `Type name[N]`: an identifier before the name, or a star.
    return bracket >= 2 and toks[bracket - 1].kind == "ident" and \
        (toks[bracket - 2].kind == "ident" or toks[bracket - 2].text == "*")


def _statement_end(toks: List[Token], pairs: Dict[int, int], k: int) -> Optional[int]:
    m = k
    while m < len(toks):
        t = toks[m]
        if t.text in ("(", "[", "{") and m in pairs:
            m = pairs[m] + 1
            continue
        if t.text in (")", "]", "}"):
            return None
        if t.text == ";":
            return m
        m += 1
    return None


def apply(src: str, m: Mutant) -> str:
    return src[:m.start] + m.replacement + src[m.end:]


# --- Selection ------------------------------------------------------------------------------

def changed_lines(base: str, rel: str) -> set:
    out = subprocess.run(["git", "diff", "-U0", base, "--", rel], cwd=ROOT, capture_output=True,
                         text=True, check=True).stdout
    lines = set()
    for hunk in re.finditer(r"^@@ -\S+ \+(\d+)(?:,(\d+))? @@", out, re.M):
        start, count = int(hunk.group(1)), int(hunk.group(2) or 1)
        lines.update(range(start, start + count))
    return lines


def parse_lines(spec: str) -> set:
    lines = set()
    for part in spec.split(","):
        a, _, b = part.partition("-")
        lines.update(range(int(a), int(b or a) + 1))
    return lines


# --- Building and running -------------------------------------------------------------------

class Failure(Exception):
    pass


def run(cmd, cwd, timeout=None, env=None, shell=False) -> Tuple[int, str, float, bool]:
    """Runs a command in its own process group; returns (code, output, seconds, timed_out)."""
    t0 = time.monotonic()
    proc = subprocess.Popen(cmd, cwd=cwd, env=env, shell=shell, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, start_new_session=True)
    try:
        out, _ = proc.communicate(timeout=timeout)
        return proc.returncode, out.decode("utf-8", "replace"), time.monotonic() - t0, False
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        out, _ = proc.communicate()
        return -9, out.decode("utf-8", "replace"), time.monotonic() - t0, True


@dataclass
class Worker:
    build: str
    commands: List[str]
    targets: List[str]
    compile_entries: Dict[str, List[dict]]  # absolute source path -> compile commands
    timeouts: List[float] = field(default_factory=list)
    relink_commands: List[str] = field(default_factory=list)

    def plan_relink(self, paths: List[str]):
        """The archive and link commands that put a mutated object into the targets.

        ninja cannot do this itself: it compares each object with the time stored in its deps
        log, so an object compiled behind its back is rebuilt from the real source. The commands
        are run by hand instead, and ninja rebuilds the real objects when the run ends."""
        objects = [os.path.relpath(o, self.build) for p in paths for o in self.objects(p)]
        plan: List[str] = []
        for target in self.targets:
            code, out, _, _ = run(["ninja", "-C", self.build, "-t", "commands", target], ROOT)
            if code != 0:
                raise Failure(f"ninja -t commands {target} failed:\n{out[-2000:]}")
            cmds = [c for c in out.splitlines() if c.strip()]
            if not cmds:
                raise Failure(f"no commands for target {target}")
            for c in cmds[:-1]:
                words = c.split()
                if any(o in words for o in objects) and re.search(r"\.a\b", c) and \
                        " -c " not in c and c not in plan:
                    plan.append(c)  # the static library holding the object
            plan.append(cmds[-1])  # the target's own link
        self.relink_commands = plan

    def relink(self):
        for c in self.relink_commands:
            code, out, _, timed_out = run(c, self.build, timeout=600, shell=True)
            if code != 0 or timed_out:
                raise Failure("relinking failed:\n" + out[-4000:])

    def ninja(self, timeout=None):
        code, out, _, timed_out = run(["ninja", "-C", self.build] + self.targets, ROOT,
                                      timeout=timeout)
        if code != 0 or timed_out:
            raise Failure("ninja failed:\n" + out[-4000:])

    def compile(self, path: str, mutant_path: str) -> Tuple[bool, str]:
        for entry in self.compile_entries[path]:
            args = entry.get("arguments") or shlex.split(entry["command"])
            args = [mutant_path if a == path or a == entry["file"] else a for a in args]
            # Includes relative to the file still resolve from its own folder.
            args.insert(1, "-iquote" + os.path.dirname(path))
            code, out, _, timed_out = run(args, entry["directory"], timeout=300)
            if code != 0 or timed_out:
                return False, out
        return True, ""

    def objects(self, path: str) -> List[str]:
        return [os.path.join(e["directory"], e["output"]) if "output" in e else _output_of(e)
                for e in self.compile_entries[path]]

    def restore(self, paths: List[str]):
        for path in paths:
            for obj in self.objects(path):
                if os.path.exists(obj):
                    os.remove(obj)
        self.ninja()

    def binaries_mtime(self) -> float:
        times = []
        for t in self.targets:
            p = os.path.join(self.build, t)
            if os.path.exists(p):
                times.append(os.path.getmtime(p))
        return max(times) if times else 0.0

    def test(self, env) -> Tuple[str, str, float]:
        total = 0.0
        for cmd, limit in zip(self.commands, self.timeouts):
            code, out, secs, timed_out = run(cmd.replace("{build}", self.build), ROOT,
                                             timeout=limit, env=env, shell=True)
            total += secs
            if timed_out:
                return "timeout", f"`{cmd}` ran over {limit:.0f} s", total
            if code != 0:
                return "killed", f"`{cmd}`: {_why(code, out)}", total
        return "survived", "", total


def _output_of(entry: dict) -> str:
    args = entry.get("arguments") or shlex.split(entry["command"])
    out = args[args.index("-o") + 1]
    return os.path.join(entry["directory"], out)


def _why(code: int, out: str) -> str:
    for pattern in (r"ERROR: AddressSanitizer: [\w-]+", r"runtime error: .*", r"FAIL +\S+",
                    r"Assertion failed.*", r"ASSERT.*failed.*"):
        m = re.search(pattern, out)
        if m:
            return m.group(0)[:120]
    return f"exit {code}" if code >= 0 else f"signal {-code}"


def configure(build: str, preset_like: str):
    if os.path.exists(os.path.join(build, "build.ninja")):
        return
    sanitize = {"sanopt": "address,undefined", "release": ""}[preset_like]
    cmd = ["cmake", "-S", ROOT, "-B", build, "-G", "Ninja", "-DCMAKE_BUILD_TYPE=RelWithDebInfo",
           "-DWYE_APP=OFF", f"-DWYE_SANITIZE={sanitize}"]
    code, out, _, _ = run(cmd, ROOT)
    if code != 0:
        raise Failure("cmake failed:\n" + out[-4000:])


def load_compile_entries(build: str, files: List[str]) -> Dict[str, List[dict]]:
    with open(os.path.join(build, "compile_commands.json")) as f:
        db = json.load(f)
    out: Dict[str, List[dict]] = {}
    for path in files:
        entries = [e for e in db if os.path.realpath(e["file"]) == os.path.realpath(path)]
        if not entries:
            raise Failure(f"{os.path.relpath(path, ROOT)} has no compile command in {build}: "
                          "only .c files built by CMake can be mutated")
        out[path] = entries
    return out


# --- Reporting ------------------------------------------------------------------------------

def summary(mutants: List[Mutant]) -> Tuple[str, float]:
    by_op: Dict[str, Dict[str, int]] = {}
    for m in mutants:
        by_op.setdefault(m.operator, {}).setdefault(m.status, 0)
        by_op[m.operator][m.status] += 1
    statuses = ["killed", "timeout", "survived", "invalid"]
    lines = [f"{'operator':10}" + "".join(f"{s:>10}" for s in statuses) + f"{'score':>8}"]
    tot = {s: 0 for s in statuses}
    for op in sorted(by_op):
        row = by_op[op]
        for s in statuses:
            tot[s] += row.get(s, 0)
        lines.append(f"{op:10}" + "".join(f"{row.get(s, 0):>10}" for s in statuses) +
                     f"{_score(row):>8}")
    lines.append(f"{'total':10}" + "".join(f"{tot[s]:>10}" for s in statuses) +
                 f"{_score(tot):>8}")
    detected = tot["killed"] + tot["timeout"]
    score = 100.0 * detected / (detected + tot["survived"]) if detected + tot["survived"] else 100.0
    return "\n".join(lines), score


def _score(row: Dict[str, int]) -> str:
    detected = row.get("killed", 0) + row.get("timeout", 0)
    total = detected + row.get("survived", 0)
    return f"{100.0 * detected / total:.1f}%" if total else "-"


def diff_of(src: str, m: Mutant) -> str:
    mutated = apply(src, m)
    a, b = src.split("\n"), mutated.split("\n")
    first = m.line - 1
    extra = len(b) - len(a)
    old = a[first:first + 1 + max(0, m.original.count("\n"))]
    new = b[first:first + 1 + max(0, m.original.count("\n") + extra)]
    return "\n".join(["- " + x for x in old] + ["+ " + x for x in new])


# --- Main -----------------------------------------------------------------------------------

def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter,
                                 epilog="Operators:\n" + "\n".join(
                                     f"  {k:5} {v}" for k, v in OPERATORS.items()))
    ap.add_argument("files", nargs="*", help="source files to mutate (.c, under src/)")
    ap.add_argument("--filter", default="",
                    help="wye_tests filter for the default test command")
    ap.add_argument("--test", action="append", default=[], metavar="CMD",
                    help="a test command (shell; {build} is the build folder); repeatable, run "
                         "in order, the first failure kills; default: {build}/wye_tests FILTER")
    ap.add_argument("--target", action="append", default=[],
                    help="ninja targets to relink (default: every {build}/NAME the commands run)")
    ap.add_argument("--operators", default=",".join(OPERATORS),
                    help="comma-separated operators (default: all)")
    ap.add_argument("--function", action="append", default=[], metavar="GLOB",
                    help="only mutate inside functions matching GLOB; repeatable")
    ap.add_argument("--lines", help="only these lines, as 10-20,35")
    ap.add_argument("--diff", metavar="REV", help="only lines changed since REV (git diff)")
    ap.add_argument("--max", type=int, default=0, help="at most N mutants (after --sample)")
    ap.add_argument("--sample", type=int, default=0, help="a random sample of N mutants")
    ap.add_argument("--seed", type=int, default=1, help="seed of --sample")
    ap.add_argument("--jobs", "-j", type=int, default=1,
                    help="mutants tested at once; each job has its own build folder "
                         "(BUILD-2, BUILD-3...), built in full the first time")
    ap.add_argument("--build", default=os.path.join(ROOT, "build", "mutate"),
                    help="build folder (default build/mutate)")
    ap.add_argument("--flavor", choices=["sanopt", "release"], default="sanopt",
                    help="how a new build folder is configured (default sanopt: ASan+UBSan, so "
                         "memory errors a mutant causes kill it)")
    ap.add_argument("--timeout-factor", type=float, default=5.0,
                    help="a mutant's tests time out at FACTOR times the baseline, plus 10 s")
    ap.add_argument("--list", action="store_true", help="list the mutants and stop")
    ap.add_argument("--show", type=int, metavar="ID", help="print one mutant as a diff and stop")
    ap.add_argument("--json", metavar="PATH", help="write every mutant and its outcome as JSON")
    ap.add_argument("--threshold", type=float, default=0.0,
                    help="exit 1 when the score (percent) is below this")
    ap.add_argument("--quiet", "-q", action="store_true", help="no line per mutant")
    ap.add_argument("--self-test", action="store_true", help="run this tool's own tests")
    args = ap.parse_args(argv)

    if args.self_test:
        suite = unittest.defaultTestLoader.loadTestsFromTestCase(SelfTest)
        ok = unittest.TextTestRunner(verbosity=1).run(suite).wasSuccessful()
        return 0 if ok else 1
    if not args.files:
        ap.error("name at least one source file")

    operators = [o.strip() for o in args.operators.split(",") if o.strip()]
    for o in operators:
        if o not in OPERATORS:
            ap.error(f"unknown operator {o}; known: {', '.join(OPERATORS)}")

    sources: Dict[str, str] = {}
    mutants: List[Mutant] = []
    for f in args.files:
        path = os.path.realpath(os.path.join(ROOT, f) if not os.path.isabs(f) else f)
        rel = os.path.relpath(path, ROOT)
        if rel.startswith("third_party") or rel.startswith("build"):
            ap.error(f"{rel}: generated or vendored code is not mutated")
        with open(path, encoding="utf-8") as fh:
            sources[path] = fh.read()
        found = find_mutants(sources[path], rel, operators)
        if args.function:
            found = [m for m in found if any(fnmatch.fnmatch(m.function, g)
                                             for g in args.function)]
        if args.lines:
            wanted = parse_lines(args.lines)
            found = [m for m in found if m.line in wanted]
        if args.diff:
            wanted = changed_lines(args.diff, rel)
            found = [m for m in found if m.line in wanted]
        mutants.extend(found)
    if args.sample and args.sample < len(mutants):
        import random
        rng = random.Random(args.seed)
        mutants = sorted(rng.sample(mutants, args.sample), key=lambda m: (m.file, m.start))
    if args.max:
        mutants = mutants[:args.max]
    for i, m in enumerate(mutants):
        m.id = i + 1

    by_rel = {os.path.relpath(p, ROOT): p for p in sources}
    if args.show is not None:
        for m in mutants:
            if m.id == args.show:
                print(f"#{m.id} {m.file}:{m.line} in {m.function}: {m.describe()}")
                print(diff_of(sources[by_rel[m.file]], m))
                return 0
        print(f"no mutant {args.show}", file=sys.stderr)
        return 1
    if args.list:
        for m in mutants:
            print(f"#{m.id:<4} {m.file}:{m.line:<5} {m.function:28} {m.describe()}")
        print(f"{len(mutants)} mutants")
        return 0
    if not mutants:
        print("no mutants for this selection")
        return 0

    commands = args.test or ["{build}/wye_tests " + shlex.quote(args.filter)
                             if args.filter else "{build}/wye_tests"]
    targets = args.target or sorted({m.group(1) for c in commands
                                     for m in re.finditer(r"\{build\}/([\w.-]+)", c)})
    if not targets:
        ap.error("no ninja target: give --target or run programs as {build}/NAME")

    build = os.path.abspath(args.build)
    builds = [build] + [f"{build}-{j}" for j in range(2, max(1, args.jobs) + 1)]
    env = dict(os.environ)
    env.setdefault("WYE_PROP_SHRINK", "0")  # a failing property is enough; no need to shrink it

    workers: List[Worker] = []
    try:
        for b in builds:
            print(f"== building {os.path.relpath(b, ROOT)} ({', '.join(targets)})", flush=True)
            configure(b, args.flavor)
            w = Worker(b, commands, targets, {})
            # Start from objects built from the real sources, whatever an earlier run left.
            w.ninja()
            w.compile_entries = load_compile_entries(b, list(sources))
            w.restore(list(sources))
            w.plan_relink(list(sources))
            workers.append(w)
        print("== baseline", flush=True)
        limits = []
        for cmd in commands:
            code, out, secs, _ = run(cmd.replace("{build}", workers[0].build), ROOT, env=env,
                                     shell=True)
            if code != 0:
                raise Failure(f"`{cmd}` fails without any mutant ({_why(code, out)}); "
                              "fix the tests first")
            limits.append(secs * args.timeout_factor + 10)
        for w in workers:
            w.timeouts = limits
        print(f"== {len(mutants)} mutants, {len(workers)} job(s), tests: "
              f"{'; '.join(commands)}", flush=True)
        run_all(mutants, workers, sources, by_rel, env, args.quiet)
    except Failure as e:
        print(f"mutate: {e}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("\nmutate: interrupted; restoring the build", file=sys.stderr)
    finally:
        for w in workers:
            try:
                w.restore(list(sources))
            except Failure as e:
                print(f"mutate: could not restore {w.build}: {e}", file=sys.stderr)
        for b in builds:
            shutil.rmtree(os.path.join(b, "mutants"), ignore_errors=True)

    done = [m for m in mutants if m.status != "pending"]
    table, score = summary(done)
    survivors = [m for m in done if m.status == "survived"]
    if survivors:
        print("\nSurvived (no test noticed these changes):")
        for m in survivors:
            print(f"  #{m.id} {m.file}:{m.line} in {m.function}: {m.describe()}")
            print("      " + m.source_line)
    print("\n" + table)
    print(f"\nmutation score: {score:.1f}% of {len(done) - sum(m.status == 'invalid' for m in done)}"
          f" valid mutants ({sum(m.status == 'invalid' for m in done)} did not compile)")
    if args.json:
        with open(args.json, "w") as f:
            json.dump({"score": score, "commands": commands,
                       "mutants": [asdict(m) for m in mutants]}, f, indent=1)
    return 1 if score < args.threshold else 0


def run_all(mutants, workers, sources, by_rel, env, quiet):
    lock = threading.Lock()
    queue = list(mutants)
    total = len(mutants)
    counter = [0]

    def one(w: Worker, m: Mutant):
        path = by_rel[m.file]
        mdir = os.path.join(w.build, "mutants")
        os.makedirs(mdir, exist_ok=True)
        mpath = os.path.join(mdir, f"m{m.id}_{os.path.basename(path)}")
        text = f'#line 1 "{path}"\n' + apply(sources[path], m)
        with open(mpath, "w", encoding="utf-8") as f:
            f.write(text)
        t0 = time.monotonic()
        ok, out = w.compile(path, mpath)
        if not ok:
            m.status, m.detail = "invalid", _first_error(out)
        else:
            before = w.binaries_mtime()
            w.relink()
            if w.binaries_mtime() == before:
                raise Failure("the targets were not relinked after a mutant")
            m.status, m.detail, _ = w.test(env)
        m.seconds = time.monotonic() - t0
        os.remove(mpath)
        with lock:
            counter[0] += 1
            if not quiet or m.status == "survived":
                mark = {"killed": "killed  ", "timeout": "timeout ", "survived": "SURVIVED",
                        "invalid": "invalid "}[m.status]
                print(f"[{counter[0]}/{total}] {mark} #{m.id} {m.file}:{m.line} "
                      f"{m.function}: {m.describe()}"
                      + (f"  ({m.detail})" if m.detail and m.status != "survived" else ""),
                      flush=True)

    def loop(w: Worker):
        while True:
            with lock:
                if not queue:
                    return
                m = queue.pop(0)
            one(w, m)

    if len(workers) == 1:
        loop(workers[0])
        return
    with concurrent.futures.ThreadPoolExecutor(len(workers)) as pool:
        for f in [pool.submit(loop, w) for w in workers]:
            f.result()


def _first_error(out: str) -> str:
    for line in out.splitlines():
        if "error:" in line:
            return line.split("error:", 1)[1].strip()[:100]
    return "did not compile"


# --- Self-test ------------------------------------------------------------------------------

SAMPLE = r'''
#include "x.h"
#define TWICE(x) ((x) + (x))
static const int k_table[] = {1, 2, 3};
// a comment with a < b
static int clamp(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi && hi != 0) return hi;
    ASSERT(lo <= hi);
    const char *s = "a < b";
    char c = '<';
    int *ptr = &v;
    total += *ptr - 1;
    count++;
    use(s, c, sizeof(int) * 2);
    for (int i = 0; i < 4; i++) { if (!ready) { break; } }
    return MIN(v, 10);
}
bool ok(void) { return true; }
'''


class SelfTest(unittest.TestCase):
    def mutants(self, ops):
        return find_mutants(SAMPLE, "sample.c", ops)

    def test_tokenizer_skips_comments_strings_and_preprocessor(self):
        toks = tokenize(SAMPLE)
        texts = [t.text for t in toks]
        self.assertNotIn("include", texts)
        self.assertNotIn("TWICE", texts)
        self.assertIn('"a < b"', texts)
        self.assertIn("'<'", texts)
        self.assertEqual(sum(t.text == "<" for t in toks), 2)  # v < lo, i < 4

    def test_relational_mutants_only_in_code(self):
        ms = self.mutants(["ror"])
        origs = sorted((m.original, m.replacement) for m in ms)
        self.assertIn(("<", "<="), origs)
        self.assertIn((">", ">="), origs)
        self.assertIn(("!=", "=="), origs)
        # Nothing from the assertion, the string, the comment or the include.
        self.assertFalse(any(m.line == 9 for m in ms))
        self.assertTrue(all(m.function == "clamp" for m in ms))

    def test_unary_operators_are_left_alone(self):
        ms = self.mutants(["aor", "bit"])
        lines = {(m.line, m.original) for m in ms}
        self.assertNotIn((12, "*"), lines)  # int *ptr
        self.assertNotIn((12, "&"), lines)  # &v
        self.assertIn((13, "-"), lines)  # *ptr - 1
        self.assertFalse(any(m.line == 15 and m.original == "*" for m in ms))  # inside sizeof

    def test_constants_booleans_min_max(self):
        ms = self.mutants(["con", "bool", "mnx"])
        got = {(m.line, m.original, m.replacement) for m in ms}
        self.assertIn((13, "1", "0"), got)
        self.assertIn((16, "4", "5"), got)
        self.assertIn((16, "4", "3"), got)
        self.assertIn((17, "MIN", "MAX"), got)
        self.assertIn((19, "true", "false"), got)
        self.assertFalse(any(m.line == 4 for m in ms))  # file-scope table

    def test_statement_deletion_and_negation(self):
        ms = self.mutants(["del", "neg", "not", "inc", "asg", "ret"])
        got = {(m.operator, m.line) for m in ms}
        self.assertIn(("del", 13), got)  # total += ...
        self.assertIn(("del", 14), got)  # count++
        self.assertIn(("del", 15), got)  # use(...)
        self.assertIn(("del", 16), got)  # break
        self.assertIn(("neg", 7), got)
        self.assertIn(("not", 16), got)
        self.assertIn(("inc", 14), got)
        self.assertIn(("asg", 13), got)
        self.assertIn(("ret", 7), got)
        neg = next(m for m in ms if m.operator == "neg" and m.line == 7)
        self.assertIn("if (!(v < lo))", apply(SAMPLE, neg))
        ret = next(m for m in ms if m.operator == "ret" and m.line == 17)
        self.assertIn("return 0;", apply(SAMPLE, ret))

    def test_every_mutant_changes_the_source_once(self):
        ms = self.mutants(list(OPERATORS))
        self.assertEqual(len({(m.start, m.end, m.replacement) for m in ms}), len(ms))
        for m in ms:
            self.assertNotEqual(apply(SAMPLE, m), SAMPLE)
        self.assertEqual([m.id for m in ms], list(range(1, len(ms) + 1)))

    def test_ignore_marker(self):
        src = SAMPLE.replace("count++;", "count++; // mutate: ignore, counted twice elsewhere")
        ms = find_mutants(src, "sample.c", list(OPERATORS))
        self.assertFalse(any(m.line == 14 for m in ms))

    def test_real_sources_tokenize(self):
        # Every source file of the repository tokenizes with balanced brackets.
        for folder, _, names in os.walk(os.path.join(ROOT, "src")):
            for name in names:
                if not name.endswith(".c"):
                    continue
                with open(os.path.join(folder, name), encoding="utf-8") as f:
                    src = f.read()
                toks = tokenize(src)
                pairs = match_brackets(toks)
                opens = sum(1 for t in toks if t.kind == "punct" and t.text in "([{")
                self.assertEqual(sum(1 for k in pairs if toks[k].text in "([{"), opens, name)
                find_mutants(src, name, list(OPERATORS))

    def test_score(self):
        ms = [Mutant(i, "f", 1, "g", "ror", 0, 0, "", "", status=s)
              for i, s in enumerate(["killed", "killed", "survived", "timeout", "invalid"])]
        _, score = summary(ms)
        self.assertAlmostEqual(score, 75.0)


if __name__ == "__main__":
    sys.exit(main())
