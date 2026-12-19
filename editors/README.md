# Editor support

Syntax highlighting for `.nox` files, and in VS Code errors marked as you type, help on names, completion, going to where a name is declared, finding its uses, renaming it, quick fixes and a debugger. Each grammar knows the keywords, the built-in functions and modules, numbers, strings with their escapes and `%( )` interpolation, and comments (block comments nest).

## Visual Studio Code

Install `nox-vscode.vsix` from the [`latest` release](https://github.com/Aerobird98/nox/releases/tag/latest): in VS Code, Extensions, `...`, Install from VSIX. From a checkout, install the language client into the folder once and link it into the extensions folder under the name `nox-language`, then restart the editor:

```sh
(cd editors/vscode && npm install --omit=dev)
ln -s "$PWD/editors/vscode" ~/.vscode/extensions/nox-language
```

On Windows the folder is `%USERPROFILE%\.vscode\extensions`.

The extension starts the language server of the nox command, `nox --lsp`. A file is checked with its program: the `main.nox` of its folder when there is one.

- **Errors as you type**: syntax errors, and what [`nox -c`](../docs/tools.md#checking-a-program-without-running-it) finds, in the files you have open and in the modules they import.
- **Going to names**: Go to Definition (F12) goes to where a name is declared, also in another module (from an import, to the module's file). Find All References lists its uses in every file of the program. Rename Symbol (F2) changes it everywhere. The name of `import shapes;` is the module's too and is not renamed; that of `import shapes as s;` is.
- **Help and completion**: resting the pointer on a name shows the line that declares it and the `//` comment above that line (for a built-in, what the [standard library](../docs/stdlib.md) says). Typing offers the variables in scope, and after `module.` the module's names. Inside the parentheses of a call it shows the parameters. It knows variables, modules and the fields of imported modules (`shapes.area` is the key `area` of the map `shapes.nox` returns); the fields of other maps and of objects are only known when the program runs.
- **Outline and symbols**: the outline (Ctrl+Shift+O, and the Outline view) lists the declarations of the file, a class holding its fields and methods. A name under the cursor is highlighted wherever the file uses it. Go to Symbol in Workspace (Ctrl+T) finds a declaration in any `.nox` file you have open or that a program you have open imports. Blocks, lists, calls and runs of `//` comments fold (from nox 0.86.0).
- **Colours and hints**: names are coloured by what they are, not only by how they look: functions, classes, parameters, modules, the built-ins, and a `def` as read-only (semantic tokens). The name of each parameter shows before its argument in a call of a function that takes two or more, unless the argument is already a name of that parameter (inlay hints; `editor.inlayHints.enabled` turns them off). The path of an import is a link to the module's file (Ctrl+click). From nox 0.90.0.
- **Quick fixes**: what is never used or never runs is shown faded, and the light bulb (Ctrl+.) fixes it. A variable nobody uses is taken away with its line, or renamed `_x` to say it is meant to be; the code after a `return` goes; a name nothing declares is changed to the one in scope it is nearest to (`scroe` to `score`).
- **Profile**: after a run with [`nox -p`](../docs/tools.md#finding-where-the-time-goes) (or `lucerna --profile`), each line that took 0.1% of the run or more shows at its end how much of the time it took, the time and how often it ran, from the `nox-profile.json` the run wrote. The setting `nox.showProfile` turns that off (nox 0.92.0, extension 0.12.0).
- **Formatting**: Format Document (Shift+Alt+F) writes the file the one way, as [`nox -f`](../docs/tools.md#formatting) does. With `"editor.formatOnSave": true` it does so at every save.

Its settings:

- `nox.path`: the nox command, 0.78.0 or later (0.80.0 to format and for the outline), when it is not on `PATH` (for example `C:\\tools\\nox\\nox.exe`).
- `nox.testCommand`: what runs the tests with `--test`, when not the nox command: an application that embeds Nox, such as `C:\\lucerna\\lucerna.exe`.
- `nox.modules`: the modules the application running the scripts gives them, which are not files: for a Lucerna game `["screen", "store", "games", "sound", "rl"]`. An import of one is not marked as missing, and its names are not judged.
- `nox.documents`: markdown documents of those modules, for help and completion on their names (see below). Relative to the folder of the workspace, or whole paths.
- `nox.libraries`: folders where the application finds modules written in Nox, which are then checked and known like the program's own: for Lucerna `["lib"]`.

The help on the standard library comes from [docs/stdlib.md](../docs/stdlib.md), and on an application's modules from its documents, read the same way. A name is told by a row of a table: its first cell names it in backquotes, and its second says what it does.

```markdown
# The screen module

| Function | What it does |
| --- | --- |
| `screen.put(x, y, glyph, fg?, bg?)` | Writes one character. |
| `screen.cols()`, `screen.rows()` | The size of the grid. |
```

A name is written as `module.name(parameters)`, as `module.name` when it is not called, or without `module.` under a heading that names the module: `# The screen module`, or `### screen` (`## Base functions` for those of no module). A `##` heading other than `## Base functions` ends the module, so a table of callbacks or options under one is not taken for its names, unless they are written with `module.`. Everything else in the document is for people only.

### Tests

The Testing view lists the tests of the files named `*_test.nox` in the workspace (the functions whose name starts with `test`, as the outline finds them) and runs them, all, a file's or one, with [`nox -t`](../docs/tools.md#testing) (nox 0.87.0 or later): a failed test is marked at the line where its error was raised, with the error. What the tests print shows in the Test Results. Debug Test runs one in the debugger, its breakpoints and the stop at its error as with F5, and its line in the Debug Console (nox 0.89.0, extension 0.10.0); the continuous run (the eye) runs the tests again at every save of a script. An application that embeds Nox runs them with its own modules there when it serves `--test` itself (it builds `cli/test.c` in and makes the VMs as it does its own: see `TestRunner` in `cli/test.h`); `nox.testCommand` names it (for Lucerna: the lucerna command; extension 0.9.0).

### Debugging

F5 in a `.nox` file runs it in the debugger of the nox command, `nox --dap`: click left of a line number to set a breakpoint there, in the script or a module it imports; when it stops, the stack and the local variables of each function are shown (a list, a map or an object opens to show what is in it), resting the pointer on a name shows its value, and the buttons go on, step over, step into and step out. The script's output and its errors show in the Debug Console, and a line typed there while it is stopped is an expression whose value is shown (`total`, `hero.hp`, written as a watch is; from nox 0.93.2), or else a command of [the debugger](../docs/tools.md#the-debugger) (`where`, `locals`, `break 12`), answered there. `debug.break()` in a script stops it too, and so does an error that no `try` catches, where it is raised, its message shown (Uncaught Errors under Breakpoints turns that off; from nox 0.84.0), and the pause button; a breakpoint set while the script runs takes hold at once (both from nox 0.81.0). While a game made with an application that serves the console runs (Lucerna 0.108.0 on), a line typed in the Debug Console runs between two frames, without stopping it: `game.hero.hp = 99;`, or `game.level.depth` to see a value (from nox 0.89.0). Such a game can also go back: Step Back, when it is stopped, plays it again to before the player's last action and stops there, so Continue makes the same turn happen again to its breakpoints (nox 0.91.0, an application that sets `DapRunner.back`: Lucerna 0.110.0 on). A breakpoint can have a condition (`hero.hp < 5`), a hit count (`10`: from the 10th time on; `% 3`: every third) and a log message (a logpoint: `hp is {hero.hp}` is printed and the script goes on); watches and the pointer show such expressions too (`hero.hp`, `items[1]`, `#items`; nothing is called), from nox 0.85.0. While it is stopped, Set Value on a variable (or a list item, or a map key) gives it a new value, written as a watch is (from nox 0.86.0). A `launch.json` names the script and what it is given:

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

An application that embeds Nox debugs its scripts the same way when it serves the protocol with `--dap` itself (it builds `cli/dap.c` in and runs the script as it does its own: see `DapRunner` in `cli/dap.h`). `"runtime"` in the `launch.json` names it, and `"program"` is the script it runs: for a Lucerna game, `"runtime": "C:\\lucerna\\lucerna.exe"` and `"program": "${workspaceFolder}/games/avernus/main.nox"` (extension 0.7.0). Breakpoints in its modules written in Nox are known from `nox.libraries` (or the launch's own `"libraries"`).

Any editor that speaks the Language Server Protocol can run `nox --lsp` the same way, with `modules` in its `initializationOptions`, and one that speaks the Debug Adapter Protocol `nox --dap` with the `launch` arguments above. From VS Code 1.64 on, `.nox` files show the icon of Nox beside their names. The grammar itself, `vscode/syntaxes/nox.tmLanguage.json`, is a TextMate grammar: Sublime Text, TextMate and the tools built on them can load it as it is.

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
