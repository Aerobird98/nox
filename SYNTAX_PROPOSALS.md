We need some kind of concurency... Wren fibers to the rescue!

- **It’s concurrent.** – Lightweight _fibers_ are core to the execution model and let you organize your scripts into a flock of communicating coroutines.

Here is Nox’s entire grammar in all of its glory:

```
DIGIT          -> "0" ... "9" ;
ALPHA          -> "a" ... "z" | "A" ... "Z" | "_" ;
IDENTIFIER     -> ALPHA ( ALPHA | DIGIT )* ;

NUMBER         -> DIGIT+ ( "." DIGIT+ )? ;
BOOLEAN        -> "true" | "false" ;
STRING         -> "\"" <any char except "\"">* "\"" ;
NIL            -> "nil" ;

arguments      -> expression ( "," expression )* ;

primary        -> IDENTIFIER | NUMBER | BOOLEAN | STRING | NIL | "(" expression ")" ;
call           -> primary ( "(" arguments? ")" )* ;
unary          -> ( "!" | "not" | "-" ) unary | call ;
factor         -> unary ( ( "/" | "*" ) unary )* ;
term           -> factor ( ( "-" | "+" | ".." ) factor )* ;
comparison     -> term ( ( ">" | ">=" | "<" | "<=" ) term )* ;
equality       -> comparison ( ( "!=" | "==" ) comparison )* ;
Logical_and    -> equality ( "and" equality )* ;
Logical_or     -> Logical_and ( "or" Logical_and )* ;
assignment     -> IDENTIFIER "=" assignment | Logical_or ;

expression     -> assignment ;

exprStmt       -> expression ";" ;
blockStmt      -> "{" ( statement* )? "}" ;
returnStmt     -> "return" expression? ";" ;
breakStmt      -> "break" ";" ;
continueStmt   -> "continue" ";" ;

ifStmt         -> "if" expression blockStmt ( "else" ( ifStmt | blockStmt ) )? ;
matchStmt      -> "match" expression? "{" ( ( ( expression | "*" ) blockStmt )* )? "}" ;
forStmt        -> "for" expression? blockStmt ;

parameters     -> IDENTIFIER ( "," IDENTIFIER )* ;

varStmt    -> "var" IDENTIFIER ( "=" expression )? ";" ;
funStmt    -> "fun" "(" parameters? ")" blockStmt ;

statement      -> exprStmt | blockStmt | returnStmt | ifStmt | matchStmt | forStmt | funStmt | varStmt ;

script         -> statement* EOF ;
```

The following are all of the reserved keywords:

```
and break continue else false for fun if match nil not or return true var
```

C’s “while” statement is spelled `for` in Nox which is its only looping statement. Unlike C, there are no parentheses surrounding the condtition of `for` statements and the braces `{ }` are always required.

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

Nox’s `if` statements are like its `for` loops; the expression need not be surrounded by parentheses `( )` but the braces `{ }` are required. The `else` clause is optional.

```
if condition
{
    statement;
    statement;
}
else if condition
{
    statement;
    statement;
}
else if condition
{
    statement;
    statement;
}
else
{
    statement;
    statement;
}
```

C’s “switch” statement is spelled `match` in Nox. It runs the first case whose value is equal to the condition. Cases evaluate from top to bottom, stopping when one succeeds or when a “wildcard” star `*` case is reached.

```
match condition {
    case {
        statement;
        statement;
    }
    case {
        statement;
        statement;
    }
    case {
        statement;
        statement;
    }
    case {
        statement;
        statement;
    }
    case {
        statement;
        statement;
    }
    * {
        statement;
        statement;
    }
}
```

A `match` statement without a condition is the same as `match true`. This construct can be a clean way to write long `if`-`else if`-`else` chains.

```
match {
    condition {
        statement;
        statement;
    }
    condition {
        statement;
        statement;
    }
    condition {
        statement;
        statement;
    }
    condition {
        statement;
        statement;
    }
    condition {
        statement;
        statement;
    }
    * {
        statement;
        statement;
    }
}
```

If we add this `match` statement then `if`-`else` becomes unnecessary, removing it reduces language complexity and trades two keywords for one which is nice.

Regarding function arguments, if you pass too many, the extra ones will be ignored. If you don’t pass enough, it will assign `nil` to the missing ones. Although we realy sould return an error when too many is given.

```
fun someFun(a, b, c, d) {}
someFun(1, 2); // Here 'c' and 'd' will be nil.
someFun(1, 2, 3, 4, 5, 6, 7, 8); // All extra arguments will be ignored or sould raise an error.
```

If we take this route, consider Lua’s approach in this or error out when too many arguments are given.

Other syntax Nox should support. Table and array literals, subscript `[ ]`, length `#` field access `.`, modulo `%`, integer division and bitwise (`&`, `|`, `^`, `~`, `<<` or `>>`) operators. We also need to allow for a few basic escape sequences in string literals like `\\`, `\"`, `\n`, `\t` and `\0`. Also consider adding the `continue` and `break` keywords as well. I think these are the absolute minimum a language should support (in addition to the standard library of course (`print` and `scan`)).

```
// The curly braces `{ }` syntax will probably conflict with block syntax in cases when we want to make a table trough its literal (is it a block or a table literal? The compiler won’t know...). The solution is to use brackets `[ ]` for arrays and tables as well.
var someTbl = [
    a = "a",
    b = "b",
    c = "c",
]
//or
var someTbl = [
    a: "a",
    b: "b",
    c: "c",
]

print(someTbl); // [ a = a, b = b, c = c ]

print(someTbl.a); // a
print(someTbl.b); // b
print(someTbl.c); // c

someTbl.a = someFun;
someTbl.b = "string";
someTbl.c = 123;

print(someTbl.a); // someFun
print(someTbl.b); // string
print(someTbl.c); // 123

someTbl.a(1, 2, 3, 4);

var someTbl = [
    ["a"] = "a",
    ["b"] = "b",
    ["c"] = "c",
]

print(someTbl["a"]); // a
print(someTbl["b"]); // b
print(someTbl["c"]); // c

someTbl["a"] = someFun;
someTbl["b"] = "string";
someTbl["c"] = 123;

print(someTbl["a"]); // someFun
print(someTbl["b"]); // string
print(someTbl["c"]); // 123

someTbl["a"](1, 2, 3, 4);

var a = "a";
var b = "b";
var c = "c";

var someTbl = [
    [a] = "a",
    [b] = "b",
    [c] = "c",
]

print(someTbl[a]); // a
print(someTbl[b]); // b
print(someTbl[c]); // c

someTbl[a] = someFun;
someTbl[b] = "string";
someTbl[c] = 123;

print(someTbl[a]); // someFun
print(someTbl[b]); // string
print(someTbl[c]); // 123

someTbl[a](1, 2, 3, 4);

fun a() {}
fun b() {}
fun c() {}

var someTbl = [
    a = a,
    b = b,
    c = c,
]

var someTbl = [
    a() {},
    b() {},
    c() {},
]

var someTbl = [
    ["a"]() {},
    ["b"]() {},
    ["c"]() {},
]

var someTbl = [
    [a]() {},
    [b]() {},
    [c]() {},
]

var someString = "abc";

print(someString); // abc

print(someString[0]);  // a
print(someString[1]);  // b
print(someString[2]);  // c
print(someString[-1]); // c
print(someString[-2]); // b
print(someString[-3]); // a

someString[0] = c;
someString[1] = b;
someString[2] = a;

print(someString[0]);  // c
print(someString[1]);  // b
print(someString[2]);  // a
print(someString[-1]); // a
print(someString[-2]); // b
print(someString[-3]); // c

print("abc"[0]);  // a
print("abc"[1]);  // b
print("abc"[2]);  // c
print("abc"[-1]); // c
print("abc"[-2]); // b
print("abc"[-3]); // a


var someArray = ["a", "b", "c"];

print(someArray); // [ a, b, c ]

print(someArray[0]);  // a
print(someArray[1]);  // b
print(someArray[2]);  // c
print(someArray[-1]); // c
print(someArray[-2]); // b
print(someArray[-3]); // a

someArray[0] = c;
someArray[1] = b;
someArray[2] = a;

print(someArray[0]);  // c
print(someArray[1]);  // b
print(someArray[2]);  // a
print(someArray[-1]); // a
print(someArray[-2]); // b
print(someArray[-3]); // c


#"abc";                        // 3
#[ "a", "b", "c" ];            // 3
#[ a = "a", b = "b", c = "c" ] // 3
```
