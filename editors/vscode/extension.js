// The Nox extension: highlighting comes from the grammar; this starts the
// language server of the nox command (nox --lsp), which marks syntax
// errors and what `nox -c` finds while you type.
const vscode = require("vscode");
const { LanguageClient } = require("vscode-languageclient/node");

let client;

// Starts the server with the settings as they are now.
function start() {
  const settings = vscode.workspace.getConfiguration("nox");
  const command = settings.get("path") || "nox";
  client = new LanguageClient(
    "nox",
    "Nox",
    { command, args: ["--lsp"] },
    {
      documentSelector: [{ scheme: "file", language: "nox" }],
      // Modules the application running the scripts provides, such as a
      // game engine's screen: known to be there, their names not judged.
      initializationOptions: { modules: settings.get("modules") || [] },
      synchronize: {
        fileEvents: vscode.workspace.createFileSystemWatcher("**/*.nox"),
      },
    }
  );
  return client.start().catch((error) => {
    vscode.window.showWarningMessage(
      `Nox: could not start "${command} --lsp" (${error.message}). Set nox.path to the nox command, version 0.74.0 or later.`
    );
  });
}

function stop() {
  const stopping = client ? client.stop() : Promise.resolve();
  client = undefined;
  return stopping;
}

function activate(context) {
  start();
  // A changed setting starts the server again with it.
  context.subscriptions.push(
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration("nox")) {
        stop().then(start);
      }
    })
  );
}

module.exports = { activate, deactivate: stop };
