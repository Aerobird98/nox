# Nox

Nox is a simple and compact high-level embedable “scripting” language. Written under 3000 lines of clean c code with **NO** external dependencies.

## Documentation

Here’s your very first taste of Nox:

```
# Your first Nox program!
print "Hello, world!";
```

The `#` starts a line comment and the trailing `;` is the statement separator. There are no parentheses around the string because print is a built-in statement, and not a library function.

Nox is dynamically typed and manages memory automagicaly for you. **Variables** can store values of any type, and a single **variable** can even store **values** of different types at different times. If you try to perform an operation on **values** of the wrong type — say, dividing a number by a string — then the error is detected and reported at runtime.

### Values

In Nox’s little universe, the atoms that make up all matter are the built-in **values**. There are only a few:

- **Booleans** – You can’t code without logic and you can’t logic without Boolean values. “true” and “false”, the yin and yang of software.

  There are two Boolean values, obviously, and a literal for each one:

  ```
  true;  # Not false.
  false; # Not *not* false.
  ```

- **Numbers** – Nox only has one kind of number: double-precision floating point. Since floating point numbers can also represent a wide range of integers, that covers a lot of territory, while keeping things simple.

  ```
  1234;  # An integer.
  12.34; # A decimal number.
  ```

- **Strings** – We’ve already seen one string literal above. Like most languages, they are enclosed in double quotes:

  ```
  "A string"; # A string.
  "";         # The empty string.
  "123";      # This is a string, not a number.
  ```

- **Tables** – or dictionaries

- **Nil** – There’s one last built-in value, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it `nil`.

### Expressions

If built-in **values** and their **literals** are atoms, then **expressions** must be the molecules. Most of these will be familiar.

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
314 == "pi"; # false.
```

Values of different types are _never_ equivalent:

```
123 == "123"; # false.
```

The not logical operator, a prefix `!`, returns `false` if its operand is `true`, and vice versa:

```
!true;  # false.
!false; # true.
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

TODO

Nox has both **expressions** and **statements**. Some languages omit the latter. Instead, they treat **declarations** and **control flow** constructs as **expressions** too.

#### Variables

#### Control Flow

#### Functions (and Closures)

### Standard Library

Sadly, Nox ships without a **standard library**.

### Embeding

TODO

## Development

Run `make` or `make MODE=debug` (from a terminal or cmd) to build the interpreter in _debug_ mode or run `make MODE=release` to buid the _release_ version and clean build files with `make clean`.

After building run `nox` (or `./nox`) without arguments to start the interpreter in interactive REPL mode.

## Contributing

TODO

# License

It is licenced under the [MIT license][], a short and simple permissive license with conditions only requiring preservation of copyright and license notices. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[bob nystrom]: https://github.com/munificent
[mit license]: https://raw.githubusercontent.com/Aerobird98/clox/master/LICENSE.txt
