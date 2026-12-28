# A first hour with Nox

This page walks you through Nox one small step at a time.
Each step is a short script; under it is exactly what it prints.
Every script is in [examples/tutorial](../examples/tutorial), and `make test` runs them, so what you read here is what Nox does.

You need the `nox` command: build it with `make` (see [Building](building.md)), or take it from the [latest release](https://github.com/Aerobird98/nox/releases/tag/latest).

## 1. Hello

Start `nox` with no arguments and you are in the REPL.
Type an expression and it shows its value; type a statement, ending in `;`, and it runs:

```
×> 1 + 2
3
×> print("Hello, darkness.");
Hello, darkness.
```

Ctrl+D on an empty line leaves it.
A script is the same code in a file.
Save this as `hello.nox` and run `nox hello.nox`:

```nox
// examples/tutorial/1_hello.nox
print("Hello, darkness.");
print(1 + 2 * 3);
```

It prints:

```
Hello, darkness.
7
```

`*` binds tighter than `+`, as in school.

## 2. Values and variables

`var` makes a variable.
`def` makes a constant: it can never be assigned again.
Inside a string, `%( )` puts in the value of an expression.

```nox
// examples/tutorial/2_values.nox
var name = "Ada";
var lamps = 3;
def most = 5;

print("%(name) carries %(lamps) lamps.");
lamps += 1;
print(lamps, lamps < most);
print(type(name), type(lamps), type(nil));
```

It prints:

```
Ada carries 3 lamps.
4 true
string number nil
```

A value is one of a few kinds: `nil` (nothing), a boolean, a number, a string, a list, a map or a range.
It can also be a function, a class or one of its objects, or a fiber.
`type` tells which.

## 3. Choices and loops

`if` needs no parentheses, but always braces.
It is also an expression: the value of the branch it takes.
`for` is the only loop.
With `in` it walks over a list, a map, a string or a `range`; with a condition it loops while the condition holds.
That is the `while` of other languages.

```nox
// examples/tutorial/3_choices.nox
var oil = 2;

if oil > 0 {
  print("The lamp burns.");
} else {
  print("It is dark.");
}

def light = if oil > 3 { "bright" } else { "dim" };
print(light);

for i in range(3) {
  print("step", i);
}

for oil > 0 {
  oil -= 1;
  print("oil left:", oil);
}
```

It prints:

```
The lamp burns.
dim
step 0
step 1
step 2
oil left: 1
oil left: 0
```

## 4. Lists and maps

A list is `[a, b, c]`, counted from 0; a negative index counts from the end.
A map is `[key = value]`.
`#` is the length of either.
Functions of a value are called with an arrow: `pack->push("map")`.

```nox
// examples/tutorial/4_lists.nox
var pack = ["rope", "lamp", "bread"];
pack->push("map");
print(pack[0], pack[-1], #pack);

var hero = [name = "Ada", hp = 10];
hero.hp -= 3;
print(hero.name, hero.hp);

for key, value in hero {
  print(key, "=", value);
}

var loud = for item in pack { item->upper() };
print(loud);

var short = for item in pack if #item <= 4 { item };
print(short);
```

It prints:

```
rope map 4
Ada 7
name = Ada
hp = 7
["ROPE", "LAMP", "BREAD", "MAP"]
["rope", "lamp", "map"]
```

A `for` that stands where a value is expected builds a new list from its body.
An `if` before the brace filters: only the items it lets through get a value.

## 5. Functions

`fun` declares a function, and `fun(...) { ... }` without a name is a function as a value.
When its body is a single expression, that expression is what it returns.
An `if` or a `for` with values in its braces is one too.

```nox
// examples/tutorial/5_functions.nox
fun heal(hp, by) {
  return hp + by;
}
print(heal(7, 3));

var twice = fun(x) { x * 2 };
print(twice(21));

fun counter() {
  var n = 0;
  return fun() {
    n += 1;
    return n;
  };
}

var next = counter();
next();
next();
print(next());
```

It prints:

```
10
42
3
```

The function that `counter` returns keeps `n` alive: it is a closure.
Each call of `counter` makes a new `n`.

## 6. Classes

A class says which fields its objects have and which functions work on them.
Calling the class, `Lamp(2)`, makes an object: the arguments are the values of the fields that have no initial one.
A function of the class takes the object as `self` and is called with an arrow.

```nox
// examples/tutorial/6_classes.nox
class Lamp {
  var oil;
  var lit = false;

  fun light(self) {
    self.lit = self.oil > 0;
    return self;
  }

  fun burn(self) {
    if self.lit { self.oil -= 1; }
    if self.oil == 0 { self.lit = false; }
  }
}

var lamp = Lamp(2)->light();
print(lamp);
lamp->burn();
lamp->burn();
print(lamp.oil, lamp.lit);

class Lantern is Lamp {
  oil = 10;

  fun burn(self) {
    if self.lit and self.oil > 0 { self.oil -= 0.5; }
  }
}

var lantern = Lantern()->light();
lantern->burn();
print(lantern.oil);
```

It prints:

```
Lamp [oil = 2, lit = true]
0 false
9.5
```

Reading or writing a field the class does not declare is an error.
`is` makes a class that starts with everything another one has, and may replace some of it.
Every lantern begins with its oil in, so the call does not ask for it.

## 7. Modules

`import name;` runs `name.nox`, found beside the script, and binds what it returns.
A module ends by returning a map of what it shares; everything else stays its own.
In a map that starts with `=`, a name alone is the key and the variable that is its value: `[= roll]` is `[roll = roll]`.

```nox
// examples/tutorial/dice.nox
// Module for 7_modules.nox: dice that roll in a fixed order, so that
// the tutorial prints the same every time.
var rolls = [4, 1, 6];
var at = 0;

fun roll() {
  def value = rolls[at % #rolls];
  at += 1;
  return value;
}

return [= roll];
```

```nox
// examples/tutorial/7_modules.nox
import dice;
import string;

print(dice.roll(), dice.roll(), dice.roll());
print(string.split("a,b,c", ","));
```

It prints:

```
4 1 6
["a", "b", "c"]
```

The standard library is imported the same way: `string`, `list`, `map`, `math`, `json` and the rest are in the [standard library](stdlib.md).

## 8. Fibers and errors

A fiber is a function that can stop in the middle with `yield` and go on later from there.
`for ... in` runs a fiber until it ends, one `yield` at a time.

`error` raises an error, and `try { } else e { }` catches it: when anything in the `try` block fails, the `else` block runs with the error.
Its `kind` says what sort of error it is, its `message` what went wrong.

```nox
// examples/tutorial/8_fibers.nox
var countdown = fiber(fun() {
  for n in range(3, 0, -1) { yield n; }
});

for n in countdown {
  print(n);
}

fun drink(potion) {
  if potion == nil { error("There is nothing to drink.", "empty"); }
  return "You drink the %(potion).";
}

try {
  print(drink("tea"));
  print(drink(nil));
} else e {
  print(e.kind, e.message);
}
```

It prints:

```
3
2
1
You drink the tea.
empty There is nothing to drink.
```

## Where to go next

- [The language](language.md) is the whole tour: everything shown here, and `match`, `defer`, operators on objects, scope and the details.
- [The standard library](stdlib.md) lists every built-in function and module.
- [Checking, formatting and testing](tools.md) checks a program before it runs and formats it.
- [Profiling and debugging](debugging.md) tells where the time goes and debugs.
- [examples/patterns](../examples/patterns) shows larger programs: the patterns of *Game Programming Patterns*, written in Nox.
- [Lucerna](https://github.com/Aerobird98/lucerna) is a roguelike engine whose games are written in Nox, with a tutorial of its own.
