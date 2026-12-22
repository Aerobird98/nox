# The nox command

For whoever runs Nox scripts: the REPL, running a script, and every option of the command.
What the tools behind the options do is in [Checking, formatting and testing](tools.md) and [Profiling and debugging](debugging.md).

## The REPL

Once you’ve got it built and running without *argument*s, it drops you into a **REPL** — an interactive session.
You can type in chunks of code and it will evaluate them immediately.
An _expression_ typed without its semicolon is evaluated and its _value_ printed.
Input that isn’t finished yet, like a function whose block is still open, continues on the next line.
An empty line gives up on it.

```
×> 1 + 2
3
×> fun double(n) {
..   return n * 2;
.. }
×> double(21)
42
```

On a terminal the REPL has a line editor of its own.
No library is needed for it, and it works in the Windows console from Windows 10 on.

| Feature | What it does |
| --- | --- |
| Editing | The arrow keys, `Home`, `End`, `Backspace` and `Delete` work, and `Ctrl`+arrows move by words. |
| Several lines | Unfinished input continues on a new, indented line, and the up and down arrows move between its lines. |
| Pasting | Pasted text keeps its line breaks. |
| History | On the first and last line, the up and down arrows bring back earlier inputs, each as a whole. |
| Completion | `Tab` completes keywords, globals, modules after `import`, and members after `.` or `->`: `math.fl` becomes `math.floor`. |
| Colors | The input is colored as you type, values and errors as they are printed. |

The history is kept in `.nox_history` in your home directory.
When several names fit, `Tab` completes as far as they agree and then lists them.
Setting the `NO_COLOR` environment variable turns the colors off.

| Key | Does |
| --- | --- |
| `Ctrl+A`, `Ctrl+E` | Moves to the start or the end of the line. |
| `Ctrl+U`, `Ctrl+K` | Deletes to the start or to the end of the line. |
| `Ctrl+W` | Deletes the word before the cursor. |
| `Ctrl+L` | Clears the screen. |
| `Ctrl+C` | Abandons the input, or stops the script that is running and returns to the prompt. |
| `Ctrl+D` | Leaves the REPL, on an empty prompt. |

When its input or output is not a terminal (a pipe, a file), the REPL reads plain lines and uses no colors.

## Running a script

Given the path of a script, it runs the script.
Scripts are usually stored in plain text files with a `.nox` file extension, though any file that holds valid source code will do.
Whatever follows the script on the command line is for the script, which finds it as a list of strings in `os.args`:

```
nox greet.nox Ada "Grace Hopper"     # os.args is ["Ada", "Grace Hopper"]
```

## Options

The options that run a script pass the arguments after it on to `os.args`.

| Option | Does | More |
| --- | --- | --- |
| `-e code`, `--eval code` | Runs the code given instead of a file: `nox -e "print(1 + 2);"`. | |
| `-c script`, `--check script` | Looks for mistakes in the script and every module it imports, running none of them. | [Checking](tools.md#checking-a-program-without-running-it) |
| `-f script...`, `--format script...` | Writes the scripts the one way Nox code is written, in place. | [Formatting](tools.md#formatting) |
| `-p script`, `--profile script` | Runs the script, and when it ends tells where its time went. | [Profiling](debugging.md#finding-where-the-time-goes) |
| `-C script`, `--coverage script` | Runs the script and writes which of its lines ran into `lcov.info`. | [Coverage](debugging.md#which-lines-ran) |
| `-r script`, `--report script` | Runs the script and, if an error ends it, writes the error and the variables of each running function into `nox-report.json`. | [Reports](debugging.md#what-a-failure-saw) |
| `-R script`, `--reduce script` | If the script fails, writes the smallest script that fails the same way as `script.reduced.nox`. | [Reducing](debugging.md#the-smallest-script-that-fails) |
| `-t script...`, `--test script...` | Runs the tests of the scripts: each function named `test...`. | [Testing](tools.md#testing) |
| `-d script`, `--debug script` | Runs the script in the debugger. | [The debugger](debugging.md#the-debugger) |
| `--dap` | Debugs for an editor: the debug adapter protocol on standard input and output. | [Editors](../editors/README.md#debugging) |
| `--lsp` | Serves an editor: the language server protocol on standard input and output. | [Editors](../editors/README.md#visual-studio-code) |
| `-v`, `--version` | Prints the version, as `nox 0.58.0`. | |
| `-h`, `--help` | Prints a summary of the options. | |
| `--` | Says that the next argument is the script, even if its name starts with a dash. | |

## Exit codes

When the script ends, the command ends with a code other programs can read.

| Code | When |
| --- | --- |
| 0 | The script returned no number from its top level. |
| 0 to 255 | The number the script returned from its top level (`return 3;`). |
| 1 | The script returned a number outside 0 to 255. |
| 64 | A wrong option. |
| 65 | A syntax error, or anything `--check` finds. |
| 70 | An error while running. |
| 74 | A file that cannot be read. |
