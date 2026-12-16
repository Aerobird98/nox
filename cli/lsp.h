/* nox --lsp: a language server for editors, on standard input and output. */

#ifndef nox_cli_lsp_h
#define nox_cli_lsp_h

// Serves one editor until it says exit; gives the code the command ends with.
int runLanguageServer(void);

#endif
