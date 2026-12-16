# Editor support

Syntax highlighting for `.nox` files, and in VS Code errors marked as you type, help on names, completion, going to where a name is declared, finding its uses and renaming it. Each grammar knows the keywords, the built-in functions and modules, numbers, strings with their escapes and `%( )` interpolation, and comments (block comments nest).

## Visual Studio Code

Install `nox-vscode.vsix` from the [`latest` release](https://github.com/Aerobird98/nox/releases/tag/latest): in VS Code, Extensions, `...`, Install from VSIX. From a checkout, install the language client into the folder once and link it into the extensions folder under the name `nox-language`, then restart the editor:

```sh
(cd editors/vscode && npm install --omit=dev)
ln -s "$PWD/editors/vscode" ~/.vscode/extensions/nox-language
```

On Windows the folder is `%USERPROFILE%\.vscode\extensions`.

The extension starts the language server of the nox command, `nox --lsp`, which marks syntax errors and what [`nox -c`](../docs/building.md#checking-a-program-without-running-it) finds in the files you have open, as you type, and in the modules they import. A file is checked with its program: the `main.nox` of its folder when there is one. It also knows what each name stands for: Go to Definition (F12) goes to where it is declared, also in another module (from an import, to the module's file); Find All References lists its uses in every file of the program; Rename Symbol (F2) changes it everywhere. Resting the pointer on a name shows the line that declares it and the `//` comment above that line (for a built-in, what the [standard library](../docs/stdlib.md) says); typing offers the variables in scope, and after `module.` the module's names; inside the parentheses of a call it shows the parameters. It knows variables, the fields of imported modules (`shapes.area` is the key `area` of the map `shapes.nox` returns) and modules; the fields of other maps and of objects are only known when the program runs. The name of `import shapes;` is the module's too and is not renamed; that of `import shapes as s;` is. Two settings:

- `nox.path`: the nox command, 0.74.0 or later, when it is not on `PATH` (for example `C:\\tools\\nox\\nox.exe`).
- `nox.modules`: the modules the application running the scripts gives them, which are not files: for a Lucerna game `["screen", "store", "games", "sound", "rl", "turn"]`. An import of one is not marked as missing, and its names are not judged.

Any editor that speaks the Language Server Protocol can run `nox --lsp` the same way, with `modules` in its `initializationOptions`. From VS Code 1.64 on, `.nox` files show the icon of Nox beside their names. The grammar itself, `vscode/syntaxes/nox.tmLanguage.json`, is a TextMate grammar: Sublime Text, TextMate and the tools built on them can load it as it is.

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
