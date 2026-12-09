"""Runs a program on a pseudo-terminal and shows what its screen looks like.

Used by test_repl.py to test the line editor of the REPL the way a person
uses it: keys go in, and what comes back is read as a terminal would show
it. Comparing the screen, not the bytes that were written, is what makes
the same tests work on Windows, whose pseudo-terminal (ConPTY) does not
pass on what the program writes but draws its own screen anew.

Terminal(program, env) starts the program on an 80x24 terminal: a pty on
POSIX, ConPTY on Windows 10 and later (through ctypes, so nothing needs to
be installed). terminal_available() says whether either can be had.
"""

import os
import re
import threading
import time

WIDTH = 80
HEIGHT = 24

if os.name == "nt":
    import ctypes
    from ctypes import wintypes
else:
    try:
        import fcntl
        import pty
        import select
        import struct
        import termios
    except ImportError:
        pty = None


# The screen


class Screen:
    """A small VT100/xterm screen: the cursor movements, erasing and colors
    that the editor and ConPTY use. Lines that scroll off the top are kept,
    so the whole session can be read back."""

    def __init__(self, width=WIDTH, height=HEIGHT):
        self.width = width
        self.height = height
        # Each line is a list of [character, color]; color is None for the
        # default, or 0-15 for the 16 colors of the palette.
        self.lines = [[] for _ in range(height)]
        self.row = 0
        self.col = 0
        self.wrap = False  # The last column was written; the next character wraps.
        self.color = None
        self.saved = (0, 0)

    def top(self):
        return len(self.lines) - self.height

    def line(self, row=None):
        return self.lines[self.top() + (self.row if row is None else row)]

    def move(self, row, col):
        self.row = max(0, min(self.height - 1, row))
        self.col = max(0, min(self.width - 1, col))
        self.wrap = False

    def linefeed(self):
        if self.row == self.height - 1:
            self.lines.append([])
        else:
            self.row += 1

    def put(self, char):
        if self.wrap:
            self.col = 0
            self.linefeed()
            self.wrap = False
        line = self.line()
        while len(line) < self.col:
            line.append([" ", None])
        if self.col < len(line):
            line[self.col] = [char, self.color]
        else:
            line.append([char, self.color])
        if self.col == self.width - 1:
            self.wrap = True
        else:
            self.col += 1

    def blank(self, line, start, end):
        for i in range(start, min(end, len(line))):
            line[i] = [" ", None]

    def erase_display(self, mode):
        if mode == 0:
            del self.line()[self.col :]
            rows = range(self.row + 1, self.height)
        elif mode == 1:
            self.blank(self.line(), 0, self.col + 1)
            rows = range(0, self.row)
        else:
            rows = range(0, self.height)
        for row in rows:
            self.line(row).clear()

    def erase_line(self, mode):
        line = self.line()
        if mode == 0:
            del line[self.col :]
        elif mode == 1:
            self.blank(line, 0, self.col + 1)
        else:
            line.clear()

    def set_colors(self, params):
        values = [int(p) if p.isdigit() else 0 for p in params.split(";")] if params else [0]
        i = 0
        while i < len(values):
            value = values[i]
            if value == 0 or value == 39:
                self.color = None
            elif 30 <= value <= 37:
                self.color = value - 30
            elif 90 <= value <= 97:
                self.color = value - 90 + 8
            elif value == 38 and i + 2 < len(values) and values[i + 1] == 5:
                self.color = values[i + 2] if values[i + 2] < 16 else -1
                i += 2
            elif value == 38 and i + 4 < len(values) and values[i + 1] == 2:
                self.color = -1  # Some color that is not in the palette.
                i += 4
            i += 1

    def csi(self, params, final):
        private = params.startswith(("?", ">", "<", "="))
        numbers = [int(p) if p.isdigit() else 0 for p in params.split(";")] if params and not private else []
        n = numbers[0] if numbers and numbers[0] > 0 else 1
        if private:
            return  # Modes: the cursor's visibility, focus reports and the like.
        if final == "A":
            self.move(self.row - n, self.col)
        elif final == "B":
            self.move(self.row + n, self.col)
        elif final == "C":
            self.move(self.row, self.col + n)
        elif final == "D":
            self.move(self.row, self.col - n)
        elif final == "E":
            self.move(self.row + n, 0)
        elif final == "F":
            self.move(self.row - n, 0)
        elif final == "G" or final == "`":
            self.move(self.row, n - 1)
        elif final == "d":
            self.move(n - 1, self.col)
        elif final in "Hf":
            col = numbers[1] if len(numbers) > 1 and numbers[1] > 0 else 1
            self.move(n - 1, col - 1)
        elif final == "J":
            self.erase_display(numbers[0] if numbers else 0)
        elif final == "K":
            self.erase_line(numbers[0] if numbers else 0)
        elif final == "X":
            self.blank(self.line(), self.col, self.col + n)
        elif final == "P":
            del self.line()[self.col : self.col + n]
        elif final == "@":
            line = self.line()
            if self.col < len(line):
                line[self.col : self.col] = [[" ", None] for _ in range(n)]
        elif final == "L" or final == "M":
            top = self.top()
            for _ in range(n):
                if final == "L":
                    self.lines.insert(top + self.row, [])
                    del self.lines[top + self.height]
                else:
                    del self.lines[top + self.row]
                    self.lines.insert(top + self.height - 1, [])
        elif final == "S":
            for _ in range(n):
                self.lines.append([])
        elif final == "T":
            top = self.top()
            for _ in range(n):
                self.lines.insert(top, [])
                del self.lines[top + self.height]
        elif final == "m":
            self.set_colors(params)
        elif final == "s":
            self.saved = (self.row, self.col)
        elif final == "u":
            self.move(*self.saved)

    TOKENS = re.compile(
        r"\x1b\[([\x30-\x3f]*)[\x20-\x2f]*([\x40-\x7e])"  # CSI
        r"|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)"  # OSC: the window title.
        r"|\x1b[()#%][\s\S]"  # Character sets.
        r"|\x1b([\s\S])"
        r"|([\x00-\x1f\x7f])"
        r"|([^\x00-\x1f\x7f\x1b]+)"
    )

    def feed(self, text):
        for match in self.TOKENS.finditer(text):
            params, final, escape, control, chars = match.groups()
            if final is not None:
                self.csi(params, final)
            elif chars is not None:
                for char in chars:
                    self.put(char)
            elif control is not None:
                if control == "\r":
                    self.move(self.row, 0)
                elif control in "\n\x0b\x0c":
                    self.wrap = False
                    self.linefeed()
                elif control == "\b":
                    self.move(self.row, self.col - 1)
                elif control == "\t":
                    self.move(self.row, (self.col // 8 + 1) * 8)
            elif escape == "7":
                self.saved = (self.row, self.col)
            elif escape == "8":
                self.move(*self.saved)
            elif escape == "M":
                if self.row == 0:
                    self.csi("1", "T")
                else:
                    self.move(self.row - 1, self.col)
            elif escape == "D":
                self.linefeed()
            elif escape == "E":
                self.move(self.row, 0)
                self.linefeed()

    def rows(self):
        """Every line of the session, as (text, colors) without what trails."""
        rows = []
        for line in self.lines:
            text = "".join(cell[0] for cell in line)
            end = len(text.rstrip())
            rows.append((text[:end], [cell[1] for cell in line[:end]]))
        while rows and rows[-1][0] == "":
            rows.pop()
        return rows


# POSIX: a pty


class _PosixTerminal:
    def __init__(self, program, env):
        self.pid, self.fd = pty.fork()
        if self.pid == 0:
            try:
                os.execve(program, [program], env)
            finally:
                os._exit(127)
        fcntl.ioctl(self.fd, termios.TIOCSWINSZ, struct.pack("HHHH", HEIGHT, WIDTH, 0, 0))
        self.output = b""

    def write(self, data):
        os.write(self.fd, data)

    def read_for(self, seconds):
        """Reads for at most [seconds]; True if anything came."""
        ready, _, _ = select.select([self.fd], [], [], seconds)
        if not ready:
            return False
        try:
            data = os.read(self.fd, 65536)
        except OSError:
            return False
        self.output += data
        return bool(data)

    def finish(self, timeout):
        deadline = time.time() + timeout
        while time.time() < deadline:
            ready, _, _ = select.select([self.fd], [], [], max(0.0, deadline - time.time()))
            if not ready:
                break
            try:
                data = os.read(self.fd, 65536)
            except OSError:
                break
            if not data:
                break
            self.output += data
        os.close(self.fd)
        status = -1
        for _ in range(100):
            pid, code = os.waitpid(self.pid, os.WNOHANG)
            if pid != 0:
                status = os.waitstatus_to_exitcode(code) if hasattr(os, "waitstatus_to_exitcode") else code
                break
            time.sleep(0.05)
        else:
            os.kill(self.pid, 9)
            os.waitpid(self.pid, 0)
        return status


# Windows: ConPTY

if os.name == "nt":
    _kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
    _HANDLE = wintypes.HANDLE
    _DWORD = wintypes.DWORD

    class _COORD(ctypes.Structure):
        _fields_ = [("X", wintypes.SHORT), ("Y", wintypes.SHORT)]

    class _STARTUPINFOW(ctypes.Structure):
        _fields_ = [
            ("cb", _DWORD),
            ("lpReserved", wintypes.LPWSTR),
            ("lpDesktop", wintypes.LPWSTR),
            ("lpTitle", wintypes.LPWSTR),
            ("dwX", _DWORD),
            ("dwY", _DWORD),
            ("dwXSize", _DWORD),
            ("dwYSize", _DWORD),
            ("dwXCountChars", _DWORD),
            ("dwYCountChars", _DWORD),
            ("dwFillAttribute", _DWORD),
            ("dwFlags", _DWORD),
            ("wShowWindow", wintypes.WORD),
            ("cbReserved2", wintypes.WORD),
            ("lpReserved2", ctypes.c_void_p),
            ("hStdInput", _HANDLE),
            ("hStdOutput", _HANDLE),
            ("hStdError", _HANDLE),
        ]

    class _STARTUPINFOEXW(ctypes.Structure):
        _fields_ = [("StartupInfo", _STARTUPINFOW), ("lpAttributeList", ctypes.c_void_p)]

    class _PROCESS_INFORMATION(ctypes.Structure):
        _fields_ = [
            ("hProcess", _HANDLE),
            ("hThread", _HANDLE),
            ("dwProcessId", _DWORD),
            ("dwThreadId", _DWORD),
        ]

    def _function(name, result, *arguments):
        function = getattr(_kernel32, name, None)
        if function is not None:
            function.restype = result
            function.argtypes = arguments
        return function

    _CreatePipe = _function("CreatePipe", wintypes.BOOL, ctypes.POINTER(_HANDLE), ctypes.POINTER(_HANDLE), ctypes.c_void_p, _DWORD)
    _CreatePseudoConsole = _function("CreatePseudoConsole", ctypes.c_long, _COORD, _HANDLE, _HANDLE, _DWORD, ctypes.POINTER(_HANDLE))
    _ClosePseudoConsole = _function("ClosePseudoConsole", None, _HANDLE)
    _InitializeProcThreadAttributeList = _function(
        "InitializeProcThreadAttributeList", wintypes.BOOL, ctypes.c_void_p, _DWORD, _DWORD, ctypes.POINTER(ctypes.c_size_t)
    )
    _UpdateProcThreadAttribute = _function(
        "UpdateProcThreadAttribute",
        wintypes.BOOL,
        ctypes.c_void_p,
        _DWORD,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_size_t,
        ctypes.c_void_p,
        ctypes.c_void_p,
    )
    _DeleteProcThreadAttributeList = _function("DeleteProcThreadAttributeList", None, ctypes.c_void_p)
    _CreateProcessW = _function(
        "CreateProcessW",
        wintypes.BOOL,
        wintypes.LPCWSTR,
        ctypes.c_void_p,
        ctypes.c_void_p,
        ctypes.c_void_p,
        wintypes.BOOL,
        _DWORD,
        ctypes.c_void_p,
        wintypes.LPCWSTR,
        ctypes.POINTER(_STARTUPINFOEXW),
        ctypes.POINTER(_PROCESS_INFORMATION),
    )
    _ReadFile = _function("ReadFile", wintypes.BOOL, _HANDLE, ctypes.c_void_p, _DWORD, ctypes.POINTER(_DWORD), ctypes.c_void_p)
    _WriteFile = _function("WriteFile", wintypes.BOOL, _HANDLE, ctypes.c_void_p, _DWORD, ctypes.POINTER(_DWORD), ctypes.c_void_p)
    _WaitForSingleObject = _function("WaitForSingleObject", _DWORD, _HANDLE, _DWORD)
    _GetExitCodeProcess = _function("GetExitCodeProcess", wintypes.BOOL, _HANDLE, ctypes.POINTER(_DWORD))
    _TerminateProcess = _function("TerminateProcess", wintypes.BOOL, _HANDLE, wintypes.UINT)
    _CloseHandle = _function("CloseHandle", wintypes.BOOL, _HANDLE)

    _PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE = 0x00020016
    _EXTENDED_STARTUPINFO_PRESENT = 0x00080000
    _CREATE_UNICODE_ENVIRONMENT = 0x00000400
    _STARTF_USESTDHANDLES = 0x00000100

    def _check(ok, what):
        if not ok:
            raise OSError("%s failed: %s" % (what, ctypes.WinError(ctypes.get_last_error())))

    class _WindowsTerminal:
        def __init__(self, program, env):
            # The pseudo console reads the keys from one pipe and writes its
            # screen to the other.
            input_read, self.input_write = _HANDLE(), _HANDLE()
            output_read, output_write = _HANDLE(), _HANDLE()
            _check(_CreatePipe(ctypes.byref(input_read), ctypes.byref(self.input_write), None, 0), "CreatePipe")
            _check(_CreatePipe(ctypes.byref(output_read), ctypes.byref(output_write), None, 0), "CreatePipe")
            self.output_read = output_read

            self.console = _HANDLE()
            result = _CreatePseudoConsole(_COORD(WIDTH, HEIGHT), input_read, output_write, 0, ctypes.byref(self.console))
            if result != 0:
                raise OSError("CreatePseudoConsole failed: 0x%08x" % (result & 0xFFFFFFFF))

            size = ctypes.c_size_t(0)
            _InitializeProcThreadAttributeList(None, 1, 0, ctypes.byref(size))
            self.attributes = ctypes.create_string_buffer(size.value)
            _check(_InitializeProcThreadAttributeList(self.attributes, 1, 0, ctypes.byref(size)), "InitializeProcThreadAttributeList")
            _check(
                _UpdateProcThreadAttribute(
                    self.attributes,
                    0,
                    _PROC_THREAD_ATTRIBUTE_PSEUDOCONSOLE,
                    ctypes.c_void_p(self.console.value),
                    ctypes.sizeof(_HANDLE),
                    None,
                    None,
                ),
                "UpdateProcThreadAttribute",
            )

            startup = _STARTUPINFOEXW()
            startup.StartupInfo.cb = ctypes.sizeof(_STARTUPINFOEXW)
            # With no handles of its own given, the program would get those
            # of this process, which are pipes when the tests run in CI;
            # given none, it uses the pseudo console's.
            startup.StartupInfo.dwFlags = _STARTF_USESTDHANDLES
            startup.lpAttributeList = ctypes.cast(self.attributes, ctypes.c_void_p).value

            block = "".join("%s=%s\0" % item for item in sorted(env.items())) + "\0"
            environment = (ctypes.c_wchar * len(block))(*block)
            command = ctypes.create_unicode_buffer('"%s"' % program)
            self.process = _PROCESS_INFORMATION()
            _check(
                _CreateProcessW(
                    None,
                    ctypes.cast(command, ctypes.c_void_p),
                    None,
                    None,
                    False,
                    _EXTENDED_STARTUPINFO_PRESENT | _CREATE_UNICODE_ENVIRONMENT,
                    ctypes.cast(environment, ctypes.c_void_p),
                    None,
                    ctypes.byref(startup),
                    ctypes.byref(self.process),
                ),
                "CreateProcessW",
            )

            # The pseudo console holds its own ends of the pipes now.
            _CloseHandle(input_read)
            _CloseHandle(output_write)

            # Its output must be read all the time, or it stops.
            self.chunks = []
            self.lock = threading.Lock()
            self.arrived = threading.Event()
            self.reader = threading.Thread(target=self._read, daemon=True)
            self.reader.start()
            self.output = b""

        def _read(self):
            buffer = ctypes.create_string_buffer(65536)
            count = _DWORD()
            while _ReadFile(self.output_read, buffer, len(buffer), ctypes.byref(count), None) and count.value > 0:
                with self.lock:
                    self.chunks.append(buffer.raw[: count.value])
                    self.arrived.set()

        def _collect(self):
            with self.lock:
                data = b"".join(self.chunks)
                self.chunks = []
                self.arrived.clear()
            self.output += data
            return data

        def write(self, data):
            written = _DWORD()
            _check(_WriteFile(self.input_write, data, len(data), ctypes.byref(written), None), "WriteFile")

        def read_for(self, seconds):
            self.arrived.wait(seconds)
            return bool(self._collect())

        def finish(self, timeout):
            status = -1
            if _WaitForSingleObject(self.process.hProcess, int(timeout * 1000)) == 0:
                code = _DWORD()
                _GetExitCodeProcess(self.process.hProcess, ctypes.byref(code))
                status = code.value
            else:
                _TerminateProcess(self.process.hProcess, 1)

            # What the program wrote last can still be on its way.
            while self.read_for(0.5):
                pass
            _ClosePseudoConsole(self.console)
            _CloseHandle(self.input_write)
            self.reader.join(5)
            self._collect()
            _CloseHandle(self.output_read)
            _CloseHandle(self.process.hProcess)
            _CloseHandle(self.process.hThread)
            _DeleteProcThreadAttributeList(self.attributes)
            return status


def terminal_available():
    if os.name == "nt":
        return _CreatePseudoConsole is not None
    return pty is not None


class Terminal:
    """A program running on a pseudo-terminal of 80x24."""

    def __init__(self, program, env):
        self.impl = _WindowsTerminal(program, env) if os.name == "nt" else _PosixTerminal(program, env)

    def write(self, text):
        self.impl.write(text.encode())

    def settle(self, quiet, first=False):
        """Waits until nothing has come for [quiet] seconds (with [first],
        until something has come at all), or 20 seconds have passed."""
        deadline = time.time() + 20
        seen = not first
        while time.time() < deadline:
            if self.impl.read_for(quiet):
                seen = True
            elif seen:
                return

    def finish(self, timeout=10):
        """Waits for the program to end; returns its exit code (-1 if it had
        to be stopped) and the screen."""
        status = self.impl.finish(timeout)
        screen = Screen()
        screen.feed(self.impl.output.decode("utf-8", errors="replace"))
        return status, screen, self.impl.output
