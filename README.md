# Nox

Nox is a simple and compact high-level embedable “scripting” language. Written in clean c with **NO** external dependencies.

## Documentation

Here’s your very first taste of Nox:

```
# Your first Nox program!
print "Hello, world!";
```

The `#` starts a line comment and the trailing `;` is the statement separator. There are no parentheses around the string because print is a built-in statement, and not a library function.

Nox is dynamically typed and manages memory automagicaly for you. **Variable**s can store values of any type, and a single variable can even store **value**s of different types at different times. If you try to perform an operation on values of the wrong type — say, dividing a number by a string — then the error is detected and reported at runtime.

### Values

In Nox’s little universe, the atoms that make up all matter are the built-in **values**. There are only a few:

- **Booleans** – You can’t code without logic and you can’t logic without Boolean values. “true” and “false”, the yin and yang of software. There are two Boolean values, obviously, and a literal for each one:

  ```
  true;  # Not false.
  false; # Not *not* false.
  ```

- **Numbers** – Nox only has one kind of number: double-precision floating point. Since floating point numbers can also represent a wide range of integers, that covers a lot of territory, while keeping things simple. There are two literals for numbers:

  ```
  1234;  # An integer.
  12.34; # A decimal number.
  ```

- **Strings** – We’ve already seen one string literal above. Like most languages, they are enclosed in double quotes (no escape sequences, simple ascii encoding):

  ```
  "A string"; # A string.
  "";         # The empty string.
  "123";      # This is a string, not a number.
  ```

- **Collections** – Todo

  TODO

- **Nil** – There’s one last built-in value, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

### Expressions

If built-in **value**s and their **literal**s are atoms, then **expression**s must be the molecules. Most of these will be familiar.

Nox features the basic arithmetic operators you know and love from C and other languages:

```
add + me;
subtract - me;
multiply * me;
divide / me;
```

The subexpressions on either side of the operator are **operands**. Because there are two of them, these are called **binary** operators. (It has nothing to do with the ones-and-zeroes use of “binary”.) Because the operator is fixed in the middle of the operands, these are also called **infix** operators as opposed to **prefix** operators where the operator comes before and **postfix** where it follows the operand.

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

All of these operators have the same precedence and associativity that you’d expect coming from C. In cases where the precedence isn’t what you want, you can use `()` to group stuff:

```
(12 + 12) / 2;
```

### Statements

Nox has both **expression**s and **statement**s. Some languages omit the latter. Instead, they treat **declaration**s and **control flow** constructs as expressions too. Where an expression’s main job is to produce a value, a statement’s job is to produce an effect.

You’ve seen a couple of kinds of statements already. The first one was:

```
print "Hello, world!";
```

A `print` statement evaluates a single expression and displays the result to the user. You’ve also seen some statements like:

```
"some expression";
```

An expression followed by a semicolon (`;`) promotes the expression to _statement-hood_. This is called, an **expression statement**.

If you want to pack a series of statements where a single one is expected, you can wrap them up in a block:

```
{
  print "One statement.";
  print "Two statements.";
}
```

You declare variables using `var` statements. If you omit the initializer, the variable’s value defaults to `nil`:

```
var imAVariable = "here is my value";
var iAmNil;
```

Once declared, you can, naturally, access and assign a variable using its name:

```
var breakfast = "bagels";
print breakfast; # "bagels".
breakfast = "beignets";
print breakfast; # "beignets".
```

It’s hard to write useful programs if you can’t skip some code, or execute some more than once. That means control flow.

An `if` statement executes one of two statements based on some condition:

```
if condition: {
  print "yes";
} else {
  print "no";
}
```

A `while` loop executes the body repeatedly as long as the condition expression evaluates to `true`:

```
var a = 1;
while a < 10: {
  print a;
  a = a + 1;
}
```

A function call expression looks the same as it does in C:

```
makeBreakfast(bacon, eggs, toast);
```

You can also call a function without passing anything to it:

```
makeBreakfast();
```

The parentheses are mandatory in this case. If you leave them off, it doesn’t _call_ the function, it just refers to it. Functions are _first class_ in Nox, which just means they are real values that you can get a reference to, store in variables, pass around, etc.

A language isn’t very fun if you can’t define your own functions. In Nox, you do that with `fun`:

```
fun printSum(a, b) {
  print a + b;
}

# The above is just syntactic sugar for this:
var printSum = fun(a, b) {
  print a + b;
};
```

The body of a function is always a block. Inside it, you can return a value using a `return` statement:

```
fun returnSum(a, b) {
  return a + b;
}
```

If execution reaches the end of the block without hitting a `return`, it implicitly returns `nil`.

### Embeding

TODO

## Development

Run `make build` or `make build MODE=debug` to build the interpreter in _debug_ mode or run `make build MODE=release` to build in _release_ mode. If you want you can clean build files with `make clean`.

Once you've got it built and running, you'll be at the main interpreter prompt. Nox is a command-line app. If you run it without any arguments, it drops you into a **REPL**, an interactive session. You can type in chunks of code and it will interpret them immediately. (If you run it with a single argument, it expects that to be a path to a `.nox` script, and it will load and run that script.)

## Contributing

Altough Nox is just a side project and I do it for my own fun, **every help is appreciated**. If you experience bugs, misbehavior or just have a good idea regarding the direction of the project, please do not hesitate to file an issue or make a pull-request. There is only one rule for this: If you contribute with code then **please be consistent with existing code style and logic**. For ideas, **everything is acceptable** as long as it is **within reason**. Bug reports and small fixes are always welcome.

# License

It is licenced under the [MIT license][], a short and simple permissive license with conditions only requiring preservation of copyright and license notices. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[bob nystrom]: https://github.com/munificent
[mit license]: https://raw.githubusercontent.com/Aerobird98/clox/master/LICENSE.txt
