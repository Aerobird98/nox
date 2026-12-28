// Programs made from the grammar: reads the rules of docs/grammar.md and
// derives random scripts from them, so that every construct the grammar
// allows gets compiled and run, in every combination, with the sanitizers
// watching.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nox.h"

/* The grammar */

typedef enum {
    NODE_TERMINAL,  // "text"
    NODE_RULE,      // a name
    NODE_RANGE,     // "a" ... "z"
    NODE_SEQUENCE,  // a b c
    NODE_CHOICE,    // a | b | c
    NODE_OPTION,    // a?
    NODE_STAR,      // a*
    NODE_PLUS       // a+
} NodeKind;

typedef struct Node {
    NodeKind kind;
    char *text;  // NODE_TERMINAL: the text; NODE_RULE: the name.
    int rule;    // NODE_RULE: the index of the rule.
    char low, high;
    struct Node **children;
    int childCount;
} Node;

typedef struct {
    char *name;
    Node *body;
    bool lexical;  // Its pieces are joined without spaces.
    int cost;      // The fewest levels of rules a derivation needs.
} Rule;

#define MAX_RULES 256
static Rule rules[MAX_RULES];
static int ruleCount = 0;

static void fail(const char *message, const char *detail) {
    fprintf(stderr, "grammar: %s%s\n", message, detail != NULL ? detail : "");
    exit(2);
}

static void *allocate(size_t size) {
    void *memory = calloc(1, size);
    if (memory == NULL) fail("out of memory", NULL);
    return memory;
}

static char *copyText(const char *start, size_t length) {
    char *text = (char *)allocate(length + 1);
    memcpy(text, start, length);
    return text;
}

static Node *newNode(NodeKind kind) {
    Node *node = (Node *)allocate(sizeof(Node));
    node->kind = kind;
    node->rule = -1;
    return node;
}

static void addChild(Node *node, Node *child) {
    node->children = (Node **)realloc(node->children, sizeof(Node *) * (size_t)(node->childCount + 1));
    if (node->children == NULL) fail("out of memory", NULL);
    node->children[node->childCount++] = child;
}

// The tokens of a rule: quoted text, names and the punctuation.
typedef enum { TOKEN_TEXT, TOKEN_NAME, TOKEN_ARROW, TOKEN_BAR, TOKEN_SEMICOLON, TOKEN_LEFT, TOKEN_RIGHT, TOKEN_QUESTION, TOKEN_STAR, TOKEN_PLUS, TOKEN_ELLIPSIS, TOKEN_DESCRIPTION, TOKEN_END } TokenKind;

typedef struct {
    TokenKind kind;
    char *text;
} Token;

static const char *cursor;
static Token token;

static void nextToken(void) {
    while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') cursor++;
    token.text = NULL;
    if (*cursor == '\0') {
        token.kind = TOKEN_END;
    } else if (*cursor == '"') {
        // Text, with \" and \\ for a quote and a backslash.
        const char *start = ++cursor;
        char *text = (char *)allocate(strlen(start) + 1);
        size_t length = 0;
        while (*cursor != '"' && *cursor != '\0') {
            if (*cursor == '\\' && cursor[1] != '\0') cursor++;
            text[length++] = *cursor++;
        }
        if (*cursor != '"') fail("unterminated text in a rule: ", start);
        cursor++;
        token.kind = TOKEN_TEXT;
        token.text = text;
    } else if (*cursor == '<') {
        // A description in words, like <any char except "\"">.
        while (*cursor != '>' && *cursor != '\0') cursor++;
        if (*cursor == '>') cursor++;
        token.kind = TOKEN_DESCRIPTION;
    } else if ((*cursor >= 'a' && *cursor <= 'z') || (*cursor >= 'A' && *cursor <= 'Z') || *cursor == '_') {
        const char *start = cursor;
        while ((*cursor >= 'a' && *cursor <= 'z') || (*cursor >= 'A' && *cursor <= 'Z') || (*cursor >= '0' && *cursor <= '9') || *cursor == '_') cursor++;
        token.kind = TOKEN_NAME;
        token.text = copyText(start, (size_t)(cursor - start));
    } else if (strncmp(cursor, "->", 2) == 0) {
        cursor += 2;
        token.kind = TOKEN_ARROW;
    } else if (strncmp(cursor, "...", 3) == 0) {
        cursor += 3;
        token.kind = TOKEN_ELLIPSIS;
    } else {
        switch (*cursor++) {
            case '|': token.kind = TOKEN_BAR; break;
            case ';': token.kind = TOKEN_SEMICOLON; break;
            case '(': token.kind = TOKEN_LEFT; break;
            case ')': token.kind = TOKEN_RIGHT; break;
            case '?': token.kind = TOKEN_QUESTION; break;
            case '*': token.kind = TOKEN_STAR; break;
            case '+': token.kind = TOKEN_PLUS; break;
            default: {
                char what[2] = {cursor[-1], '\0'};
                fail("unexpected character in a rule: ", what);
            }
        }
    }
}

static Node *parseChoice(void);

static Node *parseItem(void) {
    Node *node;
    if (token.kind == TOKEN_TEXT) {
        node = newNode(NODE_TERMINAL);
        node->text = token.text;
        nextToken();
        if (token.kind == TOKEN_ELLIPSIS) {
            nextToken();
            if (token.kind != TOKEN_TEXT || strlen(node->text) != 1 || strlen(token.text) != 1) fail("a range is two single characters", NULL);
            node->kind = NODE_RANGE;
            node->low = node->text[0];
            node->high = token.text[0];
            free(node->text);
            free(token.text);
            node->text = NULL;
            nextToken();
        }
    } else if (token.kind == TOKEN_NAME) {
        node = newNode(NODE_RULE);
        node->text = token.text;
        nextToken();
    } else if (token.kind == TOKEN_LEFT) {
        nextToken();
        node = parseChoice();
        if (token.kind != TOKEN_RIGHT) fail("expect ')' in a rule", NULL);
        nextToken();
    } else if (token.kind == TOKEN_DESCRIPTION) {
        // Words the generator cannot follow: an empty choice, which only
        // the rules made here (STRING) are allowed to hold.
        node = newNode(NODE_CHOICE);
        nextToken();
    } else {
        fail("expect an item in a rule", NULL);
        return NULL;
    }

    for (;;) {
        NodeKind kind;
        if (token.kind == TOKEN_QUESTION) kind = NODE_OPTION;
        else if (token.kind == TOKEN_STAR) kind = NODE_STAR;
        else if (token.kind == TOKEN_PLUS) kind = NODE_PLUS;
        else break;
        Node *repeat = newNode(kind);
        addChild(repeat, node);
        node = repeat;
        nextToken();
    }
    return node;
}

static Node *parseSequence(void) {
    Node *sequence = newNode(NODE_SEQUENCE);
    while (token.kind == TOKEN_TEXT || token.kind == TOKEN_NAME || token.kind == TOKEN_LEFT || token.kind == TOKEN_DESCRIPTION) {
        addChild(sequence, parseItem());
    }
    return sequence;
}

static Node *parseChoice(void) {
    Node *choice = newNode(NODE_CHOICE);
    addChild(choice, parseSequence());
    while (token.kind == TOKEN_BAR) {
        nextToken();
        addChild(choice, parseSequence());
    }
    return choice;
}

// The rules of one code block of the grammar.
static void parseBlock(const char *text, bool lexical) {
    cursor = text;
    nextToken();
    while (token.kind != TOKEN_END) {
        if (token.kind != TOKEN_NAME) fail("expect the name of a rule", NULL);
        if (ruleCount == MAX_RULES) fail("too many rules", NULL);
        Rule *rule = &rules[ruleCount++];
        rule->name = token.text;
        rule->lexical = lexical;
        nextToken();
        if (token.kind != TOKEN_ARROW) fail("expect '->' after ", rule->name);
        nextToken();
        rule->body = parseChoice();
        if (token.kind != TOKEN_SEMICOLON) fail("expect ';' at the end of ", rule->name);
        nextToken();
    }
}

static int findRule(const char *name) {
    for (int i = 0; i < ruleCount; i++) {
        if (strcmp(rules[i].name, name) == 0) return i;
    }
    return -1;
}

// The rules made here rather than from the grammar.
static bool isMadeHere(const char *name) {
    return strcmp(name, "IDENTIFIER") == 0 || strcmp(name, "STRING") == 0 || strcmp(name, "EOF") == 0;
}

static void resolve(Node *node) {
    if (node->kind == NODE_RULE) {
        node->rule = findRule(node->text);
        if (node->rule < 0 && !isMadeHere(node->text)) fail("the grammar uses a rule it does not define: ", node->text);
    }
    for (int i = 0; i < node->childCount; i++) resolve(node->children[i]);
}

#define COST_NONE 1000000

static int costOf(Node *node) {
    switch (node->kind) {
        case NODE_TERMINAL:
        case NODE_RANGE:
        case NODE_OPTION:
        case NODE_STAR:
            return 0;
        case NODE_RULE:
            return node->rule < 0 ? 1 : rules[node->rule].cost + 1;
        case NODE_PLUS:
            return costOf(node->children[0]);
        case NODE_SEQUENCE: {
            int cost = 0;
            for (int i = 0; i < node->childCount; i++) {
                int child = costOf(node->children[i]);
                if (child > cost) cost = child;
            }
            return cost;
        }
        case NODE_CHOICE: {
            int cost = COST_NONE;
            for (int i = 0; i < node->childCount; i++) {
                int child = costOf(node->children[i]);
                if (child < cost) cost = child;
            }
            return cost;
        }
    }
    return COST_NONE;
}

// Reads the code blocks of the grammar file. The blocks after the
// "Lexical" heading and before the next one are the lexical rules.
static void readGrammar(const char *path) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) fail("cannot read ", path);
    char line[1024];
    char *block = NULL;
    size_t blockLength = 0;
    bool inBlock = false;
    bool lexical = false;
    while (fgets(line, sizeof(line), file) != NULL) {
        if (strncmp(line, "```", 3) == 0) {
            if (inBlock) {
                parseBlock(block != NULL ? block : "", lexical);
                free(block);
                block = NULL;
                blockLength = 0;
            }
            inBlock = !inBlock;
            continue;
        }
        if (inBlock) {
            size_t length = strlen(line);
            block = (char *)realloc(block, blockLength + length + 1);
            if (block == NULL) fail("out of memory", NULL);
            memcpy(block + blockLength, line, length + 1);
            blockLength += length;
        } else if (line[0] == '#') {
            lexical = strstr(line, "Lexical") != NULL;
        }
    }
    fclose(file);
    if (inBlock) fail("unterminated code block in ", path);

    for (int i = 0; i < ruleCount; i++) {
        resolve(rules[i].body);
        rules[i].cost = COST_NONE;
    }
    // The cost of each rule, to a fixed point.
    for (bool changed = true; changed;) {
        changed = false;
        for (int i = 0; i < ruleCount; i++) {
            int cost = costOf(rules[i].body);
            if (cost < rules[i].cost) {
                rules[i].cost = cost;
                changed = true;
            }
        }
    }
    for (int i = 0; i < ruleCount; i++) {
        if (rules[i].cost >= COST_NONE) fail("a rule never ends: ", rules[i].name);
    }
}

/* Making scripts */

static uint64_t randomState = 0x9e3779b97f4a7c15ULL;

static uint32_t randomNext(void) {
    randomState ^= randomState << 13;
    randomState ^= randomState >> 7;
    randomState ^= randomState << 17;
    return (uint32_t)(randomState >> 16);
}

static int randomBelow(int n) {
    return n <= 0 ? 0 : (int)(randomNext() % (uint32_t)n);
}

typedef struct {
    char *text;
    size_t length;
    size_t capacity;
} Buffer;

static Buffer out;
static int maxDepth = 12;
static bool verbose = false;

// Stops a script from growing without end: past this every choice takes
// the shortest way out.
#define MAX_SCRIPT (32 * 1024)

// Metamorphic testing (-m): every script is made twice from the same
// random choices, the second time with changes that must not change what
// it does: `gc.collect();` before each statement and a block around each
// expression or assignment statement. They add no line, so the line of
// every error stays the same. [extra] counts what they added, and every
// choice looks at the length without it.
static bool metamorphic = false;
static bool transforming = false;
static size_t extra = 0;

static size_t scriptLength(void) {
    return out.length - extra;
}

static void append(const char *text, size_t length) {
    if (out.length + length + 1 > out.capacity) {
        out.capacity = (out.length + length + 1) * 2;
        out.text = (char *)realloc(out.text, out.capacity);
        if (out.text == NULL) fail("out of memory", NULL);
    }
    memcpy(out.text + out.length, text, length);
    out.length += length;
    out.text[out.length] = '\0';
}

static void appendText(const char *text) {
    append(text, strlen(text));
}

// Text that only the changed script of a metamorphic test has.
static void appendExtra(const char *text) {
    size_t before = out.length;
    if (out.length > 0 && out.text[out.length - 1] != '\n') appendText(" ");
    appendText(text);
    extra += out.length - before;
}

// A token of the syntactic rules: spaced from the one before, and a line
// of its own after the end of a statement or a block.
static void appendToken(const char *text) {
    if (out.length > 0 && out.text[out.length - 1] != '\n') appendText(" ");
    appendText(text);
    if (strcmp(text, ";") == 0 || strcmp(text, "{") == 0 || strcmp(text, "}") == 0) appendText("\n");
}

static bool endsWith(const char *end) {
    size_t length = strlen(end);
    return out.length >= length && strcmp(out.text + out.length - length, end) == 0;
}

// Some of these are defined by the prelude, the rest are new.
static const char *const names[] = {"a", "b", "f", "l", "m", "o", "C", "x", "y", "z", "item"};

static const char *const prelude =
    "var a = 1; var b = 2.5; var f = fun (p, q) { return p; }; var l = [1, \"two\", 3]; var m = [k = 1, \"s\" = 2];\n"
    "class C { var v = 1; fun get(self) { return self.v; } fun +(self, other) { return self; } }\n"
    "var o = C();\n"
    "var main = fiber(fun () {\n";

// The script runs in a fiber, where it may yield, and in a function, where
// a defer has a block around it.
static const char *const postlude = "\n});\nfor v in main { }\n";

// How many loops are around what is being made, in the function being
// made: `break` and `continue` only go where there is one.
static int loopDepth = 0;

// Whether the identifiers being made are names being declared, and how
// many new names a script has had.
static bool declaring = false;
static int leftSide = 0;  // How many names or targets the statement being made has values for.
static int freshNames = 0;

// Where the last list or map to be written out starts and ends.
static size_t literalStart = 0;
static size_t literalEnd = 0;

// Takes back all but the first [length] bytes, which had [before] of [extra],
// and forgets a list or map that was there: what is made in its place may
// happen to be as long.
static void takeBack(size_t length, size_t before) {
    out.length = length;
    out.text[length] = '\0';
    extra = before;
    if (literalEnd > length) {
        literalStart = literalEnd = 0;
    }
}

// Whether [node], an alternative of a choice, may be taken here.
static bool allowed(Node *node) {
    if (node->kind == NODE_SEQUENCE && node->childCount == 1) node = node->children[0];
    if (node->kind != NODE_RULE) return true;
    if (loopDepth == 0 && (strcmp(node->text, "breakStmt") == 0 || strcmp(node->text, "continueStmt") == 0)) return false;
    return true;
}

static void derive(Node *node, int depth, bool lexical);

static void deriveRule(Node *node, int depth, bool lexical) {
    const char *name = node->text;
    bool shallow = depth >= maxDepth || scriptLength() > MAX_SCRIPT;
    if (strcmp(name, "IDENTIFIER") == 0) {
        // Names being declared are mostly new ones, so that a declaration
        // of several is seldom refused for naming one twice.
        char fresh[16];
        const char *identifier = names[randomBelow(sizeof(names) / sizeof(names[0]))];
        if (declaring && randomBelow(4) != 0) {
            snprintf(fresh, sizeof(fresh), "v%d", ++freshNames);
            identifier = fresh;
        }
        if (lexical) appendText(identifier);
        else appendToken(identifier);
        return;
    }
    if (strcmp(name, "binding") == 0 || strcmp(name, "targets") == 0) {
        bool outer = declaring;
        int before = leftSide;  // (A target may have statements in it, in a function.)
        declaring = strcmp(name, "binding") == 0;
        derive(rules[node->rule].body, depth + 1, lexical);
        declaring = outer;
        leftSide = before + 1;
        return;
    }
    if (strcmp(name, "names") == 0) {
        leftSide = 0;
    }
    if (strcmp(name, "values") == 0) {
        // One for each, which the grammar leaves to the compiler to say.
        int expression = findRule("expression");
        int count = leftSide;
        for (int i = 0; i < count && expression >= 0; i++) {
            if (i > 0) appendToken(",");
            derive(rules[expression].body, depth + 1, false);
        }
        return;
    }
    if (strcmp(name, "EOF") == 0) {
        return;
    }
    if (strcmp(name, "STRING") == 0 && !lexical && (endsWith(" is") || endsWith(" not"))) {
        // As the grammar says in words: here only a TYPE is a string.
        appendToken("C");
        return;
    }
    if (strcmp(name, "STRING") == 0) {
        // Text, and now and then an interpolation with a format.
        static const char *const words[] = {"", "x", "two words", "%%", "\\n", "\\u{263A}"};
        if (!lexical && out.length > 0 && out.text[out.length - 1] != '\n') appendText(" ");
        appendText("\"");
        appendText(words[randomBelow(sizeof(words) / sizeof(words[0]))]);
        if (!shallow && randomBelow(3) == 0) {
            int expression = findRule("expression");
            appendText("%(");
            if (expression >= 0) derive(rules[expression].body, depth + 1, false);
            if (randomBelow(3) == 0) appendText(randomBelow(2) ? ":5" : ":-8.2");
            appendText(")");
        }
        appendText("\"");
        return;
    }

    Rule *rule = &rules[node->rule];
    if (transforming && strcmp(name, "statement") == 0) {
        appendExtra("gc.collect();");
    }
    if (strcmp(name, "forStmt") == 0 || strcmp(name, "forExpr") == 0) {
        loopDepth++;
        derive(rule->body, depth + 1, lexical);
        loopDepth--;
        return;
    }
    if (strcmp(name, "exprStmt") == 0 || strcmp(name, "assignStmt") == 0) {
        // As the grammar says in words: these never start with `if`, `match`
        // or `for`. Made again until they do not.
        size_t start = out.length;
        size_t startExtra = extra;
        for (int tries = 0; tries < 8; tries++) {
            takeBack(start, startExtra);
            if (transforming) appendExtra("{");
            leftSide = 0;
            size_t made = out.length;
            derive(rule->body, depth + 1, lexical);
            const char *first = out.text + made;
            while (*first == ' ' || *first == '\n') first++;
            if (strncmp(first, "for ", 4) != 0 && strncmp(first, "if ", 3) != 0 && strncmp(first, "match ", 6) != 0) {
                if (transforming) appendExtra("}");
                return;
            }
        }
        takeBack(start, startExtra);
        appendToken("nil");
        appendToken(";");
        return;
    }
    if (strcmp(name, "list") == 0 || strcmp(name, "map") == 0) {
        size_t start = out.length;
        derive(rule->body, depth + 1, lexical);
        literalStart = start;
        literalEnd = out.length;
        return;
    }
    if (strcmp(name, "equality") == 0 || strcmp(name, "comparison") == 0) {
        // As the grammar says in words: a list or map written out is not
        // compared. One on the left ends the expression, and one on the
        // right of an `==` is taken back together with it.
        Node *parts = rule->body;
        while (parts->childCount == 1) parts = parts->children[0];
        size_t start = out.length;
        derive(parts->children[0], depth + 1, lexical);
        if (literalStart == start && literalEnd == out.length) return;
        size_t operator = out.length;
        size_t startExtra = extra;
        derive(parts->children[1], depth + 1, lexical);
        if (name[0] == 'e' && literalStart > operator && literalStart <= operator + 3 && literalEnd == out.length) {
            takeBack(operator, startExtra);
        }
        return;
    }
    if (strcmp(name, "body") == 0) {
        int outer = loopDepth;
        loopDepth = 0;
        derive(rule->body, depth + 1, lexical);
        loopDepth = outer;
        return;
    }
    if (rule->lexical && !lexical) {
        // A whole token: spaced as one, its pieces joined.
        if (out.length > 0 && out.text[out.length - 1] != '\n') appendText(" ");
        derive(rule->body, depth + 1, true);
        return;
    }
    derive(rule->body, depth + 1, lexical);
}

static void derive(Node *node, int depth, bool lexical) {
    bool shallow = depth >= maxDepth || scriptLength() > MAX_SCRIPT;
    switch (node->kind) {
        case NODE_TERMINAL: {
            if (lexical) appendText(node->text);
            else appendToken(node->text);
            break;
        }
        case NODE_RANGE: {
            char c = (char)(node->low + randomBelow(node->high - node->low + 1));
            char text[2] = {c, '\0'};
            if (lexical) appendText(text);
            else appendToken(text);
            break;
        }
        case NODE_RULE: {
            deriveRule(node, depth, lexical);
            break;
        }
        case NODE_SEQUENCE: {
            for (int i = 0; i < node->childCount; i++) derive(node->children[i], depth, lexical);
            break;
        }
        case NODE_CHOICE: {
            if (node->childCount == 0) break;
            int pick = -1;
            if (shallow) {
                // The cheapest way, one of them if several are.
                int best = COST_NONE, ties = 0;
                for (int i = 0; i < node->childCount; i++) {
                    if (!allowed(node->children[i])) continue;
                    int cost = costOf(node->children[i]);
                    if (cost < best) {
                        best = cost;
                        pick = i;
                        ties = 1;
                    } else if (cost == best && randomBelow(++ties) == 0) {
                        pick = i;
                    }
                }
            } else {
                int choices = 0;
                for (int i = 0; i < node->childCount; i++) {
                    if (allowed(node->children[i]) && randomBelow(++choices) == 0) pick = i;
                }
            }
            if (pick >= 0) derive(node->children[pick], depth, lexical);
            break;
        }
        case NODE_OPTION: {
            if (!shallow && randomBelow(2) == 0) derive(node->children[0], depth, lexical);
            break;
        }
        case NODE_STAR:
        case NODE_PLUS: {
            int count = node->kind == NODE_PLUS ? 1 : 0;
            // More of them near the top: the statements of the script.
            if (!shallow) {
                int most = depth < 2 ? 12 : 4;
                while (count < most && randomBelow(depth < 2 ? 8 : 2) != 0) count++;
            }
            for (int i = 0; i < count; i++) derive(node->children[0], depth, lexical);
            break;
        }
    }
}

/* Running them */

// Syntax errors for what the grammar does not try to say: names, places
// and limits. Any other one is a disagreement.
static const char *const expectedErrors[] = {
    "is already declared",
    "cannot be declared again",
    "Cannot ",
    "Too many",
    "Too much",
    "'init' needs a parameter",
    "An operator takes",
    "Operator '-' takes",
    "An operator can only be declared in a class",
    "; write '",
    "Number literal is too long",
    "Invalid Unicode code point",
    "can be at most",
    "can ask for at most",
};

static char firstError[512];
static int errorLine = 0;

static void discardOutput(NoxVM *vm, const char *text) {
    (void)vm;
    (void)text;
}

static void keepError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    (void)chunk;
    if (type == NOX_ERROR_SYNTAX && firstError[0] == '\0') {
        snprintf(firstError, sizeof(firstError), "%s", message);
        errorLine = line;
    }
}

static bool isExpected(const char *message) {
    for (size_t i = 0; i < sizeof(expectedErrors) / sizeof(expectedErrors[0]); i++) {
        if (strstr(message, expectedErrors[i]) != NULL) return true;
    }
    return false;
}

typedef struct {
    long compiled, refused, ran;
} Counts;

// Compiles and runs [source]. Returns false on a syntax error the grammar
// does not explain.
static bool run(const char *source, Counts *counts) {
    FILE *last = fopen("grammar-last.nox", "wb");
    if (last != NULL) {
        fputs(source, last);
        fclose(last);
    }

    NoxConfig config;
    nox_init_config(&config);
    config.write = discardOutput;
    config.error = keepError;
    config.maxHeap = 8 * 1024 * 1024;
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) return true;
    nox_open_libs(vm);
    nox_set_step_limit(vm, 20000);

    firstError[0] = '\0';
    bool agreed = true;
    if (nox_load(vm, "grammar", source) == NOX_OK) {
        counts->compiled++;
        if (nox_call(vm, 0) == NOX_OK) counts->ran++;
    } else if (isExpected(firstError)) {
        counts->refused++;
        if (verbose) fprintf(stderr, "refused: %s\n", firstError);
    } else {
        agreed = false;
    }
    nox_free(vm);
    return agreed;
}

/* Metamorphic testing */

// What a script wrote and the errors it met, with the place an error was
// read from left out: "(local 'x' is a string)" may be "(left operand is
// a string)" when the instructions before it differ. Only the type stays.
static Buffer captured;
static bool limited;
static bool limitedToCompile;

static void captureText(const char *text) {
    size_t length = strlen(text);
    if (captured.length + length + 1 > captured.capacity) {
        captured.capacity = (captured.length + length + 1) * 2;
        captured.text = (char *)realloc(captured.text, captured.capacity);
        if (captured.text == NULL) fail("out of memory", NULL);
    }
    memcpy(captured.text + captured.length, text, length + 1);
    captured.length += length;
}

static void captureOutput(NoxVM *vm, const char *text) {
    (void)vm;
    captureText(text);
}

// Errors that come from a limit: the changed script does more work and
// needs more room, so it may meet one where the other does not.
static const char *const limits[] = {
    "Out of memory", "Stack overflow", "Too many", "Too much", "too large", "Step limit reached",
};

static bool syntaxSeen;

static void captureError(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    (void)chunk;
    // After the first syntax error the parser finds its way on through
    // the braces, which the changes add: only the first one is the same.
    if (type == NOX_ERROR_SYNTAX) {
        if (syntaxSeen) return;
        syntaxSeen = true;
    }
    char text[64];
    snprintf(text, sizeof(text), "\n!%s %d ", type == NOX_ERROR_SYNTAX ? "syntax" : type == NOX_ERROR_RUNTIME ? "error" : "trace", line);
    captureText(text);
    for (const char *c = message; *c != '\0'; c++) {
        const char *close = *c == '(' ? strchr(c, ')') : NULL;
        const char *is = close != NULL ? strstr(c, " is ") : NULL;
        if (is != NULL && is < close) {
            c = is + 3;
            captureText("(");
            continue;
        }
        char one[2] = {*c, '\0'};
        captureText(one);
    }
    captureText("\n");
    for (size_t i = 0; i < sizeof(limits) / sizeof(limits[0]); i++) {
        if (strstr(message, limits[i]) != NULL) {
            limited = true;
            if (type == NOX_ERROR_SYNTAX) limitedToCompile = true;
        }
    }
}

typedef struct {
    char *text;
    bool limited;
    bool refused;  // by a limit of the compiler
} Outcome;

static Outcome runCaptured(const char *source) {
    captured.length = 0;
    captureText("");
    limited = false;
    limitedToCompile = false;
    syntaxSeen = false;

    NoxConfig config;
    nox_init_config(&config);
    config.write = captureOutput;
    config.error = captureError;
    config.maxHeap = 8 * 1024 * 1024;
    NoxVM *vm = nox_new(&config);
    if (vm != NULL) {
        nox_open_libs(vm);
        nox_set_step_limit(vm, 20000);
        if (nox_load(vm, "grammar", source) == NOX_OK) nox_call(vm, 0);
        nox_free(vm);
    }
    Outcome outcome = {copyText(captured.text, captured.length), limited, limitedToCompile};
    return outcome;
}

// Whether two outcomes agree: the same, or, after a limit stopped one of
// them, the same up to the error of either.
static bool sameOutcome(Outcome plain, Outcome changed) {
    if (plain.refused || changed.refused) return true;
    if (!plain.limited && !changed.limited) return strcmp(plain.text, changed.text) == 0;
    const char *a = plain.text, *b = changed.text;
    for (;;) {
        const char *endA = strchr(a, '\n'), *endB = strchr(b, '\n');
        if (a[0] == '!' || b[0] == '!') return true;
        if (endA == NULL || endB == NULL) {
            // The last line of one may be cut short by the limit.
            size_t lengthA = endA != NULL ? (size_t)(endA - a) : strlen(a);
            size_t lengthB = endB != NULL ? (size_t)(endB - b) : strlen(b);
            size_t shorter = lengthA < lengthB ? lengthA : lengthB;
            return memcmp(a, b, shorter) == 0;
        }
        if (endA - a != endB - b || memcmp(a, b, (size_t)(endA - a)) != 0) {
            // A line the limit cut short is a prefix of the other one.
            size_t lengthA = (size_t)(endA - a), lengthB = (size_t)(endB - b);
            size_t shorter = lengthA < lengthB ? lengthA : lengthB;
            if (memcmp(a, b, shorter) != 0) return false;
            const char *nextA = endA + 1, *nextB = endB + 1;
            return lengthA < lengthB ? nextA[0] == '!' : nextB[0] == '!';
        }
        a = endA + 1;
        b = endB + 1;
    }
}

// Makes a script from the random state [state], plain or changed.
static void makeScript(uint64_t state, Node *script, bool changed) {
    randomState = state;
    transforming = changed;
    extra = 0;
    out.length = 0;
    literalStart = literalEnd = 0;
    if (metamorphic) appendText("import gc; ");
    appendText(prelude);
    loopDepth = 0;
    freshNames = 0;
    derive(script, 0, false);
    appendText(postlude);
    // What the script left in the names of the prelude is compared too.
    if (metamorphic) appendText("print(a, b, f, l, m, o, C);\n");
    transforming = false;
}

// It checks two things:
//
// - The grammar and the compiler agree. A script made from the grammar
//   may still be refused for what the grammar does not say (a name
//   declared twice, `break` outside a loop, too many of something), and
//   those errors are expected; any other syntax error means that
//   docs/grammar.md allows what the compiler does not, and the script and
//   the error are printed.
// - Nothing a valid script does breaks Nox: it runs under the same limits
//   as the fuzz target (fuzz/fuzz.c).
//
//     grammar-nox [-n COUNT] [-s SEED] [-d DEPTH] [-m] [-p] [-o FOLDER] [-v] GRAMMAR
//
// -n how many scripts (default 1000), -s which ones, -d how deep the
// derivations go before they take the shortest way out (default 12), -p
// prints the scripts instead of running them and -o writes them to files
// in FOLDER (for the differential tests), -v names each expected
// error. -m runs each script twice, plain and with changes that must not
// change what it does (metamorphic testing), and compares what they write. A script that breaks Nox is left in grammar-last.nox, the first
// one the compiler refuses against the grammar in grammar-fail.nox.
//
// IDENTIFIER, STRING and EOF are made here, not from their rules:
// identifiers come from a few names (some of which a prelude defines, so
// that scripts get further than their first variable), and strings hold a
// few words and interpolations.
int main(int argc, char **argv) {
    long count = 1000;
    bool print = false;
    const char *folder = NULL;
    int first = 1;
    while (first < argc && argv[first][0] == '-') {
        if (strcmp(argv[first], "-v") == 0) {
            verbose = true;
            first++;
            continue;
        }
        if (strcmp(argv[first], "-m") == 0) {
            metamorphic = true;
            first++;
            continue;
        }
        if (strcmp(argv[first], "-p") == 0) {
            print = true;
            first++;
            continue;
        }
        if (first + 1 >= argc) break;
        if (strcmp(argv[first], "-o") == 0) {
            folder = argv[first + 1];
        } else if (strcmp(argv[first], "-n") == 0) {
            count = strtol(argv[first + 1], NULL, 10);
        } else if (strcmp(argv[first], "-s") == 0) {
            randomState ^= (uint64_t)strtol(argv[first + 1], NULL, 10) * 0x2545f4914f6cdd1dULL;
        } else if (strcmp(argv[first], "-d") == 0) {
            maxDepth = (int)strtol(argv[first + 1], NULL, 10);
        } else {
            break;
        }
        first += 2;
    }
    if (first + 1 != argc) {
        fprintf(stderr, "Usage: %s [-n COUNT] [-s SEED] [-d DEPTH] [-m] [-p] [-o FOLDER] [-v] GRAMMAR\n", argv[0]);
        return 64;
    }

    readGrammar(argv[first]);
    int script = findRule("script");
    if (script < 0) fail("the grammar has no rule 'script'", NULL);

    // read() must not wait for a keyboard.
    if (freopen("/dev/null", "r", stdin) == NULL) fclose(stdin);

    Counts counts = {0, 0, 0};
    long disagreements = 0;
    long differences = 0, compared = 0, compiled = 0;
    for (long i = 0; i < count; i++) {
        uint64_t state = randomState;
        makeScript(state, rules[script].body, false);
        if (metamorphic) {
            uint64_t next = randomState;
            char *plainText = copyText(out.text, out.length);
            makeScript(state, rules[script].body, true);
            if (randomState != next) fail("the changed script took other choices", NULL);
            if (print) {
                printf("// Script %ld\n%s\n// Changed\n%s\n", i + 1, plainText, out.text);
                free(plainText);
                continue;
            }
            Outcome plain = runCaptured(plainText);
            Outcome changed = runCaptured(out.text);
            if (!plain.refused && !changed.refused) compared++;
            if (!syntaxSeen) compiled++;
            if (!sameOutcome(plain, changed)) {
                differences++;
                if (differences == 1) {
                    FILE *file = fopen("grammar-fail.nox", "wb");
                    if (file != NULL) {
                        fprintf(file, "%s\n// Changed:\n%s", plainText, out.text);
                        fclose(file);
                    }
                }
                if (differences <= 3) {
                    fprintf(stderr, "A change that must not matter did:\n%s\n--- writes:\n%s\n--- changed:\n%s\n--- writes:\n%s\n\n", plainText, plain.text, out.text, changed.text);
                }
            }
            free(plainText);
            free(plain.text);
            free(changed.text);
            continue;
        }
        if (print) {
            printf("// Script %ld\n%s\n", i + 1, out.text);
            continue;
        }
        if (folder != NULL) {
            char path[4096];
            snprintf(path, sizeof(path), "%s/%05ld.nox", folder, i + 1);
            FILE *file = fopen(path, "wb");
            if (file == NULL) fail("cannot write ", path);
            fputs(out.text, file);
            fclose(file);
            continue;
        }
        if (!run(out.text, &counts)) {
            disagreements++;
            if (verbose) fprintf(stderr, "against: %s\n", firstError);
            if (disagreements == 1) {
                FILE *file = fopen("grammar-fail.nox", "wb");
                if (file != NULL) {
                    fputs(out.text, file);
                    fclose(file);
                }
            }
            if (disagreements <= 5) {
                fprintf(stderr, "The grammar allows this script, but the compiler says \"%s\" on line %d:\n%s\n\n", firstError, errorLine, out.text);
            }
        }
    }
    free(out.text);
    free(captured.text);
    if (metamorphic) {
        if (print) return 0;
        printf("Metamorphic: %ld scripts, %ld compared (%ld compiled), %ld changed by what must not change them\n", count, compared, compiled,
               differences);
        return differences > 0 ? 1 : 0;
    }
    if (print || folder != NULL) return 0;

    remove("grammar-last.nox");
    printf("Grammar: %ld scripts, %ld compiled (%ld ran to the end), %ld refused for what the grammar does not say, %ld refused against it\n",
           count, counts.compiled, counts.ran, counts.refused, disagreements);
    return disagreements > 0 ? 1 : 0;
}
