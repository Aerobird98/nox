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
        "names.nox": "var total = 0;\nfun add(n) {\n  total += n;\n  return n;\n}\n"
                     "fun make() { var k = 1; return fun () { return k; }; }\nprint(add(total), make);\n"
                     "// Doubles a number.\nfun twice(x) { return x * 2; }\nprint(twice(1), str(2));\n",
    }
    files["uses.nox"] = 'import screen;\nimport helpers;\nscreen.put(1, 2, "@");\nprint(helpers.twice(2));\n'
    # What the application gives: a document of its module screen, and a
    # library folder with a module written in Nox.
    files["screen.md"] = "# The screen module\n\n| Function | What it does |\n| --- | --- |\n" \
                         "| `screen.put(x, y, glyph)` | Writes one character. |\n"
    files[os.path.join("lib", "helpers.nox")] = "fun twice(x) { return x * 2; }\nreturn [twice = twice];\n"
    os.mkdir(os.path.join(folder, "lib"))
    for name, text in files.items():
        with open(os.path.join(folder, name), "w", encoding="utf-8") as file:
            file.write(text)
    main_uri, shapes_uri, other_uri, names_uri, uses_uri, helpers_uri = (
        uri(os.path.join(folder, n)) for n in ("main.nox", "shapes.nox", "other.nox", "names.nox", "uses.nox",
                                                os.path.join("lib", "helpers.nox")))

    failed = []

    def expect(name, condition):
        if not condition:
            failed.append(name)
            print("FAIL lsp: %s" % name)

    editor = Editor(nox)
    initialized = answer = editor.request("initialize", {"processId": None, "rootUri": None, "capabilities": {},
                                           "initializationOptions": {"modules": ["screen"],
                                                                                    "documents": [os.path.join(folder, "screen.md")],
                                                                                    "libraries": [os.path.join(folder, "lib")]}})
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

    # Names: where each is declared, where it is used, renaming it.
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": names_uri, "languageId": "nox", "version": 1,
                                                            "text": files["names.nox"]}})

    def at(document, line, character):
        return {"textDocument": {"uri": document}, "position": {"line": line, "character": character}}

    def place(document, line, start, end):
        return {"uri": document, "range": {"start": {"line": line, "character": start},
                                           "end": {"line": line, "character": end}}}

    def result(method, params):
        return editor.request(method, params).get("result")

    expect("a module's name goes to its function", result("textDocument/definition", at(main_uri, 1, 14)) ==
           place(shapes_uri, 0, 4, 8))
    expect("an imported variable goes to its import", result("textDocument/definition", at(main_uri, 1, 7)) ==
           place(main_uri, 0, 7, 13))
    expect("an import goes to the module's file", result("textDocument/definition", at(main_uri, 0, 9)) ==
           place(shapes_uri, 0, 0, 0))
    expect("a global goes to its declaration", result("textDocument/definition", at(names_uri, 2, 4)) ==
           place(names_uri, 0, 4, 9))
    expect("a captured variable goes to its declaration", result("textDocument/definition", at(names_uri, 5, 48)) ==
           place(names_uri, 5, 17, 18))
    expect("a built-in goes nowhere", result("textDocument/definition", at(names_uri, 6, 2)) is None)
    expect("a module's name is found in every file", result("textDocument/references", dict(
        at(main_uri, 1, 14), context={"includeDeclaration": True})) == [place(main_uri, 1, 13, 17), place(shapes_uri, 1, 8, 12)])
    expect("a parameter's uses are found", result("textDocument/references", dict(
        at(names_uri, 3, 9), context={"includeDeclaration": False})) == [place(names_uri, 2, 11, 12), place(names_uri, 3, 9, 10)])
    expect("a variable can be renamed", result("textDocument/prepareRename", at(names_uri, 6, 11)) ==
           place(names_uri, 6, 10, 15)["range"])
    edit = result("textDocument/rename", dict(at(names_uri, 6, 11), newName="sum"))
    expect("renaming changes every use", edit == {"changes": {names_uri: [
        {"range": place(names_uri, line, start, start + 5)["range"], "newText": "sum"}
        for line, start in ((0, 4), (2, 2), (6, 10))]}})
    answer = editor.request("textDocument/rename", dict(at(names_uri, 6, 11), newName="fun"))
    expect("a keyword is no new name", "error" in answer)
    answer = editor.request("textDocument/prepareRename", at(main_uri, 0, 9))
    expect("an import without 'as' is not renamed", "error" in answer and "as" in answer["error"]["message"])
    answer = editor.request("textDocument/prepareRename", at(names_uri, 6, 2))
    expect("a built-in is not renamed", "error" in answer)

    # Help: the declaration's line and its comment, or docs/stdlib.md.
    shown = (result("textDocument/hover", at(names_uri, 9, 7)) or {}).get("contents", {}).get("value", "")
    expect("hover shows the declaration and its comment", "fun twice(x)" in shown and "Doubles a number." in shown)
    shown = (result("textDocument/hover", at(names_uri, 9, 17)) or {}).get("contents", {}).get("value", "")
    expect("hover shows a built-in's help", "str(value)" in shown and "string form" in shown)
    signature = result("textDocument/signatureHelp", at(names_uri, 9, 12)) or {}
    expect("a call shows its parameters", signature.get("signatures", [{}])[0].get("label") == "twice(x)" and
           signature.get("activeParameter") == 0)
    signature = result("textDocument/signatureHelp", at(main_uri, 1, 21)) or {}
    expect("a module's function shows its parameters", signature.get("signatures", [{}])[0].get("label") ==
           "area(w, h)" and signature.get("activeParameter") == 1)
    items = {item["label"]: item for item in result("textDocument/completion", at(main_uri, 1, 13)) or []}
    expect("after a module's name come its names", list(items) == ["area"] and items["area"].get("detail") == "area(w, h)")
    labels = [item["label"] for item in result("textDocument/completion", at(names_uri, 3, 2)) or []]
    expect("completion offers what is in scope", all(name in labels for name in ("n", "total", "add", "print")))
    labels = [item["label"] for item in result("textDocument/completion", at(names_uri, 9, 0)) or []]
    expect("completion leaves out what is out of scope", "n" not in labels and "k" not in labels and "twice" in labels)

    # The application's modules: help from its document, and its library.
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": uses_uri, "languageId": "nox", "version": 1,
                                                            "text": files["uses.nox"]}})
    shown = (result("textDocument/hover", at(uses_uri, 2, 8)) or {}).get("contents", {}).get("value", "")
    expect("a document says what an application's name is", "screen.put(x, y, glyph)" in shown and
           "Writes one character." in shown)
    labels = [item["label"] for item in result("textDocument/completion", at(uses_uri, 2, 7)) or []]
    expect("an application's module offers the names of its document", labels == ["put"])
    expect("a module of a library is found", result("textDocument/definition", at(uses_uri, 3, 15)) ==
           place(helpers_uri, 0, 4, 9))
    expect("a module of a library is no missing module", editor.diagnostics.get(uses_uri, []) == [])

    # What a module that is only named gives has names nobody knows: a call
    # of one is no finding.
    grid_uri = uri(os.path.join(folder, "grid.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": grid_uri, "languageId": "nox", "version": 1,
                                                            "text": "import screen;\nvar tiles = screen.put(1, 2, 3);\ntiles->cells();\nprint((tiles).x);\n"}})
    expect("what an application's module gives is not judged", result("textDocument/hover", at(grid_uri, 2, 1)) is not None and
           grid_uri not in editor.diagnostics)
    expect("after the name of no module comes nothing", result("textDocument/completion", at(grid_uri, 3, 14)) == [])

    # A file in a folder of the program, opened alone: the main.nox above it
    # is its program, whose folder its imports start from. So they do for a
    # file no script imports.
    for name, text in (("main.nox", "import core.items;\nprint(items.count());\n"),
                       ("core/items.nox", "import core.names;\nfun count() { return #names.ALL; }\nreturn [= count];\n"),
                       ("core/names.nox", "def ALL = [1, 2];\nreturn [= ALL];\n"),
                       ("core/lone.nox", "import core.names;\nimport nothing;\nprint(names.ALL, nothing);\n")):
        files["game/" + name] = text
        os.makedirs(os.path.dirname(os.path.join(folder, "game", name)), exist_ok=True)
        with open(os.path.join(folder, "game", name), "w", encoding="utf-8") as file:
            file.write(text)
    items_uri, all_uri, lone_uri = (uri(os.path.join(folder, "game", "core", n)) for n in ("items.nox", "names.nox", "lone.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": items_uri, "languageId": "nox", "version": 1,
                                                            "text": files["game/core/items.nox"]}})
    expect("the program of a file in a folder is above it", result("textDocument/definition", at(items_uri, 1, 29)) ==
           place(all_uri, 0, 4, 7) and items_uri not in editor.diagnostics)
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": lone_uri, "languageId": "nox", "version": 1,
                                                            "text": files["game/core/lone.nox"]}}, until=(lone_uri,))
    expect("so it is for one no script imports", [d["message"] for d in editor.diagnostics[lone_uri]] ==
           ["Cannot find module 'nothing'."])

    # Highlights: the uses of a name in this document, its declaration written.
    expect("a name's uses are highlighted", result("textDocument/documentHighlight", at(names_uri, 2, 3)) == [
        {"range": place(names_uri, line, start, start + 5)["range"], "kind": kind}
        for line, start, kind in ((0, 4, 3), (2, 2, 2), (6, 10, 2))])

    # The outline: top-level declarations, a class holding its members.
    outline_uri = uri(os.path.join(folder, "outline.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": outline_uri, "languageId": "nox", "version": 1,
                                                            "text": "def A = 1;\nvar b, c;\nclass P {\n  var x;\n"
                                                                    "  fun +(self, o) { if o { } }\n}\n"
                                                                    "var f = fun(y) { var inner; };\n"}})
    symbols = result("textDocument/documentSymbol", {"textDocument": {"uri": outline_uri}}) or []

    def shape(symbol):
        return [symbol["name"], symbol["kind"], [shape(child) for child in symbol["children"]]]
    expect("the outline names the declarations", [shape(symbol) for symbol in symbols] == [
        ["A", 14, []], ["b", 13, []], ["c", 13, []], ["P", 5, [["x", 8, []], ["+", 6, []]]], ["f", 13, []]])
    expect("a class spans to its brace", len(symbols) > 3 and symbols[3]["range"] == {
        "start": {"line": 2, "character": 0}, "end": {"line": 5, "character": 1}} and
        symbols[3]["selectionRange"]["start"] == {"line": 2, "character": 6})

    # Formatting: one edit with the whole text, as nox_format writes it.
    messy_uri = uri(os.path.join(folder, "messy.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": messy_uri, "languageId": "nox", "version": 1,
                                                            "text": "fun f(x){\nreturn x+1;   // One more.\n}"}})
    edits = result("textDocument/formatting", {"textDocument": {"uri": messy_uri}, "options": {}})
    expect("formatting gives the whole text", edits == [{
        "range": {"start": {"line": 0, "character": 0}, "end": {"line": 2, "character": 1}},
        "newText": "fun f(x) {\n  return x + 1;  // One more.\n}\n"}])
    editor.notify("textDocument/didChange", {"textDocument": {"uri": messy_uri, "version": 2}, "contentChanges": [
        {"text": edits[0]["newText"] if edits else ""}]})
    expect("formatted text needs no edit", result("textDocument/formatting", {"textDocument": {"uri": messy_uri}}) == [])

    # Quick fixes: what is never used or never runs is faded and can go, a
    # name nothing declares can be one in scope it is a typo of.
    fixes_uri = uri(os.path.join(folder, "fixes.nox"))
    fixes = "var count = 0;\nfun f(n) {\n  var spare = n + 1;\n  return n;\n  print(n);\n  count = n;\n}\nprint(f(1), cuont);\nimport math;\n"
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": fixes_uri, "languageId": "nox", "version": 1,
                                                            "text": fixes}}, until=(fixes_uri,))
    found = {d["message"]: d for d in editor.diagnostics.get(fixes_uri, [])}
    unreachable = found.get("Unreachable code after 'return'.", {})
    expect("unreachable code is marked whole", unreachable.get("range") == {
        "start": {"line": 4, "character": 2}, "end": {"line": 5, "character": 12}})
    expect("unused and unreachable are faded", unreachable.get("tags") == [1] and
           found.get("'spare' is never used.", {}).get("tags") == [1])
    actions = result("textDocument/codeAction", {"textDocument": {"uri": fixes_uri}, "range": {
        "start": {"line": 0, "character": 0}, "end": {"line": 9, "character": 0}}, "context": {"diagnostics": []}}) or []
    fixed = {a["title"]: a["edit"]["changes"][fixes_uri] for a in actions}

    def edit(start, end, text):
        return [{"range": {"start": {"line": start[0], "character": start[1]},
                           "end": {"line": end[0], "character": end[1]}}, "newText": text}]
    expect("unreachable code can go", fixed.get("Remove the unreachable code") == edit((3, 11), (5, 12), ""))
    expect("an unused variable can go with its line", fixed.get("Remove 'spare'") == edit((2, 0), (3, 0), ""))
    expect("an unused variable can be marked so", fixed.get("Rename 'spare' to '_spare'") == edit((2, 6), (2, 11), "_spare"))
    expect("a typo gets the name it is near", fixed.get("Change to 'count'") == edit((7, 12), (7, 17), "count"))
    expect("an unused import can go", fixed.get("Remove 'math'") == edit((8, 0), (9, 0), ""))
    expect("the nearest name is preferred", sorted(a["title"] for a in actions if a.get("isPreferred")) == [
        "Change to 'count'", "Remove 'math'", "Remove 'spare'", "Remove the unreachable code"])

    # Folding: brackets over several lines, runs of line comments.
    fold_uri = uri(os.path.join(folder, "fold.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": fold_uri, "languageId": "nox", "version": 1,
                                                            "text": "// One.\n// Two.\nfun f() {\n  var m = [\n    a = 1,\n"
                                                                    "  ];\n  return \"{\";\n}\nf();\n"}})
    folds = result("textDocument/foldingRange", {"textDocument": {"uri": fold_uri}}) or []
    expect("folding ranges", sorted((f["startLine"], f["endLine"], f.get("kind")) for f in folds) ==
           [(0, 1, "comment"), (2, 6, None), (3, 4, None)])

    # Symbols of every file of the program, by part of their name.
    found = result("workspace/symbol", {"query": "TWI"}) or []
    expect("symbols in the workspace", any(f["name"] == "twice" and f["location"]["uri"] == names_uri for f in found))

    # Colours by what a name is: the legend's names, five numbers a name.
    legend = initialized["result"]["capabilities"]["semanticTokensProvider"]["legend"]
    data = (result("textDocument/semanticTokens/full", {"textDocument": {"uri": names_uri}}) or {}).get("data", [])
    tokens = {}
    line = start = 0
    for i in range(0, len(data), 5):
        line, start = line + data[i], (start if data[i] == 0 else 0) + data[i + 1]
        tokens[(line, start)] = (legend["tokenTypes"][data[i + 3]],
                                 sorted(m for b, m in enumerate(legend["tokenModifiers"]) if data[i + 4] >> b & 1))
    expect("semantic tokens", [tokens.get(k) for k in ((0, 4), (1, 8), (3, 9), (6, 0), (9, 6))] == [
        ("variable", ["declaration"]), ("parameter", ["declaration"]), ("parameter", []),
        ("function", ["defaultLibrary"]), ("function", [])])
    data = (result("textDocument/semanticTokens/full", {"textDocument": {"uri": main_uri}}) or {}).get("data", [])
    expect("an import is a namespace", data[:5] == [0, 7, 6, legend["tokenTypes"].index("namespace"), 1])

    # A name that is the key and the value of a map at once, `[= square]`:
    # renamed as one of the two it stays the other.
    named_uri, user_uri = (uri(os.path.join(folder, n)) for n in ("named.nox", "user.nox"))
    for document, text in ((named_uri, "var side = 2;\nfun square(x) { return x * side; }\nprint([= side, more = 1]);\n"
                                       "return [= square, side];\n"),
                           (user_uri, "import named;\nprint(named.square(2), named.side);\n")):
        editor.notify("textDocument/didOpen", {"textDocument": {"uri": document, "languageId": "nox", "version": 1, "text": text}})

    def renamed(document, line, character, name):
        changes = result("textDocument/rename", dict(at(document, line, character), newName=name))["changes"]
        return {(document, edit["range"]["start"]["line"], edit["range"]["start"]["character"], edit["range"]["end"]["character"],
                 edit["newText"]) for document in changes for edit in changes[document]}
    expect("a name alone in a map goes to its function", result("textDocument/definition", at(user_uri, 1, 14)) ==
           place(named_uri, 1, 4, 10))
    expect("a renamed variable keeps its key", renamed(named_uri, 1, 5, "cube") ==
           {(named_uri, 1, 4, 10, "cube"), (named_uri, 3, 16, 16, " = cube")})
    expect("and so it does in any map", renamed(named_uri, 2, 10, "edge") ==
           {(named_uri, 0, 4, 8, "edge"), (named_uri, 1, 27, 31, "edge"), (named_uri, 2, 13, 13, " = edge"),
            (named_uri, 3, 22, 22, " = edge")})
    expect("a renamed key keeps its value", renamed(user_uri, 1, 14, "cube") ==
           {(user_uri, 1, 12, 18, "cube"), (named_uri, 3, 10, 10, "cube = ")})
    data = (result("textDocument/semanticTokens/full", {"textDocument": {"uri": named_uri}}) or {}).get("data", [])
    expect("a name alone in a map is one token", len(data) > 5 and
           data[-10:-5] == [1, 10, 6, legend["tokenTypes"].index("function"), 0] and
           data[-5:] == [0, 8, 4, legend["tokenTypes"].index("variable"), 0])

    # Parameter names before arguments, where a function takes two or more.
    def hints(document):
        return [(h["position"]["line"], h["position"]["character"], h["label"]) for h in result(
            "textDocument/inlayHint", {"textDocument": {"uri": document}, "range": {
                "start": {"line": 0, "character": 0}, "end": {"line": 99, "character": 0}}}) or []]
    expect("parameter names", hints(main_uri) == [(1, 18, "w:"), (1, 21, "h:")])
    expect("an application's parameter names", hints(uses_uri) == [(2, 11, "x:"), (2, 14, "y:"), (2, 17, "glyph:")])
    expect("no parameter names for one parameter", hints(names_uri) == [])
    calls_uri = uri(os.path.join(folder, "calls.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {"uri": calls_uri, "languageId": "nox", "version": 1,
                                                            "text": 'import shapes;\nvar w = 1;\n'
                                                                    'print(shapes.area(w, (1)), shapes.area("a,b", [1, 2]));\n'}})
    expect("no parameter name on an argument of that name, past strings and brackets", hints(calls_uri) ==
           [(2, 21, "h:"), (2, 39, "w:"), (2, 46, "h:")])

    # Names in brackets: a parameter that takes a list apart is one parameter.
    brackets_uri = uri(os.path.join(folder, "brackets.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {
        "uri": brackets_uri, "languageId": "nox", "version": 1,
        "text": "fun put([x, y], name = (1 + 2), size = 3) { return [x, y, name, size]; }\n"
                "var [a, b] = [1, 2];\nput([a, b], 5, 6);\n"}})
    expect("a parameter in brackets is one", hints(brackets_uri) == [(2, 4, "[x, y]:"), (2, 12, "name:"), (2, 15, "size:")])
    help_shown = result("textDocument/signatureHelp", at(brackets_uri, 2, 12))
    expect("and so in the help of a call", (help_shown["signatures"][0]["label"], help_shown["activeParameter"],
                                            [p["label"] for p in help_shown["signatures"][0]["parameters"]]) ==
           ("put([x, y], name = (1 + 2), size = 3)", 1, [[4, 10], [12, 26], [28, 36]]))
    data = (result("textDocument/semanticTokens/full", {"textDocument": {"uri": brackets_uri}}) or {}).get("data", [])
    kinds = [legend["tokenTypes"][data[i + 3]] for i in range(0, len(data), 5)]
    expect("names in brackets are parameters and variables", kinds[:4] == ["function", "parameter", "parameter", "parameter"] and
           kinds[9:11] == ["variable", "variable"])
    expect("a name in brackets is renamed", renamed(brackets_uri, 0, 9, "left") ==
           {(brackets_uri, 0, 9, 10, "left"), (brackets_uri, 0, 52, 53, "left")})

    # A class is called for an object: with what its init takes, or with a
    # value for each field that has no initial one, inherited ones first.
    classes_uri = uri(os.path.join(folder, "classes.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {
        "uri": classes_uri, "languageId": "nox", "version": 1,
        "text": "class Place { var x, y; var kept = 0; }\n"
                "class Trap is Place { var harm; fun go(self, z) {} }\n"
                "class Party { var names; fun init(self, names, size = 4) { self.names = names; } }\n"
                "class Band is Party { var tune; }\n"
                "print(Trap(1, 2, 3), Band(5, 6), Place(1, 2));\n"
                "class Pit is Trap { x = 0; var deep; }\n"
                "print(Pit(1, 2, 3));\n"}})
    expect("a class shows what making an object takes", hints(classes_uri) == [
        (4, 11, "x:"), (4, 14, "y:"), (4, 17, "harm:"), (4, 26, "names:"), (4, 29, "size:"), (4, 39, "x:"), (4, 42, "y:"),
        (6, 10, "y:"), (6, 13, "harm:"), (6, 16, "deep:")])
    help_shown = result("textDocument/signatureHelp", at(classes_uri, 4, 29))
    expect("and so does the help of a call", (help_shown["signatures"][0]["label"], help_shown["activeParameter"]) ==
           ("Band(names, size = 4)", 1))

    # What `..list` stands for is not known: no names from there on.
    spread_uri = uri(os.path.join(folder, "spread.nox"))
    editor.notify("textDocument/didOpen", {"textDocument": {
        "uri": spread_uri, "languageId": "nox", "version": 1,
        "text": "fun walk(a, b, c, d) { [a, b, c, d] }\nwalk(1, ..[2, 3], 4);\n"}})
    expect("no parameter names after a spread list", hints(spread_uri) == [(1, 5, "a:")])

    # An import's path opens the module.
    links = result("textDocument/documentLink", {"textDocument": {"uri": main_uri}}) or []
    expect("an import links its module", [(l["range"]["start"]["character"], l["target"]) for l in links] ==
           [(7, shapes_uri)])

    answer = editor.request("textDocument/typeDefinition", {})
    expect("an unknown request is refused", answer.get("error", {}).get("code") == -32601)
    answer = editor.request("shutdown", None)
    expect("shutdown answers null", "result" in answer and answer["result"] is None)
    editor.notify("exit", None)
    expect("exit after shutdown ends with 0", editor.process.wait(timeout=10) == 0)

    for name in files:
        os.remove(os.path.join(folder, name))
    for name in ("lib", os.path.join("game", "core"), "game", ""):
        os.rmdir(os.path.join(folder, name))
    if failed:
        print("Language server tests: %d failed" % len(failed))
        return 1
    print("Language server tests: passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
