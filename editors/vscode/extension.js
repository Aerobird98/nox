// The Nox extension: highlighting comes from the grammar; this starts the
// language server of the nox command (nox --lsp), which does the rest, and
// has the nox command debug scripts (nox --dap) and run tests (nox -t).
const { spawn } = require("child_process");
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

// What runs the tests: nox.testCommand, an application that embeds Nox and
// serves --test with its own modules (lucerna), else the nox command.
function testCommand() {
  return vscode.workspace.getConfiguration("nox").get("testCommand") || noxCommand();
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

// Tests, in the Testing view: the functions named test... of the files
// named *_test.nox. Which they are is asked of the language server's
// outline; nox --test runs them and says how each went (see runTests).
const TEST_FILES = "**/*_test.nox";

function testing(context) {
  const controller = vscode.tests.createTestController("nox", "Nox");
  context.subscriptions.push(controller);

  // The item of a file, with an item for each of its tests.
  async function discover(uri) {
    let file = controller.items.get(uri.toString());
    if (!file) {
      file = controller.createTestItem(uri.toString(), path.basename(uri.fsPath), uri);
      controller.items.add(file);
    }
    const symbols = (await vscode.commands.executeCommand("vscode.executeDocumentSymbolProvider", uri)) || [];
    const tests = symbols
      .filter((symbol) => symbol.kind === vscode.SymbolKind.Function && /^test/.test(symbol.name))
      .map((symbol) => {
        const test = controller.createTestItem(`${uri.toString()}:${symbol.name}`, symbol.name, uri);
        test.range = symbol.range;
        return test;
      });
    file.children.replace(tests);
    return file;
  }

  controller.resolveHandler = async (item) => {
    if (item) {
      return;
    }
    for (const uri of await vscode.workspace.findFiles(TEST_FILES, "**/node_modules/**")) {
      await discover(uri);
    }
  };
  const watcher = vscode.workspace.createFileSystemWatcher(TEST_FILES);
  watcher.onDidCreate(discover);
  watcher.onDidChange(discover);
  watcher.onDidDelete((uri) => controller.items.delete(uri.toString()));
  context.subscriptions.push(watcher);

  controller.createRunProfile(
    "Run",
    vscode.TestRunProfileKind.Run,
    async (request, token) => {
      const run = controller.createTestRun(request);
      const asked = request.include || [];
      if (asked.length === 0) {
        controller.items.forEach((file) => asked.push(file));
      }
      for (const item of asked) {
        if (token.isCancellationRequested) {
          break;
        }
        const file = item.parent ? item.parent : await discover(item.uri);
        const tests = item.parent ? [item] : [];
        file.children.forEach((test) => item.parent || tests.push(test));
        tests.forEach((test) => run.started(test));
        const arg = item.parent ? `${item.uri.fsPath}:${item.label}` : item.uri.fsPath;
        await runTests(run, file, tests, arg, token);
      }
      run.end();
    },
    true
  );
}

// Runs the tests of [arg] (testCommand --test) and tells [run] how each of
// [tests] went from what it prints: a line "ok   FILE:LINE NAME" or
// "FAIL FILE:LINE NAME" for each test, the error of a failure under it
// indented by four spaces; the rest is what the tests printed.
function runTests(run, file, tests, arg, token) {
  return new Promise((resolve) => {
    const byName = new Map(tests.map((test) => [test.label, test]));
    const told = new Set();
    let failing = null;
    let rest = "";
    const finishFailure = () => {
      if (failing) {
        const message = new vscode.TestMessage(failing.text.join("\n"));
        message.location = new vscode.Location(file.uri, new vscode.Position(failing.line - 1, 0));
        // A script that fails before its tests fails them all.
        const failed = failing.test === file ? tests.filter((test) => !told.has(test)) : [failing.test];
        failed.forEach((test) => {
          told.add(test);
          run.failed(test, message);
        });
        failing = null;
      }
    };
    const readLine = (line) => {
      const result = /^(ok  |FAIL) (.*):(\d+)(?: (\w+))?$/.exec(line);
      if (failing && line.startsWith("    ")) {
        failing.text.push(line.slice(4));
        return;
      }
      finishFailure();
      if (result) {
        const test = result[4] ? byName.get(result[4]) : file;
        if (test) {
          told.add(test);
          if (result[1] === "ok  ") {
            run.passed(test);
          } else {
            failing = { test, line: Number(result[3]), text: [] };
          }
          return;
        }
      }
      if (!/^\d+ passed, \d+ failed$/.test(line)) {
        run.appendOutput(line + "\r\n");
      }
    };
    const command = testCommand();
    const child = spawn(command, ["--test", arg], { cwd: path.dirname(file.uri.fsPath) });
    token.onCancellationRequested(() => child.kill());
    child.stdout.on("data", (data) => {
      const lines = (rest + data.toString()).split(/\r?\n/);
      rest = lines.pop();
      lines.forEach(readLine);
    });
    child.stderr.on("data", (data) => run.appendOutput(data.toString().replace(/\r?\n/g, "\r\n")));
    child.on("error", (error) => {
      tests.forEach((test) => run.errored(test, new vscode.TestMessage(`Could not start "${command} --test" (${error.message}). Set nox.path to the nox command, 0.87.0 or later, or nox.testCommand.`)));
      resolve();
    });
    child.on("close", () => {
      if (rest) {
        readLine(rest);
      }
      finishFailure();
      tests.filter((test) => !told.has(test)).forEach((test) => run.skipped(test));
      resolve();
    });
  });
}

function activate(context) {
  start();
  testing(context);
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
