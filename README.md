# Nox

Nox is a simple and compact high-level embedable “scripting” language. Written under 3000 lines of clean c code with **NO** external dependencies.

Its implementation is based on the c version of the _[Lox][]_ language, **Clox**, from the book [Crafting Interpreters][] by [Bob Nystrom][].

# Usage

abc

# Development

abc

# Documentation

Here’s your very first taste of Nox:

```
# Your first Nox program!
print "Hello, world!";
```

## Dynamic typing

Nox is dynamically typed. Variables can store values of any type, and a single variable can even store values of different types at different times. If you try to perform an operation on values of the wrong type — say, dividing a number by a string — then the error is detected and reported at runtime.

## Data types

In Nox’s little universe, the atoms that make up all matter are the built-in data types. There are only a few:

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

- **Nil** – There’s one last built-in value, it represents “no value”. It’s called “null” in many other languages. In Nox we spell it nil.

## Expressions

If built-in data types and their literals are atoms, then expressions must be the molecules. Most of these will be familiar.

### Arithmetic

abc

### Comparison and equality

abc

### Logical operators

abc

### Precedence and grouping

abc

## Statements

Nox has both expressions and statements. Some languages omit the latter. Instead, they treat declarations and control flow constructs as expressions too.

### Variables

abc

### Control Flow

abc

### Functions (and Closures)

abc

## Standard Library

Sadly, Nox ships without a standard library.

## Embeding

abc

# Contributing

abc

# License

It is licenced under the [MIT license][], a short and simple permissive license with conditions only requiring preservation of copyright and license notices. Licensed works, modifications, and larger works may be distributed under different terms and without source code.

[crafting interpreters]: http://www.craftinginterpreters.com
[lox]: http://craftinginterpreters.com/the-lox-language.html
[bob nystrom]: https://github.com/munificent
[mit license]: https://raw.githubusercontent.com/Aerobird98/clox/master/LICENSE.txt
