/* The reducer of the nox command: nox --reduce. */

#ifndef NOX_CLI_REDUCE_H
#define NOX_CLI_REDUCE_H

/* Runs the script [path] with [arguments] in os.args and, if an error ends
 * it, makes the smallest script that still ends with that error (its kind
 * and message) with nox_reduce, and writes it beside the script as
 * NAME.reduced.nox. Each try runs in a VM of its own with the command's
 * libraries and modules, printing nothing, stopped after a step limit.
 * Returns 0 when it wrote the file, 1 when the script does not fail. */
int reduceFile(const char *path, const char *const *arguments, int count);

#endif
