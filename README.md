# Nox

Nox is a simple and compact high-level “scripting” language.

## Grammar

The lexical grammar is regular and used by the lexer to group (lex) characters into tokens. The syntactic grammar is context free and used by the parser to parse the linear sequence of tokens into bytecode:

```
DIGIT          -> "0" ... "9" ;
ALPHA          -> "a" ... "z" | "A" ... "Z" | "_" ;
IDENTIFIER     -> ALPHA ( ALPHA | DIGIT )* ;

STRING         -> "\"" <any char except "\"">* "\"" ;
NUMBER         -> DIGIT+ ( "." DIGIT+ )? ;
BOOLEAN        -> "true" | "false" ;
NIL            -> "nil" ;
```

Expressions produce values. We encode the precedence relationships directly and use a separate rule for each precedence level to make it explicit:

```
grouping       -> "(" expression ")" ;
primary        -> NUMBER | BOOLEAN | STRING | NIL | IDENTIFIER | grouping ;
call           -> primary ( "(" ( ( "," expression )* )? ")" )* ;
unary          -> ( "!" | "not" | "-" ) unary | call ;
factor         -> unary ( ( "/" | "*" ) unary )* ;
term           -> factor ( ( "-" | "+" ) factor )* ;
comparison     -> term ( ( ">" | ">=" | "<" | "<=" ) term )* ;
equality       -> comparison ( ( "!=" | "==" ) comparison )* ;
logic_and      -> equality ( "and" equality )* ;
logic_or       -> logic_and ( "or" logic_and )* ;
assignment     -> IDENTIFIER "=" assignment | logic_or ;

expression     -> assignment ;
```

Basic statement rules produce side effects, but don’t introduce bindings. Note that `block` is a statement rule, but is also used as a nonterminal for function bodies:

```
exprStmt       -> expression ";" ;
printStmt      -> "print" expression ";" ;
returnStmt     -> "return" expression? ";" ;
ifStmt         -> "if" expression ":" statement ( "else" statement )? ;
whileStmt      -> "while" expression ":" statement ;

block          -> "{" declaration* "}" ;

statement      -> exprStmt | printStmt | returnStmt | ifStmt | whileStmt | block ;
```

Declarations are statements that bind new identifiers or any of the other basic statement types:

```
funDecl        -> "fun" IDENTIFIER "(" ( IDENTIFIER ( "," IDENTIFIER )* )? ")" block ;
varDecl        -> "var" IDENTIFIER ( "=" expression )? ";" ;

declaration    -> funDecl | varDecl | statement ;
```

A program is therefore simply a series of declarations:

```
program        -> declaration* EOF ;
```

## Syntax

The syntax is designed to be familiar to people coming from C-like languages while being a bit simpler and more streamlined.

Nox don’t have block comments. Line comments start with `#` and end at the end of the line:

```
# This is a comment.
```

One way to get a quick feel for a language’s style is to see what words it reserves. Here’s what Nox has:

```
and else false fun if nil not or print return true var while
```

Naming rules are similar to other programming languages. Identifiers start with a letter or underscore and may contain letters, digits, and underscores. Case is sensitive:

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

- **Booleans** – You can’t code without logic and you can’t logic without Boolean values. “true” and “false”, the yin and yang of software.

  There are two Boolean values, obviously, and a literal for each one:

  ```
  true;  # Not false.
  false; # Not *not* false.
  ```

- **Numbers** – Nox only has one kind of number: double-precision floating point.

  Since floating point numbers can also represent a wide range of integers, that covers a lot of territory, while keeping things simple.

  There are two distinct literals for numbers:

  ```
  1234;  # An integer.
  12.34; # A decimal number.
  ```

- **Strings** – Like most languages, they’re enclosed in double quotes:

  ```
  "A string"; # A string.
  "";         # The empty string.
  "123";      # This is a string, not a number.
  ```

- **Functions** – No self-respecting language today can get by without functions — first-class little bundles of code

  They’re real values that you can get a reference to, store in variables, pass around, etc. A function declaration statement is a kind of _literal_ — a notation that produces values of a built-in type.

  ```
  fun makeTea() {}
  ```

- **Nil** – There’s one last built-in value, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

Any value can be used in places where a Boolean is expected. The rule is: `false` and `nil` are _falsey_ and everything else is _truthy_. This means `0` and empty strings are all considered “true” values.

## Expressions

If built-in values and their literals are atoms, then **expression**s must be the molecules. Most of these will be familiar.

Nox features the basic arithmetic **operator**s we know and love from C and other languages:

```
add + me;
subtract - me;
multiply * me;
divide / me;
```

The `-` operator can also be used to negate a number:

```
-negateMe;
```

All of these operators work on numbers, and it’s an error to pass any other types to them one exeption is the `~` operator which concatenates two strings:

```
concatenate ~ me;
```

Then we have a few more operators that always return a Boolean result. We can compare numbers (and only numbers) using these operators:

```
less < than;
lessThan <= orEqual;
greater > than;
greaterThan >= orEqual;
```

We can test two values of any kind for equality or inequality:

```
1 == 2;         # false.
"cat" != "dog"; # true.
```

Even different types. Values of different types are _never_ equivalent:

```
3.14 == "pi"; # false.
```

The `not` logical operator or a prefix `!`, returns `false` if its operand is `true`, and vice versa:

```
not true;  # false.
not false; # true.

!true;     # false.
!false;    # true.
```

An `and` expression determines if two values are _both_ `true`. It returns the left operand if it’s `false`, or the right operand otherwise:

```
true and false; # false.
true and true;  # true.
```

And an `or` expression determines if _either_ of two values (or both) are `true`. It returns the left operand if it’s `true` and the right operand otherwise:

```
false or false; # false.
true or false;  # true.
```

You can assign to variables with the `=` operator. It’s an error to assign to a variable that isn’t defined. Nox doesn’t roll with implicit variable definition:

```
drink = "tea"; # Is it defined?
```

A function call expression looks the same as it does in C:

```
makeTea(sugar, milk);
```

You can also call a function without passing **argument**s to it. Remember, functions are first-class in Nox so the parentheses are mandatory in this case. If you leave them off, it doesn’t call the function, it just refers to it:

```
makeTea(); # This is a function call.
makeTea;   # This is just a reference.
```

All of these operators have the same precedence and associativity that you’d expect coming from C. If you want to see how they interact with each other grammatically, here’s the whole table from loosest to tightest:

| PREC. | OPERATOR  | DESCRIPTION                | ASSOCIATES |
| ----- | --------- | -------------------------- | ---------- |
| 0     | NONE      | NONE                       | NONE       |
| 1     | =         | Assignment                 | Right      |
| 2     | or        | Logical or                 | Left       |
| 3     | and       | Logical and                | Left       |
| 4     | == !=     | Equality, Inequality       | Left       |
| 5     | < > <= >= | Comparison                 | Left       |
| 6     | + - ~     | Add, Subtract, Concatenate | Left       |
| 7     | \* /      | Multiply, Divide           | Left       |
| 8     | not ! -   | Logical not, Negate        | Right      |
| 9     | ()        | Call                       | Left       |
| 10    | PRIMARY   | PRIMARY                    | PRIMARY    |

It shows which expressions have higher precedence — which ones bind more tightly than others — and their associativity — how a series of the same kind of expressions are ordered.

In cases where the precedence isn’t what you want, you can use `()` to group stuff:

```
12 + 12 / 2;   # "18".
(12 + 12) / 2; # "12".
```

## Statements

Nox has both expressions and **statement**s. Where an expression’s main job is to produce a value, a statement’s job is to produce an effect.

A `;` is used to separate statements:

```
someStatement; anotherStatement;
thirdStatement;
```

An expression followed by a `;` promotes the expression to _statement-hood_. This is called, an **expression statement**:

```
"some expression";
```

A `print` statement evaluates a single expression and displays the result to the user.

```
print someExpression;
```

If you want to pack a series of statements where a single one is expected, you can wrap them up in a **block**. Nox uses `{}` to define blocks:

```
{
  "One statement.";
  "Two statements.";
}
```

Function bodies are always blocks. Inside those blocks, you can return a value using a `return` statement:

```
{
  return someValue;
}
```

If execution reaches the end of the block without hitting a `return`, it implicitly returns `nil`.

## Control flow

It’s hard to write useful programs if you can’t skip some code, or execute some more than once. All **control flow** statements are based on _deciding_ whether or not to do something. Branching statements decide whether or not to execute some code and looping ones execute something more than once.

An `if` statement executes one of two statements based on some condition. The condition is always an expression. If it’s true, then the statement after the condition is evaluated. Otherwise it’s skipped:

```
if condition: print true;
```

Instead of a single statement, you can have a block:

```
if condition:
{
  print true;
}
```

You may also provide an else branch. It will be executed if the condition is false:

```
if condition: print true;
else print false;
```

And, of course, it can take a block too:

```
if condition:
{
  print true;
}
else
{
  print false;
}
```

A `while` loop executes the body repeatedly as long as the condition expression evaluates to `true`:

```
while condition: print true;
```

And, it can take a block as well:

```
while condition:
{
  print true;
}
```

## Declarations

You declare variables using `var` statements. They’re named slots for storing values. Variables can store values of any type, and a single variable can even store values of different types at different times. If you omit the initializer, the variable’s value defaults to `nil`:

```
var imAVariable = "here is my value";
var iAmNil;
```

Once declared, you can, naturally, access and assign a variable using its identifier:

```
var drink = "tea";
print drink; # "tea".
drink = "coffee";
print drink; # "coffee".
```

## Scope

Nox, like most modern languages, uses _lexical scoping_ and true _block scope_.

A variable usage refers to the preceding declaration with the same name in the innermost scope that encloses the expression where the variable is used.

A variable exists from the point where it’s defined until the end of the block where that definition appears:

```
{
  {
    print a; # Error, "a" doesn’t exist yet.
    var a = "I’m alive!";
    print a; # "I’m alive!".
  }
  print a;   # "a" doesn’t exist anymore.
}
```

Redeclaring a variable at the top-level is not an error:

```
var a = "before";
print a; # "before".
var a = "after";
print a; # "after".
```

Declaring a variable in an inner scope with the same identifier as an outer one is called _shadowing_ and is not an error:

```
{
  var a = "outer";
  {
    var a = "inner";
    print a; # "inner".
  }
  print a;   # "outer".
}
```

But declaring a variable with the same identifier in the _same_ scope that is not the top level _is_ an error:

```
{
  var a = "hi";
  var a = "again"; # Error, "a" is already declared.
}
```

Referencing a variable before it’s defined is not an error, as long as you don’t _evaluate_ the reference.

## Development

Nox is an open source project developed by me and contributors from the open source community.

The implementation presented here is based upon [Bob Nystrom]()’s [Lox]() language found in his awesome book: [Crafting Interpreters](). Written in clean C with a **hand-written** lexer and parser. It has **NO** dependencies other than the C standard library.

Nox lives on [Github](). To play around with it, sync it down, then:

- Run `make` or `make MODE=release` to build in _release_ mode.
- Run `make MODE=debug` to build in _debug_ mode.
- Run `make clean` to clean all built files.

Once you’ve got it built and running, you’ll be at the main interpreter prompt.

If you run it without any arguments, it drops you into a **REPL**, an interactive session. You can type in chunks of code and it will interpret them immediately.

Scripts are stored in plain text files with a `.nox` file extension. If you run it with a single argument, it expects that to be a path to a script, and it will load and run that script.

## Contributing

**Every help is appreciated**. I am not a language designer so if you want to improve the documentation, the implementation or both, please don’t hesitate to **file an issue** or **open a pull-request**. Ideas — reasonable ones — are also **welcome**.

# License

It is distributed under the [MIT license][], a short and simple permissive license with conditions _only_ requiring **preservation of copyright and license notices**. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[bob nystrom]: https://github.com/munificent
[mit license]: https://raw.githubusercontent.com/Aerobird98/clox/master/LICENSE.txt
[github]: https://github.com/Aerobird98/nox
