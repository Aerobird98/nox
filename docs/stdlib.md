# Standard library

The functions everyone needs are always there: `print(...)`, `read()`, `error(value, kind)`, `range(start, end, step)` (the numbers from `start` up to but not including `end`; `range(end)` starts at 0 and the step is 1 unless given), `type(value)` (the type’s name, like `"list"`), `str(value)` (the string form), `num(string)` (the number a string spells, or `nil`), `assert(condition, message)`, `fiber(fn)` and `done(fiber)`.

These names are constants: a script cannot assign to them or declare them again at its top level.

The rest lives in built-in modules, loaded like any other with `import`. A built-in module cannot be changed, and asking it for a name it does not have is an error:

- **math** – `abs`, `floor`, `ceil`, `round`, `sqrt`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan(y, x)`, `exp`, `log(x, base)`, `min(...)`, `max(...)`, `clamp(x, low, high)`, `sign(x)` (-1, 0 or 1), `trunc(x)` (rounds toward zero), `random()` (in [0, 1)), `random(n)` (an integer in [0, n)), `random(m, n)` (an integer in [m, n]), `seed(n)`, and the constants `pi`, `inf` (infinity) and `nan`.
- **string** – `find(s, part, start)`, `upper`, `lower`, `trim`, `split(s, separator)`, `join(list, separator)`, `rep(s, n)`, `starts(s, prefix)`, `ends(s, suffix)`, `replace(s, old, new)`, `pad(s, width, fill)`, `byte(s, position)` and `char(byte, ...)`. `pad` makes a string at least `width` bytes long with copies of `fill` (a space unless given) in front, or after it when the width is negative, as a width does in `"%(x:5)"`: `"7"->pad(3, "0")` is `"007"`. Positions start at `0`, negative ones count from the end, and ranges include their start but not their end.
- **list** – `push(list, value, ...)`, `pop(list)`, `insert(list, position, value)`, `remove(list, position)`, `concat(a, b)`, `reverse(list)`, `index(list, value)`, `copy(list)`, `clear(list)` and `sort(list, less)`. `sort` is stable; without `less` it sorts numbers or strings in ascending order.
- **map** – `keys(map)`, `values(map)` (both in insertion order), `remove(map, key)`, `copy(map)` and `clear(map)`. `clear` empties the list or the map itself, which everyone holding it sees, and returns it.
The functions of `string`, `list`, `map` and `math` can also be called on a value with an arrow, which passes the value as the first argument and needs no `import`: `"nox"->upper()`, `list->push(4)`, `map->keys()`, `3.7->floor()`. A plain map looks among its own keys first. A fiber has one: `f->done()`.

Whether a container has something is asked with the `in` operator: `2 in list`, `"key" in map`, `"piece" in string`.

- **gc** – the garbage collector, which needs no attention unless the script wants a say in when it works: `collect()` runs a full collection, `bytes()` tells how much memory the script’s values use, `stop()` turns the automatic steps off and `start()` back on, `step(kilobytes)` does a slice of collection sized like that much allocation and returns `true` when a cycle has finished, and `tune(pause, stepMultiplier)` changes the two settings described under [embedding](embedding.md) (`nil` leaves one as it is).
- **time** – the time of day, the calendar and a clock: `now()` is the seconds since the start of 1970 (UTC), with a fraction; `clock()` is seconds on a clock that only goes forward, for measuring how long something takes (`var start = time.clock(); ...; print(time.clock() - start);`); `date(t)` breaks a time down into a map with `year`, `month` (1 to 12), `day`, `hour`, `minute`, `second`, `weekday` (1, Monday, to 7) and `yearday` (from 1) where the computer is, and `utc(t)` does the same in UTC; `at(year, month, day, hour, minute, second)` goes the other way, from a local date to a time, the time of day being optional; `format(pattern, t)` writes a time in the notation of C’s `strftime`, as in `time.format("%Y-%m-%d %H:%M:%S")`. The letters it knows are those every system has: `a A b B c d H I j m M p S U w W x X y Y Z` and `%%`. Wherever `t` is left out it is now. There is no `sleep`: waiting belongs to the application, which knows what else has to go on meanwhile.
- **utf8** – strings as text. A string is bytes, and `#s`, `s[i]` and slices count bytes; in a string that holds UTF-8, these count characters: `len(s)` is how many there are, `chars(s)` a list of them, each a string, and `codes(s)` a list of their numbers (code points); `char(code, ...)` makes a string of characters from their numbers; `sub(s, start, end)` is the part from character `start` up to but not including character `end`, with positions as in a slice (from 0, negative ones from the end, the end optional); `valid(s)` tells whether the string is UTF-8 at all. The others raise an error of kind `"value"` on a string that is not: `Not UTF-8 at byte 3`.
- **io** – whole files by name: `read(path)` is the file as one string, byte for byte, and `lines(path)` as a list of its lines without their ends; `write(path, text)` makes the file hold exactly that text and `append(path, text)` adds to its end; `exists(path)` tells whether there is a file to read; `remove(path)` deletes one and `rename(from, to)` gives it another name. What goes wrong (no such file, no permission) is an error of kind `"io"` with the system’s reason in its message.
- **os** – the system around the script: `args` is the list of the arguments the program was given (for the `nox` command, what follows the script on the command line); `name` is `"windows"`, `"macos"`, `"linux"`, `"unix"` or `"unknown"`; `getenv(name)` is the value of an environment variable or `nil`; `execute(command)` has the system’s command interpreter run a command, waits for it and gives its exit code.

The `nox` command opens `io` and `os`; an application embedding Nox does not get them from `nox_open_libs`, since they reach outside the VM, and opens them itself with `nox_open_io` and `nox_open_os` if its scripts are to have them. Both stay within what standard C offers, so there is no listing of folders and no waiting.

```
import string;
import list;

var words = string.split("the quick brown fox", " ");
list.sort(words);
print(string.join(words, ", "));   // brown, fox, quick, the
```

These functions count their arguments like the ones written in Nox do: a call with too few or too many is an error of kind `arity`, such as `Expect 2 arguments to 'split' but got 1`, raised before the function runs. A value of the wrong type is an error of kind `argument` that names the function and the position.

An application embedding Nox gets all of this with `nox_open_libs`, only the base functions with `nox_open_base`, or the modules it picks with `nox_open_core` followed by `nox_open_math`, `nox_open_string`, `nox_open_list`, `nox_open_map`, `nox_open_gc`, `nox_open_time` and `nox_open_utf8`, and can add modules of its own written in C with `nox_register_module`.
