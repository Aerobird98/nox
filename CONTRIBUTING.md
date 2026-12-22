# Contributing to Nox

Everything in this repository is written in English: code, comments, commit messages, documentation, issues and pull requests.

## Commits

One commit holds one logical change that builds and passes the tests on its own.
Unrelated changes go in separate commits.

### Subject line

- Imperative mood, as if completing "This commit will ...": `Add for-in loops`, not `Added for-in loops` or `Adds for-in loops`.
- Starts with a capital letter and has no trailing period.
- At most 72 characters.
- Says what changed, specifically.
  `Fix`, `Changes` or `Refactors` alone is not a subject; name the thing that was fixed or changed.
- No type prefixes (`feat:`, `fix:`) and no tags in brackets.
- Code in the subject is written as it appears in the source: `#`, `..`, `OP_LENGTH`, `nox_call`.

The usual first words are `Add`, `Fix`, `Remove`, `Rename`, `Move`, `Update`, `Use`, `Speed up` and `Bump`.
Documentation-only commits name the file: `Update README`, `Update IDEAS`.

### Version numbers

A commit that changes the version in `include/nox.h` ends its subject with the new version in parentheses:

    Add fibers: yield, fiber(fn), done(f) and for-in over fibers (v0.16.0)

A commit that does nothing but change the version is `Bump version to 0.10.0`.

What the numbers of `major.minor.patch` mean:

- While the major number is 0, the language and the C API may still change.
  The **minor** number goes up with every change a script or a host can see.
  That is something added, changed or removed in the language, the library, the command or `include/nox.h`.
  The **patch** number goes up for fixes and for work that changes nothing but speed or memory.
- From 1.0.0 on, the **major** number goes up only when a script or a host that worked may stop working.
  Additions raise the minor number and fixes the patch number.
- Changes to documentation, tests and tools alone leave the version as it is.

A commit that changes the version also adds an entry to `CHANGELOG.md`, under a heading of the new version.
An entry is one sentence of at most 30 words: what changed, said for someone who uses Nox.
Why it changed, how a bug was found and which test covers it go into the body of the commit.
A change to `include/nox.h` is described in `docs/api.md` too; `make test` checks that every name of the header is there.

### Body

The body is optional for small, self-explanatory changes.
When present:

- A blank line separates it from the subject.
- Lines wrap at 72 characters.
- It explains what changed and why, not how the diff reads.
  For a fix, say what went wrong and when.
- Lists use `- ` bullets with a hanging indent.
- Trailers (`Co-Authored-By:` and the like) come last, after a blank line.

Example:

    Read test files as UTF-8 on every platform

    The runner used the locale's encoding, which is cp1252 on Windows, so the new string test (with non-ASCII text) failed to decode there.

### Pull requests and merges

- Branch from `master`; one topic per pull request.
- The pull request title follows the subject line rules above.
- Pull requests are merged with a merge commit, keeping GitHub's default message (`Merge pull request #N from ...` with the title as the body).
- CI must be green before merging.

## Code style

- C99.
  The public header must also stay usable from C++.
- Formatting is defined by `.clang-format` (Google base, 4 spaces, no tabs, no column limit).
  Run `clang-format` on the files you touch.
- Public API names, declared in `include/nox.h`, are `nox_snake_case` for functions, `NoxCamelCase` for types and `NOX_UPPER_CASE` for macros.
- Internal symbols shared between source files are `noxCamelCase`.
  Anything else is `static`.
  The library exports no unprefixed symbol.
- Comments say why, not what, and are full sentences.
- A comment describes the code as it is, never what it was.
- The comment at the top of a file is at most 8 lines.
  Its first sentence says what the file is.
- A data format is described once, where the data is declared.

## Tests

- Every language feature and every fixed bug gets a test in `tests/`, in the directory of the feature it belongs to.
  Expected output is written as `// Expect: ...` comments in the `.nox` file.
- C API changes are covered in `tests/api/api_test.c`.
- What the compiler emits is pinned down in `tests/unit/unit_test.c`.
  A change to the bytecode of a piece of code shows up there.
  The test is updated when the new listing is the intended one.
- Each built-in module is a file of its own, `src/lib_<name>.c`, with one public function `nox_open_<name>` that builds and registers it.
- A module uses the public API (`include/nox.h`) wherever that costs no speed.
  It uses the inside of the VM (`src/lib.h`, `src/vm.h`) only where a measurement shows it is faster or the public API cannot do the job.
  The comment at the top of the file says which internals it uses and why.
  `lib_gc.c` is on the public API alone and shows how an application writes its own module.
  `lib_math.c` is too, except for the state of `math.random`, which measured 7% faster inside the VM.
- Measure with `valgrind --tool=callgrind` and compare the instruction counts: wall time is too noisy for differences this small.
  `python3 tools/bench.py --count` does it for the benchmarks, and CI's `bench` job compares a pull request with its base so.
  A benchmark that runs more than 3% more instructions fails it.
  It may still go in when the pull request says why that is worth it and the owner merges it as it is.
- A function added to a library gives the number of arguments it takes in its table entry (`nox_set_arity` for one pushed by hand).
  So a wrong count is an `arity` error and not a quiet nil.
- Tests can also expect failures with `// Expect runtime error: ...` and `// Expect syntax error: ...`.
- Nox code is written the one way `nox -f` writes it, in scripts and in the `nox` blocks of documents.
  `python3 tools/format.py` does it, and `make test` checks it.
- `make test` must pass.
  `make sanitize`, `make msan` and `make stress` must pass for changes to the VM, the compiler or the garbage collector.
  [Inside Nox](docs/internals.md#the-checks) says what each check is.
- Separate VMs share nothing, so `src/` has no mutable global or static data.
  It calls no C function that keeps its result in a buffer of its own (`localtime`, `gmtime`, `strerror`, `strtok`).
  It calls none that reads numbers by the locale (`strtod`, `atof`, `printf` of a double: use `src/number.h`).
  `make tsan` must pass.
- A change to the C API keeps `make api-fuzz` passing, and a new function of the API is taught to `fuzz/api.c`.
  A new built-in function with a law to keep (an inverse, an order) gets a property in `fuzz/properties.nox`.
- `make analyze` (Clang's static analyzer and cppcheck) must pass.
  A finding that is wrong is silenced where it is, with a comment that says why, not for the whole project.
- A survivor of the weekly mutation run (`make mutation`) in code you touch is worth a test, unless the change it makes does not matter.
- A condition that holds whatever a script or a host does is written down as `NOX_ASSERT(condition)` (`src/common.h`).
  It is checked in the test builds and costs nothing in a release build.
  A new instruction with an unusual effect on the stack is taught to `noxVerifyStack` in `src/debug.c` as well.
- `make fuzz` must pass for changes to the lexer, the compiler or the VM.
  A script it finds goes into `tests/fuzz/`, cut down to what matters, in the commit that fixes it.
  New syntax or a new built-in name goes into `fuzz/nox.dict` too, so that the fuzzers try it.
- `docs/grammar.md` is the grammar the fuzzers make scripts from: a change to the syntax changes it in the same commit, and `make grammar` must pass.
- An optimization of the compiler is left out when `NOX_NO_OPTIMIZE` is 1 (`src/common.h`), and `make differential` must pass.
  The builds with and without it, NaN boxing or a tagged union, and 64 or 32 bits must print the same.
  `make metamorphic` checks that what must not change a script's output (a collection, a block) does not.
- The files of `src/` are also compiled as one (`make single`), so a `static` name or a macro of one file must not clash with another's.
- A new keyword, built-in function or module is added to the three grammars in `editors/` as well.
- The sources are C99 that is also valid C++98: `make cxx` must pass.
  No designated initializers, no compound literals, and every `void *` conversion is written out.
- The collector is incremental.
  So code that stores a reference into an object that already exists calls `noxBarrier` or `noxBarrierObject` from `src/memory.h` for the value it stores.
  An object it has just allocated needs none.
  `noxWriteValueArray` and `noxMapSet` do it themselves.
  `make stress` finds a store that forgot, provided a test in `tests/gc` exercises it.
- Lists, maps and parked fibers are marked a piece at a time.
  Code may move references toward the front inside one: removing from a list, reversing it, closing the gaps of a map.
  Or it may swap them wholesale, as a fiber that has run does.
  Such code sets the `scanned` field back to 0, which `noxListReordered` does for a list.
- An allocation cannot fail where it is made (see "Running out of memory" in `src/memory.c`).
  So code that may need a lot of memory at once asks first, at a point where it can still raise an error.
  It calls `noxCanAllocate` before building a string, `noxValueArrayRoom` before `noxWriteValueArray` on a list, and `noxMapRoom` before `noxMapSet`.
  On false it raises an error of kind `memory`.
  Add what the new code does to the script in `tests/api/oom_test.c`.

## Documentation

Nine rules keep the pages short and in order.
`python3 tools/docs.py` checks what can be counted of them, and `make test` runs it.

1. **A fact has one home.**
   It is written in one place, and every other page links to it.
   The table below names the homes.
2. **A page has one reader and one kind.**
   A tutorial teaches step by step, a guide solves one task, a reference is tables to look things up in, and an explanation says why.
   The first sentence of a page says who it is for and what it gives.
3. **A new thing gets a slot.**
   A new function, option or command is a new row of a reference table.
   If no table fits, it gets a section with a heading of its own.
   A paragraph that is there does not grow.
4. **A page tells the present.**
   What changed goes into `CHANGELOG.md`, and why it changed into the commit message.
5. **The budgets are counted.**
   A sentence has at most 25 words, a paragraph 5 sentences and a table cell 25 words.
   `README.md` has at most 800 words of prose, any other page 1500.
   A line holds one whole sentence.
6. **A program writes or checks what it can.**
   `tools/check_api_docs.py` holds `docs/api.md` to the header, `tools/stdlib_docs.py` gives the editor `docs/stdlib.md`, and `tools/tutorial.py` runs the tutorial.
7. **Comments are short.**
   [Code style](#code-style) has their rules.
8. **A changelog entry is one sentence.**
   [Version numbers](#version-numbers) has its rules.
9. **Plain words.**
   The common technical word wins over a turn of phrase.
   One thing has one name on every page.
   A heading holds the word a reader would search for.

`docs/language.md`, `docs/grammar.md` and `IDEAS.md` keep their own voice, after *Crafting Interpreters*.
The rules above do not count them.

### Where a fact lives

| Fact | Its home | Elsewhere |
| --- | --- | --- |
| What the language does | `docs/language.md`, `docs/grammar.md` | A link. |
| A built-in function or module | `docs/stdlib.md` | The editor reads it from there. |
| A name of the C API | Its comment in `include/nox.h` | One row in `docs/api.md`. |
| How the API is used together | `docs/embedding.md` | A link. |
| An option of the `nox` command | The table of `docs/cli.md`, which `make test` holds to `nox --help` | What it does is in `docs/tools.md`. |
| A make target or build option | `docs/building.md` | A link. |
| A test or check of Nox itself | `docs/internals.md` | Which must pass for which change is on this page. |
| How to work on Nox itself | This page | A link. |
| What changed in a version | `CHANGELOG.md` | Nowhere. |
| Why it was written so | The commit message | Nowhere. |

A change updates the home of what it changes in the same pull request.

### The check

`tools/docs.txt` lists what each page is still allowed over the budgets.
A page may only get better: the check fails when a count is over its allowance.
It also fails when a count is under it, until `python3 tools/docs.py --write` lowers the allowance.
A page that is not listed has no allowance, so a new page keeps every budget.

| Command | Does |
| --- | --- |
| `python3 tools/docs.py` | Checks every page and every link between them. |
| `python3 tools/docs.py --list PAGE` | Prints each finding of one page with its line. |
| `python3 tools/docs.py --reflow PAGE` | Breaks the lines of one page anew, a sentence a line. |
| `python3 tools/docs.py --write` | Writes `tools/docs.txt` from the pages as they are. |

### The tutorial

`docs/tutorial.md` shows the scripts of `examples/tutorial` and what they print.
`tools/tutorial.py` (in `make test`) fails when the two differ.
A change that changes what a step prints updates both.
