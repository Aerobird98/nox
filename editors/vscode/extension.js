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
    // The application's modules written in Nox, so their breakpoints are
    // known (nox.libraries, unless the launch names its own).
    if (!config.libraries) {
      config.libraries = paths(vscode.workspace.getConfiguration("nox"), "libraries");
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

  // What a request asks for, file by file: the file's item, its tests to
  // run, and the argument of --test (FILE, or FILE:NAME for one test).
  async function asked(request) {
    const items = request.include ? [...request.include] : [];
    if (items.length === 0) {
      controller.items.forEach((file) => items.push(file));
    }
    const runs = [];
    for (const item of items) {
      const file = item.parent ? item.parent : await discover(item.uri);
      const tests = [];
      if (item.parent) {
        tests.push(item);
      } else {
        file.children.forEach((test) => tests.push(test));
      }
      runs.push({ file, tests, arg: item.parent ? `${item.uri.fsPath}:${item.label}` : item.uri.fsPath });
    }
    return runs;
  }

  async function runAll(request, token) {
    const run = controller.createTestRun(request);
    for (const { file, tests, arg } of await asked(request)) {
      if (token.isCancellationRequested) {
        break;
      }
      tests.forEach((test) => run.started(test));
      await runTests(run, file, tests, arg, token);
    }
    run.end();
  }

  // Run: once, or (continuously) again at every save of a script until
  // stopped.
  const running = controller.createRunProfile(
    "Run",
    vscode.TestRunProfileKind.Run,
    async (request, token) => {
      await runAll(request, token);
      if (request.continuous) {
        const saved = vscode.workspace.onDidSaveTextDocument((document) => {
          if (document.languageId === "nox" && !token.isCancellationRequested) {
            runAll(request, token);
          }
        });
        token.onCancellationRequested(() => saved.dispose());
      }
    },
    true
  );
  running.supportsContinuousRun = true;

  // Debug: each test in the debugger (a launch with "test"), one after the
  // other; it passed if its run ended with 0.
  controller.createRunProfile("Debug", vscode.TestRunProfileKind.Debug, async (request, token) => {
    const run = controller.createTestRun(request);
    for (const { file, tests } of await asked(request)) {
      for (const test of tests) {
        if (token.isCancellationRequested) {
          break;
        }
        run.started(test);
        const code = await debugTest(file, test);
        if (code === 0) {
          run.passed(test);
        } else {
          run.failed(test, new vscode.TestMessage("The test failed: the Debug Console says how."));
        }
      }
    }
    run.end();
  });
}

// The code each debug session ended with, by its id, as its adapter told
// it (the "exited" event).
const exitCodes = new Map();
const tracking = {
  createDebugAdapterTracker(session) {
    return {
      onDidSendMessage(message) {
        if (message.type === "event" && message.event === "exited") {
          exitCodes.set(session.id, message.body.exitCode);
        }
      },
    };
  },
};

// Debugs one test of a file; gives the code the run ended with (undefined
// if it did not start or was stopped).
async function debugTest(file, test) {
  const name = `Test ${test.label} (${path.basename(file.uri.fsPath)})`;
  const config = { type: "nox", request: "launch", name, program: file.uri.fsPath, test: test.label };
  const runtime = vscode.workspace.getConfiguration("nox").get("testCommand");
  if (runtime) {
    config.runtime = runtime;
  }
  return new Promise((resolve) => {
    let session;
    const started = vscode.debug.onDidStartDebugSession((s) => {
      if (s.name === name) {
        session = s;
      }
    });
    const ended = vscode.debug.onDidTerminateDebugSession((s) => {
      if (session && s.id === session.id) {
        started.dispose();
        ended.dispose();
        resolve(exitCodes.get(s.id));
        exitCodes.delete(s.id);
      }
    });
    vscode.debug.startDebugging(vscode.workspace.getWorkspaceFolder(file.uri), config).then((ok) => {
      if (!ok) {
        started.dispose();
        ended.dispose();
        resolve(undefined);
      }
    });
  });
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

// The profile of the last run (nox -p, lucerna --profile): the time of
// each line from nox-profile.json, shown at the end of the line. A line
// that took less than PROFILE_LEAST of the run shows nothing.
const PROFILE_FILE = "**/nox-profile.json";
const PROFILE_LEAST = 0.001;

function profiling(context) {
  const decoration = vscode.window.createTextEditorDecorationType({
    after: { color: new vscode.ThemeColor("editorCodeLens.foreground"), margin: "0 0 0 2em" },
    overviewRulerColor: new vscode.ThemeColor("editorOverviewRuler.warningForeground"),
    overviewRulerLane: vscode.OverviewRulerLane.Right,
  });
  let times = new Map();  // A file's path: its lines, line -> [runs, seconds, share].
  const key = (file) => (process.platform === "win32" ? path.normalize(file).toLowerCase() : path.normalize(file));

  function show(editor) {
    const lines = editor.document.languageId === "nox" && vscode.workspace.getConfiguration("nox").get("showProfile")
      ? times.get(key(editor.document.uri.fsPath)) : undefined;
    const shown = [];
    for (const [line, [runs, seconds, share]] of lines || []) {
      if (share < PROFILE_LEAST || line < 1 || line > editor.document.lineCount) {
        continue;
      }
      const end = editor.document.lineAt(line - 1).range.end;
      const time = seconds >= 1 ? seconds.toFixed(2) + " s" : (seconds * 1000).toFixed(seconds >= 0.01 ? 0 : 1) + " ms";
      const percent = (share * 100).toFixed(1) + "%";
      shown.push({
        range: new vscode.Range(end, end),
        hoverMessage: `${percent} of the run's time at this line, ${time}, in ${runs} runs`,
        renderOptions: { after: { contentText: `${percent}  ${time}  \u00d7${runs}` } },
      });
    }
    editor.setDecorations(decoration, shown);
  }

  // A file just made may still be being written: one that is no JSON
  // yet is read again a little later, a few times.
  function read(uri, tries = 10) {
    vscode.workspace.fs.readFile(uri).then((bytes) => {
      let profile;
      try {
        profile = JSON.parse(Buffer.from(bytes).toString("utf8"));
      } catch (error) {
        if (tries > 1) {
          setTimeout(() => read(uri, tries - 1), 200);
        }
        return;
      }
      times = new Map();
      const folder = path.dirname(uri.fsPath);
      for (const [file, lines] of Object.entries(profile.files || {})) {
        const whole = path.isAbsolute(file) ? file : path.join(folder, file);
        times.set(key(whole), new Map(lines.map(([line, runs, seconds]) =>
          [line, [runs, seconds, profile.seconds > 0 ? seconds / profile.seconds : 0]])));
      }
      vscode.window.visibleTextEditors.forEach(show);
    }, () => {});
  }

  const watcher = vscode.workspace.createFileSystemWatcher(PROFILE_FILE);
  watcher.onDidCreate((uri) => read(uri));
  watcher.onDidChange((uri) => read(uri));
  watcher.onDidDelete(() => {
    times = new Map();
    vscode.window.visibleTextEditors.forEach(show);
  });
  vscode.workspace.findFiles(PROFILE_FILE, "**/node_modules/**", 1).then((found) => found.forEach((uri) => read(uri)));
  context.subscriptions.push(
    decoration,
    watcher,
    vscode.window.onDidChangeVisibleTextEditors((editors) => editors.forEach(show)),
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration("nox.showProfile")) {
        vscode.window.visibleTextEditors.forEach(show);
      }
    })
  );
}

function activate(context) {
  start();
  testing(context);
  profiling(context);
  context.subscriptions.push(
    vscode.debug.registerDebugAdapterDescriptorFactory("nox", debugging),
    vscode.debug.registerDebugConfigurationProvider("nox", debugging),
    vscode.debug.registerDebugAdapterTrackerFactory("nox", tracking)
  );
  // A changed setting starts the server again with it.
  context.subscriptions.push(
    vscode.workspace.onDidChangeConfiguration((event) => {
      if (event.affectsConfiguration("nox") && !event.affectsConfiguration("nox.showProfile")) {
        stop().then(start);
      }
    })
  );
}

module.exports = { activate, deactivate: stop };
