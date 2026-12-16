#!/usr/bin/env python3
"""Tests the language server of the nox command (nox --lsp): talks to it as
an editor does and checks what it says back.

Usage: tools/test_lsp.py path/to/nox
"""
import json
import os
import subprocess
import sys
import tempfile
from urllib.parse import quote


class Editor:
    """The editor's side of the protocol: framed JSON both ways."""

    def __init__(self, nox):
        self.process = subprocess.Popen([nox, "--lsp"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.next_id = 1
        self.diagnostics = {}

    def send(self, message):
        body = json.dumps(dict(jsonrpc="2.0", **message)).encode("utf-8")
        self.process.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.process.stdin.flush()

    def receive(self):
        length = None
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise EOFError("the server closed its output")
            if line in (b"\r\n", b"\n"):
                break
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        message = json.loads(self.process.stdout.read(length).decode("utf-8"))
        if message.get("method") == "textDocument/publishDiagnostics":
            self.diagnostics[message["params"]["uri"]] = message["params"]["diagnostics"]
        return message

    def request(self, method, params):
        id_ = self.next_id
        self.next_id += 1
        self.send(dict(id=id_, method=method, params=params))
        while True:
            message = self.receive()
            if message.get("id") == id_:
                return message

    def notify(self, method, params, until=()):
        """Sends a notification and reads what the server sends, until it has
        sent the diagnostics of every file in [until]."""
        self.send(dict(method=method, params=params))
        waiting = set(until)
        while waiting:
            message = self.receive()
            waiting.discard(message.get("params", {}).get("uri"))


def uri(path):
    return "file://" + quote(path.replace("\\", "/") if path.startswith("/") else "/" + path.replace("\\", "/"))


def main():
    nox = sys.argv[1] if len(sys.argv) > 1 else "./nox"
    folder = tempfile.mkdtemp()
    files = {
        "main.nox": "import shapes;\nimport screen;\nprint(shapes.aera(1, 2), screen.anything);\n",
        "shapes.nox": "fun area(w, h) { var spare = 1; return w * h; }\nreturn [area = area];\n",
        "other.nox": "var x = 1;\nprint(x é);\n",
    }
    for name, text in files.items():
        with open(os.path.join(folder, name), "w", encoding="utf-8") as file:
            file.write(text)
    main_uri, shapes_uri, other_uri = (uri(os.path.join(folder, n)) for n in ("main.nox", "shapes.nox", "other.nox"))

    failed = []

    def expect(name, condition):
        if not condition:
            failed.append(name)
            print("FAIL lsp: %s" % name)

    editor = Editor(nox)
    answer = editor.request("initialize", {"processId": None, "rootUri": None, "capabilities": {},
                                           "initializationOptions": {"modules": ["screen"]}})
    expect("initialize answers with full sync", answer["result"]["capabilities"]["textDocumentSync"] == 1)
    expect("initialize names the server", answer["result"]["serverInfo"]["name"] == "nox")
    editor.notify("initialized", {})

    # Opening main.nox checks the program: the finding in shapes.nox is
    # shown in that file too, though it is not open.
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": main_uri, "languageId": "nox", "version": 1,
                                                            "text": files["main.nox"]}}, until=(main_uri, shapes_uri))
    main = editor.diagnostics.get(main_uri, [])
    expect("a missing name of a module is found", any("has no 'aera'" in d["message"] for d in main))
    expect("an application's module is known, its names not judged", not any("screen" in d["message"] for d in main))
    aera = next((d for d in main if "aera" in d["message"]), None)
    expect("the name itself is marked", aera is not None and aera["range"] == {
        "start": {"line": 2, "character": 13}, "end": {"line": 2, "character": 17}})
    expect("a warning is a warning", aera is not None and aera["severity"] == 2)
    shapes = editor.diagnostics.get(shapes_uri, [])
    expect("a module's finding is shown in its file", any("'spare' is never used" in d["message"] for d in shapes))

    # The editor's text counts, not the disk's: fixing it clears the mark.
    editor.notify("textDocument/didChange", {"textDocument": {"uri": main_uri, "version": 2}, "contentChanges": [
        {"text": "import shapes;\nprint(shapes.area(1, 2));\n"}]}, until=(main_uri,))
    expect("a fixed file is cleared", editor.diagnostics.get(main_uri) == [])

    # A syntax error, after a character of two bytes and one UTF-16 unit.
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": other_uri, "languageId": "nox", "version": 1,
                                                            "text": files["other.nox"]}}, until=(other_uri,))
    other = editor.diagnostics.get(other_uri, [])
    expect("a syntax error is an error", len(other) >= 1 and all(d["severity"] == 1 for d in other))
    expect("a column counts UTF-16 units", len(other) >= 1 and other[0]["range"]["start"] == {"line": 1, "character": 8})

    answer = editor.request("textDocument/hover", {})
    expect("an unknown request is refused", answer.get("error", {}).get("code") == -32601)
    answer = editor.request("shutdown", None)
    expect("shutdown answers null", "result" in answer and answer["result"] is None)
    editor.notify("exit", None)
    expect("exit after shutdown ends with 0", editor.process.wait(timeout=10) == 0)

    for name in files:
        os.remove(os.path.join(folder, name))
    os.rmdir(folder)
    if failed:
        print("Language server tests: %d failed" % len(failed))
        return 1
    print("Language server tests: passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
