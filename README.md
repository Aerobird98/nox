# Nox

Nox is a small and compact dynamicaly-typed high-level “scripting” language.

- **It’s simple but not simplistic.** – It has a clean, familiar and powerful syntax. The semantics are consistent and intuitive with advanced features like closures and lots of finely tuned details.

- **It’s small, but not dense.** – The VM implementation is rather compact, readable and heavily-commented. You can skim the whole thing with ease.

- **It’s fast and efficient.** – A fast single-pass compiler to tight stack-based bytecode, and a compact value representation makes it well suited for a wide range of use-cases. Memory use is strictly contained. The core uses zero static data and it does not leak memory.

- **It’s flexible and sustainable.** – It’s a scripting language intended for embedding in applications. It has no dependencies besides a handful of ANSI C library functions and offers an easy-to-use, flexible C API. It compiles cleanly as C99, C++98 or anything later.

## Grammar

Here is Nox’s entire grammar in all of its glory. 

### Helpers

In order to keep the rules a little cleaner, some of the grammar is split out into a few reused helper rules presented here:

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

STRING         -> "\"" <any char except "\"">* "\"" ;
NUMBER         -> DIGIT+ ( "." DIGIT+ )? ;
BOOLEAN        -> "true" | "false" ;
NIL            -> "nil" ;
```

### Syntactic

The syntactic grammar is context-free and used by the parser to parse the linear-sequence of tokens into tight stack-based bytecode. Expressions produce values and come in the form of unary and binary operators with different levels of precedence. To make that explicit in the grammar, each has its own separate rule:

```
primary        -> IDENTIFIER | NUMBER | BOOLEAN | STRING | NIL | "(" expression ")" ;
call           -> primary ( "(" arguments? ")" )* ;
unary          -> ( "not" | "!" | "-" ) unary | call ;
factor         -> unary ( ( "/" | "*" ) unary )* ;
term           -> factor ( ( "-" | "+" | ".." ) factor )* ;
comparison     -> term ( ( ">" | ">=" | "<" | "<=" ) term )* ;
equality       -> comparison ( ( "!=" | "==" ) comparison )* ;
Logical_and    -> equality ( ( "and" | "&&" ) equality )* ;
Logical_or     -> Logical_and ( ( "or" | "||" ) Logical_and )* ;
assignment     -> IDENTIFIER "=" assignment | Logical_or ;

expression     -> assignment ;
```

Regular statements produce side effects, but don’t introduce bindings:

```
blockStmt      -> "{" ( statement* )? "}" ;
exprStmt       -> expression ";" ;
returnStmt     -> "return" expression? ";" ;
```

Branching and looping constructs are statements that _decide_ whether or not to do; or how many times to loop something:

```
ifStmt         -> "if" expression blockStmt ( "else" ( ifStmt | blockStmt ) )? ;
forStmt        -> "for" expression? blockStmt ;
```

Declarations are statements whose side effects bind new identifiers:

```
varStmt        -> "var" IDENTIFIER ( "=" expression )? ";" ;
funStmt        -> "fun" "(" parameters? ")" blockStmt ;
```

A script is simply a series of statements:

```
statement      -> exprStmt | blockStmt | returnStmt | ifStmt | forStmt | varStmt | funStmt ;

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
and else false for fun if nil not or return true var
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

- **Booleans** – You can’t code without logic and you can’t logic without Boolean values. “true” and “false”, the yin and yang of software.

  There are two Boolean values, obviously, and a literal for each one:

  ```
  true;  // Not false.
  false; // Not *not* false.
  ```

- **Numbers** – Since they can represent a wide range of integers as well, Nox only has one kind of number: double-precision floating point.

  There are only two distinct literals for numbers:

  ```
  1234;   // An integer.
  12.34;  // A decimal number.
  ```

- **Strings** – Nox only has raw-strings currently which means no escape-sequences or formating is possible.

  Like most languages, their literals are enclosed in double quotes:

  ```
  "A string"; // A string.
  "";         // The empty string.
  "123";      // This is a string, not a number.
  ```

- **Functions** – Nox has first-class functions which are real values, can be stored in variables, passed around etc.

  They don’t have their own literals, instead we create them trough `fun` statements which we discuss later on.

- **Nil** – There’s one last built-in value, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

Any value can be used in places where a Boolean is expected. The rule is: `false` and `nil` are _falsey_ and everything else is _truthy_. This means `0` and empty strings are all considered “true” values.

### Expressions

If built-in values and their literals are atoms, then **expression**s must be the molecules. Most of these will be familiar.

#### **Arithmetic**

Nox features the basic arithmetic **operator**s we know and love from C and other languages:

```
add + me;
subtract - me;
multiply * me;
divide / me;
```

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

We can test two values of any kind for equality or inequality:

```
1 == 2;         // false
"cat" != "dog"; // true
```

Even different types. Values of different types are _never_ equivalent. Nox dislikes implicit type conversions:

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

An `and` logical operator or ampersands `&&` determines if two values are _both_ `true`. It returns the left operand if it’s `false`, or the right operand otherwise:

```
true and false; // false
true and true;  // true

true && false; // false
true && true;  // true
```

And an `or` logical operator or pipes `||` determines if _either_ of two values (or both) are `true`. It returns the left operand if it’s `true` and the right operand otherwise:

```
false or false; // false
false or true;  // true

false || false; // false
false || true;  // true
```

#### **Other**

The period `..` operator is used to concatenate two values of any type as a string:

```
concatenate .. me;
```

#### **Precedence and associativity**

All of these operators have the same precedence and associativity that you’d expect coming from C and other languages. If you want to see how they interact with each other grammatically, here’s the whole table from tightest to loosest:

| PREC. | OPERATOR                                        | DESCRIPTION                | ASSOCIATES |
| ----- | ----------------------------------------------- | -------------------------- | ---------- |
| 10    | `someVar` `nil` `true` `false` `"string"` `123` | Identifier, Literal        | Left       |
| 9     | `( )`                                           | Call                       | Left       |
| 8     | `!` `not` `-`                                   | Logical not, Negate        | Right      |
| 7     | `*` `/`                                         | Multiply, Divide           | Left       |
| 6     | `+` `-` `..`                                    | Add, Subtract, Concatenate | Left       |
| 5     | `<` `>` `<=` `>=`                               | Comparison                 | Left       |
| 4     | `==` `!=`                                       | Equality, Inequality       | Left       |
| 3     | `&&` `and`                                      | Logical and                | Left       |
| 2     | `\|\|` `or`                                     | Logical or                 | Left       |
| 1     | `=`                                             | Assignment                 | Right      |
| 0     |                                                 |                            |            |

It shows which expressions have higher precedence — which ones bind more tightly than others — and their associativity — how a series of the same kind of expressions are ordered.

In cases where the precedence isn’t what you want, you can use parentheses `( )` to group stuff:

```
12 + 12 / 2;   // 18
(12 + 12) / 2; // 12
```

### Statements

Nox has both expressions and **statement**s. Where an expression’s main job is to produce a value, a statement’s job is to produce an effect.

A semi-colon `;` is used to separate statements:

```
statement; statement;
statement;
```

An expression followed by a semi-colon `;` promotes the expression to _statement-hood_. This is called, an **expression statement**:

```
"expression";
```

If you want to pack a series of statements where a single one is expected, wrap them up in a **block**. Nox uses braces `{ }` for blocks:

```
{
  statement;
  statement;
}
```

C's “while” statement is spelled `for` in Nox which is its only looping construct. Unlike C and other languages, there are no parentheses surrounding the condtition of `for` statements and the braces `{ }` are always required.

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

Nox's `if` statements are like its `for` loops; the expression need not be surrounded by parentheses `( )` but the braces `{ }` are required. The `else` clause is optional.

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

We declare variables using `var` statements. Variables are named slots for storing values and since Nox is dynamicaly typed, they can store values of any type and a single one can even store values of different types at different times:

```
var someVar = "value";
```

If the initializer is omited, the variable’s value defaults to `nil`.

```
var nilVar;
```

We can reference already defined variables trough their identifier:

```
someVar;
```

And assign to them with the equality `=` operator. It’s an error to reference or assign to a variable that isn’t defined. Nox doesn’t roll with implicit variable definition:

```
someVar = "value";
```

We declare functions with `fun` statements. They are kinds of *literal*s — notations that produce values of a built-in type:

```
fun someFun() {}
```

You can declare a function with *parameter*s as well:

```
fun someFun(a, b) {}
```

The body of a function is surrouded by braces `{ }`. Inside them you can return a value using a `return` statement. If execution reaches the end of the body without hitting a `return`, the function implicitly returns `nil`:

```
fun someFun() {
  return value;
}
```

A function call with *argument*s looks the same as it does in C and other languages:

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

### Scope

Nox, like most modern languages uses _lexical_ or true _block_ scope for most of its variables. It has static resolution for block-scoped *local*s and dynamic resolution for top-level *global*s.

Since functions are first-class, they can “close over” and hold onto the variables they need. We call functions that do this **closures** and Nox has dedicated support for them which spices up block scope a bit.

A variable usage thus refers to the preceding declaration with the same name in the innermost scope that encloses the expression where the variable is used.

let’s see some examples:

TODO

## Development

Nox’s based upon [Bob Nystrom]()’s [Lox]() and [Wren]() languages; the former is described in his awesome book: [Crafting Interpreters](). Nox looks most like JavaScript, mainly because most C-like languages do with some scemantics borrowed from [Go]() while it’s approach to scoping hews closely to Scheme. Written in ANSI C heavily indebted to [Lua]()’s clean and efficient implementation with a **hand-written** lexer and parser. It has **NO** dependencies other than the C standard library.

Nox lives on [Github](). To play around with it, sync it down then:

- Run `make` or `make GG=0` to build like _normal_.
- Run `make GG=1` to build in verbose _debug_.
- Run `make clean` to clean built files.

Once you’ve got it built and running without arguments, it drops you into a **REPL** — an interactive session. You can type in chunks of code and it will evaluate them immediately.

If you run it with a single argument, it expects that to be a path to a script. Scripts are usually stored in plain text files with a `.nox` file extension.

Otherwise it will signal an error.

## Contributing

**Every help is appreciated**. I’m not a language designer nor a full-time developer so if you like this lil’ language and want to improve upon things here, please don’t hesitate to **file an issue** or **open a pull-request**. Ideas — reasonable ones, regarding the language’s scemantics are also **welcome**.

I would be glad if this could be useful for someone.

# License

It is distributed under the [MIT license][], a short and simple permissive license with conditions _only_ requiring **preservation of copyright and license notices**. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[github]: https://github.com/Aerobird98/nox
[bob nystrom]: https://github.com/munificent
[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[wren]: https://wren.io
[go]: https://golang.org
[lua]: http://www.lua.org
[mit license]: https://raw.githubusercontent.com/Aerobird98/nox/master/LICENSE.txt
