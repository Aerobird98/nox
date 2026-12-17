/* The test runner of the nox command: nox -t. */

#ifndef NOX_CLI_TEST_H
#define NOX_CLI_TEST_H

/* Runs the tests of each file of [paths]: the file runs as a script, then
 * each function its top level declares whose name starts with `test`, in
 * order. A path written FILE:NAME runs only the test NAME of FILE. Prints
 * a line for each test, `ok` or `FAIL`, with the file, line and name, and
 * under a failure its error, indented. Returns 0 when every test passed,
 * 65 for a syntax error, 70 when a test or a script failed. */
int runTests(const char *const *paths, int count);

#endif
