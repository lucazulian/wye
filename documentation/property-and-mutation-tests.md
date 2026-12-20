# Property tests and mutation testing

Two ways of testing the tests, both written for Wye and both in the repository:

- **Property tests** check that something holds for every input, on hundreds of generated
  inputs, and shrink a failing input to a small counterexample. The framework is
  `tests/prop.h` (with `tests/prop.c`); the properties are in `tests/test_properties.c` and run
  with the unit tests.
- **Mutation testing** makes small deliberate bugs in a source file, one at a time, and checks
  that a test fails for each. A bug no test notices shows a behaviour that nothing pins down.
  The tool is `tools/mutate.py`.

## Running them

```sh
make test                                     # the properties run with every unit test run
build/debug/wye_tests _prop_                  # only the properties
build/debug/wye_tests rope_                   # the rope's examples and properties together
make properties                               # every property with 20 times its cases
make properties PROP_SCALE=200                # ...or 200 times, for a long run

make mutate SRC=src/text/rope.c FILTER=rope_
make mutate SRC=src/base/json.c FILTER=json MUTATE_ARGS="--function 'json_write_*' --jobs 4"
python3 tools/mutate.py src/text/diff.c --filter diff --diff main   # only lines changed since main
python3 tools/mutate.py src/base/utf8.c --list                      # list the mutants and stop
python3 tools/mutate.py --help
```

`make properties` runs on `build/sanopt` (optimised, ASan and UBSan). `make mutate` uses its
own build folder, `build/mutate`, configured the same way the first time; that first build
takes as long as a `make sanopt`.

## Property tests

### Writing one

```c
#include "prop.h"

PROP(rope_prop_slice_matches_substring, 200) {
    Str text = prop_utf8(p, 400);
    u32 a = prop_u32(p, (u32)text.len), b = prop_range_u32(p, a, (u32)text.len);
    prop_note(p, "slice %u..%u of \"%.*s\"", a, b, STR_ARG(text));
    Rope rope = rope_from_str(text);
    Rope slice = rope_slice(&rope, a, b);
    PROP_CHECK_STR(rope_to_str(&slice, prop_arena(p)), str_sub(text, a, b));
    rope_free(&slice);
    rope_free(&rope);
}
```

`PROP(name, cases)` registers an ordinary unit test, so the runner's filter finds it by name;
start the name with the area and put `_prop_` in it. The body gets `Prop *p`. `PROP_CHECK`,
`PROP_CHECK_EQ` and `PROP_CHECK_STR` record a failure and carry on, as `CHECK` does, so the
cleanup at the end still runs; `prop_failed(p)` says whether a check already failed.

| Generator | Gives | Simplest value |
| --- | --- | --- |
| `prop_u64(p, max)`, `prop_u32(p, max)` | An integer in `[0, max]`, often 0, 1, `max` or a small number | 0 |
| `prop_range_u32(p, lo, hi)` | An integer in `[lo, hi]` | `lo` |
| `prop_i64(p, lo, hi)` | A signed integer in `[lo, hi]` | the one closest to 0 |
| `prop_bool(p)`, `prop_chance(p, percent)` | A boolean; true about `percent`% of the time | false |
| `prop_pick(p, n)`, `prop_weighted(p, weights, n)` | An index, uniform or weighted | 0 (list the simplest first) |
| `prop_f64(p)` | A finite double: small integers, fractions, extremes, any bit pattern | 0.0 |
| `prop_more(p, &count, average, max)` | Whether a list goes on; call before each element | stop |
| `prop_bytes(p, max_len)` | Any bytes | empty |
| `prop_ascii(p, max_len)` | Printable ASCII, newline and tab | empty |
| `prop_from(p, alphabet, max_len)` | Bytes taken from `alphabet` | empty |
| `prop_utf8(p, max_len)` | Valid UTF-8: ASCII, newlines, 2, 3 and 4-byte characters | empty |
| `prop_codepoint(p)` | A Unicode scalar value, never a surrogate | `a` |
| `prop_lines(p, max_lines, max_line)` | Lines, mostly from a small vocabulary, so that diffs find matches | empty |
| `prop_one_of(p, options, n)` | One of the given strings | the first |

Strings live in the property's arena, `prop_arena(p)`, which is emptied between cases.
Generated sizes start small and grow over the run: the first cases are near empty, and the
largest come from half way through.

| Helper | What it does |
| --- | --- |
| `prop_assume(p, cond)` | Drops the case when `cond` is false; it is not counted. A property that drops more than ten cases for each one it keeps gives up and fails |
| `prop_note(p, fmt, ...)` | Text printed with the counterexample: what the case did, step by step |
| `prop_label(p, "name")` | Counts the cases with this label; `WYE_PROP_VERBOSE=1` prints the share of each, to show that the generators reach the interesting cases |
| `prop_case(p)` | The case number, from 0 |

### How it shrinks

Generators do not call the random generator directly. Each draw is recorded as a number, and
each generator turns a smaller number into a simpler value. To shrink, the runner edits the
recorded numbers and runs the property again on them: it removes runs of 8, 4, 2 and 1
numbers (which removes list elements), sets runs to zero, lowers each number by bisection,
swaps neighbours that are out of order, and moves value from one number to the next. It keeps
an edit when the property still fails and the sequence got simpler (shorter, or smaller at the
first difference). It stops when no edit helps, or after 5000 runs. So every generator built
from the ones above shrinks, with no shrinker to write.

### When one fails

```
FAIL buffer_prop_undo_all_and_redo_all
    counterexample:
      replica 1: edit 1..1 "a"
      replica 1: undo
    tests/test_properties.c:345: property buffer_prop_undo_all_and_redo_all failed on case 33
    (seed 8070141984817963573), shrunk 10 times: test_properties.c:355: PROP_CHECK(...)
    replay: WYE_PROP_REPLAY="1 0 0 0 1 0 1 0 1 0 0 0 1 1" wye_tests buffer_prop_undo_all_and_redo_all
    rerun:  WYE_PROP_SEED=8070141984817963573 wye_tests buffer_prop_undo_all_and_redo_all
```

The `replay` line runs only the shrunk counterexample, which is the fastest way to debug it,
in a debugger too. The `rerun` line runs the whole property again from the same seed. Runs are
reproducible without either: the default seed comes from the property's name.

### Environment variables

| Variable | Default | What it does |
| --- | --- | --- |
| `WYE_PROP_SEED` | from the name | The base seed, a number; `random` picks one and prints it |
| `WYE_PROP_SCALE` | 1 | Multiplies every property's number of cases |
| `WYE_PROP_REPLAY` | unset | A list of numbers, as printed by a failure: runs only that case |
| `WYE_PROP_VERBOSE` | unset | Prints the seed, the number of cases, discarded cases, shrinking steps and labels |
| `WYE_PROP_SHRINK` | 5000 | The most runs shrinking may spend; 0 reports the first failing case as it is |

### What is covered

| Area | Properties |
| --- | --- |
| UTF-8 | sanitizing gives valid text and keeps valid text; decoding walks the whole text, re-encodes to the same bytes, and agrees with `utf8_count` and `utf8_utf16_len` |
| Base64 | encoding then decoding gives the bytes back; decoding accepts only what encoding produces |
| Strings | `str_find` agrees with a naive search |
| JSON | written values parse back to the same values and reach a fixed point when written again; damaged text parses or fails with a message |
| Rope | any edit sequence matches a byte array; split and join restore the text; points and offsets agree, in bytes and in UTF-16 |
| Encodings | any bytes read in a single-byte encoding are written back as they were; text comes back from UTF-8 and UTF-16; any bytes decode to valid UTF-8 in every encoding, and what was read whole is written back byte for byte; the first character an encoding cannot write is where encoding stops; detection names an encoding the bytes can be read in; a document saved in any encoding, with or without a mark and with either line ending, reads back the same |
| Buffer | every operation survives the wire format; undo all gives the base text and redo all the final one; three replicas converge when operations arrive late, out of order and twice |
| Diff | the hunks rebuild the new text and are the shortest script; changed words are ordered ranges inside the lines |
| Search | ignoring case, the matches agree with a naive comparison of case-folded code points, and a regular expression of the same text finds the same ones |
| Snippets | a transformation that writes back each whole match leaves the text as it was, and replacing a letter everywhere agrees with a byte loop |
| Python refactoring | code turned into a function by Extract Method gives the same result when run by a small interpreter; a postfix template keeps the expression it was typed after; removing unused imports keeps every import that is used and leaves no name undefined |
| DEFLATE and ZIP | any bytes deflated, in stored or compressed blocks, inflate back to themselves; the entries of an archive written with any names, contents and methods read back as written |
| Documents | the paragraphs of a Word document come back as its text, in order; an archive's text lists every entry it holds |
| MCP and OAuth | any bytes put in a form come back out of it; a request written whole is parsed back to what was written and, cut short, is wanted longer; the canonical resource of an address is stable and has no fragment, query or trailing `/`; messages sent as server-sent events come out the same however the stream is cut |
| Mermaid diagrams | a chain of nodes is read and laid out one layer after another; for every kind, a diagram made of generated elements draws each of them (class, state, entity, task, slice, commit...) and every item inside the picture; any text, or a diagram damaged at random, is drawn inside its picture or refused |
| Gemini | the calls and texts of a streamed answer, with their thought signatures, are written back in the next request as they came |

The framework's own tests are in `tests/test_prop.c` (`wye_tests prop_`).

## Mutation testing

### What it does

For each source file given, `tools/mutate.py` lists the places where a small change makes a
plausible bug, then for each one: writes the mutated file under the build folder, compiles it
with the file's own command from `compile_commands.json`, relinks the test program, and runs
the tests. The source tree is never written. The mutant is:

| Outcome | Meaning |
| --- | --- |
| `killed` | A test failed, crashed, or a sanitizer reported something |
| `timeout` | The tests ran over `--timeout-factor` times the time they take without a mutant, plus 10 s; counted as killed |
| `survived` | Every test passed: the change went unnoticed |
| `invalid` | It did not compile; not counted |

The score is killed and timed out mutants over all valid ones. Each survivor is printed with
its file, line, function and change. Some survivors are equivalent mutants: changes that cannot
alter the behaviour, such as `>` to `>=` where the two sides are never equal. Mark such a line
with a comment containing `mutate: ignore` and the reason.

Before the mutants, the tests run once without any, and must pass. When the run ends, or is
interrupted with Ctrl-C, the mutated objects are deleted and rebuilt from the real sources.

### Operators

| Name | Change |
| --- | --- |
| `ror` | `<` to `<=`, `<=` to `<`, `>` to `>=`, `>=` to `>`, `==` and `!=` swapped |
| `aor` | binary `+` and `-` swapped, `*` and `/` swapped, `%` to `*` |
| `asg` | `+=` and `-=`, `*=` and `/=`, `\|=` and `&=`, `<<=` and `>>=` swapped |
| `inc` | `++` and `--` swapped |
| `lcr` | `&&` and `\|\|` swapped |
| `bit` | binary `&` and `\|` swapped, `^` to `\|`, `<<` and `>>` swapped |
| `not` | a `!` removed |
| `neg` | the condition of an `if` or a `while` negated |
| `con` | an integer constant: 0 and 1 swapped, any other n to n+1 and n-1 |
| `bool` | `true` and `false` swapped |
| `mnx` | `MIN` and `MAX` swapped |
| `del` | a statement deleted: a call, an assignment, an increment, `break`, `continue` |
| `ret` | the value of a `return` replaced by 0, `false` or `NULL` |

Only code inside function bodies is mutated. Assertions (`ASSERT`, `DASSERT`,
`static_assert`), `sizeof`, preprocessor lines, comments, strings, array sizes in declarations
and `case` labels are left alone.

### Options

| Option | What it does |
| --- | --- |
| `FILE...` | The `.c` files to mutate (built by CMake, not under `third_party/` or `build/`) |
| `--filter WORDS` | The `wye_tests` filter of the default test command |
| `--test CMD` | A test command instead of the default, run by the shell; `{build}` is the build folder. Repeatable: they run in order and the first failure kills. Example: `--test '{build}/wye_tests rope_' --test '{build}/fuzz_rope --seconds 5'` |
| `--target NAME` | What to relink; by default every `{build}/NAME` the commands run |
| `--operators LIST` | Comma-separated operators (default: all) |
| `--function GLOB` | Only inside functions matching the glob; repeatable |
| `--lines 10-20,35` | Only these lines |
| `--diff REV` | Only lines changed since a Git revision |
| `--sample N --seed S` | A random sample of N mutants |
| `--max N` | At most N mutants |
| `--jobs N` | N mutants at once, each in its own build folder (`build/mutate-2`...), each built in full the first time |
| `--build DIR` | The build folder (default `build/mutate`) |
| `--flavor sanopt\|release` | How a new build folder is configured (default `sanopt`, so a memory error a mutant causes kills it) |
| `--timeout-factor F` | The time limit, as a multiple of the tests' time without a mutant (default 5) |
| `--list`, `--show ID` | List the mutants, or print one as a diff, and stop |
| `--json PATH` | Every mutant and its outcome, as JSON |
| `--threshold P` | Exit with 1 when the score is below P percent |
| `--quiet` | Print only survivors and the summary |
| `--self-test` | The tool's own tests; also run by `ctest` when Python 3 is found |

`make mutate` passes `SRC` as the files, `FILTER` as `--filter`, and `MUTATE_ARGS` as the rest.
Runs set `WYE_PROP_SHRINK=0`, since a property that fails is enough to kill a mutant.

## Limits

- Only the test programs named in the commands are relinked. Helpers the tests start as child
  processes (`fake_lsp`, `fake_pg`...) keep the real code.
- Mutants of headers, and of code in `static inline` functions in headers, are not made.
- A mutant costs one compile, one link and one test run: about a second for a small file and
  a filtered test command, more for a large file or a broad filter. Narrow the selection with
  `--function`, `--lines`, `--diff` or `--sample`.
- Equivalent mutants are not detected; they show as survivors until marked `mutate: ignore`.
- Property tests run in one process: a property that crashes (an `ASSERT`, a sanitizer report)
  stops the run before shrinking. Rerun it with the printed or default seed in a debugger.
- The tool needs Python 3.8 or later. It is not run in CI.
