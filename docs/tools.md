# Tools

For whoever writes Nox scripts: what the `nox` command does besides running one.
It checks a program without running it, formats it, and tells where its time went and which lines ran.
It keeps what a failure saw, cuts a failing script down, runs tests, and debugs.
The options themselves are listed in [The nox command](cli.md#options).

## Checking a program without running it

`nox -c main.nox` compiles the script and every module it imports, runs none of them, and reports what would only fail, or do nothing, once it ran:

```
line 9 in 'main': Module 'shapes' has no 'aera'.
line 12 in 'main': Undefined variable 'scroe'.
line 4 in 'main': Circle has no field or method 'radus'.
line 6 in 'main': Expect 2 arguments to 'area' but got 3.
line 2 in 'main': Cannot find module 'shape'.
line 1 in 'b': Cyclic import of module 'a'.
line 5 in 'shapes': 'spare' is never used.
line 7 in 'main': Unreachable code after 'return'.
```

- A name read from a module that does not have it.
  For a module of the program that is a key missing from the map it returns.
  For a built-in module it is a name it does not hold.
  A module gives out what it has with one map written out at its end (`return [area = area, sides = 4];`).
  One that does not is reported, as is an assignment to a module's name (modules are closed).
- A global variable that nothing declares, the built-in names and the globals of the host aside.
- `self.name` or `self->name()` in a method of a class where neither the class nor what it inherits from declares `name`.
  Self is the first parameter of the method.
  What a class inherits from is always a class of the same script or `module.Name`, so the check knows them all.
  One that names no class is reported.
  A function inside the method, which reaches self from outside, is not looked at.
- A call with another number of arguments than the function takes.
  The check knows a function of the script declared with `fun` and never assigned to, and one a module gives out by its name (`area = area`).
  It also knows a function of the class called as `self->name()`, and the built-in ones.
- A module that cannot be found, and modules that import each other, at their top level, in a circle.
- A local variable, function, class or import that nothing uses.
  A parameter, a loop variable and a name that starts with an underscore (`_unused`) are never reported.
  The top level of the main script is global, so its names are not either: another script may use them.
  An import there is, when no script of the program uses it.
- Code after a `return`, `break` or `continue` in the same block.

It ends with 0 if there was nothing to report and 65 otherwise, so it can stop a build.
An application with modules of its own (a game engine, say) checks with `nox_check` from C, after it has registered them.

## Formatting

`nox -f main.nox shapes.nox` writes the scripts the one way Nox code is written, in place.
A file that is that way already is not touched.
There are no settings:

- Two spaces of indent per bracket a line is inside of, and one level more at most than the line that opened it.
  A statement that goes on over more lines gets two more levels on the lines after its first.
  So it stands apart from the block it may open.
- One space or none between tokens by what they are.
  There is none after `(`, `[`, `.`, `->` and a prefix `-`, `!`, `#` or `~`, or before `)`, `]`, `,` and `;`.
  There is none between a name and the paren of its call or the bracket of its index.
  There is one around a binary operator and inside braces (`{ x }`).
  Around a `:` it stays as written.
- Comments stay where they were.
  Those at the ends of lines that follow each other are lined up two spaces after the longest code.
  A comment line that goes on with one is lined up with them.
- At most one empty line in a row, none at the start or the end, and no space at the end of a line.
- Lines end as the file's first line does: `\r\n` stays `\r\n` (a file of Windows).
  So formatting changes no line of a checkout that converts line ends.

The line breaks stay as they were: it never joins or splits lines.
It works on tokens, so it formats a script with a mistake the compiler would stop at too.
It checks that the result has the same tokens as the source.
It ends with 65 if a file cannot be read as tokens (an unterminated string).
The language server formats the same way (Format Document in VS Code), and an application formats with `nox_format`.

Every Nox script of this repository is written so: the tests, examples and benchmarks and the `nox` blocks of its documents.
`python3 tools/format.py` formats them all, and `make test` fails, naming them, when one is not (`--check`).
A test of a script that cannot be read as tokens is left as it is.
`--root FOLDER` does the same for the scripts of another repository, as an application that embeds Nox does with its copy.

## Finding where the time goes

`nox -p main.nox` runs the script as ever.
When it ends (with an error too), it prints on standard error the functions and the lines that took the most time:

```
Profile: 0.261 s in the script, the profiler's own time left out.
Total is the time the function was running or waiting on a call.

 self %  total %       calls  function
   61.9     99.9           1  top level of method
   19.8     35.5     2000000  add (method:5)
   12.5     20.7     1000000  flip (method:12)

 self %        runs  line
   25.1     1000000  method:21
```

A function's self time is spent at its own lines, a C function it calls included.
Its total time also counts the functions it calls, and is looked at once a millisecond.
A function is named with the module and the line it starts on, so two of one name are told apart.

The scripts run in debug mode, so a little slower than without the profiler.
The time of a line includes a small share of the marks debug mode puts there.
So compare the lines with each other rather than with the time of a run without it.

It also writes the time of every line into `nox-profile.json` in the current folder.
The VS Code extension shows it at the end of each line that took 0.1% of the run or more.
The setting `nox.showProfile` turns that off.
An application profiles its own scripts with `nox_profile_start` and `nox_profile_stop`; `nox_profile_lines` gives the time of each line.

## Which lines ran

`nox -C main.nox` runs the script as ever.
When it ends, it writes `lcov.info` in the current folder.
The file has every line of the script and its modules that can run, with how often it ran.
It also says how much of each file ran:

```
Coverage, written to lcov.info:
  77.8%     7 of     9 lines  main.nox
  80.0%     4 of     5 lines  shapes.nox
```

The file is the tracefile of LCOV.
Coverage tools and editor extensions (Coverage Gutters for VS Code, say) read it to mark the lines that never ran.
A line that can run is a statement, the head of a function or a loop that goes around.
The head of a function runs when the function is declared and at every call.
An application measures its own scripts with `nox_profile_coverage` while a profile runs, before `nox_profile_stop`.

## What a failure saw

`nox -r main.nox` runs the script as ever.
If an error that no `try` catches ends it, it also writes the error into `nox-report.json` in the current folder.
The report has the variables of each function that was running at that moment, as the debugger would have shown them:

```json
{"nox": "0.94.0", "kind": "type", "message": "Operands must be numbers (right operand is nil)",
 "frames": [{"function": "heal", "module": "game", "line": 12, "locals": {"hero": "<Hero instance>", "amount": "nil"}},
            {"function": "main", "module": "main", "line": 3, "locals": {}}]}
```

The innermost function comes first.
A value is its string form, as `print` shows it, cut to 200 bytes.
It is the report of a failure where no debugger was.
An application turns it on with `nox_set_report` and keeps `nox_error_report` with what else it keeps of a crash.
So the values are there when it is looked at later.

## When it crashes

A crash of the `nox` program itself is a bug in C, of Nox's or of a library: a segmentation fault, an abort.
It says first which lines of the scripts were running, then ends as the crash would have:

```
nox: crashed while running:
heal (game:10), line 12
top level of main, line 3
```

That is where to start a bug report: with `nox -R` the script shrinks to what still crashes.
An application does the same from its own crash handler with `nox_where`.
To learn what went wrong in C, run the script with `nox` built with AddressSanitizer and UndefinedBehaviorSanitizer.
`make sanitize` builds it (and tests it), and every run of the CI keeps one for Linux as the artifact `nox-asan-ubsan-linux`.
It names where memory was misused and how, with the C stack.

## The smallest script that fails

`nox -R game.nox` runs the script, and if it fails, takes out of it whatever it can while it still fails with the same error.
The same error has the same kind and message; the line may move.
It writes what is left beside the script as `game.reduced.nox`, formatted:

```
$ nox -R game.nox
Reducing game.nox, which ends with error (name): Undefined variable 'nobody'.
127 tries: 8 of 1870 bytes left, written to game.reduced.nox.
$ cat game.reduced.nox
nobody;
```

It takes out lines first, then tokens, in ever smaller chunks.
Then it takes out a few tokens at every place, and pairs of brackets around what they hold.
It starts again until nothing more comes out.

Each try runs in a VM of its own, with the modules the script imports and the arguments after it, printing nothing.
A try that runs 20 million steps is stopped, so taking out a line that ended a loop costs a moment, not forever.
What is left is a test to begin with: the bug, without the rest of the program.
An application reduces its own scripts with `nox_reduce` and a test of its own.

## Testing

`nox -t` runs tests: functions whose name starts with `test`, declared at the top level of the scripts it is given.
By custom the scripts are named `*_test.nox`, which the VS Code extension looks for.
Each file runs first as a script in a VM of its own.
Then its tests are called one by one, in order, in that VM, so what the top level sets up is there for each.

A test passes unless an error escapes it, from `assert` or anything else.
A line tells how each went, and the error of a failure is written under it:

```
$ nox -t game_test.nox
ok   game_test.nox:4 testHeal
FAIL game_test.nox:3 testHurt
    Error (assert): too much hp.
    line 3 in 'hurt' of 'game_test'
    line 9 in 'testHurt' of 'game_test'
1 passed, 1 failed
```

The line of a failure is where in the file the error was raised (the innermost line of the trace in it).
`nox -t game_test.nox:testHeal` runs one test.
What the tests print comes between the lines.
The command ends with 0 when every test passed, 65 for a syntax error and 70 when a test or a script failed.

## The debugger

`nox -d main.nox` runs the script in the debugger.
It stops at the first line, at the breakpoints set, where the script calls `debug.break()` and where an error that no `try` catches is raised.
At such an error every function and variable is still there, before the error ends the script.
It says where it stopped, and takes commands after `(debug)`:

```
Stepped to top level of main, line 1
(debug) b shapes:4
1: shapes:4
(debug) c
Breakpoint at area (shapes:2), line 4
(debug) l
w = 3
h = 2
(debug) w
> #0 area (shapes:2), line 4
  #1 top level of main, line 9
(debug) n
```

| Command | Does |
| --- | --- |
| `continue`, `c` | Goes on to a breakpoint or `debug.break()`. |
| `step`, `s` | Goes to the next line, into a function it calls. |
| `next`, `n` | Goes to the next line of this function (or of the one it returns to). |
| `out`, `o` | Goes on until this function has returned. |
| `where`, `w` | The functions running, innermost first. |
| `frame N`, `f N` | Looks at the function N calls up from the innermost: `locals` and `print` show its variables. |
| `locals`, `l` | The local variables there and their values. |
| `print WATCH`, `p WATCH` | The value of a [watch expression](#watch-expressions) there. |
| `break [MODULE:]LINE`, `b` | Stops at that line, in the module looked at when none is named; alone it lists the [breakpoints](#breakpoints). |
| `delete [N]`, `d` | Removes breakpoint N, or all of them. |
| `quit`, `q` | Stops the script with an error of kind `"interrupt"`. |
| `help`, `h` | Lists these. |

An empty line does the last command again, and the end of the input lets the script run on.
The scripts run in debug mode, so a little slower; between stops, with no breakpoint set, as fast as ever in it.
An application debugs its scripts with `nox_debug_attach`, giving it a function that reads the commands and one that writes what it says.

### Watch expressions

A watch expression is a variable (a local, else a global), and what Nox's expressions make of it without calling anything.
It may use `hero.hp`, `items[1]`, `#items`, `-`, `not`, `+ - * / %`, comparisons, `and` and `or`.

### Breakpoints

After the line of a `break` may come these conditions, in this order:

| Condition | The breakpoint stops |
| --- | --- |
| `after N` | From the Nth time on. |
| `every N` | Then at every Nth time. |
| `if WATCH` | Only where the watch is true: `break 12 if hero.hp < 5`. |
| `log TEXT` | Never: a logpoint prints TEXT, each `{WATCH}` in it worked out, and goes on: `break 12 log hp is {hero.hp}`. |
