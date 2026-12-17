// The Nox extension: highlighting comes from the grammar; this starts the
// language server of the nox command (nox --lsp), which does the rest, and
// has the nox command debug scripts (nox --dap).
const path = require("path");
const vscode = require("vscode");
const { LanguageClient } = require("vscode-languageclient/node");

let client;

// Paths of a setting, those written relative to the first folder of the
// workspace made whole.
function paths(settings, key) {
  const folder = vscode.workspace.workspaceFolders && vscode.workspace.workspaceFolders[0];
  return (settings.get(key) || []).map((item) =>
    path.isAbsolute(item) || !folder ? item : path.join(folder.uri.fsPath, item)
  );
}

// Starts the server with the settings as they are now.
function start() {
  const settings = vscode.workspace.getConfiguration("nox");
  const command = noxCommand();
  client = new LanguageClient(
    "nox",
    "Nox",
    { command, args: ["--lsp"] },
    {
      documentSelector: [{ scheme: "file", language: "nox" }],
      // Modules the application running the scripts provides, such as a
      // game engine's screen: known to be there, their names not judged
      // unless a document says what they are; and the folders of its
      // modules written in Nox.
      initializationOptions: {
        modules: settings.get("modules") || [],
        documents: paths(settings, "documents"),
        libraries: paths(settings, "libraries"),
      },
      synchronize: {
        fileEvents: vscode.workspace.createFileSystemWatcher("**/*.nox"),
      },
    }
  );
  return client.start().catch((error) => {
    vscode.window.showWarningMessage(
      `Nox: could not start "${command} --lsp" (${error.message}). Set nox.path to the nox command, version 0.78.0 or later.`
    );
  });
}

function stop() {
  const stopping = client ? client.stop() : Promise.resolve();
  client = undefined;
  return stopping;
}

// The nox command of the settings.
function noxCommand() {
  return vscode.workspace.getConfiguration("nox").get("path") || "nox";
}

// Debugging: the nox command is the debug adapter, or the application of
// the launch's "runtime" (one that embeds Nox and serves --dap, as lucerna
// does). F5 with no launch.json debugs the script open in the editor.
const debugging = {
  createDebugAdapterDescriptor(session) {
    const runtime = session.configuration.runtime;
    return new vscode.DebugAdapterExecutable(runtime || noxCommand(), ["--dap"]);
  },
  resolveDebugConfiguration(folder, config) {
    if (!config.type && !config.request && !config.name) {
      const editor = vscode.window.activeTextEditor;
      if (editor && editor.document.languageId === "nox") {
        config.type = "nox";
        config.name = "Debug this script";
        config.request = "launch";
        config.program = "${file}";
      }
    }
    if (!config.program) {
      return vscode.window.showInformationMessage("Nox: no script to debug.").then(() => undefined);
    }
    return config;
  },
};

function activate(context) {
  start();
  context.subscriptions.push(
    vscode.debug.registerDebugAdapterDescriptorFactory("nox", debugging),
    vscode.debug.registerDebugConfigurationProvider("nox", debugging)
  );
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
