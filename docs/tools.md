# Checking, formatting and testing

For whoever writes Nox scripts: what the `nox` command does while a program is being written.
It checks a program without running it, formats it, and runs its tests.
What it does when a script is slow or has gone wrong is in [Profiling and debugging](debugging.md).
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
line 1 in 'main': This value is never used.
```

- A name read from a module that does not have it.
  For a module of the program that is a key missing from the map it returns.
  For a built-in module it is a name it does not hold.
  A module gives out what it has with one map written out at its end (`return [= area, sides = 4];`).
  One that does not is reported, as is an assignment to a module's name (modules are closed).
- A global variable that nothing declares, the built-in names and the globals of the host aside.
- `self.name` or `self->name()` in a method of a class where neither the class nor what it inherits from declares `name`.
  Self is the first parameter of the method.
  What a class inherits from is always a class of the same script or `module.Name`, so the check knows them all.
  One that names no class is reported.
  A function inside the method, which reaches self from outside, is not looked at.
- `name = value;` in a class that inherits no field `name`.
- `value->name()` where nothing has a `name`.
  A name is had by a class of the program, a map it writes out (`[name = ...]`), a field it assigns to and a built-in type.
  What the value is, the check cannot know, so a name another class has passes.
  Not reported while a module of the program cannot be read.
- A call with another number of arguments than the function takes.
  The check knows the functions and classes of the script that are never assigned to, and those a module gives out by name (`[= area]`).
  It also knows a function of the class called as `self->name()`, and the built-in ones.
- A module that cannot be found, and modules that import each other, at their top level, in a circle.
- A local variable, function, class or import that nothing uses.
  A parameter, a loop variable and a name that starts with an underscore (`_unused`) are never reported.
  The top level of the main script is global, so its names are not either: another script may use them.
  An import there is, when no script of the program uses it.
- Code after a `return`, `break` or `continue` in the same block.
- A _value_ made and dropped: `count == 0;` where an assignment was meant, or `fun double(x) { x * 2; }`, which gives `nil`.
  A call (`list->sort();`) is there for what it does and is not reported.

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
