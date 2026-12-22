# Profiling and debugging

For whoever writes Nox scripts: what the `nox` command does when a script is slow or has gone wrong.
It tells where the time went and which lines ran, keeps what a failure saw, cuts a failing script down, and debugs.
What to run while writing is in [Checking, formatting and testing](tools.md), and the options themselves are in [The nox command](cli.md#options).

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
