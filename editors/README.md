# Editor support

Syntax highlighting for `.nox` files. Each one knows the keywords, the built-in functions and modules, numbers, strings with their escapes and `%( )` interpolation, and comments (block comments nest).

## Visual Studio Code

Copy or link the `vscode` folder into the extensions folder under the name `nox-language` and restart the editor:

```sh
ln -s "$PWD/editors/vscode" ~/.vscode/extensions/nox-language
```

On Windows the folder is `%USERPROFILE%\.vscode\extensions`. From VS Code 1.64 on, `.nox` files show the icon of Nox beside their names. The grammar itself, `vscode/syntaxes/nox.tmLanguage.json`, is a TextMate grammar: Sublime Text, TextMate and the tools built on them can load it as it is.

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
