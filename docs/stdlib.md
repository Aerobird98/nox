# Standard library

A few functions are always there.
Everything else lives in a built-in module, loaded like any other with `import`:

```nox
import string;
import list;

var words = string.split("the quick brown fox", " ");
list.sort(words);
print(words->join(", "));  // brown, fox, quick, the
```

- [Base functions](#base-functions)
- Modules: [math](#math), [string](#string), [list](#list), [map](#map), [gc](#gc), [time](#time), [utf8](#utf8), [json](#json), [serial](#serial), [debug](#debug), [io](#io), [os](#os)
- [Methods on values](#methods-on-values)
- [Errors](#errors)
- [For embedders](#for-embedders)

## Base functions

These names are constants: a script cannot assign to them or declare them again at its top level.

| Function | What it does |
| --- | --- |
| `print(...)` | Prints its arguments. |
| `read()` | A line of standard input, with its line end; an empty string after the last one. |
| `error(value, kind)` | Raises an error with that value and kind (`"error"` unless given). |
| `range(start, end, step)` | The numbers from `start` up to but not including `end`. `range(end)` starts at 0; the step is 1 unless given. |
| `type(value)` | The name of the value’s type, like `"list"`. To ask about one type, `value is "list"` reads better. |
| `str(value)` | The string form of the value. |
| `num(string)` | The number a string spells, or `nil`. |
| `assert(condition, message)` | Raises an error if the condition is false. |
| `fiber(fn)` | Makes a fiber from a function. |
| `clone(value, known)` | A deep copy, without the values of `known`: see [below](#clone). |
| `same(a, b)` | Whether two values hold the same, all the way down: see [below](#same). |

### clone

`clone(value, known)` copies a whole state at once, for an undo step or a snapshot of a game:

```nox
class Hero { var hp = 10; fun hit(self, n) { self.hp -= n; } }
var world = [hero = Hero(), log = []];
var before = clone(world);
world.hero->hit(3);
print(world.hero.hp, before.hero.hp);  // 7 10
```

Lists, maps and objects are copied all the way down, and an object stays an object of its class (its `init` does not run again).
What is held in two places is copied once and held in both, and a list that holds itself holds its copy.
Strings, numbers and other values are themselves; so are functions, fibers, classes and modules, which are code, not data.
A userdata is copied by the `clone` function of its type, if the host gave one (see [embedding](embedding-types.md#snapshots)); otherwise the copy holds the same userdata.

The values of the map `known`, if given, are not copied: the copy holds them as they are.
They are what the program has anyway, such as its tables of static data: the kinds of monster a monster points at.
A copy should share those, not freeze them; [serial](#serial) writes them by name.

### same

`same(a, b)` compares all the way down, as `clone` copies:

```nox
class Hero { var name; var cell; }
var hero = Hero("Ada", [3, 4]);
print(same(hero.cell, [3, 4]));               // true
print(same(hero, clone(hero)));               // true
print(same([a = 1, b = 2], [b = 2, a = 1]));  // true
```

What is the same as another:

- a list, if it holds the same in the same order;
- a map, if it holds the same under the same keys, in any order;
- an object, if it is of the same class and its fields hold the same;
- anything else, if it is equal to the other.

NaN is the same as NaN.
A class with an `==` of its own is asked about its objects, and so is a userdata type.
A value may hold itself.
A list, a map or an object that is a key is compared with the key in its place in the other map.

## Modules

A built-in module cannot be changed, and asking it for a name it does not have is an error.

### math

| Name | What it does |
| --- | --- |
| `abs`, `floor`, `ceil`, `round`, `sqrt`, `exp` | The usual. |
| `sin`, `cos`, `tan`, `asin`, `acos`, `atan(y, x)` | Trigonometry, in radians. |
| `log(x, base)` | The logarithm. |
| `min(...)`, `max(...)` | The smallest and largest argument. |
| `clamp(x, low, high)` | `x`, kept between `low` and `high`; `low` where there is no room between them. |
| `sign(x)` | -1, 0 or 1. |
| `trunc(x)` | Rounds toward zero. |
| `random()`, `random(n)`, `random(m, n)` | A number in [0, 1), an integer in [0, n), an integer in [m, n]. |
| `seed(n)` | Seeds `random`. |
| `pi`, `inf`, `nan` | Constants. |

`exp`, `log`, the trigonometry and the `**` operator are Nox's own, not the C library's.
They follow musl and fdlibm, within one unit in the last place.
They give the same bits on every system, so a program that draws on them plays out the same everywhere.

### string

Positions start at `0`, negative ones count from the end, and ranges include their start but not their end.

| Function | What it does |
| --- | --- |
| `find(s, part, start)` | The position of the first `part` at or after `start`, or `nil`. |
| `upper`, `lower`, `trim` | Change case, strip whitespace. |
| `split(s, separator)` | Split a string into a list; `list.join` puts one back together. |
| `rep(s, n)` | `s` repeated `n` times. |
| `starts(s, prefix)`, `ends(s, suffix)` | Whether `s` starts or ends with it. |
| `replace(s, old, new)` | Every `old` replaced by `new`. |
| `pad(s, width, fill)` | `s` padded to at least `width` bytes with `fill` (a space unless given): in front, or after it for a negative width. `"7"->pad(3, "0")` is `"007"`. |
| `byte(s, position)`, `char(byte, ...)` | A byte of a string, and a string from bytes. |

`pad` does what a width does in an interpolation, as in `"%(x:5)"`.

### list

| Function | What it does |
| --- | --- |
| `push(list, value, ...)`, `pop(list)` | Add to and take from the end; `pop` on an empty list is an error, as `nil` could be an item. |
| `insert(list, position, value)`, `remove(list, position)` | Add and take anywhere. |
| `reverse(list)` | Reverses it. |
| `find(list, value, start)` | The position of the first item at or after `start` (0 if left out) that `value` is `==` to, or `nil`. |
| `first(list, fits)` | The first item that `fits(item)` holds for, or `nil`; the first of all if `fits` is left out. |
| `least(list, by)`, `most(list, by)` | The item with the smallest or the greatest `by(item)`: `words->most(fun(word) { #word })`. |
| `copy(list)` | A shallow copy. |
| `clear(list)` | Empties the list itself, which everyone holding it sees, and returns it. |
| `sort(list, less)` | A stable sort; without `less`, numbers or strings in ascending order, and objects by the `<` of their class. |
| `join(list, separator)` | One string of the items, each written as `str` would, with `separator` (nothing if left out) between them: `[1, 2]->join(", ")` is `"1, 2"`. |

Of items that are equal, `least` and `most` give the first.
They pass over one that `by` gives `nil` for, and give `nil` if none is left.

### map

| Function | What it does |
| --- | --- |
| `keys(map)`, `values(map)` | Lists of them, in insertion order. |
| `remove(map, key)` | Removes a key. |
| `copy(map)` | A shallow copy. A copy of an object is an object of the same class. |
| `clear(map)` | Empties the map itself, which everyone holding it sees, and returns it. |

### gc

The garbage collector needs no attention unless the script wants a say in when it works.

| Function | What it does |
| --- | --- |
| `collect()` | Runs a full collection. |
| `bytes()` | How much memory the script’s values use. |
| `stop()`, `start()` | Turn the automatic steps off and back on. |
| `step(kilobytes)` | A slice of collection sized like that much allocation; `true` when a cycle has finished. |
| `tune(pause, stepMultiplier)` | Changes the two settings described under [embedding](embedding-runtime.md#garbage-collector); `nil` leaves one as it is. |

### time

Wherever `t` is left out, it is now.
There is no `sleep`: waiting belongs to the application, which knows what else has to go on meanwhile.

| Function | What it does |
| --- | --- |
| `now()` | Seconds since the start of 1970 (UTC), with a fraction. |
| `clock()` | Seconds on a clock that only goes forward, for measuring: `var start = time.clock(); ...; print(time.clock() - start);` |
| `date(t)`, `utc(t)` | A map of the time, local or UTC: `year`, `month`, `day`, `hour`, `minute`, `second`, `weekday` and `yearday`. |
| `at(year, month, day, hour, minute, second)` | From a local date to a time; the time of day is optional. |
| `format(pattern, t)` | A time in the notation of C’s `strftime`: `time.format("%Y-%m-%d %H:%M:%S")`. It knows the letters every system has: `a A b B c d H I j m M p S U w W x X y Y Z` and `%%`. |

In the map of `date` and `utc`, `month` is 1 to 12, `weekday` is 1 (Monday) to 7 and `yearday` counts from 1.

### utf8

A string is bytes, and `#s`, `s[i]` and slices count bytes.
In a string that holds UTF-8, these count characters.
All but `valid` raise an error on a string that is not UTF-8, which tells the byte: `Bad argument #1 to 'utf8.len' (not UTF-8 at byte 3)`.

| Function | What it does |
| --- | --- |
| `len(s)` | How many characters there are. |
| `chars(s)`, `codes(s)` | A list of the characters, as strings or as their numbers (code points). |
| `char(code, ...)` | A string of characters from their numbers. |
| `sub(s, start, end)` | The characters from `start` up to but not including `end`, counted as in a slice; the end is optional. |
| `valid(s)` | Whether the string is UTF-8 at all. |

### json

Values as [JSON](https://www.json.org) text and back: for saved games, settings and data other programs read.
A list is an array, a map an object, `nil` is `null`.

| Function | What it does |
| --- | --- |
| `encode(value, indent)` | The value as JSON text: on one line, or with `indent` given, every item on its own line behind that many spaces a level. |
| `decode(text)` | The value the text describes. |

```nox
import json;

var save = [name = "Ada", level = 3, items = ["sword", "lamp"]];
var text = json.encode(save);       // {"name":"Ada","level":3,"items":["sword","lamp"]}
print(json.decode(text).items[1]);  // lamp
```

A map keeps the order of its keys both ways, and a number comes back as the number it was.
An object of a class is written as its fields; what `decode` gives back for it is a plain map.
Since storing `nil` in a map removes the key, a key that is `null` in the text is a key the map does not have.

Errors are of kind `"json"`.
`encode` raises one for what JSON cannot say.
That is a function, a fiber, a range or a userdata, a map key that is not a string, `nan` and `inf`.
It also raises one for anything nested deeper than 128 levels, which a list that holds itself is.

`decode` raises one for text that is not JSON and says where: `Not JSON at byte 5: ',' or ']' expected`.
It takes JSON as it is defined, so no comments, no trailing commas and no single quotes.

### serial

A whole state as text and back, with what JSON loses kept.
Objects come back as objects of their classes, what was held in two places is held in both again, and cycles are fine.
For saved games.

| Function | What it does |
| --- | --- |
| `encode(value, known, indent)` | The value as text; `indent` as in `json.encode`. |
| `decode(text, known, older)` | The value again; with `older` true also from text of an older version of the program. |

```nox
import serial;

class Hero { var name; var hp = 10; }
var hero = Hero("Ada");
var save = serial.encode([hero = hero, party = [hero]]);
var back = serial.decode(save);
print(back.hero.name, back.party[0] == back.hero);  // Ada true
```

The text is JSON: `{"serial":1,"root":...,"nodes":[...]}`.
Every list, map, object and userdata is a node in `nodes`, written once, and `[n]` stands for node `n` where it is held.
A node is `["list", item...]`, `["map", key, value...]`, `["object", "Hero", field, value...]` or `["userdata", "tag", data]`.
Numbers, strings, booleans and `nil` are written as they are, `inf`, `-inf` and `nan` as `{"number":"inf"}` and so on, and a class as `{"class":"Hero"}`.
An object keeps a field that is `nil`.

A class is written by its path: its name if the script declared it, `module.Name` if a module did.
`class Rat` in the module `zoo.animals` is `{"class":"zoo.animals.Rat"}`, so classes of two modules may share a name.
Reading finds it again among the classes the program has declared, the last one declared at that path.

An object in the text must have the fields its class has now, each in its place.
Text written when the class had other fields is turned down (`An object of 'Hero' has other fields than its class has now`).
So a program that keeps such text says which version of itself wrote it and reads only its own.

With `older` true such an object is read too, as far as it goes.
A field the text lacks is as in a new object before its `init` runs, and one the class no longer has is left out.
What the values mean may have changed as well, so a program tries what it has read before it trusts it.

`known` maps names to values the program has anyway, such as its tables of static data.
Wherever the state holds one of them, the text holds its name, `{"known":"rat"}`, and reading gives back that very value, not a copy.
A saved monster still points at the table of its kind, which may have changed since.
Strings in `known` are left out (a string is written as itself).
A class `known` names is used before a declared one of that path.

A userdata is written as what the `save` function of its type gives, which has to be plain data.
It is read back by its `load` function (see [embedding](embedding-types.md#snapshots)).
Functions, fibers, modules and ranges are not data, and neither is a userdata whose type has no `save`.
Writing one is an error of kind `"serial"`.
So is reading text that is not what `encode` writes, a class no code declared (`No class 'Rat' declared`), or a name `known` does not have (`No known value 'rat' given`).

### debug

For finding out what a script does while it runs.

| Function | What it does |
| --- | --- |
| `break()` | Stops the script here when it runs in a debugger, which then shows where it is and its variables; does nothing otherwise. |
| `trace()` | The functions running, innermost first, a line each: `area (shapes:2), line 4`. |

### io

Whole files by name.
What goes wrong (no such file, no permission) is an error of kind `"io"` with the system’s reason in its message.

| Function | What it does |
| --- | --- |
| `read(path)`, `lines(path)` | The file as one string, byte for byte, or as a list of its lines without their ends. |
| `write(path, text)`, `append(path, text)` | Make the file hold exactly that text, or add to its end. |
| `exists(path)` | Whether there is a file to read. |
| `remove(path)`, `rename(from, to)` | Delete a file or give it another name. |

### os

| Name | What it is |
| --- | --- |
| `args` | The arguments the program was given; for the `nox` command, what follows the script on the command line. |
| `name` | `"windows"`, `"macos"`, `"linux"`, `"unix"` or `"unknown"`. |
| `getenv(name)` | The value of an environment variable, or `nil`. |
| `execute(command)` | Runs a command in the system’s command interpreter, waits for it and gives its exit code. |

`io` and `os` stay within what standard C offers, so there is no listing of folders and no waiting.

## Methods on values

The functions of `string`, `list`, `map` and `math` can also be called on a value with an arrow.
The arrow passes the value as the first argument and needs no `import`: `"nox"->upper()`, `list->push(4)`, `map->keys()`, `3.7->floor()`.
A plain map looks among its own keys first.
A fiber has one: `f->done()`.

Whether a container has something is asked with the `in` operator: `2 in list`, `"key" in map`, `"piece" in string`.

## Errors

These functions count their arguments like the ones written in Nox do.
A call with too few or too many is an error of kind `arity`, raised before the function runs: `Expect 2 arguments to 'split' but got 1`.
A value of the wrong type is an error of kind `argument` that names the function and the position.

## For embedders

An application gets all of this with `nox_open_libs`, or only the base functions with `nox_open_base`.
It can also pick modules: `nox_open_core` followed by `nox_open_math`, `nox_open_string`, `nox_open_list`, `nox_open_map`, `nox_open_gc`, `nox_open_time`, `nox_open_utf8`, `nox_open_json`, `nox_open_serial` and `nox_open_debug`.
It adds modules of its own, written in C, with `nox_register_module`.

The `nox` command also opens `io` and `os`.
`nox_open_libs` does not, since they reach outside the VM: an application whose scripts should have them opens them with `nox_open_io` and `nox_open_os`.
