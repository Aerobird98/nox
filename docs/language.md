# The Nox language

Nox’s syntax is designed to be familiar to people coming from C-like languages while being a bit simpler and more streamlined. It supports mainly functional and imperative programming paradigms.

This is the tour of the whole language. The formal rules are in the [grammar](grammar.md), the built-in functions and modules in the [standard library](stdlib.md).

- [Comments](#comments), [Keywords](#keywords), [Identifiers](#identifiers)
- [Values](#values)
- [Expressions](#expressions): [arithmetic](#arithmetic), [comparison](#comparison-and-equality), [logical](#logical), [bitwise](#bitwise), [strings](#string), [indexing and slices](#indexing), [precedence](#precedence-and-associativity)
- [Statements](#statements): [variables](#variables), [constants](#constants), [several values at once](#several-values-at-once), [if](#if), [match](#match), [conditional expressions](#conditional-expressions), [loops and list building](#loops), [functions](#functions), [method calls](#method-calls), [classes](#classes), [errors](#errors), [modules](#modules)
- [Scope](#scope) and closures
- [Fibers](#fibers)

## Comments

Line-comments begin with slashes `//` and end at the end of the line:

```nox
// This is a line-comment.
```

Block-comments begin with slash-asterisk `/*` and end with asterisk-slash `*/`. They can span multiple lines:

```nox
/* This
   is
   a
   multi-line
   block-comment. */
```

Unlike C and other languages, block comments can nest in Nox:

```nox
/* This is /* a nested */ block-comment. */
```

This is handy because it lets us easily comment out an entire block of code, even if it already contains block-comments.

## Keywords

One way to get a quick feel for a language’s style is to see what keywords it reserves. The following are all of the reserved keywords. They can’t name a variable or a function, but they are fine as the name of a field: `event.in`, `[match = 1, else = 2]`.

```
and break class continue def defer else false for fun if import in is match nil not or return true try var yield
```

## Identifiers

The rules are similar to C and other languages. Identifiers begin with a letter or underscore and may contain letters, digits, and underscores. Case is sensitive:

```
hi
camelCase
PascalCase
_under_score
abc123
ALL_CAPS
```

## Values

In Nox’s little universe, the atoms that make up all matter are the built-in **values** and their **literal**s. There are only a few:

- **Booleans** – You can’t code without logic and you can’t logic without Boolean _values_. “true” and “false”, the yin and yang of software. There are two Boolean _values_ and a _literal_ for each one:

  ```
  true;  // Not false.
  false; // Not *not* false.
  ```

- **Numbers** – Since they can represent a wide range of integers as well, Nox only has one kind of number: double-precision floating point. Number *literal*s come in a few forms, and an underscore may separate digits in any of them:

  ```
  1234;       // An integer.
  12.34;      // A decimal number.
  1.5e3;      // With an exponent: 1500.
  0xff;       // Hexadecimal: 255.
  0b1010;     // Binary: 10.
  1_000_000;  // Underscores make long numbers readable.
  ```

- **Strings** – Nox is encoding-agnostic. It makes no assumptions about the contents of a string. Like most languages, string *literal*s are enclosed in double quotes. The supported escape sequences are `\"`, `\\`, `\%`, `\n`, `\t`, `\r`, `\0`, `\xNN` for the byte with that two-digit hex value, and `\u{N}` for the Unicode code point with that hex number, which is written into the string as UTF-8:

  ```
  "A string"; // A string.
  "";         // The empty string.
  "123";      // This is a string, not a number.
  "caf\u{e9}\r\n"; // café, then a Windows line ending.
  "\x00\xff"; // Two bytes.
  ```

- **Functions** – We create them either with `fun` *statement*s or with anonymous `fun` *expression*s, both of which we discuss later on.

- **Lists** – An ordered, growable sequence of *value*s of any type, written in brackets `[ ]`:

  ```
  [];                // The empty list.
  [1, "two", [3]];   // Lists can hold anything, even other lists.
  ```

- **Maps** – A collection of `key = value` pairs, also written in brackets `[ ]`. A bare identifier key is a string, any other key is an _expression_, and a parenthesized identifier uses the variable’s _value_. Any _value_ but `nil` and NaN can be a key. Maps remember the order in which keys were added:

  ```
  [=];                              // The empty map.
  [name = "Nox", version = 1];      // String keys.
  [1 = "one", "two words" = 2];     // Number and string literal keys.
  [(key) = value];                  // A key taken from a variable.
  ```

  A map that starts with `=` takes a variable by its name alone, for the key and the _value_ at once:

  ```
  [= width, height, depth = 1];     // [width = width, height = height, depth = 1]
  ```

- **Ranges** – The built-in `range` function makes a sequence of evenly spaced numbers without storing them, mostly to count with a `for` … `in` loop. The end is not included:

  ```
  range(5);         // 0, 1, 2, 3, 4.
  range(2, 5);      // 2, 3, 4.
  range(10, 0, -2); // 10, 8, 6, 4, 2: the third argument is the step.
  ```

  A range has a length, can be asked with `in`, and is indexed and sliced like a list of its numbers would be; a slice of a range is a range:

  ```
  var evens = range(0, 10, 2);
  #evens;      // 5
  evens[1];    // 2
  evens[-1];   // 8
  evens[1:3];  // range(2, 6, 2)
  ```

- **Nil** – There’s one last built-in _value_, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

All values in Nox are first-class values. This means that all values can be stored in variables, passed as arguments to other functions, and returned as results. Any _value_ can be used in places where a Boolean is expected. The rule is: `false` and `nil` are _falsey_ and everything else is _truthy_. This means `0` and empty strings are all considered “true” *value*s.

## Expressions

If built-in *value*s and their *literal*s are atoms, then **expression**s must be the molecules. Most of these will be familiar.

### Arithmetic

Nox features the basic arithmetic **operator**s we know and love from C and other languages:

```nox
add + me;
subtract - me;
multiply * me;
divide / me;
modulo % me;
whole \ division;
power ** me;
```

The modulo `%` operator is floored, so the result takes the sign of the divisor, as in Lua and Python: `-7 % 3` is `2`. The backslash `\` operator is **integer division**: it divides and rounds down to a whole number, so `7 \ 2` is `3`, `-7 \ 2` is `-4`, and `a` always equals `(a \ b) * b + a % b`. The power `**` operator is right-associative and binds tighter than a negation on its left, so `2 ** 3 ** 2` is `512` and `-2 ** 2` is `-4`. It gives the same bits on every system (see the [math module](stdlib.md#math)).

The minus `-` operator can be used to negate a number as well:

```nox
-negateMe;
```

### Comparison and Equality

Then we have a few more operators that always return a Boolean result:

```nox
less < than;
lessThan <= orEqual;
greater > than;
greaterThan >= orEqual;
```

All of these operators work on two numbers or on two strings, and it’s an error to pass anything else to them, or a number with a string. Strings are ordered byte by byte, the way `list.sort` sorts them: `"apple" < "banana"`, a string comes after any of its prefixes, and uppercase letters come before lowercase ones.

Comparisons can be **chained**, as in mathematics: `a < b <= c` means `a < b and b <= c`, except that `b` is evaluated only once. The chain stops at the first comparison that fails, without evaluating what comes after it:

```nox
if 0 <= index < #list {}
low < middle < high;
```

Only these four operators chain. `a == b == c` is an error, since it could mean `(a == b) == c` or `a == b and b == c`: write the one you mean. The same goes for `in` and `is` below.

We can test two *value*s of any kind for equality or inequality:

```nox
1 == 2;          // false
"cat" != "dog";  // true
```

Even different types. *Value*s of different types are _never_ equivalent. Nox dislikes implicit type conversions:

```nox
3.14 == "pi";  // false
```

The arithmetic, ordering and equality operators can be given a meaning for the objects of a [class](#classes).

The `in` operator asks whether something is in a container, and `not in` whether it is missing. It is the same word a `for` loop uses to walk a container, and it looks at the same things the loop would give: the items of a list, the keys of a map (the fields of an object), the numbers of a range. In a string it looks for a piece of any length:

```nox
2 in [1, 2, 3];            // true
"name" in [name = "Nox"];  // true: maps are asked for a key.
"ox" in "Nox";             // true
4 in range(0, 10, 2);      // true
5 not in [1, 2, 3];        // true
```

An item of a list is found if it `==` what is looked for, which a [class](#classes) can decide for its objects.

A loop that starts `for name in` always walks, so a condition of that shape takes parentheses: `for (item not in seen) { ... }`.

### Logical

The `not` logical operator or a prefix bang `!` returns `false` if its operand is `true`, and vice versa:

```nox
not true;   // false
not false;  // true

!true;   // false
!false;  // true
```

It belongs to the *value* right after it, so a comparison to be negated takes parentheses: `not (a < b)`. Nox refuses `not a == b`, which could be read both ways. `in` and `is` have an opposite of their own, `x not in list` and `x is not Class`.

An `and` logical operator or ampersands `&&` determines if two *value*s are _both_ `true`. It returns the left operand if it’s `false`, or the right operand otherwise:

```nox
true and false;  // false
true and true;   // true

true && false;  // false
true && true;   // true
```

And an `or` logical operator or pipes `||` determines if _either_ of two *value*s (or both) are `true`. It returns the left operand if it’s `true` and the right operand otherwise:

```nox
false or false;  // false
false or true;   // true

false || false;  // false
false || true;   // true
```

### Bitwise

The bitwise operators treat their operands as 32-bit unsigned integers, so the result is never negative: a number is truncated toward zero and wrapped into the range first, which makes `-1` the same as `0xffffffff`:

```nox
0b1100 & 0b1010;  // 8, and: bits set in both
0b1100 | 0b1010;  // 14, or: bits set in either
0b1100 ^ 0b1010;  // 6, xor: bits set in only one
~0;               // 4294967295, not: every bit flipped
1 << 4;           // 16, shift left
0xff00 >> 8;      // 255, shift right
```

The shifts fill with zeros, and shifting by 32 or more leaves `0`. Unlike in C, these operators bind tighter than the comparisons, so `flags & mask == 0` tests what it reads as. It’s an error to use them on anything but numbers.

### String

The dots `..` operator joins two strings into one. A number is as good as a string here and is written the way `print` shows it:

```nox
concatenate .. me;
"item " .. 3;  // item 3
1 .. 2;        // 12
```

Anything else is an error, so that a `nil` that shouldn’t be there doesn’t quietly end up in the text. To put any *value* in a string, interpolate it or pass it to `str`.

The same dots join two lists into a new list with the elements of both; neither list is changed, and a list is only joined with a list:

```nox
[1, 2] .. [3];  // [1, 2, 3]
var all = defaults .. extras;
```

`list ..= more` makes a new list each time, so to grow one list in place use `list->push(item)`.

Two maps join the same way, into a new map with the keys of the left one and then the new keys of the right one; where both have a key, the right one wins. That is how settings override defaults:

```nox
var defaults = [width = 800, title = "Nox"];
defaults .. [title = "Game"];  // ["width" = 800, "title" = "Game"]
```

Objects, classes and modules are not plain maps and are not joined.

A string *literal* can also hold *expression*s: `%(` … `)` inside it is replaced by the string form of the _expression_ between the parentheses, which may be anything, even another string with interpolations of its own. Write `\%` for a plain percent sign in front of a parenthesis:

```nox
var name = "Nox";
"Hello, %(name)!";               // Hello, Nox!
"2 + 2 = %(2 + 2)";              // 2 + 2 = 4
"%(#name) letters, 100\%(ish)";  // 3 letters, 100%(ish)
```

An interpolated _value_ can be given a **format** after a colon: a width, a dot with a number of decimals, or both. The width is the least number of characters the _value_ takes; a shorter one is padded with spaces in front, or after it when the width starts with a minus, and a longer one is never cut. A width that starts with a zero pads a number with zeros instead:

```nox
var price = 3.14159;
var count = 42;
"%(price:.2)";     // 3.14
"[%(count:5)]";    // [   42]
"[%(count:-5)]";   // [42   ]
"[%(count:05)]";   // [00042]
"[%(price:8.2)]";  // [    3.14]
"[%("nox":6)]";    // [   nox]
```

Any _value_ can have a width, but only a number can have decimals or zeros: on anything else they are an error. The width can be at most 255 and the decimals at most 99.

A hashtag `#` operator is used to get the length of a string. The length of a string is its number of bytes which is the usual meaning of string length when each character is one byte:

```nox
#"night";  // 5
```

### Indexing

Brackets `[ ]` after a list, map or string read one of its elements. Lists and strings are indexed from `0`, and a negative index counts from the end, so `-1` is the last element. Indexing a string gives a one-character string. Reading outside a list or string is an error, while reading a missing map key gives `nil`:

```nox
var list = [10, 20, 30];
list[0];     // 10
list[-1];    // 30
"hello"[1];  // "e"

var map = [name = "Nox"];
map["name"];  // "Nox"
map.name;     // The same: a dot reads a string key.
map.missing;  // nil
```

Lists and maps can be changed in place with any kind of assignment. Assigning at index `#list` appends to a list, and assigning `nil` to a map key removes it:

```nox
list[0] = 1;
list[#list] = 40;  // Append.
list[1] += 5;
map.version = 2;
map.name = nil;  // Remove the key.
```

A **slice** copies a part of a list or a string, or gives a part of a range: `list[start:end]` is a new list with the elements from `start` up to, but not including, `end`. Either bound can be left out, meaning the beginning or the end, and negative bounds count from the end. Unlike an index, a bound that is out of range is not an error: the slice just stops at the edge.

```nox
var list = [10, 20, 30, 40];
list[1:3];          // [20, 30]
list[:2];           // [10, 20]
list[-2:];          // [30, 40]
list[:];            // A copy of the whole list.
"hello world"[:5];  // "hello"
```

The hashtag `#` operator gives the number of elements of a list and the number of keys of a map too. For a range it is how many numbers it holds. Lists and maps are compared by identity: two separate lists are never `==`, even with the same contents. A list written out beside `==` is therefore an error; [`same(cell, [3, 4])`](stdlib.md#same) compares what the two hold. A range cannot change, so like a string it is compared by what it holds: `range(3) == range(0, 3)`, and either finds the other as the key of a map.

### Precedence and associativity

All of these operators have the same precedence and associativity that you’d expect coming from C and other languages. If you want to see how they interact with each other grammatically, here’s the whole table from tightest to loosest:

| PREC. | OPERATOR                                                             | DESCRIPTION                              | ASSOCIATES |
| ----- | -------------------------------------------------------------------- | ---------------------------------------- | ---------- |
| 15    | `identifier` `nil` `true` `false` `"string"` `123`                   | Identifier, Literal                      | Left       |
| 14    | `( )` `[ ]` `[ : ]` `.` `->`                                         | Call, Index, Slice, Field, Method call   | Left       |
| 13    | `**`                                                                 | Power                                    | Right      |
| 12    | `!` `not` `-` `#` `~`                                                | Logical not, Negate, Length, Bitwise not | Right      |
| 11    | `*` `/` `%` `\`                                                     | Multiply, Divide, Modulo, Integer divide | Left       |
| 10    | `+` `-` `..`                                                         | Add, Subtract, Concatenate               | Left       |
| 9     | `<<` `>>`                                                            | Shift left, Shift right                  | Left       |
| 8     | `&`                                                                  | Bitwise and                              | Left       |
| 7     | `^`                                                                  | Bitwise xor                              | Left       |
| 6     | `\|`                                                                 | Bitwise or                               | Left       |
| 5     | `<` `>` `<=` `>=`                                                    | Comparison                               | Chained    |
| 5     | `is`                                                                 | Object of a class                        | No         |
| 5     | `in` `not in`                                                        | In a container                           | No         |
| 4     | `==` `!=`                                                            | Equality, Inequality                     | No         |
| 3     | `&&` `and`                                                           | Logical and                              | Left       |
| 2     | `\|\|` `or`                                                          | Logical or                               | Left       |
| 1     | `=` `+=` `-=` `*=` `/=` `%=` `\=` `**=` `..=` `&=` `\|=` `^=` `<<=` `>>=` | Assignment                         | Right      |
| 0     |                                                                      |                                          |            |

It shows which *expression*s have higher precedence — which ones bind more tightly than others — and their associativity — how a series of the same kind of *expression*s are ordered.

In cases where the precedence isn’t what you want, you can use parentheses `( )` to group stuff:

```nox
12 + 12 / 2;    // 18
(12 + 12) / 2;  // 12
```

## Statements

Nox has both *expression*s and **statement**s. Where an _expression_’s main job is to produce a _value_, a _statement_’s job is to produce an effect.

A semi-colon `;` is used to separate *statement*s:

```nox
statement; statement;
statement;
```

An _expression_ followed by a semi-colon `;` promotes the _expression_ to _statement-hood_. This is called an **expression statement**:

```nox
"expression";
```

If you want to pack a series of *statement*s where a single one is expected, wrap them up in a **block**. Nox uses braces `{ }` for *block*s, they also “create” **scopes** which we will discuss later:

```nox
{
  statement;
  statement;
}
```

### Variables

We declare variables using `var` *statement*s. Variables are named slots for storing *value*s and since Nox is dynamically typed, they can store *value*s of any type and a single one can even store *value*s of different types at different times. This means that variables do not have types, only values do. There are no type definitions in the language. All values carry their own type:

```nox
var someVar = "value";
```

If the initializer is omitted, the variable’s _value_ defaults to `nil`.

```nox
var nilVar;
```

The name of a variable gives its value:

```nox
someVar;
```

And assign to them with the equality `=` operator. It’s an error to reference or assign to a variable that isn’t defined. Nox doesn’t roll with implicit variable definition:

```nox
someVar = "value";
```

An assignment is a *statement*, it has no _value_. So a `=` typed instead of `==` is a syntax error wherever a _value_ is expected:

```nox
if someVar = "value" {}  // Syntax error: Cannot assign inside an expression.
```

Compound assignment combines an arithmetic, bitwise or concatenation operator with assignment, so `count += 1` is short for `count = count + 1`. The forms are `+=`, `-=`, `*=`, `/=`, `%=`, `\=`, `**=`, `..=`, `&=`, `|=`, `^=`, `<<=` and `>>=`:

```nox
count += 1;
name ..= "!";
```

A script declares a name once. A second `var`, `def`, `fun`, `class` or `import` of the same name at the top level of one script is a syntax error, as it already is inside a block, since it is nearly always a slip that silently replaces the first value:

```nox
var score = 1;
var score = 2;  // Syntax error: 'score' is already declared in this script.
```

Each script is checked by itself, so a line typed into the REPL or a script the application runs again declares its names anew and replaces the earlier ones.

### Constants

A `def` *statement* declares a **constant**: a variable that must be given a _value_ and can’t be assigned to afterwards. Assigning to one is an error the compiler reports before the script runs. It is the name that is fixed, not what it refers to: a list or map held by a constant can still change.

```nox
def maxSpeed = 120;
maxSpeed = 130;  // Error: Cannot assign to 'maxSpeed': it is a constant.

def colors = ["red"];
colors[0] = "green";  // Fine: the list changes, the constant still names it.
```

### Several values at once

`var` and `def` can declare several names at once, and an assignment can have several targets. With as many *value*s as names, each name gets its own _value_. All *value*s are evaluated before anything is stored, so two variables can be swapped without a helper:

```nox
var width, height = 4, 3;
width, height = height, width;
print(width, height);  // 3 4
```

Targets can be variables, list elements and map fields. They are stored from left to right once every _value_ is known. Compound assignment takes a single target.

### Brackets on the left

Brackets on the right build a list; brackets on the left take one apart. The list must hold exactly one element per name. This is how a function gives back more than one _value_:

```nox
fun divide(a, b) {
  return [a \ b, a % b];
}

var [quotient, remainder] = divide(17, 5);
print(quotient, remainder);  // 3 2

[quotient, remainder] = divide(quotient, remainder);  // Targets too.
```

It means the same wherever a name gets a _value_: in a declaration, an assignment, a [loop](#loops) and the [parameters](#functions) of a function. Without brackets a comma only puts things side by side, each with a _value_ of its own:

```nox
var name, [x, y] = "lamp", [3, 4];  // "lamp" for name, the list for [x, y].

for [x, y] in cells {}     // Each cell is taken apart.
for i, cell in cells {}    // The index and the cell.
for i, [x, y] in cells {}  // The index, and the cell taken apart.

fun inside([x, y]) {  // Called with a cell: inside(cell).
  return 0 <= x < width and 0 <= y < height;
}
```

What is not wanted is called `_`, the one name that may be declared again in the same _scope_: `for [_, _, depth] in rooms {}`.

### if

Nox’s `if` *statement*s are like its `for` loops; the _expression_ need not be surrounded by parentheses `( )` but the braces `{ }` are required. The `else` clause is optional.

```nox
if condition {
  statement;
  statement;
}
else if condition {
  statement;
  statement;
}
else if condition {
  statement;
  statement;
}
else {
  statement;
  statement;
}
```

### match

When one _value_ has to be compared against many, `match` is clearer than a chain of `if`s. The subject is evaluated once and compared with `==` against each case in order. A case may list several *value*s separated by commas. Only the first matching case runs, there is no fall-through, and the optional `else` runs when nothing matched:

```nox
match value {
  1 {
    statement;
  }
  2, 3 {
    statement;
  }
} else {
  statement;
}
```

Without a subject, `match` runs the first case whose _expression_ is truthy, so it is a tidy replacement for long `if`/`else if` chains. Like `if`, the `else` clause can be another `match`:

```nox
match {
  x < 0 { statement; }
  x > 100, x == 42 { statement; }
} else match y {
  "a" { statement; }
} else {
  statement;
}
```

### Conditional expressions

Where a _value_ is expected, `if` and `match` are *expression*s: each branch holds a single _expression_ (without a semicolon) and the whole thing produces the _value_ of the branch that was chosen. Only that branch is evaluated:

```nox
var size = if count > 10 { "big" } else { "small" };

var name = match digit {
  0 { "zero" }
  1, 2, 3 { "few" }
} else { "many" };

return if n < 0 { -n } else { n };
```

Without an `else` the _value_ is `nil` when no branch is chosen, as that of a function that returns nothing:

```nox
return if place != nil { place.name };
```

At the start of a statement the two keywords keep their statement meaning.

### Loops

C’s “while” _statement_ is spelled `for` in Nox which is its only looping construct. Unlike C and other languages, there are no parentheses surrounding the condition of `for` *statement*s and the braces `{ }` are always required.

```nox
for condition {
  statement;
  statement;
}
```

If you omit the loop condition it loops forever, so an infinite loop is compactly expressed.

```nox
for {
  statement;
  statement;
}
```

`break` leaves the innermost loop right away and `continue` jumps straight to its next condition check. Both are only allowed inside a loop.

```nox
for {
  if done { break; }
  if skip { continue; }
  statement;
}
```

`for` … `in` walks over the elements of a list, the keys of a map (in the order they were added), the characters of a string or the numbers of a range, or resumes a fiber until it finishes (see [Fibers](#fibers)). With two names, the first gets the index (or the key) and the second the element (or the value). The loop variables are new in every iteration, so a closure made in the body keeps its own copy:

```nox
for item in list {
  statement;
}
for index, item in list {
  statement;
}
for key, value in map {
  statement;
}
for i in range(10) {
  statement;  // i goes from 0 to 9
}
```

When every element is a list of the same few *value*s, brackets take it [apart](#brackets-on-the-left):

```nox
for [x, y] in [[1, 2], [3, 4]] {
  print(x + y);  // 3, then 7
}
for name, [x, y] in [door = [3, 0], stairs = [7, 5]] {
  print(name, x, y);  // door 3 0, then stairs 7 5
}
```

An `if` after what the loop goes through is a condition for each element. The body runs only for those it holds for, so the elements it is about stand in the head of the loop instead of a `continue` in its body:

```nox
for foe in foes if foe.life > 0 {
  statement;
}
for i, foe in foes if i > 0 and foe.near {
  statement;
}
```

A `for` loop may have an `else` clause. It runs only when the loop body never ran: the condition was falsy on the very first check, or there was no element, or none the `if` holds for. It can be chained with another `for`, which makes “try this loop, otherwise that one” easy to say:

```nox
for condition {
  statement;
} else for otherCondition {
  statement;
} else {
  statement;  // neither loop ran
}
```

Where a _value_ is expected, `for` … `in` is an *expression* that builds a **new list**: the body is a single _expression_, and its _value_ in each iteration becomes the next element. It walks over the same things as the *statement*, with the same names:

```nox
var numbers = [1, 2, 3, 4, 5];

var squares = for n in numbers { n * n };  // [1, 4, 9, 16, 25]
var labels = for i, n in numbers { "%(i): %(n)" };
var areas = for [w, h] in [[2, 3], [4, 5]] { w * h };  // [6, 20]
var table = for x in range(3) { for y in range(3) { x * y } };
```

An `if` in the head filters here too, only the elements it holds for add a _value_:

```nox
var evens = for n in numbers if n % 2 == 0 { n };  // [2, 4]
var picked = for i in [0, 2, 4] { numbers[i] };    // [1, 3, 5]
```

An `if` _in_ the body picks between two *value*s, so there it needs its `else`.

It goes through all of them: there is no `break`, `continue` or `else` clause here, and a loop that never ran gives an empty list. A `for` at the start of a statement is a *statement*, unless it is the whole body of a [function](#functions).

### Functions

We declare functions with `fun` *statement*s. They are kinds of *literal*s — notations that produce *value*s of a built-in type:

```nox
fun someFun() {}
```

You can declare a function with **parameter**s as well:

```nox
fun someFun(a, b) {}
```

The body of a function is surrounded by braces `{ }` and it functions much like *block*s. Inside them you can return a _value_ using a `return` _statement_. If execution reaches the end of the body without hitting a `return`, the function implicitly returns `nil`:

```nox
fun someFun() {
  return value;
}
```

A function call with **argument**s looks the same as it does in C and other languages:

```nox
someFun(a, b);
```

You can call a function without passing anything to it as well. Remember, functions are first-class in Nox so the parentheses are mandatory:

```nox
someFun();  // This is a function call.
```

If you leave them off, it doesn’t call the function, it just refers to it:

```nox
someFun;  // This is just a reference.
```

Leave off the name and `fun` becomes an _expression_ that produces an **anonymous function**. It can be stored, passed to another function or returned, and like any function it can capture the variables around it:

```nox
var add = fun(a, b) { return a + b; };

fun counter() {
  var n = 0;
  return fun() { n += 1; return n; };
}

fun() { print("called right away"); }();
```

A body that is nothing but one _expression_, with no semicolon after it, returns the _value_ of that _expression_. It is the short way to write the small functions that get passed around:

```nox
var double = fun(x) { x * 2 };
print(double(21));  // 42

fun area(w, h) { w * h }
names->sort(fun(a, b) { #a < #b });
```

This is only for a body of a single _expression_: with a semicolon it is a _statement_ whose _value_ is dropped, and a longer body says `return`. A body that is one `if`, `match` or `for` with *value*s in its braces returns what the _expression_ gives, the [chosen value](#conditional-expressions) or the [list of them](#loops):

```nox
fun size(x) { if x < 0 { -x } else { x } }
fun doubled(xs) { for x in xs { x * 2 } }
```

With *statement*s in the braces it stays a _statement_.

A parameter may have a **default value**, the value it takes when a call leaves its argument out:

```nox
fun greet(name, greeting = "Hello") {
  return greeting .. ", " .. name;
}

greet("Ada");        // "Hello, Ada"
greet("Ada", "Hi");  // "Hi, Ada"
```

The parameters with a default value come last, so a call leaves out arguments from its end only. A call must still give every other parameter, and never more than there are: `greet()` and `greet(1, 2, 3)` are errors.

The default is an _expression_, worked out each time a call leaves the argument out, not once when the function is declared. A list or a map written there is a new one for every call. It may name the parameters before it:

```nox
fun push(item, list = []) {  // A list of its own for each call.
  list->push(item);
  return list;
}

fun span(from, to = from + 10) { to - from }
```

An argument of `nil` is an argument: the parameter is `nil`, not its default.

A parameter in brackets takes one list and gives its elements names, [as elsewhere](#brackets-on-the-left): `fun inside([x, y])` is called as `inside(cell)`.

The other way round, `..list` in a call gives the elements of a list, each as an argument of its own:

```nox
fun walk(fromX, fromY, toX, toY) { [toX - fromX, toY - fromY] }

var start = [3, 4];
walk(..start, 10, 10);  // walk(3, 4, 10, 10)
walk(..start, ..goal);
print(..names);  // However many there are.
```

It works in every call, `object->name(..list)` and `Vector(..list)` too, and any _expression_ that gives a list may follow the dots.

A comma may follow the last parameter and the last argument, as it may follow the last element of a list, which keeps a long call that is split over lines tidy:

```nox
window.open(
  "Nox",
  800,
  600,
);
```

### Method calls

A function kept in a map needs the map it works on, so it takes it as its first parameter, by convention named `self`:

```nox
var counter = [
  count = 0,
  add = fun(self, n) { self.count += n; return self; }
];
counter.add(counter, 2);
```

Writing the object twice gets old quickly, so an arrow `->` does it for you. `object->name(arguments)` looks up `name` in the object and calls it with the object itself as the first argument. The object is evaluated only once, and the calls chain:

```nox
counter->add(2);  // The same as counter.add(counter, 2).
counter->add(1)->add(1);
```

An arrow is always a call, so parentheses must follow the name, and like a field the name can be a keyword. It works on maps, on the objects of a class and on the userdata values of a host program. Calling a name the object does not have is an error:

```nox
counter->reset();  // Error: Can only call functions and fibers (method 'reset' is nil).
```

Strings, lists and numbers have methods too: the functions of the `string`, `list` and `math` [modules](stdlib.md), which take the value as their first argument. No `import` is needed. A plain map that has no key of that name falls back to the `map` module in the same way:

```nox
"hello"->upper();  // "HELLO", the same as string.upper("hello").
list->push(4);     // list.push(list, 4).
3.7->floor();      // 3
[a = 1]->keys();   // ["a"]
"hello"->shout();  // Error: No method 'shout' on a string.
```

A dot and an arrow never do the same thing by accident: `counter.add(2)` passes one argument where `add` expects two, and fails right there.

### Classes

A map with functions in it is an object already, but every such object carries its own functions and nothing says what it should look like. A **class** says it once: which fields its objects have and which functions work on them.

```nox
class Enemy {
  var x, y;
  var hp = 10;
  var items = [];

  fun hit(self, n) { self.hp -= n; return self; }
  fun alive(self) { return self.hp > 0; }
}

var enemy = Enemy(3, 4);
enemy->hit(4);
print(enemy.hp, enemy->alive());  // 6 true
print(enemy);                     // Enemy [x = 3, y = 4, hp = 6, items = []]
```

A `class` *statement* declares a variable, like `fun` does. Its body holds only fields (`var`) and functions (`fun`).

**Fields.** Every object of a class has exactly the fields the class declares, from the moment it is made. An initial value is computed anew for every object, so `var items = [];` gives each object a list of its own, and it can use `self`, the object being made. Reading or assigning a field the class does not declare is an error, where a map would quietly give `nil` or grow:

```nox
enemy.hpp = 5;  // Error: Enemy has no field 'hpp'.
```

Assigning `nil` to a field keeps the field. `#object` is the number of fields and a `for` loop goes through them in the order they were declared.

**Functions.** A function of a class is an ordinary function. One that works on an object takes it as its first parameter and is called with an arrow, `enemy->hit(4)`. One that does not is called on the class with a dot:

```nox
class Vector {
  var x, y;
  fun zero() { return Vector(0, 0); }
}
var origin = Vector.zero();
```

Calling a name the object's class does not have is an error that says so: `Enemy has no method 'fly'`. Once declared, a class cannot be changed: assigning to `Enemy.hit` is an error.

**Making objects.** Calling the class makes an object. The call gives a value for each field declared without an initial one, in order, inherited fields first. They are there before the initial values are computed, which can use them. A field that starts empty and is filled later is not asked for if it says so, `var target = nil;`:

```nox
class Room {
  var width, height;
  var area = self.width * self.height;
  var owner = nil;
}
print(Room(3, 4));  // Room [width = 3, height = 4, area = 12, owner = nil]
```

A class whose objects take more to make has a function named `init`. Then a field without an initial value starts as `nil`, and once the others have theirs, `init` is called with the new object and the arguments of the call. The call gives the object, whatever `init` does; `init` cannot return a value.

```nox
class Party {
  var members, leader;

  fun init(self, names) {
    self.members = for name in names { Hero(name) };
    self.leader = self.members[0];
  }
}
var party = Party(["Ada", "Brian"]);
```

**Inheritance.** `class Boss is Enemy` makes a class that starts with everything `Enemy` has: its fields, its functions and its `init`. It can add fields and functions, and replace a function by declaring one with the same name; the one it replaced is still there on the parent class, called with a dot and the object spelled out:

```nox
class Boss is Enemy {
  var rage = 0;

  fun hit(self, n) {
    self.rage += 1;
    return Enemy.hit(self, n \ 2);
  }
}

var boss = Boss(0, 0);
boss->hit(10);
print(boss.hp, boss.rage);  // 5 1
```

A class inherits from one class, named by its name or, from another module, as `module.Name`: `class Boss is Enemy` or `class Boss is enemies.Enemy`, never a call or another expression, so that what a class has is known before the program runs. It cannot declare a field its parent already has.

It can have such a field start as something else. As anywhere, `var` makes something new and an assignment alone changes what is there:

```nox
class Troll is Enemy {
  hp = 30;
}
print(Troll(3, 4));  // Troll [x = 3, y = 4, hp = 30, items = []]
```

The call that makes an object does not ask for a field that is given so. All initial values are computed in the order of the fields, the inherited ones first, and `init` comes after them.

**is.** `value is Class` tells whether a value is an object of the class, or of a class that inherits from it:

```nox
boss is Boss;       // true
boss is Enemy;      // true
enemy is Boss;      // false
5 is Enemy;         // false
enemy is not Boss;  // true: the opposite, as `not in` is of `in`.
```

With a name in quotes on the right, `is` asks what kind of _value_ it has, by the name the built-in `type` function gives: `"nil"`, `"bool"`, `"number"`, `"string"`, `"list"`, `"map"`, `"range"`, `"function"`, `"fiber"`, `"error"`, `"userdata"`, `"class"`, `"object"` or `"module"`.

```nox
5 is "number";      // true
items is "list";    // true
boss is "object";   // true, and boss is "map" is false
name is not "nil";  // true if there is a name
```

Any other name is an error before the program runs, so a misspelled `"lisst"` is caught; that goes for the name of a class too, which is asked with the class itself. A name that is in a variable is compared: `type(value) == name`.

**Private members.** A field or a function whose name starts with an underscore is private: only code written inside a class body can read, assign or call it.

```nox
class Account {
  var _balance = 0;

  fun deposit(self, amount) { self._balance += amount; return self; }
  fun balance(self) { return self._balance; }
  fun _audit(self) {}
}

var account = Account()->deposit(50);
print(account->balance());  // 50
account._balance = 1000;    // Error: '_balance' is private to Account.
account->_audit();          // Error: '_audit' is private to Account.
```

It makes no difference how the name is spelled: `account["_balance"]`, or a key put together at run time, is refused the same way. "Inside a class body" means every function of a class, the initial values of its fields and the functions nested in them; that includes subclasses, and other classes too, so a class can look into the objects it works closely with. A function written outside does not get in by being called from a class or stored in an object.

The underscore means nothing anywhere else: plain maps and variables can use such names freely. Privacy guards the code that uses an object, not the eyes of a programmer: `print` shows private fields, and the `map` module and a `for` loop go through them like any others.

**Operators.** A class can say what a handful of operators mean for its objects, with a function named after the sign:

```nox
class Vec {
  var x, y;

  fun +(self, other) { return Vec(self.x + other.x, self.y + other.y); }
  fun *(self, k) { return Vec(self.x * k, self.y * k); }
  fun -(self) { return Vec(-self.x, -self.y); }
  fun ==(self, other) { return other is Vec and self.x == other.x and self.y == other.y; }
}

var v = Vec(1, 2) + Vec(3, 4) * 2;
print(v, -v);            // Vec [x = 7, y = 10] Vec [x = -7, y = -10]
print(v == Vec(7, 10));  // true
```

The list is closed: `+`, `-`, `*`, `/`, the `-` of one operand (a `-` function with only `self`), `==`, `<` and `<=`. Each takes exactly its operands. The rules are few:

- The class of the **left** operand decides: `v * 2` calls the function with `2` as `other`. A number on the left of `+`, `-`, `*` or `/` has nothing to say, so there the class of the right operand is asked, and its function gets the operands in the order they were written: `2 * v` calls it with `2` first and `v` second. A function that wants to allow both looks at which of the two is the number.
- An object whose class lacks the operator gives an error that says so: `Vec has no operator '/'`.
- `a != b` is always the opposite of `a == b`. Without a `==` function two objects are equal only if they are the same object. The function is called only with another object: `v == nil` or `v == 5` is `false` without asking it, and an object always equals itself.
- `a > b` is `b < a`, and `a >= b` is `b <= a`, so here the class of `b` decides.
- A class with `<` but no `<=` gets it for free: `a <= b` is then `a < b or a == b`.
- `in` and the functions of the `list` module ask them too: `Vec(1, 2) in list` finds an item its `==` calls equal, and a list of objects sorts by their `<` when `sort` is given no function of its own.
- `x += y` and the other compound assignments use the same functions.

Everything else (`%`, `**`, `\`, `..`, the bitwise operators, calling, indexing, the way an object is printed) keeps its one meaning, and plain maps have no operators however their keys are named. The functions are ordinary members of the class: `Vec["+"](a, b)` calls one directly, which is how a class reaches the operator it replaced in its parent.

`type` gives `"class"` for a class and `"object"` for an object. Plain maps are not affected by any of this: they keep taking any key, give `nil` for a missing one, and `->` calls the function under a key.

### Errors

Errors are raised with the built-in `error` function, which takes any _value_, and handled with `try` … `else`. When anything inside the `try` block raises an error, even deep inside the functions it calls, execution jumps to the `else` block with the **error** in the named variable. The name is optional, and like the `else` of `for` and `match`, the block runs when the body did not get to finish. An error that no `try` catches stops the script and is reported with a stack trace.

Whatever went wrong, the `else` block always receives the same kind of _value_, an error, with these fields:

- `kind` – a short word that says what sort of error it is. This is what a script should branch on: the wording of messages may change, the kinds will not.
- `message` – the text an uncaught error is reported with. Printing an error, or putting it in a string, gives its message.
- `value` – what was given to `error`, or `nil` for an error raised by Nox itself.
- `line` – the line the error happened on.
- `trace` – the calls that led there, innermost first, as a list of `[name = function, module = script or module, line = number]`. A built-in function that was waiting for a function it called, such as `list.sort` for its comparison, is there as `[name = function, native = true]`: it has no line. A very deep trace keeps its first and last ten calls with a `[skipped = count]` entry between them.

```nox
try {
  var count = nil;
  var sum = count + 1;
} else e {
  print(e);       // Operands must be numbers (local 'count' is nil)
  print(e.kind);  // type
  print(e.line);  // 3
}

try {
  error([code = 404, reason = "not found"]);
} else e {
  print(e.kind);        // error
  print(e.value.code);  // 404
}
```

The errors Nox and its standard library raise have one of these kinds:

| KIND        | RAISED WHEN                                                                         |
| ----------- | ----------------------------------------------------------------------------------- |
| `type`      | A _value_ of the wrong type is used: `nil + 1`, calling a number, `for x in 5`      |
| `index`     | A list or string index is out of bounds or not an integer, or a map key is invalid  |
| `name`      | A variable that isn’t defined is read or assigned                                   |
| `arity`     | A function is called with the wrong number of *argument*s                           |
| `argument`  | A built-in function is given an _argument_ it can’t use                             |
| `overflow`  | A limit is exceeded: too many nested calls, a string that would be too long         |
| `fiber`     | A fiber is misused: resuming a finished one, `yield` outside of a fiber             |
| `import`    | A module can’t be found, loaded or compiled, or imports itself                      |
| `assert`    | `assert` failed                                                                     |
| `error`     | `error(value)` was called without a kind                                            |
| `interrupt` | The application stopped the script, or its step limit ran out; `try` can’t catch it |
| `memory`    | There is no memory left, or no more than the application allows (see below)         |

A `memory` error comes in two forms. When one large thing doesn’t fit, such as a very long string or a list that has to grow, the error is raised before it is made and `try` catches it like any other. When memory runs out little by little, the script is stopped, and `try` can’t catch that.

`error` takes a kind of your own as its second _argument_, so that a handler can pick out the errors it knows about and pass the rest on. Raising an error that was caught passes it on unchanged: it keeps its kind and its trace, so an uncaught error is always reported where it first happened:

```nox
fun load(path) {
  error("No such file: " .. path, "io");
}

try {
  load("save.dat");
} else e {
  if e.kind == "io" {
    print("Starting a new game.");
  } else {
    error(e);  // Not ours to handle.
  }
}
```

An error nothing catches is reported with the calls that led to it. Each line names the function and the script or module it is in, so the line number can be found in the right file:

```
Error (type): Operands must be numbers (local 'x' is nil).
line 1 in 'twice' of 'helper'
line 2 in 'run' of 'main'
line 4 in 'main'
```

The message of a runtime error says what the offending _value_ was and, when it was read straight from a variable or a field, which one: `local 'count'`, `global 'config'`, `upvalue 'total'` or `field 'volume'`. Calling `settings.missing()` reports `Can only call functions and fibers (field 'missing' is nil)`.

### defer

A `defer` block is set aside and runs when the block it is written in ends, whichever way that happens: by reaching its end, by a `return`, a `break` or a `continue`, or by an error passing through. It keeps what has to be undone next to what did it:

```nox
fun draw(canvas, sprite) {
  canvas->push();
  defer { canvas->pop(); }

  if sprite.hidden {
    return;  // pop() runs here,
  }
  canvas->blit(sprite);  // and here if blit raises an error,
}                        // and here otherwise.
```

Several deferred blocks run last one first, so things are undone in the opposite order they were done. The block the `defer` is written in can be any block: the body of a loop ends on every turn, and its deferred blocks run each time.

The value of a `return` is worked out before the deferred blocks run, so they cannot change what is returned. An error passing through runs them and then goes on as it was, with its trace; an error raised in a deferred block is an error of the function, and when that happens on the way of another error, the later one is the one that goes on. The blocks further out run either way.

A deferred block can't `return`, and a `break` or `continue` in it can't reach a loop around the `defer`. Outside of any block, at the top of a script, there is nothing for a `defer` to wait for and it is an error. Two things end a block without running what it deferred: a host stopping the script (an interrupt, a step or memory limit), and a fiber that is dropped while it waits at a `yield` inside the block.

### Modules

Code can be split into **modules**. `import name;` runs the module called `name` and binds the _value_ it returns to a variable of the same name. A module is an ordinary script whose variables and functions stay private to it; it usually ends by returning a map of what it wants to share. Each module runs only once, later imports reuse its _value_, and a module that imports itself (even through others) is an error. Where modules come from is up to the application embedding Nox; the `nox` command looks for `name.nox` next to the script it runs:

```nox
// shapes.nox
fun area(w, h) { return w * h; }
return [= area];

// main.nox
import shapes;
print(shapes.area(2, 3));  // 6
```

A module can live in a folder: the name is then a path with dots, and the variable is named after its last part. `as` gives the variable another name, which also helps when two modules end the same way:

```nox
import shapes.square;           // shapes/square.nox, bound to square
import shapes.solid.cube as c;  // shapes/solid/cube.nox, bound to c
print(square.area(3), c.volume(2));
```

A path always starts from the same place, wherever the `import` is written (for the `nox` command, the folder of the script it runs), so a module is known by one name and runs once however many scripts import it.

Every module is shared by every script that imports it, so it is closed: the map a module returns, like the built-in modules (`math`, `string` and the rest) and those an application registers, cannot be changed: assigning to `shapes.area` or `math.pi` is an error (`A module cannot be changed (math)`), and so is reading a name the module does not have (`Module 'string' has no 'uper'`), where a plain map would give `nil`. The map functions that only read (`shapes->keys()`) work on it. The name an `import` binds is a constant, as if declared with `def`; another script may import into the same global name again. `nox -c` asks a module to give out what it has with one `return [name = value, ...];` at its end, so that every `shapes.name` can be checked before the program runs. The built-in functions are constants for the same reason: a script can neither assign to `print` nor declare a `print` of its own at the top level, though a parameter or a local variable may still be called `type`.

## Scope

Nox is a lexically scoped language. A variable usage thus refers to the preceding declaration with the same identifier in the innermost scope that encloses the _expression_ where the variable is used. Too much? Read on.

In Nox, every _block_ “creates” a scope which can have its own variables visible only inside its body:

```nox
{
  var a = 1;
  print(a);  // 1
  {
    var b = 2;
    print(a);  // 1
    print(b);  // 2
    {
      var c = 3;
      print(a);  // 1
      print(b);  // 2
      print(c);  // 3
    }
    print(a);  // 1
    print(b);  // 2
    //print(c);   // Error: Undefined variable 'c'.
  }
  print(a);  // 1
  //print(b);     // Error: Undefined variable 'b'.
  //print(c);     // Error: Undefined variable 'c'.
}
```

It’s an error to have two variables with the same identifier in the same scope:

```nox
{
  var a = 1;
  var a = 1;  // Error: 'a' is already declared in this scope near 'a'.
}
```

But it’s OK to have two variables with the same identifier in different scopes, even when the scopes overlap such that both are visible at the same time. That’s _shadowing_ and is not an error:

```nox
{
  var a = 1;
  print(a);  // 1
  {
    var a = 2;
    print(a);  // 2
  }
}
```

Since functions are first-class, they can “close over” and hold onto the variables they need. We call functions that do this **closures**. A variable used by a closure is called an **upvalue** inside its body:

```nox
fun outer() {
  var outsideInner = "outside inner";

  fun inner() {
    print(outsideInner);
  }

  return inner;
}

var fn = outer();
fn();
```

Here, `inner()` accesses a variable declared outside of its body in the surrounding function. For that to work, `inner()` has to “hold on” to references to any surrounding variables that it uses so that they stay around even after `outer()` has returned, so the above example will print "outside inner".

## Fibers

A **fiber** is a function that can stop halfway and carry on later: a lightweight coroutine with its own stack. `fiber(fn)` makes one from a function taking at most one parameter. Calling the fiber runs it until it reaches `yield`, which hands a _value_ back to the caller and suspends the fiber right there. The next call resumes it, and the argument of that call becomes the value of the `yield` _expression_. When the function returns, the fiber is done; resuming it again is an error, and `fiber->done()` tells whether that has happened:

```nox
var gen = fiber(fun() {
  yield 1;
  yield 2;
  return 3;
});
print(gen(), gen(), gen());  // 1 2 3
print(gen->done());          // true

var echo = fiber(fun(x) {  // The first call's argument goes to x.
  for true {
    x = yield x * 2;  // Later ones arrive here.
  }
});
print(echo(1), echo(5));  // 2 10
```

`for` … `in` resumes a fiber until it is done, so a fiber works as a generator. What it finally returns is not a loop value:

```nox
fun range(n) {
  return fiber(fun() {
    var i = 0;
    for i < n {
      yield i;
      i += 1;
    }
  });
}

for i in range(3) {
  print(i);  // 0, 1, 2
}
```

An error inside a fiber finishes it and is raised in whoever resumed it, where `try` can catch it. `yield` outside of any fiber is an error, and so is yielding from a function called by a native one (like a `list.sort` comparator), because the native’s C frame can’t be suspended. A function of the application can itself suspend the fiber that called it, which is how a `wait(seconds)` provided by a game works (see [embedding](embedding.md)). At the top level of a script `yield` is a syntax error.
