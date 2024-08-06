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
forStmt        -> "for" expression? blockStmt ( "else" ( forStmt | blockStmt ) )? ;
matchStmt      -> "match" expression? "{" ( expression blockStmt )+ "}" ( "else" ( matchStmt | blockStmt ) )? ;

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

C’s “switch” statement is spelled `match` in Nox. It runs the first case whose value is equal to the condition. Cases evaluate from top to bottom, stopping when one succeeds. No falltrough. The else clause is optional which is similar to the “default” case in C.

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
} else {
    statement;
    statement;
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
} else {
    statement;
    statement;
}
```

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
} else match condition {
  case {
    statement;
    statement;
  }
  case {
    statement;
    statement;
  }
} else match condition {
  case {
    statement;
    statement;
  }
  case {
    statement;
    statement;
} else {
  statement;
  statement;
}
```

```
for condition {
  statement;
  statement;
} else for condition {
  statement;
  statement;
} else for condition {
  statement;
  statement;
} else {
  statement;
  statement;
}
```