# Editor support

For whoever writes Nox in an editor: syntax highlighting for `.nox` files, and what Visual Studio Code does beyond it.
In VS Code that is errors marked as you type, help on names, completion and going to where a name is declared.
It also finds the uses of a name, renames it, offers quick fixes and has a debugger.
Each grammar knows the keywords, the built-in functions and modules, numbers, and strings with their escapes and `%( )` interpolation.
It also knows comments (block comments nest).

## Visual Studio Code

Install `nox-vscode.vsix` from the [`latest` release](https://github.com/Aerobird98/nox/releases/tag/latest): in VS Code, Extensions, `...`, Install from VSIX.
From a checkout, install the language client into the folder once and link it into the extensions folder under the name `nox-language`.
Then restart the editor.

```sh
(cd editors/vscode && npm install --omit=dev)
ln -s "$PWD/editors/vscode" ~/.vscode/extensions/nox-language
```

On Windows the folder is `%USERPROFILE%\.vscode\extensions`.

The extension starts the language server of the nox command, `nox --lsp`.
A file is checked with its program: the nearest `main.nox`, in its folder or in one above it.

### Errors as you type

The editor marks syntax errors, and what [`nox -c`](../docs/tools.md#checking-a-program-without-running-it) finds.
It marks them in the files you have open and in the modules they import.

### Going to names

Go to Definition (F12) goes to where a name is declared, also in another module (from an import, to the module's file).
Find All References lists its uses in every file of the program.
Rename Symbol (F2) changes it everywhere.
The name of `import shapes;` is the module's too and is not renamed; that of `import shapes as s;` is.

### Help and completion

Resting the pointer on a name shows the line that declares it and the `//` comment above that line.
For a built-in it shows what the [standard library](../docs/stdlib.md) says.
Typing offers the variables in scope, and after `module.` the module's names.
Inside the parentheses of a call it shows the parameters.

It knows variables, modules and the fields of imported modules: `shapes.area` is the key `area` of the map `shapes.nox` returns.
The fields of other maps and of objects are only known when the program runs.

### Outline and symbols

The outline (Ctrl+Shift+O, and the Outline view) lists the declarations of the file, a class holding its fields and methods.
A name under the cursor is highlighted wherever the file uses it.
Go to Symbol in Workspace (Ctrl+T) finds a declaration in any `.nox` file you have open or that a program you have open imports.
Blocks, lists, calls and runs of `//` comments fold.

### Colours and hints

Names are coloured by what they are, not only by how they look (semantic tokens).
The kinds are functions, classes, parameters, modules, the built-ins, and a `def` as read-only.

The name of each parameter shows before its argument in a call of a function that takes two or more (inlay hints).
It does not show where the argument is already a name of that parameter.
`editor.inlayHints.enabled` turns the hints off.
The path of an import is a link to the module's file (Ctrl+click).

### Quick fixes

What is never used or never runs is shown faded, and the light bulb (Ctrl+.) fixes it.

| Finding | The fix |
| --- | --- |
| A variable nobody uses | It is taken away with its line, or renamed `_x` to say it is meant to be. |
| Code after a `return` | It goes. |
| A name nothing declares | It is changed to the one in scope it is nearest to (`scroe` to `score`). |

### Profile

After a run with [`nox -p`](../docs/debugging.md#finding-where-the-time-goes) or `lucerna --profile`, the editor reads the `nox-profile.json` the run wrote.
Each line that took 0.1% of the run or more shows at its end how much of the time it took.
It also shows the time and how often the line ran.
The setting `nox.showProfile` turns that off.

### Formatting

Format Document (Shift+Alt+F) writes the file the one way, as [`nox -f`](../docs/tools.md#formatting) does.
With `"editor.formatOnSave": true` it does so at every save.

### Settings

| Setting | What it is |
| --- | --- |
| `nox.path` | The nox command, when it is not on `PATH`: for example `C:\\tools\\nox\\nox.exe`. |
| `nox.testCommand` | What runs the tests with `--test`, when not the nox command: an application that embeds Nox. |
| `nox.modules` | The modules the application running the scripts gives them, which are not files. |
| `nox.documents` | Markdown documents of those modules, for help and completion on their names. |
| `nox.libraries` | Folders where the application finds modules written in Nox. |
| `nox.showProfile` | Whether the times of a profile show at the ends of the lines. |

An import of one of `nox.modules` is not marked as missing, and its names are not judged.
The paths of `nox.documents` are relative to the folder of the workspace, or whole paths.
The modules of `nox.libraries` are checked and known like the program's own.
For a Lucerna game the modules are `["screen", "store", "games", "sound", "rl"]`, the libraries `["lib"]` and the test command `C:\\lucerna\\lucerna.exe`.

### Documents of an application's modules

The help on the standard library comes from [docs/stdlib.md](../docs/stdlib.md), and on an application's modules from its documents, read the same way.
A name is told by a row of a table: its first cell names it in backquotes, and its second says what it does.

```markdown
# The screen module

| Function | What it does |
| --- | --- |
| `screen.put(x, y, glyph, fg?, bg?)` | Writes one character. |
| `screen.cols()`, `screen.rows()` | The size of the grid. |
```

A name is written as `module.name(parameters)`, or as `module.name` when it is not called.
Under a heading that names the module it may stand without `module.`: `# The screen module`, or `### screen`.
`## Base functions` is the heading for those of no module.

A `##` heading other than `## Base functions` ends the module.
So a table of callbacks or options under one is not taken for its names, unless they are written with `module.`.
Everything else in the document is for people only.

### Tests

The Testing view lists the tests of the files named `*_test.nox` in the workspace.
They are the functions whose name starts with `test`, as the outline finds them.
It runs them, all, a file's or one, with [`nox -t`](../docs/tools.md#testing).
A failed test is marked at the line where its error was raised, with the error.
What the tests print shows in the Test Results.

Debug Test runs one in the debugger, with its breakpoints and the stop at its error as with F5.
Its line shows in the Debug Console.
The continuous run (the eye) runs the tests again at every save of a script.

An application that embeds Nox runs them with its own modules there when it serves `--test` itself.
It builds `cli/test.c` in and makes the VMs as it does its own: see `TestRunner` in `cli/test.h`.
`nox.testCommand` names it; for Lucerna that is the lucerna command.

### Debugging

F5 in a `.nox` file runs it in the debugger of the nox command, `nox --dap`.
Click left of a line number to set a breakpoint there, in the script or a module it imports.
A breakpoint set while the script runs takes hold at once.

When it stops, the stack and the local variables of each function are shown.
A list, a map or an object opens to show what is in it.
Resting the pointer on a name shows its value, and the buttons go on, step over, step into and step out.

| What stops the script | Note |
| --- | --- |
| A breakpoint | It can have a condition, a hit count and a log message. |
| `debug.break()` in a script | |
| An error that no `try` catches | It stops where it is raised, its message shown; Uncaught Errors under Breakpoints turns that off. |
| The pause button | |

| Part of a breakpoint | Example |
| --- | --- |
| A condition | `hero.hp < 5` |
| A hit count | `10`: from the 10th time on; `% 3`: every third. |
| A log message | `hp is {hero.hp}` is printed and the script goes on (a logpoint). |

Watches and the pointer show such expressions too (`hero.hp`, `items[1]`, `#items`); nothing is called.
While it is stopped, Set Value gives a variable, a list item or a map key a new value, written as a watch is.

The script's output and its errors show in the Debug Console.
A line typed there while it is stopped is an expression whose value is shown (`total`, `hero.hp`, written as a watch is).
Otherwise it is a command of [the debugger](../docs/debugging.md#the-debugger) (`where`, `locals`, `break 12`), answered there.

A `launch.json` names the script and what it is given:

```json
{
  "type": "nox",
  "request": "launch",
  "name": "Debug the game",
  "program": "${workspaceFolder}/main.nox",
  "args": ["one"],
  "stopOnEntry": false
}
```

### Debugging an application that embeds Nox

An application that embeds Nox debugs its scripts the same way when it serves the protocol with `--dap` itself.
It builds `cli/dap.c` in and runs the script as it does its own: see `DapRunner` in `cli/dap.h`.
`"runtime"` in the `launch.json` names it, and `"program"` is the script it runs.
For a Lucerna game they are `"runtime": "C:\\lucerna\\lucerna.exe"` and `"program": "${workspaceFolder}/games/avernus/main.nox"`.
Breakpoints in its modules written in Nox are known from `nox.libraries` (or the launch's own `"libraries"`).

Such an application may serve the console too, as Lucerna does.
Then a line typed in the Debug Console while the game runs is run between two frames, without stopping it.
`game.hero.hp = 99;` changes a value, and `game.level.depth` shows one.

Such a game can also go back, when the application sets `DapRunner.back`.
Step Back, when it is stopped, plays it again to before the player's last action and stops there.
So Continue makes the same turn happen again to its breakpoints.

### Versions

| Feature | Needs |
| --- | --- |
| The extension | nox 0.78.0 |
| Formatting, the outline | nox 0.80.0 |
| The pause button, breakpoints set while the script runs | nox 0.81.0 |
| The stop at an uncaught error | nox 0.84.0 |
| Conditions, hit counts and log messages of breakpoints | nox 0.85.0 |
| Folding, Set Value | nox 0.86.0 |
| The Testing view | nox 0.87.0 |
| An application's own test command | extension 0.9.0 |
| Debug Test | nox 0.89.0, extension 0.10.0 |
| The Debug Console while a game runs | nox 0.89.0, Lucerna 0.108.0 |
| Colours and hints | nox 0.90.0 |
| Step Back | nox 0.91.0, Lucerna 0.110.0 |
| Profile | nox 0.92.0, extension 0.12.0 |
| Expressions in the Debug Console | nox 0.93.2 |
| An application's own debugger (`"runtime"`) | extension 0.7.0 |

### Other editors

Any editor that speaks the Language Server Protocol can run `nox --lsp` the same way, with `modules` in its `initializationOptions`.
One that speaks the Debug Adapter Protocol can run `nox --dap` with the `launch` arguments above.
From VS Code 1.64 on, `.nox` files show the icon of Nox beside their names.
The grammar itself, `vscode/syntaxes/nox.tmLanguage.json`, is a TextMate grammar.
Sublime Text, TextMate and the tools built on them can load it as it is.

## Vim and Neovim

Copy the two files into the matching folders of `~/.vim` (Neovim: `~/.config/nvim`):

```sh
mkdir -p ~/.vim/syntax ~/.vim/ftdetect
cp editors/vim/syntax/nox.vim ~/.vim/syntax/
cp editors/vim/ftdetect/nox.vim ~/.vim/ftdetect/
```

or, with a plugin manager, point it at the `editors/vim` folder of a checkout.

## nano

Add one line to `~/.nanorc`, with the path of a checkout:

```
include "/path/to/nox/editors/nano/nox.nanorc"
```

## When the language changes

A new keyword, built-in function or module has to be added to all three: `vscode/syntaxes/nox.tmLanguage.json`, `vim/syntax/nox.vim` and `nano/nox.nanorc`.
