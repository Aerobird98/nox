# Nox

Nox is a small and compact dynamicaly-typed high-level “scripting” language.

- **It’s simple but not simplistic.** – It has a clean, familiar and powerful syntax. The semantics are consistent and intuitive with advanced features like closures and lots of finely tuned details.

- **It’s small, but not dense.** – The VM implementation is rather compact, readable and logical. You can skim the whole thing with ease.

- **It’s fast and efficient.** – A fast single-pass compiler to tight stack-based bytecode, and a compact _value_ representation makes it well suited for a wide range of use-cases. Memory use is strictly contained. The core uses zero static data and it does not leak memory.

- **It’s concurrent.** – Lightweight _fibers_ are core to the execution model and let you organize your scripts into a flock of communicating coroutines.

- **It’s flexible and sustainable.** – It’s an extendable scripting language intended for embedding in applications. It has no dependencies besides a handful of ANSI C library functions and offers an easy-to-use, flexible C API. It compiles cleanly as C99, C++98 or anything later.

## Grammar

Here is Nox’s entire grammar in all of its glory.

### Helpers

In order to keep the rules a little cleaner, some of the grammar is split out into a few reused helper rules presented here.

An _argument_ is a _value_ you pass to a function when you call it. A _parameter_ is a variable that holds the _value_ of the _argument_ inside the body of the function:

```
parameters     -> IDENTIFIER ( "," IDENTIFIER )* ;
arguments      -> expression ( "," expression )* ;
```

### Lexical

The lexical grammar is regular and used by the lexer to lex characters into tokens:

```
DIGIT          -> "0" ... "9" ;
ALPHA          -> "a" ... "z" | "A" ... "Z" | "_" ;
IDENTIFIER     -> ALPHA ( ALPHA | DIGIT )* ;

STRING         -> "\"" ( <any char except "\""> | "%(" expression ")" )* "\"" ;
NUMBER         -> DIGITS ( "." DIGITS )? ( ( "e" | "E" ) ( "+" | "-" )? DIGITS )?
                | "0" ( "x" | "X" ) HEX ( "_"? HEX )*
                | "0" ( "b" | "B" ) BIT ( "_"? BIT )* ;
DIGITS         -> DIGIT ( "_"? DIGIT )* ;
BOOLEAN        -> "true" | "false" ;
NIL            -> "nil" ;
```

### Syntactic

The syntactic grammar is context-free and used by the parser to parse the linear-sequence of tokens into tight stack-based bytecode.

*Expression*s produce *value*s and come in the form of unary and binary operators with different levels of precedence. To make that explicit in the grammar, each has its own separate rule:

```
primary        -> IDENTIFIER | NUMBER | BOOLEAN | STRING | NIL | function | list | map | ifExpr | matchExpr | "(" expression ")" ;
ifExpr         -> "if" expression branch "else" ( ifExpr | branch ) ;
matchExpr      -> "match" expression? "{" ( expression ( "," expression )* branch )+ "}" "else" ( matchExpr | branch ) ;
branch         -> "{" expression "}" ;
list           -> "[" ( Logical_or ( "," Logical_or )* ","? )? "]" ;
map            -> "[" "=" "]" | "[" mapEntry ( "," mapEntry )* ","? "]" ;
mapEntry       -> ( IDENTIFIER | Logical_or ) "=" Logical_or ;
function       -> "fun" "(" parameters? ")" blockStmt ;
call           -> primary ( "(" arguments? ")" | "[" expression "]" | "." IDENTIFIER )* ;
power          -> call ( "**" unary )? ;
unary          -> ( "not" | "!" | "-"  | "#" | "~" ) unary | power ;
factor         -> unary ( ( "/" | "*" | "%" ) unary )* ;
term           -> factor ( ( "-" | "+" | ".." ) factor )* ;
shift          -> term ( ( "<<" | ">>" ) term )* ;
Bitwise_and    -> shift ( "&" shift )* ;
Bitwise_xor    -> Bitwise_and ( "^" Bitwise_and )* ;
Bitwise_or     -> Bitwise_xor ( "|" Bitwise_xor )* ;
comparison     -> Bitwise_or ( ( ">" | ">=" | "<" | "<=" ) Bitwise_or )* ;
equality       -> comparison ( ( "!=" | "==" ) comparison )* ;
Logical_and    -> equality ( ( "and" | "&&" ) equality )* ;
Logical_or     -> Logical_and ( ( "or" | "||" ) Logical_and )* ;
assignment     -> ( call "[" expression "]" | call "." IDENTIFIER | IDENTIFIER ) ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "**=" | "..=" | "&=" | "|=" | "^=" | "<<=" | ">>=" ) assignment
                | "yield" Logical_or? | Logical_or ;

expression     -> assignment ;
```

Regular *statement*s produce side effects, but don’t introduce bindings:

```
blockStmt      -> "{" ( statement* )? "}" ;
exprStmt       -> expression ";" ;
assignStmt     -> target ( "," target )+ "=" values ";" ;
target         -> call "[" expression "]" | call "." IDENTIFIER | IDENTIFIER ;
returnStmt     -> "return" expression? ";" ;
breakStmt      -> "break" ";" ;
continueStmt   -> "continue" ";" ;
```

Branching and looping constructs are *statement*s that _decide_ whether or not to do; or how many times to loop something:

```
ifStmt         -> "if" expression blockStmt ( "else" ( ifStmt | blockStmt ) )? ;
forStmt        -> "for" ( expression | IDENTIFIER ( "," IDENTIFIER )? "in" expression )? blockStmt
                  ( "else" ( forStmt | blockStmt ) )? ;
importStmt     -> "import" IDENTIFIER ";" ;
tryStmt        -> "try" blockStmt "else" IDENTIFIER? blockStmt ;
matchStmt      -> "match" expression? "{" matchCase+ "}" ( "else" ( matchStmt | blockStmt ) )? ;
matchCase      -> expression ( "," expression )* blockStmt ;
```

Declarations are *statement*s whose side effects bind new identifiers:

```
varStmt        -> "var" names ( "=" values )? ";" ;
defStmt        -> "def" names "=" values ";" ;
names          -> IDENTIFIER ( "," IDENTIFIER )* ;
values         -> expression ( "," expression )* ;
funStmt        -> "fun" IDENTIFIER "(" parameters? ")" blockStmt ;
```

A script is simply a series of *statement*s:

```
statement      -> exprStmt | assignStmt | blockStmt | returnStmt | breakStmt | continueStmt
               | ifStmt | forStmt | matchStmt | tryStmt | importStmt | varStmt | defStmt | funStmt ;

script         -> statement* EOF ;
```

## Syntax

Nox’s syntax is designed to be familiar to people coming from C-like languages while being a bit simpler and more streamlined. It supports mainly functional and imperative programing paradigms.

### Comments

Line-comments begin with slashes `//` and end at the end of the line:

```
// This is a line-comment.
```

Block-comments begin with slash-asterisk `/*` and end with asterisk-slash `*/`. They can span multiple lines:

```
/* This
   is
   a
   multi-line
   block-comment. */
```

Unlike C and other languages, block comments can nest in Nox:

```
/* This is /* a nested */ block-comment. */
```

This is handy because it lets us easily comment out an entire block of code, even if it already contains block-comments.

### Keywords

One way to get a quick feel for a language’s style is to see what keywords it reserves. The following are all of the reserved keywords, they can’t be used as identifiers:

```
and break continue def else false for fun if import in match nil not or return true try var yield
```

### Identifiers

The rules are similar to C and other languages. Identifiers begin with a letter or underscore and may contain letters, digits, and underscores. Case is sensitive:

```
hi
camelCase
PascalCase
_under_score
abc123
ALL_CAPS
```

### Values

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

- **Strings** – Nox is encoding-agnostic. It makes no assumptions about the contents of a string. Like most languages, string *literal*s are enclosed in double quotes. The supported escape sequences are `\"`, `\\`, `\%`, `\n`, `\t` and `\0`:

  ```
  "A string"; // A string.
  "";         // The empty string.
  "123";      // This is a string, not a number.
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

- **Ranges** – The built-in `range` function makes a sequence of evenly spaced numbers without storing them, mostly to count with a `for` … `in` loop. The end is not included:

  ```
  range(5);         // 0, 1, 2, 3, 4.
  range(2, 5);      // 2, 3, 4.
  range(10, 0, -2); // 10, 8, 6, 4, 2: the third argument is the step.
  ```

- **Nil** – There’s one last built-in _value_, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

All values in Nox are first-class values. This means that all values can be stored in variables, passed as arguments to other functions, and returned as results. Any _value_ can be used in places where a Boolean is expected. The rule is: `false` and `nil` are _falsey_ and everything else is _truthy_. This means `0` and empty strings are all considered “true” *value*s.

### Expressions

If built-in *value*s and their *literal*s are atoms, then **expression**s must be the molecules. Most of these will be familiar.

#### **Arithmetic**

Nox features the basic arithmetic **operator**s we know and love from C and other languages:

```
add + me;
subtract - me;
multiply * me;
divide / me;
modulo % me;
power ** me;
```

The modulo `%` operator is floored, so the result takes the sign of the divisor, as in Lua and Python: `-7 % 3` is `2`. The power `**` operator is right-associative and binds tighter than a negation on its left, so `2 ** 3 ** 2` is `512` and `-2 ** 2` is `-4`.

The minus `-` operator can be used to negate a number as well:

```
-negateMe;
```

#### **Comparison and Equality**

Then we have a few more operators that always return a Boolean result:

```
less < than;
lessThan <= orEqual;
greater > than;
greaterThan >= orEqual;
```

All of these operators work on numbers, and it’s an error to pass any other types to them.

We can test two *value*s of any kind for equality or inequality:

```
1 == 2;         // false
"cat" != "dog"; // true
```

Even different types. *Value*s of different types are _never_ equivalent. Nox dislikes implicit type conversions:

```
3.14 == "pi"; // false
```

#### **Logical**

The `not` logical operator or a prefix bang `!` returns `false` if its operand is `true`, and vice versa:

```
not true;  // false
not false; // true

!true;     // false
!false;    // true
```

An `and` logical operator or ampersands `&&` determines if two *value*s are _both_ `true`. It returns the left operand if it’s `false`, or the right operand otherwise:

```
true and false; // false
true and true;  // true

true && false; // false
true && true;  // true
```

And an `or` logical operator or pipes `||` determines if _either_ of two *value*s (or both) are `true`. It returns the left operand if it’s `true` and the right operand otherwise:

```
false or false; // false
false or true;  // true

false || false; // false
false || true;  // true
```

#### **Bitwise**

The bitwise operators treat their operands as 32-bit unsigned integers, so the result is never negative: a number is truncated toward zero and wrapped into the range first, which makes `-1` the same as `0xffffffff`:

```
0b1100 & 0b1010; // 8, and: bits set in both
0b1100 | 0b1010; // 14, or: bits set in either
0b1100 ^ 0b1010; // 6, xor: bits set in only one
~0;              // 4294967295, not: every bit flipped
1 << 4;          // 16, shift left
0xff00 >> 8;     // 255, shift right
```

The shifts fill with zeros, and shifting by 32 or more leaves `0`. Unlike in C, these operators bind tighter than the comparisons, so `flags & mask == 0` tests what it reads as. It’s an error to use them on anything but numbers.

#### **String**

The dots `..` operator is used to concatenate two *value*s of any type as a string:

```
concatenate .. me;
```

A string *literal* can also hold *expression*s: `%(` … `)` inside it is replaced by the string form of the _expression_ between the parentheses, which may be anything, even another string with interpolations of its own. Write `\%` for a plain percent sign in front of a parenthesis:

```
var name = "Nox";
"Hello, %(name)!";             // Hello, Nox!
"2 + 2 = %(2 + 2)";            // 2 + 2 = 4
"%(#name) letters, 100\%(ish)"; // 3 letters, 100%(ish)
```

A hashtag `#` operator is used to get the length of a string. The length of a string is its number of bytes which is the usual meaning of string length when each character is one byte:

```
#MeasureMe
```

#### **Indexing**

Brackets `[ ]` after a list, map or string read one of its elements. Lists and strings are indexed from `0`, and a negative index counts from the end, so `-1` is the last element. Indexing a string gives a one-character string. Reading outside a list or string is an error, while reading a missing map key gives `nil`:

```
var list = [10, 20, 30];
list[0];          // 10
list[-1];         // 30
"hello"[1];       // "e"

var map = [name = "Nox"];
map["name"];      // "Nox"
map.name;         // The same: a dot reads a string key.
map.missing;      // nil
```

Lists and maps can be changed in place with any kind of assignment. Assigning at index `#list` appends to a list, and assigning `nil` to a map key removes it:

```
list[0] = 1;
list[#list] = 40;  // Append.
list[1] += 5;
map.version = 2;
map.name = nil;    // Remove the key.
```

The hashtag `#` operator gives the number of elements of a list and the number of keys of a map too. For a range it is how many numbers it holds. Lists and maps are compared by identity: two separate lists are never `==`, even with the same contents.

#### **Precedence and associativity**

All of these operators have the same precedence and associativity that you’d expect coming from C and other languages. If you want to see how they interact with each other grammatically, here’s the whole table from tightest to loosest:

| PREC. | OPERATOR                                                             | DESCRIPTION                              | ASSOCIATES |
| ----- | -------------------------------------------------------------------- | ---------------------------------------- | ---------- |
| 15    | `identifier` `nil` `true` `false` `"string"` `123`                   | Identifier, Literal                      | Left       |
| 14    | `( )` `[ ]` `.`                                                      | Call, Index, Field                       | Left       |
| 13    | `**`                                                                 | Power                                    | Right      |
| 12    | `!` `not` `-` `#` `~`                                                | Logical not, Negate, Length, Bitwise not | Right      |
| 11    | `*` `/` `%`                                                          | Multiply, Divide, Modulo                 | Left       |
| 10    | `+` `-` `..`                                                         | Add, Subtract, Concatenate               | Left       |
| 9     | `<<` `>>`                                                            | Shift left, Shift right                  | Left       |
| 8     | `&`                                                                  | Bitwise and                              | Left       |
| 7     | `^`                                                                  | Bitwise xor                              | Left       |
| 6     | `\|`                                                                 | Bitwise or                               | Left       |
| 5     | `<` `>` `<=` `>=`                                                    | Comparison                               | Left       |
| 4     | `==` `!=`                                                            | Equality, Inequality                     | Left       |
| 3     | `&&` `and`                                                           | Logical and                              | Left       |
| 2     | `\|\|` `or`                                                          | Logical or                               | Left       |
| 1     | `=` `+=` `-=` `*=` `/=` `%=` `**=` `..=` `&=` `\|=` `^=` `<<=` `>>=` | Assignment                               | Right      |
| 0     |                                                                      |                                          |            |

It shows which *expression*s have higher precedence — which ones bind more tightly than others — and their associativity — how a series of the same kind of *expression*s are ordered.

In cases where the precedence isn’t what you want, you can use parentheses `( )` to group stuff:

```
12 + 12 / 2;   // 18
(12 + 12) / 2; // 12
```

### Statements

Nox has both *expression*s and **statement**s. Where an _expression_’s main job is to produce a _value_, a _statement_’s job is to produce an effect.

A semi-colon `;` is used to separate *statement*s:

```
statement; statement;
statement;
```

An _expression_ followed by a semi-colon `;` promotes the _expression_ to _statement-hood_. This is called, an **expression statement**:

```
"expression";
```

If you want to pack a series of *statement*s where a single one is expected, wrap them up in a **block**. Nox uses braces `{ }` for *block*s, they also “create” **scopes** which we will discuss later:

```
{
  statement;
  statement;
}
```

C’s “while” _statement_ is spelled `for` in Nox which is its only looping construct. Unlike C and other languages, there are no parentheses surrounding the condtition of `for` *statement*s and the braces `{ }` are always required.

```
for condition {
    statement;
    statement;
}
```

If you omit the loop condition it loops forever, so an infinite loop is compactly expressed.

```
for {
    statement;
    statement;
}
```

`break` leaves the innermost loop right away and `continue` jumps straight to its next condition check. Both are only allowed inside a loop.

```
for {
    if done { break; }
    if skip { continue; }
    statement;
}
```

`for` … `in` walks over the elements of a list, the keys of a map (in the order they were added), the characters of a string or the numbers of a range, or resumes a fiber until it finishes (see [Fibers](#fibers)). With two names, the first gets the index (or the key) and the second the element (or the value). The loop variables are new in every iteration, so a closure made in the body keeps its own copy:

```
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
    statement; // i goes from 0 to 9
}
```

A `for` loop may have an `else` clause. It runs only when the loop body never ran, that is when the condition was falsy on the very first check or the iterable was empty. It can be chained with another `for`, which makes “try this loop, otherwise that one” easy to say:

```
for condition {
    statement;
} else for otherCondition {
    statement;
} else {
    statement; // neither loop ran
}
```

Nox’s `if` *statement*s are like its `for` loops; the _expression_ need not be surrounded by parentheses `( )` but the braces `{ }` are required. The `else` clause is optional.

```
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

When one _value_ has to be compared against many, `match` is clearer than a chain of `if`s. The subject is evaluated once and compared with `==` against each case in order. A case may list several *value*s separated by commas. Only the first matching case runs, there is no fall-through, and the optional `else` runs when nothing matched:

```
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

```
match {
    x < 0 { statement; }
    x > 100, x == 42 { statement; }
} else match y {
    "a" { statement; }
} else {
    statement;
}
```

Where a _value_ is expected, `if` and `match` are *expression*s: each branch holds a single _expression_ (without a semicolon) and the whole thing produces the _value_ of the branch that was chosen. Since there must always be a _value_, the `else` is required. Only the chosen branch is evaluated:

```
var size = if count > 10 { "big" } else { "small" };

var name = match digit {
    0 { "zero" }
    1, 2, 3 { "few" }
} else { "many" };

return if n < 0 { -n } else { n };
```

At the start of a statement the two keywords keep their statement meaning.

Errors are raised with the built-in `error` function, which takes any _value_, and handled with `try` … `else`. When anything inside the `try` block raises an error, even deep inside the functions it calls, execution jumps to the `else` block with the **error** in the named variable. The name is optional, and like the `else` of `for` and `match`, the block runs when the body did not get to finish. An error that no `try` catches stops the script and is reported with a stack trace.

Whatever went wrong, the `else` block always receives the same kind of _value_, an error, with these fields:

- `kind` – a short word that says what sort of error it is. This is what a script should branch on: the wording of messages may change, the kinds will not.
- `message` – the text an uncaught error is reported with. Printing an error, or putting it in a string, gives its message.
- `value` – what was given to `error`, or `nil` for an error raised by Nox itself.
- `line` – the line the error happened on.
- `trace` – the calls that led there, innermost first, as a list of `[name = function, line = number]`. A very deep trace keeps its first and last ten calls with a `[skipped = count]` entry between them.

```
try {
    var count = nil;
    var sum = count + 1;
} else e {
    print(e);        // Operands must be numbers (local 'count' is nil)
    print(e.kind);   // type
    print(e.line);   // 3
}

try {
    error([code = 404, reason = "not found"]);
} else e {
    print(e.kind);        // error
    print(e.value.code);  // 404
}
```

The errors Nox and its standard library raise have one of these kinds:

| KIND       | RAISED WHEN                                                                        |
| ---------- | ---------------------------------------------------------------------------------- |
| `type`     | A _value_ of the wrong type is used: `nil + 1`, calling a number, `for x in 5`     |
| `index`    | A list or string index is out of bounds or not an integer, or a map key is invalid |
| `name`     | A variable that isn’t defined is read or assigned                                  |
| `arity`    | A function is called with the wrong number of *argument*s                          |
| `argument` | A built-in function is given an _argument_ it can’t use                            |
| `overflow` | A limit is exceeded: too many nested calls, a string that would be too long        |
| `fiber`    | A fiber is misused: resuming a finished one, `yield` outside of a fiber            |
| `import`   | A module can’t be found, loaded or compiled, or imports itself                     |
| `assert`   | `assert` failed                                                                    |
| `error`    | `error(value)` was called without a kind                                           |

`error` takes a kind of your own as its second _argument_, so that a handler can pick out the errors it knows about and pass the rest on. Raising an error that was caught passes it on unchanged: it keeps its kind and its trace, so an uncaught error is always reported where it first happened:

```
fun load(path) {
    error("No such file: " .. path, "io");
}

try {
    load("save.dat");
} else e {
    if e.kind == "io" {
        print("Starting a new game.");
    } else {
        error(e);    // Not ours to handle.
    }
}
```

The message of a runtime error says what the offending _value_ was and, when it was read straight from a variable or a field, which one: `local 'count'`, `global 'config'`, `upvalue 'total'` or `field 'volume'`. Calling `settings.missing()` reports `Can only call functions and fibers (field 'missing' is nil)`.

Code can be split into **modules**. `import name;` runs the module called `name` and binds the _value_ it returns to a variable of the same name. A module is an ordinary script whose variables and functions stay private to it; it usually ends by returning a map of what it wants to share. Each module runs only once, later imports reuse its _value_, and a module that imports itself (even through others) is an error. Where modules come from is up to the application embedding Nox; the `nox` command looks for `name.nox` next to the script it runs:

```
// shapes.nox
fun area(w, h) { return w * h; }
return [area = area];

// main.nox
import shapes;
print(shapes.area(2, 3)); // 6
```

We declare variables using `var` *statement*s. Variables are named slots for storing *value*s and since Nox is dynamicaly typed, they can store *value*s of any type and a single one can even store *value*s of different types at different times. This means that variables do not have types, only values do. There are no type definitions in the language. All values carry their own type:

```
var someVar = "value";
```

Compound assignment combines an arithmetic, bitwise or concatenation operator with assignment, so `count += 1` is short for `count = count + 1`. The forms are `+=`, `-=`, `*=`, `/=`, `%=`, `**=`, `..=`, `&=`, `|=`, `^=`, `<<=` and `>>=`:

```
count += 1;
name ..= "!";
```

If the initializer is omited, the variable’s _value_ defaults to `nil`.

```
var nilVar;
```

A `def` *statement* declares a **constant**: a variable that must be given a _value_ and can’t be assigned to afterwards. Assigning to one is an error the compiler reports before the script runs. It is the name that is fixed, not what it refers to: a list or map held by a constant can still change.

```
def maxSpeed = 120;
maxSpeed = 130;      // Error: Cannot assign to constant 'maxSpeed'.

def colors = ["red"];
colors[0] = "green"; // Fine: the list changes, the constant still names it.
```

`var` and `def` can declare several names at once, and an assignment can have several targets. With as many *value*s as names, each name gets its own _value_. All *value*s are evaluated before anything is stored, so two variables can be swapped without a helper:

```
var width, height = 4, 3;
width, height = height, width;
print(width, height); // 3 4
```

With a single _value_ on the right, it must be a list holding exactly one element per name, and it is **unpacked**. This is how a function returns more than one _value_:

```
fun divide(a, b) {
    return [(a - a % b) / b, a % b];
}

var quotient, remainder = divide(17, 5);
print(quotient, remainder); // 3 2
```

Targets can be variables, list elements and map fields. They are stored from left to right once every _value_ is known. Compound assignment takes a single target.

We can reference already defined variables trough their identifier:

```
someVar;
```

And assign to them with the equality `=` operator. It’s an error to reference or assign to a variable that isn’t defined. Nox doesn’t roll with implicit variable definition:

```
someVar = "value";
```

We declare functions with `fun` *statement*s. They are kinds of *literal*s — notations that produce *value*s of a built-in type:

```
fun someFun() {}
```

You can declare a function with **parameter**s as well:

```
fun someFun(a, b) {}
```

The body of a function is surrouded by braces `{ }` and it functions much like *block*s. Inside them you can return a _value_ using a `return` _statement_. If execution reaches the end of the body without hitting a `return`, the function implicitly returns `nil`:

```
fun someFun() {
  return value;
}
```

A function call with **argument**s looks the same as it does in C and other languages:

```
someFun(a, b);
```

You can call a function without passing anything to it as well. Remember, functions are first-class in Nox so the parentheses are mandatory:

```
someFun(); // This is a function call.
```

If you leave them off, it doesn’t call the function, it just refers to it:

```
someFun;   // This is just a reference.
```

Leave off the name and `fun` becomes an _expression_ that produces an **anonymous function**. It can be stored, passed to another function or returned, and like any function it can capture the variables around it:

```
var add = fun(a, b) { return a + b; };

fun counter() {
  var n = 0;
  return fun() { n += 1; return n; };
}

fun() { print("called right away"); }();
```

### Scope

Nox is a lexically scoped language. A variable usage thus refers to the preceding declaration with the same identifier in the innermost scope that encloses the _expression_ where the variable is used. Too much? Read on.

In Nox, every _block_ “creates” a scope which can have its own variables visible only inside its body:

```
{
  var a = 1;
  print(a);       // 1
  {
    var b = 2;
    print(a);     // 1
    print(b);     // 2
    {
      var c = 3;
      print(a);   // 1
      print(b);   // 2
      print(c);   // 3
    }
    print(a);     // 1
    print(b);     // 2
    //print(c);   // Error: Undefined variable 'c'.
  }
  print(a);       // 1
  //print(b);     // Error: Undefined variable 'b'.
  //print(c);     // Error: Undefined variable 'c'.
}
```

It’s an error to have two variables with the same identifier in the same scope:

```
{
  var a = 1;
  var a = 1; // Error: Variable is already in scope near 'a'.
}
```

But it’s OK to have two variables with the same identifier in different scopes, even when the scopes overlap such that both are visible at the same time. That’s _shadowing_ and is not an error:

```
{
  var a = 1;
  print(a);    // 1
  {
    var a = 2;
    print(a);  // 2
  }
}
```

Since functions are first-class, they can “close over” and hold onto the variables they need. We call functions that do this **closures**. A variable used by a closure is called an **upvalue** inside its body:

```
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

### Fibers

A **fiber** is a function that can stop halfway and carry on later: a lightweight coroutine with its own stack. `fiber(fn)` makes one from a function taking at most one parameter. Calling the fiber runs it until it reaches `yield`, which hands a _value_ back to the caller and suspends the fiber right there. The next call resumes it, and the argument of that call becomes the value of the `yield` _expression_. When the function returns, the fiber is done; resuming it again is an error, and `done(fiber)` tells whether that has happened:

```
var gen = fiber(fun() {
  yield 1;
  yield 2;
  return 3;
});
print(gen(), gen(), gen());   // 1 2 3
print(done(gen));             // true

var echo = fiber(fun(x) {      // The first call's argument goes to x.
  for true {
    x = yield x * 2;            // Later ones arrive here.
  }
});
print(echo(1), echo(5));      // 2 10
```

`for` … `in` resumes a fiber until it is done, so a fiber works as a generator. What it finally returns is not a loop value:

```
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
  print(i);                   // 0, 1, 2
}
```

An error inside a fiber finishes it and is raised in whoever resumed it, where `try` can catch it. `yield` outside of any fiber is an error, and so is yielding from a function called by a native one (like a `list.sort` comparator), because the native’s C frame can’t be suspended. At the top level of a script `yield` is a syntax error.

## Standard library

The functions everyone needs are always there: `print(...)`, `read()`, `error(value, kind)`, `range(start, end, step)` (the numbers from `start` up to but not including `end`; `range(end)` starts at 0 and the step is 1 unless given), `type(value)` (the type’s name, like `"list"`), `str(value)` (the string form), `num(string)` (the number a string spells, or `nil`), `assert(condition, message)`, `fiber(fn)` and `done(fiber)`.

The rest lives in built-in modules, loaded like any other with `import`:

- **math** – `abs`, `floor`, `ceil`, `round`, `sqrt`, `sin`, `cos`, `tan`, `asin`, `acos`, `atan(y, x)`, `exp`, `log(x, base)`, `min(...)`, `max(...)`, `clamp(x, low, high)`, `random()` (in [0, 1)), `random(n)` (an integer in [0, n)), `random(m, n)` (an integer in [m, n]), `seed(n)`, and the constants `pi`, `inf` (infinity, also available as `huge`) and `nan`.
- **string** – `sub(s, start, end)`, `find(s, part, start)`, `upper`, `lower`, `trim`, `split(s, separator)`, `join(list, separator)`, `rep(s, n)`, `starts(s, prefix)`, `ends(s, suffix)`, `replace(s, old, new)`, `byte(s, position)` and `char(byte, ...)`. Positions start at `0`, negative ones count from the end, and ranges include their start but not their end.
- **list** – `push(list, value, ...)`, `pop(list)`, `insert(list, position, value)`, `remove(list, position)`, `slice(list, start, end)`, `concat(a, b)`, `reverse(list)`, `index(list, value)`, `contains(list, value)`, `copy(list)` and `sort(list, less)`. `sort` is stable; without `less` it sorts numbers or strings in ascending order.
- **map** – `keys(map)`, `values(map)` (both in insertion order), `has(map, key)`, `remove(map, key)` and `copy(map)`.

```
import string;
import list;

var words = string.split("the quick brown fox", " ");
list.sort(words);
print(string.join(words, ", "));   // brown, fox, quick, the
```

An application embedding Nox gets all of this with `nox_open_libs`, or only the base functions with `nox_open_base`, and can add modules of its own written in C with `nox_register_module`.

## Development

Nox’s based upon [Bob Nystrom]()’s [Lox]() and [Wren]() languages; the former is described in his awesome book: [Crafting Interpreters](). Nox looks most like JavaScript, mainly because most C-like languages do with some scemantics borrowed from [Go]() while it’s approach to scoping hews closely to [Scheme](). Written in ANSI C heavily indebted to [Lua]()’s clean and efficient implementation with a **hand-written** lexer and parser. It has **NO** dependencies other than the C standard library.

Nox lives on [Github](). To play around with it, sync it down then:

- Run `make` or `make GG=0` to build like _normal_.
- Run `make GG=1` to build in verbose _debug_.
- Run `make clean` to clean built files.
- Run `make test` to build and run the test suite (needs Python 3).
- Run `make sanitize` to build with AddressSanitizer and UndefinedBehaviorSanitizer and run the tests.
- Values are NaN-boxed (8 bytes) and the interpreter dispatches with computed gotos on GCC and Clang. `make NOX_FLAGS="-DNOX_NAN_BOXING=0 -DNOX_COMPUTED_GOTO=0"` builds the portable configuration (a tagged union and a plain `switch`), for platforms where pointers don't fit in 48 bits.
- Run `make bench` to time the benchmarks in `bench/`. `python3 tools/bench.py --save before.json` and later `--compare before.json` show the speedup of a change, and `--lua` / `--wren` / `--python` time idiomatic versions of the same programs in Lua, Wren and Python as reference points (`--lua-bin` and `--wren-bin` name the interpreters; Wren's is `wren_cli`).

The source is split into a small library and a command line interpreter:

- `include/nox.h` – the public C API, the only header an embedding application needs.
- `src/` – the library (`build/libnox.a`): lexer, compiler, VM, objects, tables, memory and the base library (`print`, `read`, `error`) and the standard library (`lib_std.c`). Internal names are prefixed with `nox`, public ones with `nox_`.
- `cli/` – the `nox` executable, built only on top of `nox.h`.
- `examples/embed.c` – an embedding example (`make example`).
- `tests/api/api_test.c` – tests for the C API, run by `make test`.

Embedding Nox looks like this:

```c
#include "nox.h"

// A native function: arguments are at stack indices 1..argc.
static int add(NoxVM *vm, int argc) {
    double a = nox_check_number(vm, 1);  // Reports an error on a bad argument.
    double b = nox_check_number(vm, 2);
    nox_push_number(vm, a + b);
    return 1;                            // One result, on top of the stack.
}

int main(void) {
    NoxVM *vm = nox_new(NULL);           // Or pass a NoxConfig.
    nox_open_base(vm);
    nox_register(vm, "add", add);

    nox_eval(vm, "script", "fun twice(x) { return add(x, x); }");

    nox_get_global(vm, "twice");         // Call a script function from C.
    nox_push_number(vm, 21);
    if (nox_call(vm, 1) == NOX_OK) {
        printf("%g\n", nox_to_number(vm, -1));  // 42
        nox_pop(vm, 1);
    }

    nox_free(vm);
}
```

The C API in a nutshell (see `include/nox.h` for the details):

- **Configuration** – `NoxConfig` sets the allocator, where `print` writes and where errors go. Each VM is independent; there is no global state.
- **A value stack, like Lua’s** – positive indices count from the bottom of the current window (inside a native, 1 is the first argument), negative ones from the top. `nox_push_*`, `nox_to_*`, `nox_is_*`, `nox_type`, `nox_get_top`/`nox_set_top`.
- **Errors without `longjmp`** – a native reports an error with `return nox_error(vm, ...)`, a failed `nox_check_*`, or `return nox_raise(vm)` to raise the value on top of the stack; it is raised when the native returns, and a script’s `try` … `else` can catch it. `nox_error_kind` and `nox_raise_kind` give the error a kind of the host’s own, such as `"io"`, for scripts to branch on. A caught error is a value of type `NOX_TYPE_ERROR` (`nox_is_error`) whose fields `nox_get_field` reads. Safe to use from C++.
- **Calling back into scripts** – `nox_call` works from the host and from inside natives; an error is unwound to the caller and the VM stays usable. `nox_load` compiles a script without running it and pushes it as a function, so the host can check it first, run it later with `nox_call` and read the value it returned.
- **Handles** – `nox_ref` keeps a value (for example a callback) alive from C until `nox_unref`.
- **Userdata** – `nox_new_userdata` wraps C memory with a type tag and a finalizer the collector runs.
- **Modules** – `nox_register_module` makes a value (usually a map of native functions) importable by name. `NoxConfig.load` decides what `import name;` loads: push the module’s source as a string and return `true`. Without a loader nothing can be imported, so an embedded VM never touches the file system unless you let it.
- **Lists and maps** – `nox_new_list`, `nox_new_map`, `nox_append`, `nox_get_index`/`nox_set_index`, `nox_get_field`/`nox_set_field`, `nox_len`, and `nox_next` for iterating either in order. `nox_new_range` makes what `range` does. They return `false` on a bad container or key instead of raising an error.
- **Fibers** – `nox_new_fiber` makes a fiber from a script function, `nox_call` resumes it (at most one argument; the result is what it yielded or returned), and `nox_fiber_done` tells whether it has finished. A game can keep a fiber per entity and resume each one every frame.

Once you’ve got it built and running without *argument*s, it drops you into a **REPL** — an interactive session. You can type in chunks of code and it will evaluate them immediately. An _expression_ typed without its semicolon is evaluated and its _value_ printed. Input that isn’t finished yet, like a function whose block is still open, continues on the next line; an empty line gives up on it:

```
x> 1 + 2
3
x> fun double(n) {
..   return n * 2;
.. }
x> double(21)
42
```

If you run it with a single _argument_, it expects that to be a path to a script. Scripts are usually stored in plain text files with a `.nox` file extension. Actualy the compiler do not complain if you pass it any other file extension as long as it contains valid source code.

Otherwise it will signal an error.

## Performance

The programs in `bench/` exercise one part of the interpreter each, and every one has an idiomatic Lua and Python version next to it. Timed with `python3 tools/bench.py --runs 10 --lua --python` (the best of ten runs of the whole process, in seconds) on Linux x86-64 with GCC 13 at `-O3`:

| benchmark | what it stresses           | Nox 0.16.9 | Lua 5.4.6 | Python 3.13 |
| --------- | -------------------------- | ---------- | --------- | ----------- |
| closure   | closure calls and upvalues | 0.029      | 0.032     | 0.127       |
| fib       | recursive function calls   | 0.053      | 0.056     | 0.114       |
| fiber     | fiber switches             | 0.036      | 0.129     | 0.096       |
| list      | list append, read, write   | 0.045      | 0.166     | 0.168       |
| loop      | arithmetic in nested loops | 0.080      | 0.092     | 0.323       |
| map       | maps with many string keys | 0.045      | 0.061     | 0.107       |
| objects   | maps used as records       | 0.039      | 0.046     | 0.105       |
| string    | split, join and appending  | 0.049      | 0.064     | 0.043       |

[Wren]() is the closest relative of Nox, so it is a reference point too (`--wren`). The same programs on Windows x86-64, Nox built with MinGW-w64 GCC 16 at `-O3` against the official `wren_cli` 0.4.0 release:

| benchmark | Nox 0.16.9 | Wren 0.4.0 |
| --------- | ---------- | ---------- |
| closure   | 0.017      | 0.041      |
| fib       | 0.027      | 0.067      |
| fiber     | 0.024      | 0.045      |
| list      | 0.028      | 0.463      |
| loop      | 0.051      | 0.098      |
| map       | 0.027      | 0.324      |
| objects   | 0.038      | 0.103      |

There is no Wren version of the string benchmark: joining a hundred thousand strings takes Wren 0.4.0 close to a minute, which measures its `join` and not the interpreter.

These are small programs and the numbers move with the machine and the compiler, so read them as an order of magnitude: Nox runs in the same class as the reference Lua interpreter. Run `make bench` to measure on your own machine.

## Contributing

**Every help is appreciated**. I’m not a language designer nor a full-time developer (heck, not even a programer!) so if you like this lil’ language and want to improve upon things here, please don’t hesitate to **file an issue** or **open a pull-request**. Ideas — reasonable ones, regarding the language’s scemantics are also **welcome**.

I would be glad if this could be useful for someone.

The commit message, code style and testing conventions are in [CONTRIBUTING.md](CONTRIBUTING.md).

# License

It is distributed under the [MIT license][], a short and simple permissive license with conditions _only_ requiring **preservation of copyright and license notices**. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[github]: https://github.com/Aerobird98/nox
[bob nystrom]: https://github.com/munificent
[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[wren]: https://wren.io
[go]: https://golang.org
[scheme]: https://www.scheme.com/tspl4/
[lua]: http://www.lua.org
[mit license]: https://raw.githubusercontent.com/Aerobird98/nox/master/LICENSE.txt
