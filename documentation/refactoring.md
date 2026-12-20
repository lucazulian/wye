# Python refactoring, inspections and templates

Wye has tools of its own for Python, modelled on PyCharm's, that need no language server: they
read the file's syntax tree (tree-sitter) and the project's other `.py` files. A language
server, when there is one, still offers its own problems, fixes and renames beside them.

- **Refactorings**: Extract Method, Change Signature and Move.
- **Inspections**: problems found as you type, shown with the language server's, with quick
  fixes in Code Actions.
- **Live templates**: abbreviations such as `main` or `iter` expanded with Tab, inserted by name,
  or put around a selection.
- **Postfix templates**: `items.if`, `x.print`, `name.isnone` in the completion list.

## Keys and menus

| Keys | Menu | Action | What it does |
| --- | --- | --- | --- |
| Cmd+Alt+M | Edit > Refactor > Extract Method…, editor context menu | `extract-method` | Turns the selection into a function |
| Cmd+F6 | Edit > Refactor > Change Signature…, editor context menu | `change-signature` | Changes the parameters of the function under the cursor and every call |
| F6 | Edit > Refactor > Move…, editor context menu | `move-definition` | Moves the top-level function or class under the cursor to another module |
| Cmd+. | Edit > Code Actions…, editor context menu | `code-actions` | Lists the fixes of the problems under the cursor, Wye's and the server's |
| F8, Shift+F8 | Go | `next-problem`, `previous-problem` | Goes to the next or previous problem, inspections included |
| Tab | Edit > Templates > Expand Template | `expand-template` | Expands the template whose abbreviation is before the cursor |
| Cmd+J | Edit > Templates > Insert Template… | `insert-template` | Lists the templates that fit at the cursor and inserts the one chosen |
| Cmd+Alt+J | Edit > Templates > Surround With…, editor context menu | `surround-with-template` | Puts the selected lines inside a template |

"Cmd" is Control outside macOS. The keys are PyCharm's on macOS, except Cmd+Alt+M, which is
also the review's comment key: in a review tab that one wins. The refactorings and Code Actions
for Wye's fixes are enabled in Python files only; the templates in any text.

## Extract Method

Select whole statements, or one whole expression, and press Cmd+Alt+M. The picker asks for the
function's name (`extracted` to start with); Enter makes the change in one undo step.

- The parameters are the names the selection reads that were bound before it, in the order
  they are first read.
- The results are the names the selection assigns that are read after it (or again in a loop
  around it, or anywhere in the module for code at the top of a module). One result is
  returned as it is, several as a tuple: `a, b = compute(x)`.
- In a method, the new function is a method of the same class, called through `self` (or `cls`
  in a class method, which keeps `@classmethod`; a static method's is called through the
  class). It goes after the method the selection is in; a function's after that function,
  with two blank lines at the top of a module.
- A selection that awaits makes an `async def`, called with `await`.
- A name declared `global` in the function stays global in the new one.

Extract Method refuses, and says why in the status bar, when the selection returns from the
function, yields, breaks or continues a loop around it, declares names `global` or
`nonlocal`, assigns a `nonlocal` name, assigns with `:=` inside an expression, sits in a lambda
or a comprehension, or when the file has a syntax error. The name must be a Python name that
is not taken there.

## Change Signature

Put the cursor in a function (its name, its parameters or its body) and press Cmd+F6. The
picker lists, for each parameter, Rename, Default value, Move left and Remove, then Add a
parameter…; the first row shows the signature as it now stands and reviews the change.

- Add a parameter asks `name` or `name=default`. Without a default, it then asks the value
  every existing call passes for it.
- A default value given to a parameter is written in the definition; the calls are left as
  they are.
- Removing a parameter removes its argument from every call; moving one reorders the
  positional arguments; renaming one renames its keyword arguments and its uses in the body.

The calls found are those through the function's name in its own module, through every
`from module import name` (with `as` too) and `import module` + `module.name` in the project,
and for a method, `self.name(...)` inside its class and `Class.name(...)` (with the instance
as the first argument). Then the change is shown before it is made, as below.

Calls it cannot change safely are listed as "left as it is", each with its file, line and
reason, and not touched: a call that passes `*args` or `**kwargs`, one with more positional
arguments than the parameters take, one with a keyword the function does not take, and
`something.name(...)` on an object whose class Wye cannot tell, which may or may not call this
method.

## Move

Put the cursor in a function or class at the top of a module and press F6. The picker asks for
the module to move it to, as a `.py` path in the project (it starts with the file's own folder):
an existing module, or a new file that is made.

- The definition, with its decorators, goes to the end of the destination; the imports it needs come with it (a relative import becomes absolute).
- Every `from source import name` in the project imports it from the destination instead; a
  statement that imports other names too is split. `source.name` through `import source`
  becomes `destination.name`, with an `import destination` added.
- If the source module still uses the name, it imports it from the destination.
- When the two modules would then import each other, the change says so.

Move refuses when the destination already defines the name (unless it is the import of it from
the source), when it is the same module, or when either file has a syntax error.

### Reviewing a change

Change Signature and Move change several files. Before anything is changed, the picker lists
every edit: the line as it will read, with its file and line on the right, then what was left
as it is. Enter on the first row, "Make the change", makes every edit; Escape makes none. The
edits are made as a language server's rename is: in the open documents, unsaved, shown
together in a Changes tab, and undone in one step by Undo in any of them. Save All writes them.
A file changed since the list was shown makes the whole change refused.

## Inspections

Wye checks every open Python file as it changes, and shows what it finds as problems, beside the
language server's: underlined in the text, marked in the scroll bar, in the message under the
cursor, and reached with F8. Each message ends with `[wye NAME]`, so it is told apart from the
server's. Cmd+. on a problem offers its fixes.

| Name | Finds | Fixes |
| --- | --- | --- |
| `unused-import` | An import at the top of a module whose name is never used, nor written in a string (as in `__all__`). Not in a package's `__init__.py`, inside `try` or `if`, or on a line with `noqa` | Remove unused import |
| `unused-variable` | A local variable assigned and never read; not a name that starts with `_` | Remove the assignment (keeping the value when it calls something), Rename to `_` |
| `unreachable-code` | Statements after `return`, `raise`, `break` or `continue` in the same block | Remove unreachable code |
| `redeclared` | A function or class defined again in the same scope without being used in between | Remove the earlier definition |
| `mutable-default` | A list, dict or set (a literal, a comprehension, or `list()`, `dict()`, `set()`, `bytearray()`) as a parameter's default | Replace with `None`, with `if x is None: x = ...` at the top of the body |
| `none-comparison` | `x == None`, `x != None` | Replace with `is` / `is not` |
| `shadowed-builtin` | A name bound that hides a built-in: `list = ...`, `def f(id):` | Rename to `list_` in its scope |
| `undefined-name` | A name read that nothing binds and is not a built-in (an error) | |

`undefined-name` stays silent in a file that uses `from x import *`, `globals()`, `locals()`,
`vars()`, `exec`, `eval` or `__import__`, that has a syntax error, or that is Python 2; and for
names read under a `try` that catches `NameError`, `Exception` or everything, and names bound
in a class.

### Settings

```jsonc
{
    "python": {
        // Wye's own inspections, each true or false. Default: all true.
        "inspections": {
            "unused_import": true,
            "unused_variable": true,
            "unreachable_code": true,
            "redeclared": true,
            "mutable_default": true,
            "none_comparison": true,
            "shadowed_builtin": true,
            "undefined_name": true
        }
    },
    "snippets": {
        // Whether Tab expands a template's abbreviation typed before the cursor. true or
        // false. Default: true.
        "expand_with_tab": true
    }
}
```

## Live templates

Live templates are [snippets](snippets.md): Wye's own Python templates are snippets built in,
and yours are snippets in the usual files, with one key more, `"context"`. They were not made a
separate system because snippets already have everything a template needs: placeholders, mirrors,
variables, transformations and selected text.

- Typing a template's abbreviation offers it in the completion list, as snippets are offered.
- Tab right after an abbreviation expands it, as in PyCharm, when the abbreviation is a
  template's and its context holds there (`snippets.expand_with_tab`). Otherwise Tab does what
  it does without templates.
- Insert Template (Cmd+J) lists the templates that fit at the cursor, by abbreviation.
- Surround With (Cmd+Alt+J) lists the templates that use the selected text. The selection is
  widened to whole lines, its indentation taken off, and the lines are put where the template
  says `$TM_SELECTED_TEXT`, indented to match.

| Abbreviation | Context | Writes |
| --- | --- | --- |
| `main` | top of a module | `if __name__ == "__main__":` and `main()` |
| `iter` | statement | `for item in iterable:` |
| `itere` | statement | `for i, item in enumerate(iterable):` |
| `prop` | class body | a property getter |
| `props` | class body | a property getter and setter |
| `super` | expression | `super().__init__()` |
| `compl`, `compli` | expression | a list comprehension, with `if` |
| `compd`, `compdi` | expression | a dict comprehension, with `if` |
| `comps`, `compsi` | expression | a set comprehension, with `if` |
| `compg`, `compgi` | expression | a generator expression, with `if` |

Surround With: `if`, `if/else`, `while`, `try/except`, `try/finally`, `with`.

### Contexts

`"context"` is a string or a list of strings; the template is offered where any of them holds.
Without it, or with `"anywhere"`, it is offered everywhere, as snippets are.

| Context | Where |
| --- | --- |
| `statement` | Where a statement may start |
| `expression` | Inside an expression, or where one may start |
| `class` | In a class body |
| `toplevel` | At the top of a module |
| `comment` | In a comment |
| `string` | In a string |
| `surround` | Never typed: listed by Surround With only |
| `anywhere` | Everywhere |

The contexts are worked out for Python files; in other languages every context holds.

```jsonc
// <config>/snippets/python.json
{
    "Log": {
        "prefix": "log",
        "context": ["statement"],
        "body": "logger.${1|debug,info,warning|}(\"$TM_FILENAME_BASE: ${2:message}\")$0"
    },
    "Surround with timing": {
        "prefix": "timed",
        "context": "surround",
        "body": ["start = time.monotonic()", "$TM_SELECTED_TEXT", "print(time.monotonic() - start)"]
    }
}
```

### PyCharm's variables as snippets

| PyCharm | Snippet |
| --- | --- |
| `$END$` | `$0` |
| `$SELECTION$` | `$TM_SELECTED_TEXT` |
| `$NAME$` with a default | `${1:default}`, the same number again for each copy |
| `fileNameWithoutExtension()` | `$TM_FILENAME_BASE` |
| `fileName()` | `$TM_FILENAME` |
| `clipboard()` | `$CLIPBOARD` |
| `date()`, `time()` | `$CURRENT_YEAR-$CURRENT_MONTH-$CURRENT_DATE`, `$CURRENT_HOUR:$CURRENT_MINUTE` |
| `user()` | not available |
| `capitalize(NAME)` | `${1/(.*)/${1:/capitalize}/}` |
| `enum("a", "b")` | `${1\|a,b\|}` (the first option is inserted) |

## Postfix templates

After an expression and a dot, the completion list offers postfix templates for Python, with or
without a language server (their items come beside the server's). The template replaces the
expression, the dot and what was typed after it.

| Key | Writes | Where |
| --- | --- | --- |
| `.if`, `.ifn`, `.ifnn` | `if EXPR:`, `if EXPR is None:`, `if EXPR is not None:` | a whole statement |
| `.while` | `while EXPR:` | a whole statement |
| `.for`, `.enum` | `for item in EXPR:`, `for i, item in enumerate(EXPR):` | a whole statement |
| `.return`, `.assert` | `return EXPR`, `assert EXPR` | a whole statement |
| `.main` | `if __name__ == "__main__":` with `EXPR` inside | a whole statement |
| `.not` | `not EXPR` (in parentheses when it needs them) | any expression |
| `.print`, `.len`, `.str`, `.list`, `.set`, `.tuple` | `print(EXPR)`... | any expression |
| `.par` | `(EXPR)` | any expression |
| `.isnone`, `.notnone` | `EXPR is None`, `EXPR is not None` | any expression |

When several expressions end before the dot (`a + b.len` could be `b` or `a + b`), each is
offered, the shortest first, with the expression shown in the list's filter. An attribute name
is never taken alone: in `g(x).h.par` the expression is `g(x).h`.

## Limits

- The analysis is by name, not by type: a call through a variable that holds the function, a
  method called on an object whose class is not known, `getattr`, or a name made at run time is
  not followed. Change Signature lists the method calls it is unsure of; Move does not.
- Change Signature does not handle functions with a lone `*` or a `/` among their parameters;
  comments inside a rewritten argument list are lost. Comments right above a moved definition
  stay where they were.
- Move takes top-level functions and classes only, not methods or variables, and does not move
  the tests of what it moves. Imports in strings, `__all__` and `importlib` are not updated.
- The project's files are read up to 64 MB of Python and 20,000 files; a refactoring of a larger
  project is refused. Files outside the project's scan (ignored by `.gitignore`) are not
  searched for calls, except the one the cursor is in.
- Inspections run on the thread pool after each change, on files up to 4 MB, not on large
  files, shared projects' guest files, or excerpts. A module of 200 KB takes about 30 ms, one of
  1 MB about 0.4 s: until they come, the previous findings are shown where their text moved.
  Their fixes are offered only once the findings are for the text as it is. They are not in the Problems tab or the file tree's marks, which list what language
  servers found; the hover does not show them either.
- Inspections are per file: an import kept only for other modules to import counts as unused
  unless a string such as `__all__` names it, or its line says `noqa`.
- The contexts of templates are worked out for Python only.
- What was checked by a machine: unit, property and fuzz tests of the analysis, the
  refactorings, the inspections and the templates, and application tests of each action in the
  editor. Not compared by hand against PyCharm on real projects.
