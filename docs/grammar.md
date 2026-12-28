# Grammar

Here is Nox’s entire grammar in all of its glory.

## Helpers

In order to keep the rules a little cleaner, some of the grammar is split out into a few reused helper rules presented here.

A _binding_ is where a _value_ gets its name. Brackets take a list apart, one name for each of its elements:

```
binding        -> IDENTIFIER | "[" IDENTIFIER ( "," IDENTIFIER )* "]" ;
```

An _argument_ is a _value_ you pass to a function when you call it. A _parameter_ is a variable that holds the _value_ of the _argument_ inside the body of the function:

```
parameters     -> ( binding ( "," binding )* ( "," default )* | default ( "," default )* ) ","? ;
default        -> binding "=" expression ;
arguments      -> argument ( "," argument )* ","? ;
argument       -> ".."? expression ;
```

The _body_ of a function is a series of *statement*s in braces, or a single _expression_ without a semicolon, whose _value_ it returns:

```
body           -> "{" ( bodyValue | statement* ) "}" ;
bodyValue      -> expression ;
```

## Lexical

The lexical grammar is regular and used by the lexer to lex characters into tokens:

```
DIGIT          -> "0" ... "9" ;
ALPHA          -> "a" ... "z" | "A" ... "Z" | "_" ;
IDENTIFIER     -> ALPHA ( ALPHA | DIGIT )* ;
KEYWORD        -> "and" | "break" | "class" | "continue" | "def" | "defer" | "else" | "false" | "for" | "fun" | "if" | "import" | "in" | "is" | "match" | "nil" | "not" | "or" | "return" | "true" | "try" | "var" | "yield" ;
NAME           -> IDENTIFIER | KEYWORD ;

STRING         -> "\"" ( <any char except "\""> | "%(" expression ( ":" FORMAT )? ")" )* "\"" ;
FORMAT         -> "-"? DIGIT* ( "." DIGIT+ )? ;
TYPE           -> "\"" ( "nil" | "bool" | "number" | "string" | "list" | "map" | "range" | "function" | "fiber" | "error" | "userdata" | "class" | "object" | "module" ) "\"" ;
NUMBER         -> DIGITS ( "." DIGITS )? ( ( "e" | "E" ) ( "+" | "-" )? DIGITS )?
                | "0" ( "x" | "X" ) HEX ( "_"? HEX )*
                | "0" ( "b" | "B" ) BIT ( "_"? BIT )* ;
DIGITS         -> DIGIT ( "_"? DIGIT )* ;
HEX            -> DIGIT | "a" ... "f" | "A" ... "F" ;
BIT            -> "0" | "1" ;
BOOLEAN        -> "true" | "false" ;
NIL            -> "nil" ;
```

## Syntactic

The syntactic grammar is context-free and used by the parser to parse the linear-sequence of tokens into tight stack-based bytecode.

*Expression*s produce *value*s and come in the form of unary and binary operators with different levels of precedence. To make that explicit in the grammar, each has its own separate rule:

```
primary        -> IDENTIFIER | NUMBER | BOOLEAN | STRING | NIL | function | list | map | ifExpr | matchExpr | forExpr | "(" expression ")" ;
ifExpr         -> "if" expression branch ( "else" ( ifExpr | branch ) )? ;
matchExpr      -> "match" expression? "{" ( expression ( "," expression )* branch )+ "}" ( "else" ( matchExpr | branch ) )? ;
branch         -> "{" expression "}" ;
forExpr        -> "for" elements branch ;
elements       -> ( IDENTIFIER "," )? binding "in" Logical_or ( "if" expression )? ;
list           -> "[" ( expression ( "," expression )* ","? )? "]" ;
map            -> "[" "=" ( namedEntry ( "," namedEntry )* ","? )? "]" | "[" mapEntry ( "," mapEntry )* ","? "]" ;
namedEntry     -> IDENTIFIER | mapEntry ;
mapEntry       -> ( NAME | expression ) "=" expression ;
function       -> "fun" "(" parameters? ")" body ;
call           -> primary ( "(" arguments? ")" | "[" expression "]" | "[" expression? ":" expression? "]" | "." NAME | "->" NAME "(" arguments? ")" )* ;
power          -> call ( "**" unary )? ;
unary          -> ( "not" | "!" | "-"  | "#" | "~" ) unary | power ;
factor         -> unary ( ( "/" | "*" | "%" | "\\" ) unary )* ;
term           -> factor ( ( "-" | "+" | ".." ) factor )* ;
shift          -> term ( ( "<<" | ">>" ) term )* ;
Bitwise_and    -> shift ( "&" shift )* ;
Bitwise_xor    -> Bitwise_and ( "^" Bitwise_and )* ;
Bitwise_or     -> Bitwise_xor ( "|" Bitwise_xor )* ;
comparison     -> Bitwise_or ( ( ( ">" | ">=" | "<" | "<=" ) Bitwise_or )+
               | "is" "not"? ( TYPE | Bitwise_or ) | "not"? "in" Bitwise_or )? ;
equality       -> comparison ( ( "!=" | "==" ) comparison )? ;
Logical_and    -> equality ( ( "and" | "&&" ) equality )* ;
Logical_or     -> Logical_and ( ( "or" | "||" ) Logical_and )* ;

expression     -> "yield" Logical_or? | Logical_or ;
```

The _value_ a for expression collects never starts with an `if` that has no `else`: what filters stands before the brace. And no comparison follows the _value_ of a `not` or `!`: `not (a == b)` and `(not a) == b` say which of the two is meant.

A _string_ right after `is` is always a TYPE, with nothing joined to it.

A _list_ or _map_ written out is no operand of `==` and `!=`, does not stand on the left of `in`, and is not what a `match` compares its subject with: a new one equals no other.

Regular *statement*s produce side effects, but don’t introduce bindings:

```
blockStmt      -> "{" ( statement* )? "}" ;
exprStmt       -> expression ";" ;
assignStmt     -> ( target compound expression | targets ( "," targets )* "=" values ) ";" ;
targets        -> target | "[" target ( "," target )* "]" ;
compound       -> "+=" | "-=" | "*=" | "/=" | "%=" | "\\=" | "**=" | "..=" | "&=" | "|=" | "^=" | "<<=" | ">>=" ;
target         -> call "[" expression "]" | call "." NAME | IDENTIFIER ;
returnStmt     -> "return" expression? ";" ;
breakStmt      -> "break" ";" ;
continueStmt   -> "continue" ";" ;
```

An _expression_ _statement_ or the first target of an _assignment_ never starts with `if`, `match` or `for`: there those words start the _statement_ of the same name. Put the _expression_ in parentheses to use it as a _statement_: `(if ready { a } else { b })();`.

Branching and looping constructs are *statement*s that _decide_ whether or not to do; or how many times to loop something:

```
ifStmt         -> "if" expression blockStmt ( "else" ( ifStmt | blockStmt ) )? ;
forStmt        -> "for" ( expression | elements )? blockStmt
                  ( "else" ( forStmt | blockStmt ) )? ;
importStmt     -> "import" IDENTIFIER ( "." IDENTIFIER )* ( "as" IDENTIFIER )? ";" ;
tryStmt        -> "try" blockStmt "else" IDENTIFIER? blockStmt ;
deferStmt      -> "defer" blockStmt ;
matchStmt      -> "match" expression? "{" matchCase+ "}" ( "else" ( matchStmt | blockStmt ) )? ;
matchCase      -> expression ( "," expression )* blockStmt ;
```

Declarations are *statement*s whose side effects bind new identifiers:

```
varStmt        -> "var" ( names "=" values | IDENTIFIER ( "," IDENTIFIER )* ) ";" ;
defStmt        -> "def" names "=" values ";" ;
names          -> binding ( "," binding )* ;
values         -> expression ( "," expression )* ;
funStmt        -> "fun" IDENTIFIER "(" parameters? ")" body ;
classStmt      -> "class" IDENTIFIER "{" ( fieldDecl | methodDecl )* "}"
                | "class" IDENTIFIER "is" IDENTIFIER ( "." IDENTIFIER )? "{" ( fieldDecl | inherited | methodDecl )* "}" ;
fieldDecl      -> "var" NAME ( "=" expression | ( "," NAME )* ) ";" ;
inherited      -> NAME "=" expression ";" ;
methodDecl     -> "fun" ( NAME | OPERATOR ) "(" parameters? ")" body ;
OPERATOR       -> "+" | "-" | "*" | "/" | "==" | "<" | "<=" ;
```

A script is simply a series of *statement*s:

```
statement      -> exprStmt | assignStmt | blockStmt | returnStmt | breakStmt | continueStmt
               | ifStmt | forStmt | matchStmt | tryStmt | deferStmt | importStmt | varStmt | defStmt | funStmt | classStmt ;

script         -> statement* EOF ;
```
