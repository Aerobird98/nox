#ifndef nox_ahead_h
#define nox_ahead_h

#include "common.h"
#include "lexer.h"

/* Looking ahead in the source. The compiler makes one pass, and at a few
   places what stands further on decides what it does here. These read the
   tokens with a copy of the lexer, so nothing is consumed. */

// A look over the source from a token on: for what stands outside any brackets.
typedef struct {
    Lexer lexer;       // Just past the token.
    Token token;
    TokenType before;  // The type of the token before it.
    int depth;         // How many brackets are open after the token.
} Skim;

// A look from [token], which came after one of type [before], with [lexer]
// just past it.
Skim noxSkimFrom(Lexer lexer, Token token, TokenType before);

// Takes in the token the look is at. An expression with blocks is passed
// over first, since its commas are its own: `f(for k, v in m { v })` has one
// argument. False at the end: at a bracket that closes one opened
// before the look (the depth is then below 0), at a semicolon outside any
// (inside, it belongs to a function body) or where the source ends.
bool noxSkim(Skim *ahead);

// Goes on to the next token.
void noxSkimOn(Skim *ahead);

// Whether the look is at a token of that type outside any brackets.
bool noxSkimAt(Skim *ahead, TokenType type);

// How many arguments (or parameters) the brackets opened by [open] hold,
// with [lexer] just past it; -1 if [open] is no `(`, they do not close or
// one is a list to spread.
// How many of the parameters have a default value (`name = value`) goes
// to [defaults], if it is given.
int noxArgumentsAhead(Token open, Lexer lexer, int *defaults);

// Whether an `else` stands at the end of the block that comes up, after the
// condition [lexer] is at the start of (`if a { } else if b { }` has none).
bool noxElseAhead(Lexer lexer);

// Whether a loop goes through something, from the [token] after its `for` on,
// with [lexer] just past it: `name in`, `name, name in`, `[name, name] in`.
// If not, it goes on while a condition holds.
bool noxGoesThrough(Lexer lexer, Token token);

// Whether the first block of the `if`, `match` or `for` that is [token] holds
// a value (`{ x * 2 }`) and not statements. Only then can it be a value at
// all, so a function whose whole body it is returns it:
// `fun (x) { if x < 0 { -x } else { x } }`.
bool noxBranchesHoldValues(Lexer lexer, Token token);

#endif
