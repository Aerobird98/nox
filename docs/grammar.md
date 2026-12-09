# Grammar

Here is Nox’s entire grammar in all of its glory.

## Helpers

In order to keep the rules a little cleaner, some of the grammar is split out into a few reused helper rules presented here.

An _argument_ is a _value_ you pass to a function when you call it. A _parameter_ is a variable that holds the _value_ of the _argument_ inside the body of the function:

```
parameters     -> IDENTIFIER ( "," IDENTIFIER )* ","? ;
arguments      -> expression ( "," expression )* ","? ;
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
NUMBER         -> DIGITS ( "." DIGITS )? ( ( "e" | "E" ) ( "+" | "-" )? DIGITS )?
                | "0" ( "x" | "X" ) HEX ( "_"? HEX )*
                | "0" ( "b" | "B" ) BIT ( "_"? BIT )* ;
DIGITS         -> DIGIT ( "_"? DIGIT )* ;
BOOLEAN        -> "true" | "false" ;
NIL            -> "nil" ;
```

## Syntactic

The syntactic grammar is context-free and used by the parser to parse the linear-sequence of tokens into tight stack-based bytecode.

*Expression*s produce *value*s and come in the form of unary and binary operators with different levels of precedence. To make that explicit in the grammar, each has its own separate rule:

```
primary        -> IDENTIFIER | NUMBER | BOOLEAN | STRING | NIL | function | list | map | ifExpr | matchExpr | forExpr | "(" expression ")" ;
ifExpr         -> "if" expression branch "else" ( ifExpr | branch ) ;
matchExpr      -> "match" expression? "{" ( expression ( "," expression )* branch )+ "}" "else" ( matchExpr | branch ) ;
branch         -> "{" expression "}" ;
forExpr        -> "for" ( IDENTIFIER ( "," IDENTIFIER )? "in" expression | expression )? "{" collect "}" ;
collect        -> "if" expression "{" collect "}" ( "else" ( "{" collect "}" | collect ) )? | "break" | expression ;
list           -> "[" ( Logical_or ( "," Logical_or )* ","? )? "]" ;
map            -> "[" "=" "]" | "[" mapEntry ( "," mapEntry )* ","? "]" ;
mapEntry       -> ( NAME | Logical_or ) "=" Logical_or ;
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
comparison     -> Bitwise_or ( ( ">" | ">=" | "<" | "<=" | "is" | "is" "not" | "in" | "not" "in" ) Bitwise_or )* ;
equality       -> comparison ( ( "!=" | "==" ) comparison )* ;
Logical_and    -> equality ( ( "and" | "&&" ) equality )* ;
Logical_or     -> Logical_and ( ( "or" | "||" ) Logical_and )* ;
assignment     -> ( call "[" expression "]" | call "." NAME | IDENTIFIER ) ( "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "\\=" | "**=" | "..=" | "&=" | "|=" | "^=" | "<<=" | ">>=" ) assignment
                | "yield" Logical_or? | Logical_or ;

expression     -> assignment ;
```

Regular *statement*s produce side effects, but don’t introduce bindings:

```
blockStmt      -> "{" ( statement* )? "}" ;
exprStmt       -> expression ";" ;
assignStmt     -> target ( "," target )+ "=" values ";" ;
target         -> call "[" expression "]" | call "." NAME | IDENTIFIER ;
returnStmt     -> "return" ( expression ( "," expression )* )? ";" ;
breakStmt      -> "break" ";" ;
continueStmt   -> "continue" ";" ;
```

Branching and looping constructs are *statement*s that _decide_ whether or not to do; or how many times to loop something:

```
ifStmt         -> "if" expression blockStmt ( "else" ( ifStmt | blockStmt ) )? ;
forStmt        -> "for" ( expression | IDENTIFIER ( "," IDENTIFIER )? "in" expression )? blockStmt
                  ( "else" ( forStmt | blockStmt ) )? ;
importStmt     -> "import" IDENTIFIER ( "." IDENTIFIER )* ( "as" IDENTIFIER )? ";" ;
tryStmt        -> "try" blockStmt "else" IDENTIFIER? blockStmt ;
deferStmt      -> "defer" blockStmt ;
matchStmt      -> "match" expression? "{" matchCase+ "}" ( "else" ( matchStmt | blockStmt ) )? ;
matchCase      -> expression ( "," expression )* blockStmt ;
```

Declarations are *statement*s whose side effects bind new identifiers:

```
varStmt        -> "var" names ( "=" values )? ";" ;
defStmt        -> "def" names "=" values ";" ;
names          -> IDENTIFIER ( "," IDENTIFIER )* ;
values         -> expression ( "," expression )* ;
funStmt        -> "fun" IDENTIFIER "(" parameters? ")" body ;
classStmt      -> "class" IDENTIFIER ( "is" call )? "{" ( fieldDecl | methodDecl )* "}" ;
fieldDecl      -> "var" NAME ( "=" expression | ( "," NAME )* ) ";" ;
methodDecl     -> "fun" ( NAME | OPERATOR ) "(" parameters? ")" body ;
OPERATOR       -> "+" | "-" | "*" | "/" | "==" | "<" | "<=" ;
```

A script is simply a series of *statement*s:

```
statement      -> exprStmt | assignStmt | blockStmt | returnStmt | breakStmt | continueStmt
               | ifStmt | forStmt | matchStmt | tryStmt | deferStmt | importStmt | varStmt | defStmt | funStmt | classStmt ;

script         -> statement* EOF ;
```
