# Nox

Nox is a simple and compact, bytecode interpreted, imperative, functional, high-level, embedable, dynamically-typed, “scripting” language.

Written in clean C with a hand-written lexer and parser. It has **NO** dependencies other than the C standard library.

The implementation presented here is based upon [Bob Nystrom]()’s [Lox]() language found in his awesome book: [Crafting Interpreters]().

## Documentation

Nox’s syntax is designed to be familiar to people coming from C-like languages while being a bit simpler and more streamlined.

Scripts are stored in plain text files with a `.nox` file extension. Nox does not compile ahead of time: programs are run directly from source, from top to bottom like a typical scripting language.

Line comments start with `#` and end at the end of the line:

```
# This is a comment.
```

One way to get a quick feel for a language’s style is to see what words it reserves. Here’s what Nox has:

```
and else false fun if nil not or print return true var while
```

Naming rules are similar to other programming languages. Identifiers start with a letter or underscore and may contain letters, digits, and underscores. Case is sensitive. Here are a few examples:

```
hi
camelCase
PascalCase
_under_score
abc123
ALL_CAPS
```

A trailing `;` is the statement separator:

```
someStatement; anotherStatement;
thirdStatement;
```

### Values

In Nox’s little universe, the atoms that make up all matter are the built-in **values** and their **literal**s. There are only a few:

- **Booleans** – You can’t code without logic and you can’t logic without Boolean values. “true” and “false”, the yin and yang of software.

  There are two Boolean values, obviously, and a literal for each one:

  ```
  true;  # Not false.
  false; # Not *not* false.
  ```

- **Numbers** – Nox only has one kind of number: double-precision floating point. Since floating point numbers can also represent a wide range of integers, that covers a lot of territory, while keeping things simple.

  There are two distinct literals for numbers:

  ```
  1234;  # An integer.
  12.34; # A decimal number.
  ```

- **Strings** – Like most languages, they are enclosed in double quotes and for simplicity they are encoded in simple ascii (escape sequences are not supported yet):

  ```
  "A string"; # A string.
  "";         # The empty string.
  "123";      # This is a string, not a number.
  ```

- **Functions** – No self-respecting language today can get by without functions — first class little bundles of code.

  In Nox they are real values that you can get a reference to, store in variables, pass around, etc.

- **Nil** – There’s one last built-in value, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

Since Nox is dynamically typed, **variable**s can store values of any type, and a single variable can even store values of different types at different times. If you try to perform an operation on values of the wrong type — say, dividing a number by a string — then the error is detected and reported at runtime.

### Expressions

If built-in values and their literals are atoms, then **expression**s must be the molecules. Most of these will be familiar.

Nox features the basic arithmetic operators you know and love from C and other languages:

```
add + me;
subtract - me;
multiply * me;
divide / me;
```

The subexpressions on either side of the operator are **operands**.

Because there are two of them, these are called **binary** operators. (It has nothing to do with the ones-and-zeroes use of “binary”.)

Because the operator is fixed in the middle of the operands, these are also called **infix** operators as opposed to **prefix** operators where the operator comes before and **postfix** where it follows the operand.

One arithmetic operator is actually both an infix and a prefix one. The `-` operator can also be used to negate a number:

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

Even different types:

```
3.14 == "pi"; # false.
```

Values of different types are _never_ equivalent:

```
123 == "123"; # false.
```

The `not` logical operator or a prefix `!`, returns `false` if its operand is `true`, and vice versa:

```
!true;  # false.
!false; # true.

not true;  # false.
not false; # true.
```

The other two logical operators really are control flow constructs in the guise of expressions. An `and` expression determines if two values are _both_ `true`. It returns the left operand if it’s `false`, or the right operand otherwise:

```
true and false; # false.
true and true;  # true.
```

And an `or` expression determines if _either_ of two values (or both) are `true`. It returns the left operand if it is `true` and the right operand otherwise:

```
false or false; # false.
true or false;  # true.
```

The reason `and` and `or` are like control flow structures is because they **short-circuit**. Not only does `and` return the left operand if it is `false`, it doesn’t even evaluate the right one in that case. Conversely, if the left operand of an `or` is true, the right is skipped.

You can assign to variables with the `=` operator. When used in a larger expression, an assignment expression evaluates to the assigned value:

```
var breakfast = "bagels";
print breakfast = "beignets"; # "beignets".
```

A function call expression looks the same as it does in C:

```
makeBreakfast(bacon, eggs, toast);
```

You can also call a function without passing anything to it. The parentheses are mandatory in this case. If you leave them off, it doesn’t call the function, it just refers to it:

```
makeBreakfast(); # This is a function call.
makeBreakfast;   # This is just a reference.
```

Now’s a good time to clarify some terminology. Some people throw around “parameter” and “argument” like they are interchangeable and, to many, they are. From here on out:

- An **argument** is an actual value you pass to a function when you call it. So a function call has an argument list.

- A **parameter** is a variable that holds the value of the argument inside the body of the function. Thus, a function declaration has a parameter list.

All of these operators have the same precedence and associativity that you’d expect coming from C. If you want to see how they interact with each other grammatically, here’s the whole table from loosest to tightest:

| PREC. | OPERATOR  | DESCRIPTION                | ASSOCIATES |
| ----- | --------- | -------------------------- | ---------- |
| 9     | =         | Assignment                 | Right      |
| 8     | or        | Logical or                 | Left       |
| 7     | and       | Logical and                | Left       |
| 6     | == !=     | Equality                   | Left       |
| 5     | < > <= >= | Comparison                 | Left       |
| 4     | + - ~     | Add, Subtract, Concatenate | Left       |
| 3     | \* /      | Multiply, Divide           | Left       |
| 2     | not ! -   | Logical not, Negate        | Right      |
| 1     | ()        | Call                       | Left       |

It shows which expressions have higher precedence — which ones bind more tightly than others — and their associativity — how a series of the same kind of expressions are ordered.

In cases where the precedence isn’t what you want, you can use `()` to group stuff:

```
12 + 12 / 2;   # "18".
(12 + 12) / 2; # "12".
```

### Statements

Nox has both **expression**s and **statement**s. Some languages omit the latter. Instead, they treat **declaration**s and **control flow** constructs as expressions too.

Where an expression’s main job is to produce a value, a statement’s job is to produce an effect.

A `print` statement evaluates a single expression and displays the result to the user.

```
print someExpression;
```

An expression followed by a semicolon (`;`) promotes the expression to _statement-hood_. This is called, an **expression statement**. Here is an example:

```
"some expression";
```

If you want to pack a series of statements where a single one is expected, you can wrap them up in a block:

```
{
  print "One statement.";
  print "Two statements.";
}
```

Nox uses curly braces to define blocks. You can use a block anywhere a statement is allowed. They also affect scoping which we will discuss later.

Inside a block, you can return a value using a `return` statement:

```
{
  return someValue;
}
```

If execution reaches the end of the block without hitting a `return`, it implicitly returns `nil`.

You could also return from top-level code, to end execution earlier, but in that case the returned value will be discarded.

### Control flow

It’s hard to write useful programs if you can’t skip some code, or execute some more than once.

Control flow is used to determine which chunks of code are executed and how many times.

Branching statements decide whether or not to execute some code and looping ones execute something more than once.

All control flow are based on _deciding_ whether or not to do something. This decision depends on some expression’s value.

We take the entire universe of possible objects and divide them into two buckets: some we consider “true” and the rest are “false”. If the expression results in a value in the “true” bucket, we do one thing. Otherwise, we do something else:

Obviously, the boolean `true` is in the “true” bucket and `false` is in “false”, but what about values of other types?

- The boolean value `false` is false.
- The no-value `nil` is false.
- Everything else is true.

This means `0` and empty strings are all considered “true” values.

An `if` statement executes one, or one of two statements based on some condition. The condition is always an expression. If it’s true, then the statement after the condition is evaluated. Otherwise it is skipped.

```
if condition: print true;

```

Instead of a single statement, you can have a block:

```
if condition: {
  print true;
}
```

You may also provide an else branch. It will be executed if the condition is false:

```
if condition: print true; else print false;

```

And, of course, it can take a block too:

```
if condition: {
  print true;
} else {
  print false;
}
```

A `while` loop executes the body repeatedly as long as the condition expression evaluates to `true`:

```
while condition: print "yay";
```

And, it can take a block as well:

```
while condition: {
  print "yay";
}
```

### Declarations

**Declarations** are statements too, exept – as the name suggests – they always, well, declare something and you cannot use them in certain places outside of a block.

You declare variables using `var` statements. They are named slots for storing values. If you omit the initializer, the variable’s value defaults to `nil`:

```
var imAVariable = "here is my value";
var iAmNil;
```

Once declared, you can, naturally, access and assign a variable using its name. It’s an error to assign to a variable that isn’t defined. Nox doesn’t roll with implicit variable definition:

```
var breakfast = "bagels";
print breakfast; # "bagels".
breakfast = "beignets";
print breakfast; # "beignets".
```

A language isn’t very fun if you can’t define your own functions. In Nox, you do that with `fun`:

```
fun sum(a, b, c) print a + b + c;
```

Instead of a simgle statement after the parameter list, you can also use a block:

```
fun sum(a, b, c) {
  print a + b + c;
}
```

You can also define a function without parameters or with an empty block:

```
fun f() {}
```

### Scoping

Nox has true block scope: a variable exists from the point where it is defined until the end of the block where that definition appears.

```
{
  {
    print breakfast; # "breakfast" doesn't exist yet.
    var breakfast = "bagels";
    print breakfast; # "bagels".
  }
  print breakfast;   # "breakfast" doesn't exist anymore.
}
```

Variables defined at the top level of a script are _global_. All other variables are _local_. Declaring a local variable in an inner scope with the same name as an outer one is called _shadowing_ and is not an error:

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

But declaring a _local_ variable with the same name in the _same_ scope _is_ an error:

```
{
  var a = "hi";
  var a = "again"; # Error, "a" is already declared.
}
```

Globals, – defined at the top level – are late bound and it’s not an error to redefine them later.

### Embeding

TODO

## Development

Nox lives on [Github](). To play around with it, sync it down, then:

Just run `make`, `make build` or `make build MODE=release` to build the interpreter in _release_ mode or run `make build MODE=debug` to build it in _debug_ mode.

Once you’ve got it built and running, you’ll be at the main interpreter prompt. Nox is a command-line app. If you run it without any arguments, it drops you into a **REPL**, an interactive session. You can type in chunks of code and it will interpret them immediately. (If you run it with a single argument, it expects that to be a path to a `.nox` script, and it will load and run that script.)

After you’ve done, you can clean up all built files with `make clean`.

## Contributing

Altough Nox is just a side project and I do it for my own fun, **every help is appreciated**. If you experience bugs, misbehavior, want to improve the docs or just have a good idea regarding the direction of the project, please do not hesitate to file an issue or make a pull-request. There are only a few rules for this:

- If you contribute with code, **be consistent with existing code style and logic**.
- For ideas, **everything is acceptable** as long as it is **within reason**.

Bug reports, fixes and corrections to the code or the documentation are always welcome.

# License

It is licenced under the [MIT license][], a short and simple permissive license with conditions only requiring preservation of copyright and license notices. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[bob nystrom]: https://github.com/munificent
[mit license]: https://raw.githubusercontent.com/Aerobird98/clox/master/LICENSE.txt
[github]: https://github.com/Aerobird98/nox
