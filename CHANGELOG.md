# Changelog

What changed in each version of Nox, newest first. A version is the one in
`include/nox.h`; what its three numbers mean is in
[CONTRIBUTING.md](CONTRIBUTING.md#version-numbers). Every commit that changes
the version adds its line here.

## 0.119.1 (2026-12-31)

- The formatter puts no space before a comma or a bracket that follows a string of 120 or more letters.

## 0.119.0 (2026-12-28)

- A class can have a field it inherits start as something else, `hp = 30;`; the call that makes an object does not ask for it then.
- `_` may be declared as often as it is needed, as in `for [_, _, z] in cells`.

## 0.118.0 (2026-12-28)

- `list.first(list, fits)` gives the first item that a function holds for, and `list.least` and `list.most` the item for which a function gives the smallest or the greatest value.
- `math.clamp` gives the low end where there is no room between the two, so a place in an empty list comes out as 0.
- `nox_check_type` checks that an argument of a C function is of a type, any there is.

## 0.117.0 (2026-12-28)

- After each key the language server needs a tenth of the time in a large program, since it looks into names only when the editor asks.
- A file in a folder of a program is checked with the `main.nox` above it, so its imports are found however it was opened.
- A call of what an application's module gives is no longer told as unknown when the editor knows that module by its name only.
- The editor colors a function in a variable and a class of another module as what they are.
- `n`, `s`, `o` and `c` typed in an editor's console move the script for the editor too; before, it went on showing the line that was left.
- In the debugger `print name` shows the whole value and a logpoint its whole line; a value beside others is cut at a whole character.
- `nox_debug_show` gives a value in string form as a debugger shows it, 200 bytes at most.
- Nothing joins the name of a type after `is`: `x is "list" .. "s"` is an error.
- A class that inherits from what is not there is told as one mistake.

## 0.116.1 (2026-12-28)

- Two nested block comments right after each other are read; before, the second was an error.
- `nox -c` checks a large program with a seventh less work.

## 0.116.0 (2026-12-28)

- A name after a dot or an arrow is looked for first where it was the last time, so the scripts of a large game take 7% less time.
- A class holds the functions it inherits.
- A name in quotes after `is` is the name of a type and is checked before the program runs; a name in a variable is compared, `type(x) == name`.
- `nox_set_parent` and `nox_get_parent` are gone, since classes do what the parents of maps were for, and `nox_get_class` gives the class of an object.

## 0.115.0 (2026-12-28)

- `io.write` and `io.append` leave a file alone when what they are to write is not a string; before, `io.write(path, 5)` emptied it.
- `print`, `str` and `json.encode` stop when a text is too long, where lists held in many places could keep them going for ever.
- `read` gives a line whole, however long; before, it was cut after 1,023 bytes.
- What a library function finds wrong with an argument names it, `Bad argument #1 to 'time.utc' (time out of range)`, and is of the kind `argument`; the kind `value` is gone.
- C functions say the same with `nox_error_argument`, and `nox_check_string` gives `NULL` for what is not a string, as its documentation says.
- `string.find`, `replace` and `in` search a long string about 8 times as fast.

## 0.114.2 (2026-12-28)

- An error that gives the right form gives it at its end, `...; write 'same(a, b)'`, and only where no slip can have led to it.
- What cannot be assigned to, a name declared again and a constant are told in the same words everywhere.

## 0.114.1 (2026-12-28)

- One mistake in a script gives one message: what only follows from it, such as the brace of its block, is no longer told as a second.
- A class whose closing brace is missing is taken to end at the first word that cannot stand in one.

## 0.114.0 (2026-12-28)

- A function whose body is one `for` with a value in its block returns the list: `fun doubled(xs) { for x in xs { x * 2 } }`.

## 0.113.0 (2026-12-28)

- `same(a, b)` says whether two values hold the same, all the way down, as `clone` copies them.
- A list or map written out beside `==` or `!=`, on the left of `in` or as a value of a `match` is an error, since it equals no other.

## 0.112.0 (2026-12-28)

- In a call `..list` gives the elements of a list, each as an argument of its own: `path(..start, ..goal)`.

## 0.111.0 (2026-12-28)

- A class without an `init` is called with a value for each field that has no initial one: `class Vector { var x, y; }` makes `Vector(3, 4)`.
- `nox -c` counts the arguments of a call that makes an object, and the language server shows them.

## 0.110.0 (2026-12-28)

- Only the orderings chain: `a == b == c`, `a in b in c` and `not a == b` are errors that show the two readings.
- `nox -c` reports a value made and dropped, `count == 0;` or `fun double(x) { x * 2; }`.

## 0.109.0 (2026-12-28)

- Where a value is expected, an `if` or a `match` without `else` gives `nil` when no branch is taken: `return if place != nil { place.name };`.

## 0.108.0 (2026-12-28)

- A loop takes a condition in its head: `for foe in foes if foe.life > 0 {` runs the body for the elements it holds for.
- The `else` of a loop with a condition runs when that held for no element.
- A `for` expression filters the same way, `for n in list if n > 2 { n }`, no longer with an `if` without `else` in its body.

## 0.107.0 (2026-12-28)

- Brackets on the left take a list apart everywhere: `var [x, y] = cell;`, `[x, y] = cell;`, `for i, [x, y] in cells` and `fun inside([x, y])`.
- `var x, y = cell;` and `return x, y;` are errors that name the form with brackets.
- The editors' parameter names leave out default values and go past parentheses in them.

## 0.106.0 (2026-12-28)

- An assignment is a statement, not a value: `if a = 2 {` and `greet(name = "Ada")` are syntax errors that say so.
- A `for` expression goes through something: its forms with a condition and with `break`, which only an assignment inside a value made useful, are gone.
- In the REPL and in the debug console the last semicolon of any statement may be left out.

## 0.105.0 (2026-12-28)

- A map that starts with `=` takes a variable by its name alone: `[= x, y, z = 0]` is `[x = x, y = y, z = 0]`; renaming in an editor keeps the key.
- `for [x, y] in cells` unpacks each element into the names, in the statement and in the expression.

## 0.104.2 (2026-12-28)

- An error raised in a script that the module loader runs ends the import right there, as it ends a call of a C function.
- Inside, finding an interned string, asking the loader for a source and the answers to a watch are written once.

## 0.104.1 (2026-12-28)

- Code nested very deep compiles within 1 MB of the C stack; it needed up to 4 MB, which a program on Windows does not have, and crashed there.

## 0.104.0 (2026-12-28)

- `serial.decode` takes a third argument, `older`: with it true, an object is read too that was written when its class had other fields.

## 0.103.5 (2026-12-25)

- The prompt completes `clone` and the modules `json`, `serial` and `debug`, and the editors color them; `tools/check_words.py` finds a word missing from any such list.
- Inside, what was said several times is said once: the parse rules hold the instruction of each operator, and an operator on two numbers is one macro.

## 0.103.4 (2026-12-24)

- One function compiles every assignment, to a variable, an index or a field; the keys of the line editor are a table.

## 0.103.3 (2026-12-24)

- The wrong number of arguments is told in one way everywhere, also of a function without a name; the compiler's look ahead is in `src/ahead.c`.

## 0.103.2 (2026-12-24)

- Resuming a fiber takes less work; `src/vm.c` is shorter, with the errors and the indexing in `src/error.c` and `src/index.c`.

## 0.103.1 (2026-12-23)

- A check no longer takes the comma of a loop with a value (`for k, v in m { v }`) for one between arguments or between what a module returns, and warns of neither.

## 0.103.0 (2026-12-23)

- A parameter may have a default value (`fun greet(name, greeting = "Hello")`), which it takes when a call leaves its argument out.
- The default is an expression worked out at each such call, with the parameters before it in scope; parameters that have one come last.
- A call with too few or too many arguments is still an error (`Expect 1 to 2 arguments to 'greet' but got 0`), and a check reports it.

## 0.102.0 (2026-12-23)

- A check reports `value->name()` where nothing of the program has a `name`: no class, map, assigned field or built-in type.
- The names a check learns stay with the VM, so a program's scripts checked one after another, the main one first, are held to all of them.

## 0.101.4 (2026-12-21)

- The line editor writes only what a key changes when the input is one row in one colour: a typed letter alone, not the row again. A screen reader speaks what is written, so it read the whole row at every key. Input in several rows or with highlighted colours is drawn anew as before. `tools/test_repl.py` checks the bytes written for each key.

## 0.101.3 (2026-12-21)

- The line editor of the REPL (`cli/line.c`) says whether the input it gave last was abandoned with Ctrl+C (`lineAbandoned`), for a program that uses it and to which an empty line says something too. The REPL reads as it did.
- The prompt of the REPL is `×> ` (it was `x> `).

## 0.101.2 (2026-12-20)

- The profiler (and the coverage it gives) no longer writes into freed memory when its table of sites grows in the middle of a look at the stack. A look took the place of the table before it asked for a site, and asking may move the table; whether that went wrong was the compiler's choice, and when it did the program crashed now and then, or counted wrongly. Found in Lucerna, whose checks crashed with coverage on once a game's scripts changed a little. Where the script is now is also kept right when the table grows (an index moved to a slot could be taken for another and moved again). `tests/unit` fills the table at just that moment.

## 0.101.1 (2026-12-20)

- `serial.decode` turns down an object whose fields are not those of its class, each in its place (`serial An object of 'Name' has other fields than its class has now`). It made such an object before, from text written when the class had a field more, a field fewer or another order, and that broke every object of the class: the VM reads a field by its place, which it remembers from the last object, so after one odd object a field read on the next gave the value of its neighbour. Found in Lucerna, where a game copied before a field was removed made a new game read `false` for a list.

## 0.101.0 (2026-12-18)

- `**` and `math.exp`, `log`, `sin`, `cos`, `tan`, `asin`, `acos` and `atan` no longer call the C library, whose results differ between systems in the last bit: Nox has its own (`src/fmath.c`, after musl and fdlibm), so a program gives the same numbers on Linux, Windows, macOS and Android. `src/fmath.c` tells the compiler itself to fuse no multiply and add (which some processors offer), whatever flags an application builds it with. `exp`, `log` and `**` are the table-driven ones of musl (from Arm's optimized routines), within 1 unit in the last place of glibc's; the trigonometry is fdlibm's. `sin`, `cos` and `atan` got a little faster, `**` and `log` slightly slower (13 ns instead of 11 for `**`).

## 0.100.0 (2026-12-18)

- `serial` writes a class by its path, `module.Name` for a class a module declares (its name for a script's), and reads it back by that path among the classes the program declared: `serial.decode(text)` needs no list of classes, and classes of two modules may share a name. Text written before still reads, for a script's classes or with the classes given by name in `known`.
- Known values: `serial.encode(value, known, indent)` writes each value of the map `known` it meets as its name (`{"known":"rat"}`) and `serial.decode(text, known)` gives back that very value; `clone(value, known)` holds them as they are instead of copying them. For a program's static data, which a saved or copied state should point at, not freeze. `indent` moved to `encode`'s third argument.

## 0.99.0 (2026-12-18)

- Every module is closed, not only the built-in and registered ones: the map a module returns cannot be changed, and reading a name it does not give out is an error (`Module 'shapes' has no 'aera'`) instead of `nil`. The map functions that only read (`->keys()`, `->values()`) work on any module.
- The name an `import` binds is a constant, as if declared with `def`; another script may import into the same global again (an application running several scripts, a module loaded again after `nox_forget_module`).
- `nox -c` reports an assignment to a module's name (`A module cannot be changed (shapes)`) and a module that does not give out what it has with one `return [name = value, ...];` at its end, so that the check knows the names of every module.
- `nox -c` reports a call with another number of arguments than the function takes (`Expect 2 arguments to 'area' but got 3`): a function of the script declared with `fun` and never assigned to, one a module gives out by its name, a function of a class called through `self->`, and the built-in ones.

## 0.98.0 (2026-12-18)

- What a class inherits from is named, `class Boss is Enemy` or `class Boss is enemies.Enemy`; any other expression after `is` (a call, an index, a map's field) is a syntax error. So the check knows the parent of every class: it reports one that names no class (`Boss inherits from 'Enmy', but the script declares no class of that name`), and checks `self.name` in every class.
- `nox -f` keeps the line ends of the code between its comments: a file whose first line break was inside a block comment (or a blank first line in Windows style) was written in another style the second time.

## 0.97.0 (2026-12-18)

- `nox -c` (and the editor) reports `self.name` and `self->name()` in a method whose class has no such field or function, nor any class it inherits from, as running it would: `Circle has no field or method 'radus'`. It looks at what it can know: classes of the same script and those of `is module.Name`.

## 0.96.0 (2026-12-18)

- A crash of `nox` (a segmentation fault, an abort: a bug in C) prints which lines of the scripts were running before it ends the program as the crash would have. `nox_where` gives that text to an application's own crash handler: it allocates nothing and uses no stdio. `debug.trace()` is made with it too. Every CI run keeps `nox` built with AddressSanitizer and UndefinedBehaviorSanitizer for Linux (artifact `nox-asan-ubsan-linux`), to run a crashing script with.

## 0.95.0 (2026-12-18)

- `nox -R script` (`--reduce`) makes the smallest script that fails with the same error as the script, and writes it beside it as `script.reduced.nox`: lines, then tokens, in ever smaller chunks, then windows of a few tokens and pairs of brackets, each try in a VM of its own with a step limit. `nox_reduce` does it for an application, with a test of its own.

## 0.94.0 (2026-12-18)

- Error reports: `nox_set_report` writes every error that no `try` catches down where it is raised, before the functions unwind, as one line of JSON with its kind, message and the variables of each function running; `nox_error_report` gives the last one. `nox -r script` (`--report`) runs a script and writes it into `nox-report.json` when an error ends it. An application keeps it with what else it keeps of a crash (Lucerna's proofs), so the values are there where no debugger was.

## 0.93.3 (2026-12-17)

- Fix: `nox --dap` ran nothing when the editor finished its configuration (configurationDone) before it launched, which the protocol allows since the initialized event comes first; the script now runs at whichever of the two comes last.

## 0.93.2 (2026-12-17)

- `nox --dap`: a line typed in the editor's debug console while the script is stopped is an expression first (`actor.hp`), its value the answer, as editors expect; only a line that is none is a command of the debugger (`where`, `break 12`). Before, `actor.hp` answered "No command".

## 0.93.1 (2026-12-17)

- The VS Code extension (0.13.1) is the formatter of `.nox` files by default, so Format Document formats with Nox where another formatter (Prettier) is the default for everything; and it reads a `nox-profile.json` that is still being written again a moment later, where the line times showed only after the next run.

## 0.93.0 (2026-12-17)

From trying the tools out on a game (Lucerna's Avernus) on Windows:

- Fix: `nox --dap` knew no breakpoint in a module of the application's libraries (Lucerna's `lib/turn.nox`): it showed it set but never stopped there. A launch names those folders in `"libraries"`, which the VS Code extension (0.13.0) fills from `nox.libraries`; the stack shows their files too.
- Fix: Step Over (`next`) over a call that resumes a fiber stopped inside the fiber; the debugger counts the functions of the fibers waiting for it as well.
- `nox -c` and the language server report an import of the top level that no script of the program uses, and the light bulb takes it away with its line.
- Go to Definition on a module's name (`ui.arrange`) goes to its declaration (`fun arrange`), not to the key the module returns it by.
- The formatter keeps Windows line ends (`\r\n`): lines end as the file's first line does.
- The six tests that imported a module they did not use no longer do.

## 0.92.1 (2026-12-17)

- Fix: the formatter put a space between a field named by a keyword and its call or index (`debug.break ()`, `set->in (1)`); three tests had been written so.

## 0.92.0 (2026-12-17)

- `nox -p` writes the time of every line into `nox-profile.json` too (`nox_profile_lines`), and the VS Code extension (0.12.0) shows it at the end of each line that took 0.1% of the run or more (`nox.showProfile`).

## 0.91.0 (2026-12-17)

- `nox --dap` steps back for an application that can go back a step (`DapRunner.back`, a game to before the player's last action): Step Back runs the script on to the end of its frame without its breakpoints, `runConsole` goes back there, and the debugger stops where the program calls `debug.break()`, its breakpoints set again.

## 0.90.0 (2026-12-17)

- `nox --lsp` colours names by what they are (`textDocument/semanticTokens/full`: functions, classes, parameters, modules, built-ins, a `def` read-only), shows the names of the parameters before the arguments of a call of a function that takes two or more (`textDocument/inlayHint`), and links the path of an import to the module's file (`textDocument/documentLink`).
- The VS Code extension (0.11.0) turns semantic colours on for `.nox` files.

## 0.89.0 (2026-12-17)

- `nox --dap` debugs one test of a program: a launch with `"test"` runs the program and then that test under the debugger, its `ok` or `FAIL` line in the console. `DapRunner.tests` names the application's `TestRunner` for it.
- `runTests` takes a `TestOutput`: where its lines and the scripts' output go, and the debugger the VMs run under; `TestRunner.open` is given where the script prints.
- A live console while the script runs: an application that sets `DapRunner.console` calls `runConsole` between its frames, which runs what was typed in the editor's console in the scripts' globals (an expression's value is said; a line ending in `;` or `}` is statements).
- Fix: what a local class inherits from could assign to the class's own name and crash the VM (grammar fuzzing, seed 566); the class is named only after it, as a variable in its own initializer is.
- The VS Code extension (0.10.0) debugs a test from the Testing view (Debug Test), and runs the tests again at every save (continuous run).

## 0.88.0 (2026-12-17)

- `TestRunner` (`cli/test.h`): an application that embeds Nox runs the tests of `nox -t` in VMs it makes itself, with its own modules (`lucerna --test`).
- The VS Code extension (0.9.0) runs the tests with `nox.testCommand` when it is set.

## 0.87.0 (2026-12-17)

- `nox -t` (`--test`) runs tests: the top-level functions named `test...` of the scripts given, each file in a VM of its own; `FILE:NAME` runs one. A line for each test, `ok` or `FAIL` with the file, line and name, the error of a failure under it.
- The VS Code extension (0.8.0) lists the tests of `*_test.nox` files in the Testing view and runs them with `nox -t`.

## 0.86.0 (2026-12-17)

- `nox --lsp` folds blocks, lists, calls and runs of `//` comments (`textDocument/foldingRange`), and finds declarations in every `.nox` file it knows (`workspace/symbol`, Ctrl+T in VS Code).
- `nox --dap` sets a variable while the script is stopped (`setVariable`): a local, a list item or a map key, to a value written as a watch.
- `nox_brackets` tells each pair of brackets of a script, read as tokens.

## 0.85.0 (2026-12-17)

- Breakpoints with conditions, hit counts and log messages: `break 12 after 10 every 2 if hero.hp < 5 log hp is {hero.hp}` in the debugger, and a breakpoint's condition, hit count (`10`, `% 3`) and log message (a logpoint, which prints and goes on) in the editor
- Watch expressions: `print`, conditions, log messages, the editor's watches and the pointer read a variable and what Nox's expressions make of it without calling anything (`hero.hp`, `items[1]`, `#items`, `- not + - * / %`, comparisons, `and`, `or`). `nox_debug_watch` gives one to a host

## 0.84.0 (2026-12-17)

- The debugger stops where an error that no `try` catches is raised, before the error ends the script: the stack and every variable are still there to look at (`nox -d`, and in the editor with the reason "exception" and the error's message; its filter Uncaught Errors, on by default, turns it off)
- `NOX_HOOK_ERROR`: a hook hears of an error no `try` catches before the stack unwinds, also in code compiled without debug mode; `nox_get_error` gives the error then. Errors the host stops a script with (interrupt, step and heap limits) are not reported to it

## 0.83.0 (2026-12-17)

Quick fixes in the editor (`textDocument/codeAction` of `nox --lsp`):

- A variable nothing uses can be taken away (`var x = value;` with its line, when its value holds no function, string or comment) or renamed `_x`, the name that says it is meant to be unused
- Code after a `return`, `break` or `continue` can be taken away
- A name nothing declares, or that a module does not have, can be changed to one in scope that is one or two letters off (`scroe` to `score`, `shapes.aera` to `shapes.area`), the nearest first
- What is never used or never runs is marked unnecessary, which an editor shows faded

The check:

- Unreachable code is told as one span, from its first statement to its last, where before only its first token was marked

## 0.82.0 (2026-12-17)

- An application that embeds Nox can serve the editor's debugger itself: it builds `cli/dap.c` in and gives `runDebugAdapter` a `DapRunner`, which runs the script as the application does (a game in its window), attaching the debugger to each VM it loads the scripts in; the adapter learns the main script's name at its first line
- The VS Code extension (0.7.0) starts such an application for a launch with `"runtime"`

## 0.81.0 (2026-12-17)

The debugger in the editor:

- A list, a map or an object among the variables (or under the pointer) opens to show what is in it, item by item
- The pause button stops a running script where it is, and a breakpoint set while the script runs takes hold at once
- `NoxDebugIO.poll` asks the host every thousand lines or so whether to pause the running script; give it `NULL` (a new field: initializers of three fields get a fourth)

Fixed:

- A step limit stops operators of classes that call one another too (`==` asking `!=`, found by the fuzzer): a call of an operator function counts toward it like any call, where before a script could run on past the limit for as long as such calls took

## 0.80.0 (2026-12-17)

Formatting:

- `nox -f a.nox b.nox` (`--format`) writes scripts the one way, in place: two spaces of indent per bracket, one space or none between tokens by what they are, comments at the ends of neighbouring lines lined up; line breaks stay, and there are no settings (see [building](docs/tools.md#formatting))
- The language server formats a document the same way (Format Document), and `nox_format` gives an application the same
- The examples are formatted with it

In the editor:

- The language server gives the outline of a document (Ctrl+Shift+O, the Outline view): its declarations at the top level and in its classes, and highlights the uses of the name under the cursor in the file
- `nox_outline` tells an application the same declarations; it reads tokens only, so a script with a mistake has an outline too

## 0.79.0 (2026-12-17)

Coverage:

- `nox -C script.nox` (`--coverage`) runs the script and writes which of its lines ran, and how often, into `lcov.info`, the format coverage tools and editors read, and says how much of each file ran (see [building](docs/debugging.md#which-lines-ran))
- `nox_profile_coverage` gives an application the same of a profile that runs

## 0.78.0 (2026-12-17)

The debugger in the editor:

- `nox --dap` is a debug adapter (the Debug Adapter Protocol): an editor launches a script through it, with breakpoints in the script and its modules, stepping, the stack, the local variables, their values under the pointer, and the debugger's commands in its console (see [editor support](editors/README.md#debugging))
- The VS Code extension (0.6.0) debugs `.nox` files with it: F5 runs the open script
- `nox_format_error` words an error as the default error callback does, for a host that shows errors elsewhere

## 0.77.0 (2026-12-17)

A debugger:

- `nox -d script.nox` (`--debug`) runs the script in the debugger: it stops at the first line, at breakpoints and where the script calls `debug.break()`, and its commands step a line or a function at a time and show the stack and the variables (see [building](docs/debugging.md#the-debugger))
- The `debug` module: `break()`, which does nothing without a debugger, and `trace()`, the functions running as a string
- `nox_debug_attach` gives the debugger to applications, with a function of theirs that reads the commands
- `nox_interrupt` called from a hook, or by a C function a script in debug mode calls, stops the script at once instead of some steps later

## 0.76.0 (2026-12-16)

A profiler:

- `nox -p script.nox` (`--profile`) runs the script and then tells where its time went: the functions with their own and their total time and how often they were called, and the lines with their time and how often they ran (see [building](docs/debugging.md#finding-where-the-time-goes))
- `nox_profile_start` and `nox_profile_stop` do the same for an application's scripts; the report is a string
- `NoxFrame` has `start`, the line a function starts on (0 for top-level code), which tells functions of one name apart

## 0.75.0 (2026-12-16)

The application's modules in the editor:

- `nox --lsp` reads the documents an application gives of its modules (`initializationOptions.documents`, the VS Code setting `nox.documents`) for help and completion on their names: a row of a table a name, `` `module.name(parameters)` `` and what it does (see [editor support](editors/README.md#visual-studio-code)). The standard library's help is read from `docs/stdlib.md` the same way, which `tools/stdlib_docs.py` now puts into the server as it is
- It finds modules written in Nox in the folders the application keeps them in (`initializationOptions.libraries`, `nox.libraries`), and checks and knows them like the program's own
- After the name of a module the application provides and a dot, completion offers what its document says it has

## 0.74.0 (2026-12-16)

Help in the editor:

- `nox --lsp` shows what a name is when the pointer rests on it: the line that declares it and the `//` comment above that line, or for a base function and a name of a built-in module what [the standard library](docs/stdlib.md) says of it. For `shapes.area` it shows the function the module gives as `area`
- Completion: after the name of a module and a dot, the names it has; elsewhere the variables in scope there, the globals of the program and the base functions
- Inside the parentheses of a call, how the function is called, with the parameter the cursor is at
- `NoxName` tells what kind of name it is (`kind`: a variable, a field of a module, a module), the module a field is of, and where the scope of a local variable ends (`scopeEnd`)
- `tools/stdlib_docs.py` writes what the language server knows of the standard library from `docs/stdlib.md`, and `make test` fails when the two differ

## 0.73.0 (2026-12-16)

Names in the editor:

- `nox --lsp` goes to where a name is declared (F12 in VS Code), also in another module, and from an import to the module's file; finds every use of a name, in every file of the program; and renames a name everywhere it is used (F2). It knows variables, the fields of imported modules (`shapes.area` is the key `area` of the map the module returns) and modules. The name of `import shapes;` is not renamed, as it is the module's too; `import shapes as s;` can be
- `nox_check_names(vm, name, source, fn, data)` is `nox_check` that then tells `fn` every name it compiled, and where what it stands for is declared (`NoxName`)

## 0.72.1 (2026-12-16)

- Broken code with several `a, b = ...` statements whose targets do not end where they should no longer takes seconds or longer to report: each such statement compiled the rest of the source again, so the time doubled with every one (found by the fuzzer)

## 0.72.0 (2026-12-16)

Errors marked in the editor as you type:

- `nox --lsp` is a language server: an editor sends it the files it has open and it answers with their syntax errors and what `nox -c` finds, each on the word it is about. A file is checked with its program (the `main.nox` of its folder when there is one), and what is found in a module shows in that module's file too
- The VS Code extension starts it (settings `nox.path` and `nox.modules`), and the `latest` release has the extension as `nox-vscode.vsix`
- `nox_error_span(vm, &offset, &length)` tells an error callback where in the source a syntax error or a finding of `nox_check` is

## 0.71.0 (2026-12-16)

Mistakes found without running anything:

- `nox -c script.nox` (also `--check`) compiles the script and every module it imports, runs none of them, and reports a name a module does not have (`Module 'shapes' has no 'aera'`), a global variable nothing declares, a module that cannot be found, modules that import each other in a circle, a local variable, function, class or import that nothing uses, and code after a `return`, `break` or `continue`. It ends with 65 if it found anything. A name that starts with an underscore is never reported as unused
- `nox_check(vm, name, source)` does the same for a host, with the modules it registered; what it finds comes to the error callback as the new `NOX_ERROR_WARNING`
## 0.70.1 (2026-12-16)

- Nox has an icon: the flower of the night jasmine (*Nyctanthes*, "night flower"), 24 pixels a side in the colours of Lucerna. `nox.exe` carries it on Windows, built with `make` (windres) or CMake, and the Visual Studio Code extension shows it as its own icon and beside `.nox` files (VS Code 1.64 or later). `art/icon.py` draws it and writes every form of it
- `nox_new_range` turns a NaN start or end into the plain NaN, as `nox_push_number` does. A NaN from the host with another payload could, with NaN boxing, be read back as an object, and stringifying the range crashed. Found by `make api-fuzz`

## 0.70.0 (2026-12-12)

Snapshots of a whole program state, for undo steps and saved games:

- `clone(value)`, a new global: a deep copy that keeps what JSON loses. An object stays an object of its class (its `init` does not run again), what is held in two places is copied once and held in both, and cycles stay cycles. Functions, fibers, classes and modules are shared. A userdata is copied by the `clone` function in its type's fields, and shared without one. It copies in a loop, not by recursion in C
- The `serial` module: `serial.encode(value, indent)` writes such a state as JSON text with every list, map, object and userdata as a node written once, and `serial.decode(text, classes)` reads it back, finding each class by name in `classes`. A userdata is written with the `save` function of its type and read with its `load`; `inf`, `-inf` and `nan` survive. `nox_open_serial` opens it, and `nox_open_libs` does too
- `map.copy` of an object is an object of the same class, not a plain map, and keeps a field that is `nil`
- A long string whose buffer happened to come right after it in memory (both from the same pool) was taken for a short one when it was freed, and its buffer was kept until the VM was. Found by the unit test that runs scripts again to see they leave nothing behind, which failed once a few more built-in names moved the allocations

## 0.69.5 (2026-12-10)

Separate VMs may run in separate threads at once (`make threads`, `make tsan`):

- `time.date`, `time.utc` and `time.format` break times down with `localtime_r` and `gmtime_r` (`localtime_s` and `gmtime_s` on Windows): `localtime` and `gmtime` share one buffer between all threads, so a VM in another thread could change a date while it was copied
- The message of an `io` error is made with `strerror_r` (`strerror_s` on Windows), not `strerror`, which may keep it in one buffer for all threads
- Numbers are read and written with a `.` whatever C locale the host sets: number literals, `num`, `str`, `print`, interpolation with decimals, `json` and index errors no longer follow `setlocale`: in a locale with a decimal comma `1.5` was read as 1 and printed as `1,5`, and `num("1,5")` was a number. A bug even with one thread

## 0.69.4 (2026-12-10)

Fixes found by driving the C API with random sequences of calls (`make api-fuzz`):

- The collector could free a value the host pushed between two calls while a cycle was under way: the slots where the frames of an earlier call had waited were still taken for marked. A host that keeps values on its stack across `nox_call`s, as a game loop does, could read freed memory
- `nox_append` pops the value also when the index is not a list, as its comment says and as `nox_insert` does; it left the value on the stack

## 0.69.3 (2026-12-10)

Fixes found by comparing builds and changed scripts (`make differential`, `make metamorphic`):

- Comparing a string with a number names the string in the error, on either side, whether the number is a constant or not; it named the right operand when neither was a constant
- Dates before 1901 and after 2038 work on 32-bit Linux too: `time` asks for a 64-bit `time_t` where the C library has one

## 0.69.2 (2026-12-09)

Fixes found by making scripts from the grammar (`make grammar`):

- `return for k, v in m { v };` returns the list, not a list holding it: the commas of a for expression, a function or a conditional after `return` are their own
- Several targets may start with any expression and hold commas of their own: `(l)[0], x = 1, 2;`, `fun () { m }().a, x = 1, 2;`, `a, for i, v in l { v }[0] = 1, 2;`, and a keyword after `.` or `->` or before the `=` of a map entry is a name there
- `yield` with nothing after it yields nil also before the block of an `if` (`if yield { ... }`) and at the end of an interpolation (`"%(yield)"`)
- A function body that starts with an `if` or `match` whose condition holds an expression with blocks (`if if c { a } else { b } { ... }`), or whose first branch is a statement starting with `fun (`, compiles as it should
- A syntax error in one of several targets no longer compiles the values after it a second time: with such statements nested in each other's values the compile time doubled at each level (found by libFuzzer)
- `docs/grammar.md` defines `body`, `HEX` and `BIT`, says where a statement or a body cannot start with `if`, `match` or `for`, and lets `else` in a for expression be followed by a block or another `if`, as the compiler does

## 0.69.1 (2026-12-09)

- Fix crashes on 64-bit Android (Termux): `nox_new` turns off the pointer tags of Android 11 and later, which NaN boxing cut off; `print` in a loop of the REPL stopped with a segmentation fault

## 0.69.0 (2026-12-09)

- A function whose body is one `if` or `match` with values in its branches returns the chosen value: `fun (x) { if x < 0 { -x } else { x } }`
- Rename `list.index` to `list.find`, the name `string.find` has, with the same optional start: `items->find(x, 2)`
- Ranges are equal by their numbers, `range(3) == range(0, 3)`, and work as map keys that way
- `..` joins two plain maps into a new one, the right one winning where both have a key
- `+` given a string says that `..` joins strings, and the error of `..` names lists and maps among what it joins
- `list.pop` on an empty list is an error, as `list.remove(list, -1)` is, where it gave `nil`

## 0.68.0 (2026-12-09)

- Remove the global `done(f)`: a fiber is asked with `f->done()`, the one spelling left; `done` is free to name a variable

## 0.67.0 (2026-12-09)

- `value is "list"` asks the kind of a value by the name `type` gives; a string that names no type is an error

## 0.66.0 (2026-12-09)

- A range is indexed and sliced like a list of its numbers: `range(0, 10, 2)[1]` is `2`, and a slice of a range is a range
- `..` joins two lists into a new one, as it joins two strings; `list.concat` is gone
- The error for indexing or slicing something else names ranges among what can be

## 0.65.0 (2026-12-09)

- A function whose body is one expression with no semicolon returns its value: `fun (x) { x * 2 }`
- Add `value is not Class`, the opposite of `is`, as `not in` is of `in`
- `return a, b;` returns a list of the values, for `var x, y = f();`
- Allow a comma after the last parameter and the last argument, as after the last element of a list

## 0.64.0 (2026-12-09)

- Move `join` from the `string` module to `list`, where the value it works on lives: `parts->join(", ")` or `list.join(parts, ", ")`; `string.join` is gone

## 0.63.0 (2026-12-09)

- `in` and `list.index` find an object or a userdata by the `==` of its type, and `list.sort` without a function orders them by their `<`
- A type with `<` but no `<=` gets `a <= b` as `a < b or a == b` (and `a >= b` as `b <= a`)
- A number on the left of `+`, `-`, `*` or `/` asks the type of the right operand: `2 * v` calls the `*` of `v` with the operands as written
- Errors about arguments say `object`, `class` and `module` for those, as `type` does, where they said `map`
- A string inside a printed list or map is written with its escapes, as a script would write it: `["a\"b", "x\ny"]`
- Add `nox_test_userdata`: the memory of a userdata of a tag, or `NULL` without an error

## 0.62.0 (2026-12-09)

- Add `defer { ... }`: the block runs when the block around it ends, by its end, a `return`, `break` or `continue`, or an error passing through; `defer` is a keyword now
- Raise `NOX_MAX_TRY`, the `try` blocks and `defer`s open at once, from 256 to 65536, the depth of calls

## 0.61.0 (2026-12-09)

- Add the `json` module: `json.encode(value, indent)` and `json.decode(text)`, opened by `nox_open_libs` or `nox_open_json`

## 0.60.0 (2026-12-09)

- Add `nox_forget_module`: the next `import` of a forgotten module loads it again, for a host that reloads scripts while it runs

## 0.59.0 (2026-12-09)

- Let a userdata type define operators: functions named `+`, `-`, `*`, `/`, `unary -`, `==`, `<` and `<=` in the map given to `nox_set_userdata_fields` are called as those of a class are

## 0.58.7 (2026-12-09)

- Store the line numbers of the bytecode as runs, not one number a byte: a script of many small functions takes about a seventh less memory

## 0.58.6 (2026-12-09)

- Shrink the set of interned strings at the end of a collection, not only when a later string fills it up

## 0.58.5 (2026-12-09)

- Stop interning the strings a program computes (str(), split, slices, concatenation); a short one is interned when it becomes the key of a map, so names are still found by comparing pointers

## 0.58.4 (2026-12-09)

- Shrink the header of every object from 24 to 16 bytes and a string from 64 to 48

## 0.58.3 (2026-12-09)

- Serve small allocations from pools inside the VM instead of the host's allocator for each: programs that make many objects or strings run about 15% fewer instructions (`-DNOX_POOL=0` turns it off)

## 0.58.2 (2026-12-09)

- Make short strings cheaper: str() of a number no longer goes through a heap buffer, and interned strings live in a set of their own that is half the size, shrinks again and survives a failed growth

## 0.58.1 (2026-12-09)

- Compute arithmetic on number constants at compile time; no jump at the end of an `if` without an `else`; no second return or cleanup at the end of a function; hold parent chains to 64 however they are built

## 0.58.0 (2026-12-08)

- Give the nox command script arguments (os.args), -e/--eval, -v/--version, -h/--help and an exit code from the script's top-level return; add nox_get_module to the C API

## 0.57.0 (2026-12-08)

- Add list.clear, map.clear, math.sign, math.trunc and string.pad

## 0.56.0 (2026-12-08)

- Add the utf8 module: valid, len, chars, codes, char and sub count characters instead of bytes

## 0.55.0 (2026-12-08)

- Add the io and os modules, which a host opens by choice: files by name, the environment and commands

## 0.54.0 (2026-12-08)

- Add the time module: now, clock, date, utc, at and format

## 0.53.0 (2026-12-08)

- Add nox_set_hook and nox_set_debug for debuggers

## 0.52.0 (2026-12-08)

- Add nox_yield to suspend a fiber from a C function

## 0.51.0 (2026-12-08)

- Add paths and other names to import

## 0.50.0 (2026-12-08)

- Add formats to string interpolation

## 0.49.1 (2026-12-08)

- Add a fuzz target and fix the trace of a frame that has not run

## 0.49.0 (2026-12-08)

- Make the limits of the VM build options

## 0.48.0 (2026-12-08)

- Add a line editor to the REPL

## 0.47.0 (2026-12-08)

- Show C functions in stack traces

## 0.46.0 (2026-12-08)

- Let libraries be written on the public API

## 0.45.0 (2026-12-08)

- Split the library by module and drop list.contains and map.has

## 0.44.0 (2026-12-08)

- Close built-in modules and add the in operator

## 0.43.1 (2026-12-08)

- Make error messages say more and add pattern examples

## 0.43.0 (2026-12-08)

- Count native arguments and refuse repeated declarations

## 0.42.1 (2026-12-08)

- Remember methods and fields at each call site

## 0.42.0 (2026-12-08)

- Remove the str function of classes

## 0.41.0 (2026-12-08)

- Make underscore members of classes private

## 0.40.0 (2026-12-07)

- Let classes define operators and str

## 0.39.0 (2026-12-07)

- Give strings, lists, numbers and maps methods

## 0.38.0 (2026-12-07)

- Add classes

## 0.37.0 (2026-12-07)

- Give maps a parent to read missing keys from

## 0.36.0 (2026-12-07)

- Add method calls with a colon

## 0.35.0 (2026-12-07)

- Give userdata types fields and accessors

## 0.34.0 (2026-12-07)

- Allow keywords as field names and name the module in traces

## 0.33.1 (2026-12-07)

- Mark only the part of the stack that has run

## 0.33.0 (2026-12-07)

- Compare strings, add escapes and make concatenation strict

## 0.32.1 (2026-12-07)

- Mark every long object in pieces, one way

## 0.32.0 (2026-12-07)

- Survive running out of memory

## 0.31.1 (2026-12-07)

- Mark large maps in pieces

## 0.30.0 (2026-12-07)

- Leave the heap size and collection API to the collector

## 0.29.1 (2026-12-07)

- Mark long lists in pieces and add the gc module

## 0.29.0 (2026-12-07)

- Make the garbage collector incremental

## 0.28.0 (2026-12-07)

- Let for expressions take a condition and break
- Let the host read errors and stop runaway scripts

## 0.27.0 (2026-12-07)

- Add for as an expression

## 0.26.0 (2026-12-07)

- Add chained comparison, integer division and slices
- Add an error type with kind, message, value, line and trace

## 0.25.0 (2026-12-07)

- Add if and match as expressions

## 0.24.0 (2026-12-07)

- Add multiple declaration and assignment with unpacking

## 0.23.0 (2026-12-07)

- Add constants with def

## 0.22.1 (2026-12-07)

- Fix crash when `..` makes a string longer than the limit

## 0.22.0 (2026-12-07)

- Name variables in runtime errors and disassembly

## 0.21.0 (2026-12-07)

- Make the REPL multi-line and echo expressions

## 0.20.0 (2026-12-07)

- Add string interpolation

## 0.19.0 (2026-12-07)

- Add bitwise operators

## 0.18.0 (2026-12-07)

- Add the built-in range function

## 0.17.0 (2026-12-07)

- Add number literal forms and math.nan, math.inf

## 0.16.9 (2026-12-07)

- Store short strings in one allocation and speed up split/join

## 0.16.8 (2026-12-07)

- Fuse common instruction pairs into superinstructions

## 0.16.7 (2026-12-07)

- Keep small map entries inside the map object

## 0.16.6 (2026-12-07)

- Speed up map access and short concatenations

## 0.16.5 (2026-12-07)

- Fix stale stack pointers in run() and limit nesting

## Earlier

Versions before 0.16.5 are described by the commits of the git history.
