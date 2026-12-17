/* nox --dap: a debug adapter for editors, on standard input and output. */

#ifndef nox_cli_dap_h
#define nox_cli_dap_h

// Serves one editor's debugging session until it disconnects; gives the
// code the command ends with.
int runDebugAdapter(void);

#endif
