# Nox

Nox is a simple and compact high-level embedable “scripting” language. Written under 3000 lines of clean c code with **NO** external dependencies.

# Usage

abc

# Documentation

Here’s your very first taste of Nox:

```
# Your first Nox program!
print "Hello, world!";
```

As that `#` line comment and the trailing semicolon imply, Nox’s syntax is started out as a member of the C family with some twists here and there.

## Dynamic typing

Nox is dynamically typed. **Variables** can store values of any type, and a single **variable** can even store **values** of different types at different times. If you try to perform an operation on **values** of the wrong type — say, dividing a number by a string — then the error is detected and reported at runtime.

## Automatic memory managment

Nox uses an algorithm called **“tracing garbage collection”** for automatic memory managment.

## Values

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

## Expressions

If built-in **values** and their **literals** are atoms, then **expressions** must be the molecules. Most of these will be familiar.

### Arithmetic

Lox features the basic arithmetic operators you know and love from C and other languages:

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

All of these operators work on numbers, and it’s an error to pass any other types to them.

### Comparison and equality

We have a few more operators that always return a Boolean result. We can compare numbers (and only numbers) using these operators:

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

### Logical

abc

### Other

The only operator left is the `~` operator which works on strings (and only strings) and concatenates them:

```
"concatenate" ~ "Me";
```

### Precedence and grouping

abc

## Statements

Nox has both **expressions** and **statements**. Some languages omit the latter. Instead, they treat **declarations** and **control flow** constructs as **expressions** too.

### Variables

abc

### Control Flow

abc

### Functions (and Closures)

abc

## Standard Library

Sadly, Nox ships without a **standard library**.

## Embeding

abc

# Development

abc

# Contributing

abc

# License

It is licenced under the [MIT license][], a short and simple permissive license with conditions only requiring preservation of copyright and license notices. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[bob nystrom]: https://github.com/munificent
[mit license]: https://raw.githubusercontent.com/Aerobird98/clox/master/LICENSE.txt
