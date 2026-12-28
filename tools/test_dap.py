#!/usr/bin/env python3
"""Tests the debug adapter of the nox command (nox --dap): debugs a script
through it as an editor does and checks what it says back.

Usage: tools/test_dap.py path/to/nox
"""
import json
import os
import subprocess
import sys
import tempfile

MAIN = """import shapes;
var total = 0;
for i in range(3) {
  total = total + shapes.area(i, 2);
}
print("total", total);
return 3;
"""

SHAPES = """fun area(w, h) {
  var a = w * h;
  return a;
}
return [area = area];
"""


class Editor:
    """The editor's side of the protocol: framed JSON both ways."""

    def __init__(self, nox):
        self.process = subprocess.Popen([nox, "--dap"], stdin=subprocess.PIPE, stdout=subprocess.PIPE)
        self.seq = 0
        self.events = []  # Not looked at yet.
        self.said = []    # All output, in order.

    def send(self, command, arguments=None):
        self.seq += 1
        message = dict(seq=self.seq, type="request", command=command)
        if arguments is not None:
            message["arguments"] = arguments
        body = json.dumps(message).encode("utf-8")
        self.process.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.process.stdin.flush()
        return self.seq

    def receive(self):
        length = None
        while True:
            line = self.process.stdout.readline()
            if not line:
                raise EOFError("the adapter closed its output")
            if line in (b"\r\n", b"\n"):
                break
            if line.lower().startswith(b"content-length:"):
                length = int(line.split(b":")[1])
        message = json.loads(self.process.stdout.read(length).decode("utf-8"))
        if message["type"] == "event":
            self.events.append(message)
            if message["event"] == "output":
                self.said.append(message["body"]["output"])
        return message

    def request(self, command, arguments=None):
        seq = self.send(command, arguments)
        while True:
            message = self.receive()
            if message["type"] == "response" and message["request_seq"] == seq:
                return message

    def until(self, event):
        """The next event named [event], reading what comes before it."""
        while True:
            for i, message in enumerate(self.events):
                if message["event"] == event:
                    return self.events.pop(i)
            self.receive()

    def said_soon(self, text):
        """Whether [text] is in the output once some more has come."""
        for _ in range(20):
            if text in self.output():
                return True
            self.receive()
        return False

    def output(self):
        return "".join(self.said)


def main():
    nox = sys.argv[1] if len(sys.argv) > 1 else "./nox"
    folder = tempfile.mkdtemp()
    main_path = os.path.join(folder, "main.nox")
    shapes_path = os.path.join(folder, "shapes.nox")
    open(main_path, "w").write(MAIN)
    open(shapes_path, "w").write(SHAPES)
    failures = []

    def check(what, ok):
        if not ok:
            failures.append(what)

    editor = Editor(nox)
    answer = editor.request("initialize", dict(adapterID="nox"))
    check("initialize answers", answer["success"] and answer["body"]["supportsConfigurationDoneRequest"])
    editor.until("initialized")
    check("launch without program fails", not editor.request("launch", dict())["success"])
    check("launch", editor.request("launch", dict(program=main_path, args=["a"]))["success"])
    answer = editor.request("setBreakpoints", dict(source=dict(path=shapes_path), breakpoints=[dict(line=3)]))
    check("breakpoints verified", [b["verified"] for b in answer["body"]["breakpoints"]] == [True])
    check("configuration done", editor.request("configurationDone")["success"])

    stopped = editor.until("stopped")
    check("stops at the breakpoint", stopped["body"]["reason"] == "breakpoint")
    check("one thread", editor.request("threads")["body"]["threads"][0]["id"] == 1)
    frames = editor.request("stackTrace", dict(threadId=1))["body"]["stackFrames"]
    check("stack: area in shapes", frames[0]["name"] == "area" and frames[0]["line"] == 3 and frames[0]["source"]["path"] == shapes_path)
    check("stack: the main script", frames[1]["name"] == "top level of main" and frames[1]["source"]["path"] == main_path)
    scope = editor.request("scopes", dict(frameId=0))["body"]["scopes"][0]
    variables = editor.request("variables", dict(variablesReference=scope["variablesReference"]))["body"]["variables"]
    check("locals of area", [(v["name"], v["value"]) for v in variables] == [("w", "0"), ("h", "2"), ("a", "0")])
    check("hover on a local", editor.request("evaluate", dict(expression="h", frameId=0, context="hover"))["body"]["result"] == "2")
    check("hover on a caller's", editor.request("evaluate", dict(expression="total", frameId=1, context="hover"))["body"]["result"] == "0")
    check("hover on nothing", not editor.request("evaluate", dict(expression="nobody", frameId=0, context="hover"))["success"])
    answer = editor.request("evaluate", dict(expression="w * h", frameId=0, context="repl"))
    check("console expression", answer["success"] and answer["body"]["result"] == "0")
    check("console command", editor.request("evaluate", dict(expression="where", frameId=0, context="repl"))["success"])
    check("console shows the answer", editor.said_soon("> #0 area (shapes:1), line 3"))

    check("step out", editor.request("stepOut", dict(threadId=1))["success"])
    stopped = editor.until("stopped")
    frames = editor.request("stackTrace", dict(threadId=1))["body"]["stackFrames"]
    check("stepped out to main", stopped["body"]["reason"] == "step" and frames[0]["source"]["path"] == main_path)
    # No more breakpoints: on to the end.
    editor.request("setBreakpoints", dict(source=dict(path=shapes_path), breakpoints=[]))
    check("continue", editor.request("continue", dict(threadId=1))["success"])
    exited = editor.until("exited")
    check("exit code", exited["body"]["exitCode"] == 3)
    editor.until("terminated")
    check("the script's output", "total 6\n" in editor.output() and "Breakpoint" not in editor.output())
    check("disconnect", editor.request("disconnect")["success"])
    editor.process.stdin.close()
    check("ends", editor.process.wait(timeout=10) == 0)

    # A runtime error is shown, and stopping on entry works.
    open(main_path, "w").write('var x = 1;\nerror("broken");\n')
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path, stopOnEntry=True))
    editor.request("configurationDone")
    check("stops on entry", editor.until("stopped")["body"]["reason"] == "entry")
    editor.request("next", dict(threadId=1))
    check("next is a step", editor.until("stopped")["body"]["reason"] == "step")
    editor.request("continue", dict(threadId=1))
    stopped = editor.until("stopped")["body"]
    check("stops at an uncaught error", stopped["reason"] == "exception" and stopped.get("text") == "broken")
    frames = editor.request("stackTrace", dict(threadId=1))["body"]["stackFrames"]
    check("where the error was raised", frames[0]["line"] == 2)
    editor.request("continue", dict(threadId=1))
    check("error exit code", editor.until("exited")["body"]["exitCode"] == 70)
    check("error shown", "Error: broken.\nline 2 in 'main'\n" in editor.output())
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    # Next over a call that resumes a fiber goes over it, not into it.
    open(main_path, "w").write('var f = fiber(fun() {\n  var a = 1;\n  yield a;\n});\nf();\nvar b = 2;\n')
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path, stopOnEntry=True))
    editor.request("configurationDone")
    editor.until("stopped")
    lines = []
    for _ in range(2):
        editor.request("next", dict(threadId=1))
        editor.until("stopped")
        lines.append(editor.request("stackTrace", dict(threadId=1))["body"]["stackFrames"][0]["line"])
    check("next over a fiber", lines == [5, 6])
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    # Without the filter, an error does not stop it; a caught one never does.
    open(main_path, "w").write('try { error("caught"); } else { }\nerror("broken");\n')
    editor = Editor(nox)
    caps = editor.request("initialize", dict(adapterID="nox"))["body"]
    check("the filter is offered", [f["filter"] for f in caps.get("exceptionBreakpointFilters", [])] == ["uncaught"])
    editor.request("launch", dict(program=main_path))
    check("filters set", editor.request("setExceptionBreakpoints", dict(filters=[]))["success"])
    editor.request("configurationDone")
    exited = editor.until("exited")["body"]
    check("no stop without the filter", exited["exitCode"] == 70 and
          not any(e["event"] == "stopped" for e in editor.events))
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    # The configuration may be done before the launch: the script runs then.
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("configurationDone")
    open(main_path, "w").write("return 4;\n")
    editor.request("launch", dict(program=main_path))
    check("configured before launched", editor.until("exited")["body"]["exitCode"] == 4)
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    # Disconnecting while stopped stops the script.
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path, stopOnEntry=True))
    editor.request("configurationDone")
    editor.until("stopped")
    editor.request("disconnect")
    editor.process.stdin.close()
    check("disconnect while stopped ends", editor.process.wait(timeout=10) == 0)

    # Lists and maps are looked into, item by item.
    open(main_path, "w", encoding="utf-8").write('import debug;\nimport string;\nfun f() {\n  var items = [1, [2, 3]];\n'
                               '  var o = [a = 1, e = [=]];\n  var text = string.rep("\u00e9", 150);\n  debug.break();\n  print(#items);\n}\nf();\n')
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path))
    editor.request("configurationDone")
    editor.until("stopped")
    scope = editor.request("scopes", dict(frameId=0))["body"]["scopes"][0]
    local = {v["name"]: v for v in editor.request("variables", dict(variablesReference=scope["variablesReference"]))["body"]["variables"]}
    check("a list can be looked into", local.get("items", {}).get("variablesReference", 0) > 0)
    items = editor.request("variables", dict(variablesReference=local["items"]["variablesReference"]))["body"]["variables"]
    check("a list's items", [(v["name"], v["value"]) for v in items] == [("[0]", "1"), ("[1]", "[2, 3]")])
    inner = editor.request("variables", dict(variablesReference=items[1]["variablesReference"]))["body"]["variables"]
    check("a list in a list", [(v["name"], v["value"]) for v in inner] == [("[0]", "2"), ("[1]", "3")])
    fields = editor.request("variables", dict(variablesReference=local["o"]["variablesReference"]))["body"]["variables"]
    check("a map's keys, an empty one not opened", [(v["name"], v["variablesReference"] > 0) for v in fields] ==
          [("a", False), ("e", False)])
    hovered = editor.request("evaluate", dict(expression="items", frameId=0, context="hover"))["body"]
    check("a hovered list can be looked into", hovered["variablesReference"] > 0)
    # A command typed in the console by its first letter moves the script,
    # and the editor is told where it stops; an empty line does nothing.
    editor.request("evaluate", dict(expression="", frameId=0, context="repl"))
    check("an empty line is no command", editor.request("evaluate", dict(expression="#items", frameId=0, context="repl"))["body"]["result"] == "2")
    editor.request("evaluate", dict(expression="n", frameId=0, context="repl"))
    check("a step typed is told", editor.until("stopped")["body"]["reason"] == "step")
    long = {v["name"]: v["value"] for v in editor.request("variables", dict(variablesReference=scope["variablesReference"]))["body"]["variables"]}
    check("a long value is cut between characters", long.get("text") == "\u00e9" * 100 + "...")
    hovered = editor.request("evaluate", dict(expression="items", frameId=0, context="hover"))["body"]
    answer = editor.request("setVariable", dict(variablesReference=scope["variablesReference"], name="items", value="#items + 40"))
    check("a local is set", answer["success"] and answer["body"]["value"] == "42")
    check("a list's item is set", editor.request("setVariable", dict(
        variablesReference=hovered["variablesReference"], name="[0]", value="\"one\""))["body"]["value"] == "one")
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    # A condition, a hit count and a logpoint; watches are expressions.
    open(main_path, "w").write('var hero = [hp = 10];\nfor i in range(10) {\n  hero.hp = hero.hp - 1;\n}\n')
    editor = Editor(nox)
    caps = editor.request("initialize", dict(adapterID="nox"))["body"]
    check("conditions offered", caps.get("supportsConditionalBreakpoints") and caps.get("supportsLogPoints") and
          caps.get("supportsHitConditionalBreakpoints"))
    check("no Step Back without an application that goes back", not caps.get("supportsStepBack"))
    editor.request("launch", dict(program=main_path))
    editor.request("setBreakpoints", dict(source=dict(path=main_path), breakpoints=[
        dict(line=3, condition="hero.hp < 5 and i % 2 == 0")]))
    editor.request("configurationDone")
    editor.until("stopped")
    watched = editor.request("evaluate", dict(expression="hero.hp * 2", frameId=0, context="watch"))["body"]
    check("a condition stops where it is true", watched.get("result") == "8")
    check("a watch that cannot be worked out says why", "No variable 'nobody'" in
          editor.request("evaluate", dict(expression="nobody + 1", frameId=0, context="watch")).get("message", ""))
    hero = editor.request("evaluate", dict(expression="hero", frameId=0, context="watch"))["body"]
    answer = editor.request("setVariable", dict(variablesReference=hero["variablesReference"], name="hp", value="hero.hp + 100"))
    check("a map's item is set", answer["success"] and answer["body"]["value"] == "104")
    check("a value that cannot be worked out is refused", not editor.request("setVariable", dict(
        variablesReference=hero["variablesReference"], name="hp", value="nobody"))["success"])
    check("the value set is seen", editor.request("evaluate", dict(expression="hero.hp", frameId=0, context="watch"))["body"]["result"] == "104")
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path))
    editor.request("setBreakpoints", dict(source=dict(path=main_path), breakpoints=[
        dict(line=3, logMessage="hp {hero.hp}", hitCondition="9")]))
    editor.request("configurationDone")
    editor.until("exited")
    check("a logpoint prints from its hit count on", editor.output().count("hp ") == 2 and "hp 2\n" in editor.output())
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    # A running script stops for a breakpoint set while it runs, and for pause.
    open(main_path, "w").write('var i = 0;\nfor i < 100000000 {\n  i = i + 1;\n}\n')
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path))
    editor.request("configurationDone")
    editor.send("setBreakpoints", dict(source=dict(path=main_path), breakpoints=[dict(line=3)]))
    stopped = editor.until("stopped")
    check("a breakpoint set while running stops it", stopped["body"]["reason"] == "breakpoint")
    editor.request("setBreakpoints", dict(source=dict(path=main_path), breakpoints=[]))
    editor.request("continue", dict(threadId=1))
    check("pause answers", editor.request("pause", dict(threadId=1))["success"])
    check("pause stops it", editor.until("stopped")["body"]["reason"] == "pause")
    editor.request("continue", dict(threadId=1))
    editor.request("disconnect")
    editor.process.stdin.close()
    check("disconnect while running ends", editor.process.wait(timeout=10) == 0)

    # A test of the program is debugged alone: the script runs, then the
    # test, which stops at its breakpoint; its line (ok or FAIL) is told.
    open(main_path, "w").write('var base = 40;\nfun testOther() { error("not this one"); }\n'
                               'fun testSum() {\n  var sum = base + 2;\n  assert(sum == 41, "sum is %(sum)");\n}\n')
    editor = Editor(nox)
    editor.request("initialize", dict(adapterID="nox"))
    editor.request("launch", dict(program=main_path, test="testSum"))
    editor.request("setBreakpoints", dict(source=dict(path=main_path), breakpoints=[dict(line=5)]))
    editor.request("configurationDone")
    stopped = editor.until("stopped")
    frames = editor.request("stackTrace", dict(threadId=1))["body"]["stackFrames"]
    check("a test stops at its breakpoint", stopped["body"]["reason"] == "breakpoint" and frames[0]["line"] == 5 and
          frames[0]["name"].startswith("testSum"))
    check("the test's locals are there", editor.request("evaluate", dict(expression="sum", frameId=0))["body"]["result"] == "42")
    editor.request("setExceptionBreakpoints", dict(filters=[]))
    editor.request("continue", dict(threadId=1))
    exited = editor.until("exited")["body"]
    said = editor.output()
    check("the failed test is told and ends the run with 70", exited["exitCode"] == 70 and
          "FAIL %s:5 testSum" % main_path in said and "sum is 42" in said and "not this one" not in said)
    editor.request("disconnect")
    editor.process.stdin.close()
    editor.process.wait(timeout=10)

    for path in (main_path, shapes_path):
        os.remove(path)
    os.rmdir(folder)
    for failure in failures:
        print("FAIL debug adapter: " + failure)
    if failures:
        return 1
    print("Debug adapter tests: passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
