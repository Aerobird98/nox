/* nox --lsp: a language server (the Language Server Protocol) for editors.
 *
 * The editor sends the text of the files it has open, as the user types.
 * The server checks the program they belong to with nox_check and sends
 * back where its syntax errors and findings are, so the editor can mark
 * them. Messages are JSON, each after a Content-Length header, on standard
 * input and output; the json module of a VM of the server's own reads and
 * writes them.
 */

#include "lsp.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"
#include "protocol.h"
#include "stdlib_docs.h"

/* Files */

// A file the server knows: open in the editor, or a module read from the
// disk for a check, or one it has shown findings in.
typedef struct {
    char *uri;
    char *path;
    char *text;      // Its text: the editor's while open, the disk's during a check.
    int *lines;      // Where each line of the text starts, once asked; NULL before.
    int lineCount;
    bool open;
    bool marked;     // Findings of it are shown, so new ones (even none) must be sent.
} Document;

// One thing a check found: in which file, where (lines and UTF-16 columns
// from 0, as the protocol counts) and what.
typedef struct {
    int document;
    int severity;  // 1 error, 2 warning.
    int offset, length;  // Bytes.
    int startLine, startCharacter, endLine, endCharacter;
    char *message;
} Finding;

// A name of a checked program (nox_check_names): where it is, and where
// what it stands for is declared. Lines from 0, columns in UTF-16 units.
typedef struct {
    NoxNameKind kind;
    int document;
    int offset, length;  // Bytes.
    int line, start, end;
    int declDocument;  // -1: declared nowhere in a file.
    int declOffset;
    int declLine, declStart, declEnd;
    int module;  // The file of the module an import binds it to, or -1.
    char moduleName[48];  // That module's name, file or not; "" for none.
    bool fixed;  // Its declaration cannot be renamed alone.
    bool alone;  // The key and the value of a map at once, `[= area]`.
    int scopeEnd;  // A local's declaration: the byte where its scope ends; else -1.
    // A declaration: its line and the comment above it (hover), and how it
    // is called when it is a function (`area(w, h)`); else NULL.
    char *label;  // Its text, the file's being gone once checked.
    char *help;
    char *call;
    // The key of a map a module returns, `area = area`: the name its value
    // is, whose help it shows; else -1.
    int value;
} Name;

// A script of the program being checked: the name the check reports it by.
typedef struct {
    char name[300];
    int document;
} Unit;

// What a document says of a name of a module (module "": a base function):
// how it is called (NULL for a name that is not called) and what it does.
typedef struct {
    char *module;
    char *name;
    char *call;
    char *text;
} Help;

typedef enum { EVENT_CHECK } EventType;

#define MAX_EVENTS 8
#define MAX_UNITS 1024

typedef struct {
    NoxVM *vm;  // For JSON, and nothing else.
    Channel channel;  // server->vm's.

    Document *documents;
    int documentCount;
    int documentCapacity;

    Finding *findings;
    int findingCount;
    int findingCapacity;

    Name *names;
    int nameCount;
    int nameCapacity;

    // The program being checked.
    char folder[NOX_PATH_MAX];
    Unit units[MAX_UNITS];
    int unitCount;

    // The modules the application provides (a game engine's screen, say),
    // from the editor (initializationOptions.modules): taken as there,
    // with names unknown.
    char **modules;
    int moduleCount;
    // Folders the application finds modules written in Nox in, after the
    // program's own (its library).
    char **libraries;
    int libraryCount;
    // What the documents say of the names of modules (see readHelp).
    Help *helps;
    int helpCount;
    int helpCapacity;

    EventType events[MAX_EVENTS];
    int eventCount;

    bool shutdown;  // The editor asked for it; exit then ends with 0.
} Server;



static int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// The path of a file: URI, or NULL for another kind of URI.
static char *pathOfUri(const char *uri) {
    if (strncmp(uri, "file://", 7) != 0) {
        return NULL;
    }
    const char *rest = uri + 7;
    char *path = copyText(rest, strlen(rest));
    size_t length = 0;
    for (const char *c = rest; *c != '\0'; c++) {
        if (*c == '%' && hexValue(c[1]) >= 0 && hexValue(c[2]) >= 0) {
            path[length++] = (char)(hexValue(c[1]) * 16 + hexValue(c[2]));
            c += 2;
        } else {
            path[length++] = *c;
        }
    }
    path[length] = '\0';
    // file:///c:/folder is c:/folder on Windows.
    if (path[0] == '/' && isalpha((unsigned char)path[1]) && path[2] == ':') {
        memmove(path, path + 1, length);
    }
    return path;
}

// The file: URI of a path, written the way VS Code writes it.
static char *uriOfPath(const char *path) {
    size_t length = strlen(path);
    char *uri = (char *)malloc(length * 3 + 16);
    if (uri == NULL) {
        exit(70);
    }
    size_t at = (size_t)sprintf(uri, "file://%s", path[1] == ':' ? "/" : "");
    for (const char *c = path; *c != '\0'; c++) {
        unsigned char byte = (unsigned char)*c;
        if (isalnum(byte) || strchr("-._~/", byte) != NULL) {
            uri[at++] = (char)byte;
        } else if (byte == '\\') {
            uri[at++] = '/';
        } else {
            at += (size_t)sprintf(uri + at, "%%%02X", byte);
        }
    }
    uri[at] = '\0';
    return uri;
}

// The file at [path], made known if it is not yet.
static int documentAt(Server *server, const char *path) {
    for (int i = 0; i < server->documentCount; i++) {
        if (samePath(server->documents[i].path, path)) {
            return i;
        }
    }
    server->documents = (Document *)grow(server->documents, &server->documentCapacity, server->documentCount, sizeof(Document));
    Document *document = &server->documents[server->documentCount];
    document->path = copyText(path, strlen(path));
    document->uri = uriOfPath(path);
    document->text = NULL;
    document->lines = NULL;
    document->lineCount = 0;
    document->open = false;
    document->marked = false;
    return server->documentCount++;
}

// Gives a file another text (NULL for none), and forgets its lines.
static void replaceText(Document *document, char *text) {
    free(document->text);
    free(document->lines);
    document->text = text;
    document->lines = NULL;
    document->lineCount = 0;
}

// The text of a file: the editor's, or else the disk's (kept until the
// check is over). NULL if there is none.
static const char *textOf(Server *server, int index) {
    Document *document = &server->documents[index];
    if (document->text == NULL && !document->open) {
        replaceText(document, tryReadFile(document->path));
    }
    return document->text;
}

static bool exists(Server *server, const char *path) {
    for (int i = 0; i < server->documentCount; i++) {
        if (server->documents[i].open && samePath(server->documents[i].path, path)) {
            return true;
        }
    }
    FILE *file = fopen(path, "rb");
    if (file != NULL) {
        fclose(file);
    }
    return file != NULL;
}

/* Checking */

// Where a byte offset of the text of [document] is, as the protocol
// counts: lines from 0, and columns in UTF-16 units. The lines are found
// once for a text, as a check asks this for every name in it.
static void positionOf(Document *document, int offset, int *line, int *character) {
    const char *text = document->text;
    if (document->lines == NULL) {
        int capacity = 0;
        document->lineCount = 0;
        for (int i = 0;; i++) {
            if (i == 0 || text[i - 1] == '\n') {
                document->lines = (int *)grow(document->lines, &capacity, document->lineCount, sizeof(int));
                document->lines[document->lineCount++] = i;
            }
            if (text[i] == '\0') {
                break;
            }
        }
    }
    // The last line that starts at or before the offset.
    int low = 0;
    int high = document->lineCount - 1;
    while (low < high) {
        int middle = (low + high + 1) / 2;
        if (document->lines[middle] <= offset) {
            low = middle;
        } else {
            high = middle - 1;
        }
    }
    *line = low;
    *character = 0;
    for (int i = document->lines[low]; i < offset && text[i] != '\0'; i++) {
        unsigned char byte = (unsigned char)text[i];
        if ((byte & 0xC0) != 0x80) {
            // A code point past the 16 bits takes two units.
            *character += byte >= 0xF0 ? 2 : 1;
        }
    }
}

// The byte offset where line [line] (from 0) of [text] starts, and its length.
static int lineAt(const char *text, int line, int *length) {
    int start = 0;
    for (int i = 0; text[i] != '\0' && line > 0; i++) {
        if (text[i] == '\n') {
            line--;
            start = i + 1;
        }
    }
    int end = start;
    while (text[end] != '\0' && text[end] != '\n' && text[end] != '\r') {
        end++;
    }
    *length = end - start;
    return start;
}

static void addFinding(Server *server, int document, int severity, int offset, int length, int line, const char *message) {
    Document *file = &server->documents[document];
    Finding finding;
    finding.document = document;
    finding.severity = severity;
    if (offset < 0) {
        // No place of its own: the whole line.
        offset = lineAt(file->text, line > 0 ? line - 1 : 0, &length);
    }
    finding.offset = offset;
    finding.length = length;
    positionOf(file, offset, &finding.startLine, &finding.startCharacter);
    positionOf(file, offset + length, &finding.endLine, &finding.endCharacter);

    // A module checked as part of two programs is found the same twice.
    for (int i = 0; i < server->findingCount; i++) {
        Finding *other = &server->findings[i];
        if (other->document == document && other->startLine == finding.startLine &&
            other->startCharacter == finding.startCharacter && strcmp(other->message, message) == 0) {
            return;
        }
    }
    finding.message = copyText(message, strlen(message));
    server->findings = (Finding *)grow(server->findings, &server->findingCapacity, server->findingCount, sizeof(Finding));
    server->findings[server->findingCount++] = finding;
}

static int unitNamed(Server *server, const char *name) {
    for (int i = 0; i < server->unitCount; i++) {
        if (strcmp(server->units[i].name, name) == 0) {
            return server->units[i].document;
        }
    }
    return -1;
}

static void addUnit(Server *server, const char *name, int document) {
    if (server->unitCount < MAX_UNITS && unitNamed(server, name) < 0) {
        snprintf(server->units[server->unitCount].name, sizeof(server->units[0].name), "%s", name);
        server->units[server->unitCount].document = document;
        server->unitCount++;
    }
}

// The file of a script the check names, while its text is there; -1 else.
static int checkedDocument(Server *server, const char *chunk) {
    int document = chunk != NULL ? unitNamed(server, chunk) : -1;
    return document >= 0 && server->documents[document].text != NULL ? document : -1;
}

// The error callback of a check: what it reports, kept for its file.
static void onFinding(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    if (type != NOX_ERROR_SYNTAX && type != NOX_ERROR_WARNING) {
        return;
    }
    Server *server = (Server *)nox_get_userdata(vm);
    int document = checkedDocument(server, chunk);
    if (document < 0) {
        return;
    }
    int offset;
    int length;
    nox_error_span(vm, &offset, &length);
    addFinding(server, document, type == NOX_ERROR_SYNTAX ? 1 : 2, offset, length, line, message);
}

static bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

static bool isNameChar(char c) {
    return isalnum((unsigned char)c) || c == '_';
}

// The word that ends right before byte [offset] of [text], blanks passed
// over: its start, and its length (0 for none).
static int wordBefore(const char *text, int offset, int *length) {
    int end = offset;
    while (end > 0 && isBlank(text[end - 1])) {
        end--;
    }
    int start = end;
    while (start > 0 && isNameChar(text[start - 1])) {
        start--;
    }
    *length = end - start;
    return start;
}

static bool isWord(const char *text, int start, int length, const char *word) {
    return length == (int)strlen(word) && strncmp(text + start, word, (size_t)length) == 0;
}

// A copy of [length] bytes of [text] from [start], without the blanks at
// either end.
static char *trimmed(const char *text, int start, int length) {
    while (length > 0 && isspace((unsigned char)text[start])) {
        start++;
        length--;
    }
    while (length > 0 && isspace((unsigned char)text[start + length - 1])) {
        length--;
    }
    return copyText(text + start, (size_t)length);
}

// The help of a declaration: its line, and the `//` comment lines right
// above it, which say what it is (Nox code says so there).
static char *helpOf(Document *document, int line) {
    const char *text = document->text;
    int first = line;
    for (;;) {
        if (first == 0) {
            break;
        }
        int start = document->lines[first - 1];
        while (text[start] == ' ' || text[start] == '\t') {
            start++;
        }
        if (text[start] != '/' || text[start + 1] != '/') {
            break;
        }
        first--;
    }
    size_t size = 32;
    for (int i = first; i <= line; i++) {
        int end = i + 1 < document->lineCount ? document->lines[i + 1] : (int)strlen(text);
        size += (size_t)(end - document->lines[i]) + 2;
    }
    char *help = (char *)malloc(size);
    if (help == NULL) {
        exit(70);
    }
    // ```nox, the line; then the comment as text.
    int length;
    int start = lineAt(text, line, &length);
    char *code = trimmed(text, start, length);
    size_t at = (size_t)sprintf(help, "```nox\n%s\n```", code);
    free(code);
    for (int i = first; i < line; i++) {
        start = lineAt(text, i, &length);
        char *comment = trimmed(text, start, length);
        const char *words = comment + 2;
        words += *words == ' ';
        at += (size_t)sprintf(help + at, "%s%s", i == first ? "\n\n" : "\n", words);
        free(comment);
    }
    return help;
}

// The byte after the argument starting at byte [at] of [text]: at the
// comma or the parenthesis that ends it, past brackets, strings and
// comments; -1 where the text ends first.
static int argumentEnd(const char *text, int at) {
    int depth = 0;
    for (; text[at] != '\0'; at++) {
        char c = text[at];
        if (c == '"') {
            for (at++; text[at] != '\0' && text[at] != '"'; at++) {
                if (text[at] == '\\' && text[at + 1] != '\0') {
                    at++;
                }
            }
            if (text[at] == '\0') {
                return -1;
            }
        } else if (c == '/' && text[at + 1] == '/') {
            while (text[at + 1] != '\0' && text[at + 1] != '\n') {
                at++;
            }
        } else if (c == '(' || c == '[' || c == '{') {
            depth++;
        } else if ((c == ')' || c == ']' || c == '}') && depth > 0) {
            depth--;
        } else if ((c == ',' || c == ')') && depth == 0) {
            return at;
        } else if (c == ';' || c == ')' || c == ']' || c == '}') {
            return -1;
        }
    }
    return -1;
}

// The byte of the parenthesis that closes the one at byte [open] of [text];
// -1 where the text ends first.
static int closingParenthesis(const char *text, int open) {
    int at = open;
    do {
        at = argumentEnd(text, at + 1);
    } while (at >= 0 && text[at] == ',');
    return at;
}

// How the function declared at [offset] for [length] bytes is called: its
// name and the parameters that follow it, `fun area(w, h)` or
// `var area = fun (w, h)`. NULL when no list of parameters follows.
static char *callOf(const char *text, int offset, int length) {
    const char *at = text + offset + length;
    while (*at == ' ' || *at == '\t') {
        at++;
    }
    if (*at == '=') {
        at++;
        while (*at == ' ' || *at == '\t') {
            at++;
        }
        if (strncmp(at, "fun", 3) != 0 || isNameChar(at[3])) {
            return NULL;
        }
        at += 3;
        while (*at == ' ' || *at == '\t') {
            at++;
        }
    }
    if (*at != '(') {
        return NULL;
    }
    int close = closingParenthesis(at, 0);
    const char *newline = strchr(at, '\n');
    if (close < 0 || (newline != NULL && newline < at + close)) {
        return NULL;
    }
    size_t size = (size_t)length + (size_t)close + 2;
    char *call = (char *)malloc(size);
    if (call == NULL) {
        exit(70);
    }
    snprintf(call, size, "%.*s%.*s", length, text + offset, close + 1, at);
    return call;
}

// The declarations of a document, from nox_outline.
typedef struct {
    NoxSymbol *symbols;
    int count;
} Symbols;

static void addSymbol(NoxVM *vm, const NoxSymbol *symbol, int index, void *data) {
    (void)vm;
    Symbols *symbols = (Symbols *)data;
    if (index == symbols->count) {
        NoxSymbol *grown = (NoxSymbol *)realloc(symbols->symbols, sizeof(NoxSymbol) * (size_t)(index + 1));
        if (grown != NULL) {
            symbols->symbols = grown;
            symbols->symbols[symbols->count++] = *symbol;
        }
    }
}

// The class declared at byte [offset] of [text], or the first called what
// stands there; its index, or -1.
static int classAt(const Symbols *symbols, const char *text, int offset, int length) {
    int named = -1;
    for (int i = 0; i < symbols->count; i++) {
        const NoxSymbol *symbol = &symbols->symbols[i];
        if (symbol->kind != NOX_SYMBOL_CLASS) {
            continue;
        }
        if (symbol->offset == offset) {
            return i;
        }
        if (named < 0 && symbol->length == length && strncmp(text + symbol->offset, text + offset, (size_t)length) == 0) {
            named = i;
        }
    }
    return named;
}

// The class that class [index] inherits from; -1: none, or it is one of
// another file ([seen] false).
static int parentClass(const Symbols *symbols, const char *text, int index, bool *seen) {
    int at = symbols->symbols[index].offset + symbols->symbols[index].length;
    while (isBlank(text[at])) {
        at++;
    }
    *seen = true;
    if (strncmp(text + at, "is", 2) != 0 || !isBlank(text[at + 2])) {
        return -1;
    }
    at += 2;
    while (isBlank(text[at])) {
        at++;
    }
    int length = 0;
    while (isNameChar(text[at + length])) {
        length++;
    }
    int parent = text[at + length] == '.' ? -1 : classAt(symbols, text, at, length);
    *seen = parent >= 0;
    return parent;
}

#define MAX_ANCESTORS 16

// How an object of the class declared at [offset] is made, `Vector(x, y)`:
// what its init takes after self, or a value for each field that has no
// initial one, what it inherits first. To free; NULL when a class of another
// file has a say in it.
static char *makingOf(NoxVM *vm, const char *text, int offset, int length) {
    Symbols symbols = {NULL, 0};
    nox_outline(vm, text, addSymbol, &symbols);
    size_t size = 3;
    for (int i = 0; i < symbols.count; i++) {
        size += (size_t)symbols.symbols[i].length + 2;
    }

    int classes[MAX_ANCESTORS];
    int count = 0;
    char *init = NULL;
    bool seen = true;
    for (int at = classAt(&symbols, text, offset, length); at >= 0 && init == NULL; at = parentClass(&symbols, text, at, &seen)) {
        if (count == MAX_ANCESTORS) {
            seen = false;
            break;
        }
        classes[count++] = at;
        for (int i = at + 1; i < symbols.count && init == NULL; i++) {
            const NoxSymbol *member = &symbols.symbols[i];
            if (member->parent == at && member->kind == NOX_SYMBOL_METHOD && member->length == 4 &&
                strncmp(text + member->offset, "init", 4) == 0) {
                init = callOf(text, member->offset, member->length);
            }
        }
    }

    char *call = NULL;
    if (init != NULL) {
        int self = argumentEnd(init, 5);  // Past `init(`.
        self += init[self] == ',';
        while (init[self] == ' ') {
            self++;
        }
        call = (char *)malloc((size_t)length + strlen(init + self) + 2);
        if (call != NULL) {
            sprintf(call, "%.*s(%s", length, text + offset, init + self);
        }
        free(init);
    } else if (seen && count > 0 && (call = (char *)malloc(size)) != NULL) {
        int at = sprintf(call, "%.*s(", length, text + offset);
        int start = at;
        for (int i = count - 1; i >= 0; i--) {
            for (int j = classes[i] + 1; j < symbols.count; j++) {
                const NoxSymbol *member = &symbols.symbols[j];
                int after = member->offset + member->length;
                while (isBlank(text[after])) {
                    after++;
                }
                if (member->parent == classes[i] && member->kind == NOX_SYMBOL_FIELD && text[after] != '=') {
                    at += sprintf(call + at, "%s%.*s", at > start ? ", " : "", member->length, text + member->offset);
                }
            }
        }
        sprintf(call + at, ")");
    }
    free(symbols.symbols);
    return call;
}

// The observer of nox_check_names: each name, kept with its place. The
// check tells every name it compiled and where what it stands for is
// declared. Going to a declaration, finding the uses of a name, renaming
// it, the help on it and completion all answer from that.
static void onName(NoxVM *vm, const NoxName *found, void *data) {
    Server *server = (Server *)data;
    Name name;
    name.document = checkedDocument(server, found->chunk);
    if (name.document < 0) {
        return;
    }
    Document *document = &server->documents[name.document];
    int endLine;
    name.offset = found->offset;
    positionOf(document, found->offset, &name.line, &name.start);
    positionOf(document, found->offset + found->length, &endLine, &name.end);

    name.declDocument = checkedDocument(server, found->declChunk);
    name.declOffset = found->declOffset;
    name.declLine = name.declStart = name.declEnd = 0;
    if (name.declDocument >= 0) {
        Document *declared = &server->documents[name.declDocument];
        positionOf(declared, found->declOffset, &name.declLine, &name.declStart);
        positionOf(declared, found->declOffset + found->declLength, &endLine, &name.declEnd);
    }
    name.module = checkedDocument(server, found->module);
    snprintf(name.moduleName, sizeof(name.moduleName), "%s", found->module != NULL ? found->module : "");
    name.fixed = found->fixed;
    name.alone = found->alone;
    name.kind = found->kind;
    name.length = found->length;
    name.scopeEnd = found->scopeEnd;
    name.label = NULL;
    name.help = NULL;
    name.call = NULL;
    name.value = -1;
    if (name.declDocument == name.document && name.declOffset == name.offset) {
        name.label = copyText(document->text + found->offset, (size_t)found->length);
        name.help = helpOf(document, name.line);
        int length;
        int word = wordBefore(document->text, found->offset, &length);
        name.call = isWord(document->text, word, length, "class") ? makingOf(vm, document->text, found->offset, found->length)
                                                                  : callOf(document->text, found->offset, found->length);
    }

    server->names = (Name *)grow(server->names, &server->nameCapacity, server->nameCount, sizeof(Name));
    server->names[server->nameCount++] = name;
}

static int compareNames(const void *a, const void *b) {
    const Name *x = (const Name *)a;
    const Name *y = (const Name *)b;
    if (x->document != y->document) {
        return x->document < y->document ? -1 : 1;
    }
    if (x->offset != y->offset) {
        return x->offset < y->offset ? -1 : 1;
    }
    return x->kind < y->kind ? -1 : x->kind > y->kind;
}

static void freeName(Name *name) {
    free(name->label);
    free(name->help);
    free(name->call);
}

// The name of [kind] at byte [offset] of [document] (sorted names), or -1.
static int nameNumbered(Server *server, NoxNameKind kind, int document, int offset) {
    Name key;
    memset(&key, 0, sizeof(key));
    key.kind = kind;
    key.document = document;
    key.offset = offset;
    Name *found = (Name *)bsearch(&key, server->names, (size_t)server->nameCount, sizeof(Name), compareNames);
    return found != NULL ? (int)(found - server->names) : -1;
}

// The declaration a name stands for, among the names, or -1.
static int declarationOf(Server *server, int name) {
    Name *found = &server->names[name];
    return found->declDocument >= 0 ? nameNumbered(server, found->kind, found->declDocument, found->declOffset) : -1;
}

// What a name stands for: its declaration, and for a key `area = area` of
// a map a module returns, the name its value is. -1 for none.
static int meaningOf(Server *server, int name) {
    int declaration = declarationOf(server, name);
    if (declaration >= 0 && server->names[declaration].value >= 0) {
        declaration = server->names[declaration].value;
    }
    return declaration;
}

// In file order, each once: a module of two programs is told twice. Then
// the keys `area = area` learn the name their value is. (That of `[= area]`
// is a name of its own at the same place, before the key.)
static void sortNames(Server *server) {
    qsort(server->names, (size_t)server->nameCount, sizeof(Name), compareNames);
    int kept = 0;
    for (int i = 0; i < server->nameCount; i++) {
        if (kept == 0 || compareNames(&server->names[kept - 1], &server->names[i]) != 0) {
            server->names[kept++] = server->names[i];
        } else {
            freeName(&server->names[i]);
        }
    }
    server->nameCount = kept;

    for (int i = 0; i < server->nameCount; i++) {
        Name *key = &server->names[i];
        if (key->kind != NOX_NAME_FIELD || key->help == NULL) {
            continue;
        }
        if (key->alone) {
            int value = nameNumbered(server, NOX_NAME_VARIABLE, key->document, key->offset);
            key->value = value >= 0 ? declarationOf(server, value) : -1;
            continue;
        }
        Name *next = &server->names[i + 1];
        if (i + 1 == server->nameCount || next->document != key->document) {
            continue;
        }
        const char *text = server->documents[key->document].text;
        const char *at = text + key->offset + key->length;
        while (*at == ' ' || *at == '=') {
            at++;
        }
        if (at == text + next->offset && strchr(",]\n ", text[next->offset + next->length]) != NULL) {
            key->value = declarationOf(server, i + 1);
        }
    }
}

// The loader of a check: the editor's text of a module when it is open,
// else the file, found the way the nox command finds it.
// The program's folder first, then the application's libraries.
static bool onLoad(NoxVM *vm, const char *name) {
    Server *server = (Server *)nox_get_userdata(vm);
    for (int i = -1; i < server->libraryCount; i++) {
        char path[NOX_PATH_MAX];
        if (!modulePath(i < 0 ? server->folder : server->libraries[i], name, path, sizeof(path)) || !exists(server, path)) {
            continue;
        }
        int document = documentAt(server, path);
        const char *text = textOf(server, document);
        if (text != NULL) {
            addUnit(server, name, document);
            nox_push_string(vm, text);
            return true;
        }
    }
    return false;
}

static void *plainReallocate(void *memory, size_t size, void *userData) {
    (void)userData;
    if (size == 0) {
        free(memory);
        return NULL;
    }
    return realloc(memory, size);
}

// Checks the program whose main script is the file [root]: a VM of its
// own, with what the nox command gives scripts and the application's
// modules.
static void checkProgram(Server *server, int root) {
    const char *text = textOf(server, root);
    if (text == NULL) {
        return;
    }
    char name[300];
    scriptName(server->documents[root].path, name, sizeof(name));
    folderOf(server->documents[root].path, server->folder, sizeof(server->folder));
    server->unitCount = 0;
    addUnit(server, name, root);

    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = plainReallocate;
    config.error = onFinding;
    config.load = onLoad;
    config.userData = server;
    NoxVM *vm = nox_new(&config);
    if (vm == NULL) {
        return;
    }
    openLibraries(vm);
    for (int i = 0; i < server->moduleCount; i++) {
        // Not a map: the check knows it is there, not what it holds.
        nox_push_bool(vm, true);
        nox_register_module(vm, server->modules[i]);
    }
    nox_check_names(vm, name, text, onName, server);
    nox_free(vm);
}

static bool inProgram(Server *server, int document) {
    for (int i = 0; i < server->unitCount; i++) {
        if (server->units[i].document == document) {
            return true;
        }
    }
    return false;
}

static void publish(Server *server, int document);

// Checks every program an open file belongs to, and shows what was found.
static void checkAll(Server *server) {
    for (int i = 0; i < server->findingCount; i++) {
        free(server->findings[i].message);
    }
    server->findingCount = 0;
    for (int i = 0; i < server->nameCount; i++) {
        freeName(&server->names[i]);
    }
    server->nameCount = 0;

    // Which files were checked, as part of some program. The program of a
    // file is the main.nox of its folder, when there is one, else itself.
    // What is found in any module of it is shown in that module's file
    // too, open or not.
    int count = server->documentCount;
    bool *checked = (bool *)calloc((size_t)count + 1, sizeof(bool));
    int *roots = (int *)calloc((size_t)count + 1, sizeof(int));
    if (checked == NULL || roots == NULL) {
        exit(70);
    }
    int rootCount = 0;
    for (int i = 0; i < count; i++) {
        if (!server->documents[i].open) {
            continue;
        }
        char folder[NOX_PATH_MAX];
        char main[NOX_PATH_MAX];
        folderOf(server->documents[i].path, folder, sizeof(folder));
        int root = modulePath(folder, "main", main, sizeof(main)) && exists(server, main) ? documentAt(server, main) : i;
        bool known = false;
        for (int j = 0; j < rootCount; j++) {
            known = known || roots[j] == root;
        }
        if (!known) {
            roots[rootCount++] = root;
        }
    }
    // A file of no program is a program of its own.
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < rootCount; i++) {
            checkProgram(server, roots[i]);
            for (int j = 0; j < count; j++) {
                checked[j] = checked[j] || inProgram(server, j);
            }
        }
        rootCount = 0;
        for (int i = 0; i < count && pass == 0; i++) {
            if (server->documents[i].open && !checked[i]) {
                roots[rootCount++] = i;
            }
        }
    }
    free(checked);
    free(roots);
    sortNames(server);

    for (int i = 0; i < server->documentCount; i++) {
        publish(server, i);
        if (!server->documents[i].open) {
            replaceText(&server->documents[i], NULL);
        }
    }
}

/* Messages */



// Sends the message whose fields are on top of the stack, with [key] set to
// [value] (JSON text) after them, and pops it. JSON cannot hold a nil in a
// map, and "result": null is what some answers are.
static void sendWith(Server *server, const char *key, const char *value) {
    char *fields = encodeTop(&server->channel);
    size_t length = strlen(fields);
    char *body = (char *)malloc(length + strlen(key) + strlen(value) + 8);
    if (body == NULL) {
        exit(70);
    }
    // {"jsonrpc":"2.0",...} becomes {"jsonrpc":"2.0",...,"key":value}.
    sprintf(body, "%.*s,\"%s\":%s}", (int)length - 1, fields, key, value);
    sendText(body);
    free(body);
    free(fields);
}


// Answers the request with the id at [id] by the value on top of the stack
// (popped), or by an error when [code] is not 0.
static void respond(Server *server, int id, int code, const char *error) {
    NoxVM *vm = server->vm;
    char *result = code == 0 ? encodeTop(&server->channel) : NULL;
    nox_new_map(vm);
    setString(vm, "jsonrpc", "2.0");
    nox_push_value(vm, id);
    nox_set_field(vm, -2, "id");
    if (code == 0) {
        sendWith(server, "result", result);
        free(result);
        return;
    }
    char text[512];
    snprintf(text, sizeof(text), "{\"code\":%d,\"message\":\"%s\"}", code, error);
    sendWith(server, "error", text);
}

static void pushPosition(NoxVM *vm, int line, int character) {
    nox_new_map(vm);
    setNumber(vm, "line", line);
    setNumber(vm, "character", character);
}

// What a finding is, as the check tells it in words: what a quick fix can
// do about it (textDocument/codeAction).
typedef enum {
    FIX_NONE,
    FIX_UNUSED,       // 'x' is never used: rename it _x, or take it away.
    FIX_UNREACHABLE,  // Code after a return: take it away.
    FIX_NAME          // A name nothing declares: the names it may be a typo of.
} Fix;

static bool startsWith(const char *text, const char *start) { return strncmp(text, start, strlen(start)) == 0; }

static Fix fixOf(const Finding *finding) {
    const char *message = finding->message;
    size_t length = strlen(message);
    const char *unused = "' is never used.";
    if (length > strlen(unused) && strcmp(message + length - strlen(unused), unused) == 0) {
        return FIX_UNUSED;
    }
    if (startsWith(message, "Unreachable code")) {
        return FIX_UNREACHABLE;
    }
    if (startsWith(message, "Undefined variable '") || (startsWith(message, "Module '") && strstr(message, "' has no '") != NULL)) {
        return FIX_NAME;
    }
    return FIX_NONE;
}

// A Diagnostic of the protocol. What is never used or never runs is
// marked unnecessary, which an editor shows faded.
static void pushDiagnostic(NoxVM *vm, const Finding *finding) {
    nox_new_map(vm);
    nox_new_map(vm);
    pushPosition(vm, finding->startLine, finding->startCharacter);
    nox_set_field(vm, -2, "start");
    pushPosition(vm, finding->endLine, finding->endCharacter);
    nox_set_field(vm, -2, "end");
    nox_set_field(vm, -2, "range");
    setNumber(vm, "severity", finding->severity);
    setString(vm, "source", "nox");
    setString(vm, "message", finding->message);
    Fix fix = fixOf(finding);
    if (fix == FIX_UNUSED || fix == FIX_UNREACHABLE) {
        nox_new_list(vm);
        nox_push_number(vm, 1);  // DiagnosticTag.Unnecessary
        nox_append(vm, -2);
        nox_set_field(vm, -2, "tags");
    }
}

// Sends what was found in a file, if anything was or was before.
static void publish(Server *server, int document) {
    NoxVM *vm = server->vm;
    Document *file = &server->documents[document];
    int found = 0;
    for (int i = 0; i < server->findingCount; i++) {
        found += server->findings[i].document == document;
    }
    if (found == 0 && !file->marked) {
        return;
    }
    file->marked = found > 0;

    nox_new_map(vm);
    setString(vm, "jsonrpc", "2.0");
    setString(vm, "method", "textDocument/publishDiagnostics");
    nox_new_map(vm);
    setString(vm, "uri", file->uri);
    nox_new_list(vm);
    for (int i = 0; i < server->findingCount; i++) {
        Finding *finding = &server->findings[i];
        if (finding->document != document) {
            continue;
        }
        pushDiagnostic(vm, finding);
        nox_append(vm, -2);
    }
    nox_set_field(vm, -2, "diagnostics");
    nox_set_field(vm, -2, "params");
    char *body = encodeTop(&server->channel);
    sendText(body);
    free(body);
}

/* Events */

// Posts an event for after the message (the Event Queue pattern). A
// handler that changes a file does not check the program itself: it posts
// a check to `events`, which the loop works off once the message is
// handled. Posting what is already waiting does nothing, so a burst of
// changes is checked once (the book's "aggregating").
static void post(Server *server, EventType type) {
    for (int i = 0; i < server->eventCount; i++) {
        if (server->events[i] == type) {
            return;
        }
    }
    if (server->eventCount < MAX_EVENTS) {
        server->events[server->eventCount++] = type;
    }
}

static void processEvents(Server *server) {
    for (int i = 0; i < server->eventCount; i++) {
        switch (server->events[i]) {
            case EVENT_CHECK:
                checkAll(server);
                break;
        }
    }
    server->eventCount = 0;
}

/* Commands */

// What a handler is given: the stack indices of the message's params and
// of its id (nil for a notification). It answers a request itself.
typedef void (*Handler)(Server *server, int params, int id);


/* Help from documents */

// What the documents say of [name] of [module] ("" for a base function).
static Help *helpFor(Server *server, const char *module, const char *name, int length) {
    for (int i = 0; i < server->helpCount; i++) {
        Help *help = &server->helps[i];
        if (strcmp(help->module, module) == 0 && (int)strlen(help->name) == length && strncmp(help->name, name, (size_t)length) == 0) {
            return help;
        }
    }
    return NULL;
}

// Adds what a document says of [name] of [module]; a name told twice (a
// row for each way it is called) has its calls together.
static void addHelp(Server *server, const char *module, const char *name, int length, const char *call, int callLength,
                    const char *text) {
    Help *help = helpFor(server, module, name, length);
    if (help == NULL) {
        server->helps = (Help *)grow(server->helps, &server->helpCapacity, server->helpCount, sizeof(Help));
        help = &server->helps[server->helpCount++];
        help->module = copyText(module, strlen(module));
        help->name = copyText(name, (size_t)length);
        help->call = NULL;
        help->text = copyText(text, strlen(text));
    }
    if (callLength == 0) {
        return;
    }
    size_t had = help->call != NULL ? strlen(help->call) : 0;
    char *calls = (char *)malloc(had + (size_t)callLength + 3);
    if (calls == NULL) {
        exit(70);
    }
    sprintf(calls, "%s%s%.*s", had > 0 ? help->call : "", had > 0 ? ", " : "", callLength, call);
    free(help->call);
    help->call = calls;
}

// The second cell of a row, without its links' targets: [a](b) is a.
static char *cellText(const char *cell, int length) {
    char *text = (char *)malloc((size_t)length + 1);
    if (text == NULL) {
        exit(70);
    }
    int at = 0;
    for (int i = 0; i < length; i++) {
        if (cell[i] == ']' && i + 1 < length && cell[i + 1] == '(') {
            while (i < length && cell[i] != ')') {
                i++;
            }
        } else if (cell[i] != '[') {
            text[at++] = cell[i];
        }
    }
    while (at > 0 && text[at - 1] == ' ') {
        at--;
    }
    text[at] = '\0';
    return text;
}

static bool titleIs(const char *title, int length, const char *text) {
    return (size_t)length == strlen(text) && strncmp(title, text, (size_t)length) == 0;
}

// Reads what a document in markdown says of the names of modules. A table
// row says it: its first cell names one or more in backquotes, as
// `module.name(parameters)`, `name(parameters)` or just `name`, and its
// second says what they are. Without `module.` the name is of the module
// the heading above says: `# The screen module`, `### math`, and
// `## Base functions` for those of no module.
// The documents are docs/stdlib.md, which stdlib_docs.h holds, and those
// the application gives of its own.
static void readHelp(Server *server, const char *document) {
    char module[64] = "";
    bool inModule = false;
    for (const char *line = document; *line != '\0';) {
        const char *end = strchr(line, '\n');
        if (end == NULL) {
            end = line + strlen(line);
        }
        int length = (int)(end - line);
        int level = 0;
        while (level < length && line[level] == '#') {
            level++;
        }
        const char *title = line + level + 1;
        int titleLength = length - level - 1;
        char word[64];
        if (level == 1) {
            inModule = sscanf(title, "The %63[a-z0-9_] module", word) == 1;
            if (inModule) {
                snprintf(module, sizeof(module), "%s", word);
            }
        } else if (level == 2) {
            inModule = titleIs(title, titleLength, "Base functions");
            module[0] = '\0';
        } else if (level == 3 && !(inModule && module[0] == '\0') && sscanf(title, "%63[a-z0-9_]", word) == 1 &&
                   (int)strlen(word) == titleLength) {
            inModule = true;
            snprintf(module, sizeof(module), "%s", word);
        } else if (length > 2 && line[0] == '|' && strncmp(line, "| `", 3) == 0) {
            const char *second = (const char *)memchr(line + 1, '|', (size_t)(length - 1));
            const char *third = second != NULL ? (const char *)memchr(second + 1, '|', (size_t)(end - second - 1)) : NULL;
            if (third != NULL) {
                const char *cell = second + 1;
                while (*cell == ' ') {
                    cell++;
                }
                char *text = cellText(cell, (int)(third - cell));
                // Each name in backquotes in the first cell.
                for (const char *at = line + 1; at < second; at++) {
                    if (*at != '`') {
                        continue;
                    }
                    const char *close = (const char *)memchr(at + 1, '`', (size_t)(second - at - 1));
                    if (close == NULL) {
                        break;
                    }
                    const char *name = at + 1;
                    const char *stop = name;
                    while (stop < close && isNameChar(*stop)) {
                        stop++;
                    }
                    char owner[64];
                    snprintf(owner, sizeof(owner), "%s", module);
                    bool known = inModule;
                    if (stop < close && *stop == '.') {
                        snprintf(owner, sizeof(owner), "%.*s", (int)(stop - name), name);
                        known = true;
                        name = stop + 1;
                        stop = name;
                        while (stop < close && isNameChar(*stop)) {
                            stop++;
                        }
                    }
                    bool called = stop < close && *stop == '(' && close[-1] == ')';
                    if (known && stop > name && (stop == close || called) && !isdigit((unsigned char)*name)) {
                        addHelp(server, owner, name, (int)(stop - name), name, called ? (int)(close - name) : 0, text);
                    }
                    at = close;
                }
                free(text);
            }
        }
        line = *end == '\0' ? end : end + 1;
    }
}

// What a name is to the editor's colours (semanticTokens): the legend's
// types and modifiers, in initialize's order.
enum { TOKEN_NAMESPACE, TOKEN_CLASS, TOKEN_FUNCTION, TOKEN_PARAMETER, TOKEN_VARIABLE, TOKEN_PROPERTY };
enum { MODIFIER_DECLARATION = 1, MODIFIER_READONLY = 2, MODIFIER_DEFAULT_LIBRARY = 4 };

// What the server can do, as initialize answers. (textDocumentSync 1: the
// editor sends the whole text on every change.)
static const char *const ABILITIES =
    "{\"capabilities\":{\"textDocumentSync\":1,"
    "\"definitionProvider\":true,"
    "\"referencesProvider\":true,"
    "\"renameProvider\":{\"prepareProvider\":true},"
    "\"hoverProvider\":true,"
    "\"documentFormattingProvider\":true,"
    "\"documentSymbolProvider\":true,"
    "\"documentHighlightProvider\":true,"
    "\"foldingRangeProvider\":true,"
    "\"workspaceSymbolProvider\":true,"
    "\"inlayHintProvider\":true,"
    "\"documentLinkProvider\":{\"resolveProvider\":false},"
    "\"semanticTokensProvider\":{\"legend\":{"
    "\"tokenTypes\":[\"namespace\",\"class\",\"function\",\"parameter\",\"variable\",\"property\"],"
    "\"tokenModifiers\":[\"declaration\",\"readonly\",\"defaultLibrary\"]},\"full\":true},"
    "\"codeActionProvider\":{\"codeActionKinds\":[\"quickfix\"]},"
    "\"completionProvider\":{\"triggerCharacters\":[\".\"]},"
    "\"signatureHelpProvider\":{\"triggerCharacters\":[\"(\",\",\"]}},"
    "\"serverInfo\":{\"name\":\"nox\",\"version\":\"" NOX_VERSION_STRING "\"}}";

static void initialize(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    // initializationOptions: the modules the application provides, the
    // folders of its modules written in Nox, and the documents of them.
    if (nox_get_field(vm, params, "initializationOptions") == NOX_TYPE_MAP) {
        server->modules = stringsField(vm, -1, "modules", &server->moduleCount);
        server->libraries = stringsField(vm, -1, "libraries", &server->libraryCount);
        int count;
        char **documents = stringsField(vm, -1, "documents", &count);
        for (int i = 0; i < count; i++) {
            char *text = tryReadFile(documents[i]);
            if (text != NULL) {
                readHelp(server, text);
            }
            free(text);
        }
        freeStrings(documents, count);
    }
    nox_set_top(vm, params > id ? params : id);

    decodeMessage(&server->channel, ABILITIES);
    respond(server, id, 0, NULL);
}

static void shutdownServer(Server *server, int params, int id) {
    (void)params;
    server->shutdown = true;
    nox_push_nil(server->vm);
    respond(server, id, 0, NULL);
}

// The file of a textDocument in the params, made known; -1 for none.
static int documentOf(Server *server, int params) {
    NoxVM *vm = server->vm;
    int document = -1;
    if (nox_get_field(vm, params, "textDocument") == NOX_TYPE_MAP) {
        char *uri = stringField(vm, -1, "uri");
        char *path = uri != NULL ? pathOfUri(uri) : NULL;
        if (path != NULL) {
            document = documentAt(server, path);
            // The editor's spelling of it, for what is sent back.
            free(server->documents[document].uri);
            server->documents[document].uri = uri;
            uri = NULL;
        }
        free(path);
        free(uri);
    }
    nox_pop(vm, 1);
    return document;
}

static void setText(Server *server, int document, char *text) {
    if (document < 0 || text == NULL) {
        free(text);
        return;
    }
    replaceText(&server->documents[document], text);
    server->documents[document].open = true;
    post(server, EVENT_CHECK);
}

static void didOpen(Server *server, int params, int id) {
    (void)id;
    int document = documentOf(server, params);
    nox_get_field(server->vm, params, "textDocument");
    setText(server, document, stringField(server->vm, -1, "text"));
    nox_pop(server->vm, 1);
}

static void didChange(Server *server, int params, int id) {
    (void)id;
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    char *text = NULL;
    // The whole text, the last change being the one that counts.
    if (nox_get_field(vm, params, "contentChanges") == NOX_TYPE_LIST && nox_len(vm, -1) > 0) {
        nox_push_number(vm, nox_len(vm, -1) - 1);
        nox_get_index(vm, -2);
        text = stringField(vm, -1, "text");
        nox_pop(vm, 1);
    }
    nox_pop(vm, 1);
    setText(server, document, text);
}

static void didClose(Server *server, int params, int id) {
    (void)id;
    int document = documentOf(server, params);
    if (document >= 0) {
        // From now on the disk's text is the one that counts.
        replaceText(&server->documents[document], NULL);
        server->documents[document].open = false;
        post(server, EVENT_CHECK);
    }
}

// A file saved, open or not, may change what other files find in it.
static void didSave(Server *server, int params, int id) {
    (void)params;
    (void)id;
    post(server, EVENT_CHECK);
}

/* Names: where a name is declared, where it is used, renaming it */

// The position that is the field [name] of the map at [index]; -1 and -1 if
// it has none.
static void readPosition(NoxVM *vm, int index, const char *name, int *line, int *character) {
    *line = -1;
    *character = -1;
    if (nox_get_field(vm, index, name) == NOX_TYPE_MAP) {
        *line = numberField(vm, -1, "line");
        *character = numberField(vm, -1, "character");
    }
    nox_pop(vm, 1);
}

// The first and last line of the range of the params; -1 and -1 if they have
// none.
static void readLines(NoxVM *vm, int params, int *first, int *last) {
    int character;
    *first = -1;
    *last = -1;
    if (nox_get_field(vm, params, "range") == NOX_TYPE_MAP) {
        readPosition(vm, -1, "start", first, &character);
        readPosition(vm, -1, "end", last, &character);
    }
    nox_pop(vm, 1);
}

// The name at the textDocument and position of the params, or -1.
static int nameAt(Server *server, int params) {
    int document = documentOf(server, params);
    int line, character;
    readPosition(server->vm, params, "position", &line, &character);
    for (int i = 0; i < server->nameCount; i++) {
        Name *name = &server->names[i];
        if (name->document == document && name->line == line && name->start <= character && character <= name->end) {
            return i;
        }
    }
    return -1;
}

static bool isDeclaration(Name *name) {
    return name->declDocument == name->document && name->declOffset == name->offset;
}

// Whether two names stand for the same thing, declared in a file.
static bool sameDeclaration(Name *a, Name *b) {
    return a->declDocument >= 0 && a->declDocument == b->declDocument && a->declOffset == b->declOffset;
}

static void pushRange(NoxVM *vm, int line, int start, int end) {
    nox_new_map(vm);
    pushPosition(vm, line, start);
    nox_set_field(vm, -2, "start");
    pushPosition(vm, line, end);
    nox_set_field(vm, -2, "end");
}

static void pushLocation(Server *server, int document, int line, int start, int end) {
    NoxVM *vm = server->vm;
    nox_new_map(vm);
    setString(vm, "uri", server->documents[document].uri);
    pushRange(vm, line, start, end);
    nox_set_field(vm, -2, "range");
}

// textDocument/definition: where the name is declared (for a module's
// `ui.arrange`, its `fun arrange`, not the key the module returns it by);
// for the name of an import (or its path), the module's file.
static void definition(Server *server, int params, int id) {
    int found = nameAt(server, params);
    Name *name = found >= 0 ? &server->names[found] : NULL;
    int meaning = found >= 0 ? meaningOf(server, found) : -1;
    if (name == NULL) {
        nox_push_nil(server->vm);
    } else if (name->module >= 0 && (isDeclaration(name) || name->declDocument < 0)) {
        pushLocation(server, name->module, 0, 0, 0);
    } else if (meaning >= 0) {
        Name *value = &server->names[meaning];
        pushLocation(server, value->document, value->line, value->start, value->end);
    } else if (name->declDocument >= 0) {
        pushLocation(server, name->declDocument, name->declLine, name->declStart, name->declEnd);
    } else {
        nox_push_nil(server->vm);
    }
    respond(server, id, 0, NULL);
}

// textDocument/references: every name that stands for the same thing.
// Pushes a list of every name that stands for the same thing as [found]:
// in every file as locations, or in [document] only as highlights.
static void pushUses(Server *server, int found, bool withDeclaration, int document) {
    NoxVM *vm = server->vm;
    nox_new_list(vm);
    for (int i = 0; i < server->nameCount && found >= 0; i++) {
        Name *name = &server->names[i];
        if (!sameDeclaration(name, &server->names[found]) || (!withDeclaration && isDeclaration(name))) {
            continue;
        }
        if (document < 0) {
            pushLocation(server, name->document, name->line, name->start, name->end);
        } else if (name->document == document) {
            nox_new_map(vm);
            pushRange(vm, name->line, name->start, name->end);
            nox_set_field(vm, -2, "range");
            setNumber(vm, "kind", isDeclaration(name) ? 3 : 2);  // Write, Read.
        } else {
            continue;
        }
        nox_append(vm, -2);
    }
}

static void references(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int found = nameAt(server, params);
    bool withDeclaration = true;
    if (nox_get_field(vm, params, "context") == NOX_TYPE_MAP) {
        withDeclaration = nox_get_field(vm, -1, "includeDeclaration") != NOX_TYPE_BOOL || nox_to_bool(vm, -1);
        nox_pop(vm, 1);
    }
    nox_pop(vm, 1);

    pushUses(server, found, withDeclaration, -1);
    respond(server, id, 0, NULL);
}

// textDocument/documentHighlight: the uses of the name in this document,
// its declaration marked as written.
static void highlights(Server *server, int params, int id) {
    int found = nameAt(server, params);
    pushUses(server, found, true, found >= 0 ? server->names[found].document : -1);
    respond(server, id, 0, NULL);
}

// The name at the position, if it can be renamed: what it stands for is
// declared in a file, by a declaration that is only a name. Else -1, and
// the request is answered with why.
static int renameable(Server *server, int params, int id) {
    int found = nameAt(server, params);
    const char *why = "There is no name here that can be renamed";
    for (int i = 0; i < server->nameCount && found >= 0; i++) {
        Name *name = &server->names[i];
        if (isDeclaration(name) && sameDeclaration(name, &server->names[found])) {
            if (!name->fixed) {
                return found;
            }
            why = "This is the name of the module too: rename it with 'as'";
        }
    }
    respond(server, id, -32803, why);
    return -1;
}

static void prepareRename(Server *server, int params, int id) {
    int found = renameable(server, params, id);
    if (found >= 0) {
        Name *name = &server->names[found];
        pushRange(server->vm, name->line, name->start, name->end);
        respond(server, id, 0, NULL);
    }
}

// Whether [text] is a name a variable can have: the compiler is asked.
static bool isName(Server *server, const char *text) {
    if (!isalpha((unsigned char)text[0]) && text[0] != '_') {
        return false;
    }
    for (const char *c = text; *c != '\0'; c++) {
        if (!isalnum((unsigned char)*c) && *c != '_') {
            return false;
        }
    }
    // Declared, read and assigned: a keyword fails one way or another, and
    // so does a built-in, which cannot be declared again.
    char source[800];
    if ((size_t)snprintf(source, sizeof(source), "var %s; %s = %s;", text, text, text) >= sizeof(source)) {
        return false;
    }
    if (nox_load(server->vm, "name", source) != NOX_OK) {
        return false;
    }
    nox_pop(server->vm, 1);
    return true;
}

// The edits of a WorkspaceEdit's changes (uri -> edits) on top: the list
// of [uri]'s, made when there is none yet.
static void pushEditsOf(NoxVM *vm, const char *uri) {
    if (nox_get_field(vm, -1, uri) != NOX_TYPE_LIST) {
        nox_pop(vm, 1);
        nox_new_list(vm);
        nox_push_value(vm, -1);
        nox_set_field(vm, -3, uri);
    }
}

// A WorkspaceEdit giving every name that stands for the same thing as
// name [found], in every file, the new [text]. A name that is a key and its
// value at once, `[= area]`, stays the other of the two: `[= area = text]`
// or, when it is the key that is renamed, `[= text = area]`.
static void pushRenaming(Server *server, int found, const char *text) {
    NoxVM *vm = server->vm;
    char value[300], key[300];
    snprintf(value, sizeof(value), " = %s", text);
    snprintf(key, sizeof(key), "%s = ", text);
    nox_new_map(vm);  // WorkspaceEdit
    nox_new_map(vm);  // changes: uri -> edits
    for (int i = 0; i < server->nameCount; i++) {
        Name *name = &server->names[i];
        if (!sameDeclaration(name, &server->names[found])) {
            continue;
        }
        int start = name->start, end = name->end;
        const char *newText = text;
        if (name->alone && name->kind == NOX_NAME_FIELD) {
            end = start;
            newText = key;
        } else if (name->alone) {
            start = end;
            newText = value;
        }
        pushEditsOf(vm, server->documents[name->document].uri);
        nox_new_map(vm);
        pushRange(vm, name->line, start, end);
        nox_set_field(vm, -2, "range");
        setString(vm, "newText", newText);
        nox_append(vm, -2);
        nox_pop(vm, 1);
    }
    nox_set_field(vm, -2, "changes");
}

// textDocument/rename: every name that stands for the same thing, in
// every file, gets the new text.
static void renameName(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    char *text = stringField(vm, params, "newName");
    int found = renameable(server, params, id);
    if (found >= 0 && (text == NULL || !isName(server, text))) {
        respond(server, id, -32602, "Not a name a variable can have");
    } else if (found >= 0) {
        pushRenaming(server, found, text);
        respond(server, id, 0, NULL);
    }
    free(text);
}

/* Help: what a name is (hover), what may come next (completion), how a
 * function is called (signature help) */

// The byte offset of a position in an open file, as the protocol counts
// (lines from 0, columns in UTF-16 units); -1 if the file has no text.
static int offsetAt(Document *document, int line, int character) {
    if (document->text == NULL || line < 0) {
        return -1;
    }
    int ignored;
    positionOf(document, 0, &ignored, &ignored);  // Its lines, found.
    if (line >= document->lineCount) {
        return (int)strlen(document->text);
    }
    int offset = document->lines[line];
    const char *text = document->text;
    for (int units = 0; units < character && text[offset] != '\0' && text[offset] != '\n';) {
        unsigned char byte = (unsigned char)text[offset];
        units += byte >= 0xF0 ? 2 : 1;
        offset++;
        while (((unsigned char)text[offset] & 0xC0) == 0x80) {
            offset++;
        }
    }
    return offset;
}

// The open file and byte offset of the textDocument and position of the
// params; false if there is no such text.
static bool cursorOf(Server *server, int params, int *document, int *offset) {
    *document = documentOf(server, params);
    int line, character;
    readPosition(server->vm, params, "position", &line, &character);
    *offset = *document >= 0 ? offsetAt(&server->documents[*document], line, character) : -1;
    return *offset >= 0;
}

// The name whose text holds byte [offset] of [document] (or ends there).
static int nameHolding(Server *server, int document, int offset) {
    for (int i = 0; i < server->nameCount; i++) {
        Name *name = &server->names[i];
        if (name->document == document && name->offset <= offset && offset <= name->offset + name->length) {
            return i;
        }
    }
    return -1;
}

// The declaration whose help a name shows: what it stands for, and for a
// key `area = area`, the name its value is. -1 for none.
static int helpingDeclaration(Server *server, int name) {
    int declaration = meaningOf(server, name);
    return declaration >= 0 && server->names[declaration].help != NULL ? declaration : -1;
}

// The built-in a name is, when the documents say what it is: a base
// function, or a name of a module that is no file (`math.floor`,
// `screen.put`).
static Help *builtInOf(Server *server, int name) {
    Name *found = &server->names[name];
    if (found->declDocument >= 0 || found->kind == NOX_NAME_MODULE) {
        return NULL;
    }
    const char *text = server->documents[found->document].text;
    return helpFor(server, found->kind == NOX_NAME_FIELD ? found->moduleName : "", text + found->offset, found->length);
}

// The help of a built-in, as markdown, to free.
static char *builtInHelp(const Help *help) {
    size_t size = strlen(help->module) + strlen(help->name) + (help->call != NULL ? strlen(help->call) : 0) + strlen(help->text) + 32;
    char *text = (char *)malloc(size);
    if (text == NULL) {
        exit(70);
    }
    snprintf(text, size, "```nox\n%s%s%s\n```\n\n%s", help->module, help->module[0] != '\0' ? "." : "",
             help->call != NULL ? help->call : help->name, help->text);
    return text;
}

static void pushMarkdown(NoxVM *vm, const char *text) {
    nox_new_map(vm);
    setString(vm, "kind", "markdown");
    setString(vm, "value", text);
}

// textDocument/formatting: the whole text, as nox_format writes it; no
// change if it is that already or cannot be read as tokens.
static void formatDocument(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    nox_new_list(vm);
    const char *text = document >= 0 ? server->documents[document].text : NULL;
    if (text != NULL && nox_format(vm, text)) {
        size_t length;
        const char *formatted = nox_to_string(vm, -1, &length);
        if (strlen(text) != length || memcmp(text, formatted, length) != 0) {
            int line, character;
            positionOf(&server->documents[document], (int)strlen(text), &line, &character);
            nox_new_map(vm);
            nox_new_map(vm);
            pushPosition(vm, 0, 0);
            nox_set_field(vm, -2, "start");
            pushPosition(vm, line, character);
            nox_set_field(vm, -2, "end");
            nox_set_field(vm, -2, "range");
            nox_push_value(vm, -2);
            nox_set_field(vm, -2, "newText");
            nox_append(vm, -3);
        }
        nox_pop(vm, 1);
    } else if (text != NULL) {
        nox_pop(vm, 1);  // The message: the findings tell what is wrong.
    }
    respond(server, id, 0, NULL);
}

static void pushSpan(Server *server, int document, int from, int to) {
    NoxVM *vm = server->vm;
    int line, character;
    nox_new_map(vm);
    positionOf(&server->documents[document], from, &line, &character);
    pushPosition(vm, line, character);
    nox_set_field(vm, -2, "start");
    positionOf(&server->documents[document], to, &line, &character);
    pushPosition(vm, line, character);
    nox_set_field(vm, -2, "end");
}

// The protocol's numbers of NOX_SYMBOL_FUNCTION, CLASS, METHOD, FIELD,
// VARIABLE and CONSTANT.
static const int symbolKinds[] = {12, 5, 6, 8, 13, 14};

// A DocumentSymbol for symbol [index], with those in it as its children.
static void pushSymbol(Server *server, int document, const Symbols *symbols, int index) {
    const int *kinds = symbolKinds;
    NoxVM *vm = server->vm;
    const NoxSymbol *symbol = &symbols->symbols[index];
    const char *text = server->documents[document].text;
    nox_new_map(vm);
    nox_push_lstring(vm, text + symbol->offset, (size_t)symbol->length);
    nox_set_field(vm, -2, "name");
    setNumber(vm, "kind", kinds[symbol->kind]);
    pushSpan(server, document, symbol->start, symbol->end);
    nox_set_field(vm, -2, "range");
    pushSpan(server, document, symbol->offset, symbol->offset + symbol->length);
    nox_set_field(vm, -2, "selectionRange");
    nox_new_list(vm);
    for (int i = index + 1; i < symbols->count; i++) {
        if (symbols->symbols[i].parent == index) {
            pushSymbol(server, document, symbols, i);
            nox_append(vm, -2);
        }
    }
    nox_set_field(vm, -2, "children");
}

// textDocument/documentSymbol: the outline of the document, its classes
// holding their members.
static void documentSymbols(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    Symbols symbols = {NULL, 0};
    if (document >= 0 && server->documents[document].text != NULL) {
        nox_outline(vm, server->documents[document].text, addSymbol, &symbols);
    }
    nox_new_list(vm);
    for (int i = 0; i < symbols.count; i++) {
        if (symbols.symbols[i].parent < 0) {
            pushSymbol(server, document, &symbols, i);
            nox_append(vm, -2);
        }
    }
    free(symbols.symbols);
    respond(server, id, 0, NULL);
}

// workspace/symbol: the declarations of every file the server has met
// (those open and the modules they import) whose names hold what was
// typed (any case), for "go to symbol in workspace".
static void workspaceSymbols(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    char *query = stringField(vm, params, "query");
    nox_new_list(vm);
    for (int document = 0; document < server->documentCount; document++) {
        const char *path = server->documents[document].path;
        size_t length = strlen(path);
        if (length < 4 || strcmp(path + length - 4, ".nox") != 0) {
            continue;
        }
        bool loaded = server->documents[document].text == NULL;
        const char *text = textOf(server, document);
        Symbols symbols = {NULL, 0};
        if (text != NULL) {
            nox_outline(vm, text, addSymbol, &symbols);
        }
        for (int i = 0; i < symbols.count; i++) {
            const NoxSymbol *symbol = &symbols.symbols[i];
            bool found = query == NULL || query[0] == '\0';
            for (int at = 0; !found && at + (int)strlen(query) <= symbol->length; at++) {
                found = true;
                for (int j = 0; query[j] != '\0' && found; j++) {
                    found = tolower((unsigned char)text[symbol->offset + at + j]) == tolower((unsigned char)query[j]);
                }
            }
            if (!found) {
                continue;
            }
            nox_new_map(vm);
            nox_push_lstring(vm, text + symbol->offset, (size_t)symbol->length);
            nox_set_field(vm, -2, "name");
            setNumber(vm, "kind", symbolKinds[symbol->kind]);
            if (symbol->parent >= 0) {
                const NoxSymbol *parent = &symbols.symbols[symbol->parent];
                nox_push_lstring(vm, text + parent->offset, (size_t)parent->length);
                nox_set_field(vm, -2, "containerName");
            }
            nox_new_map(vm);
            setString(vm, "uri", server->documents[document].uri);
            pushSpan(server, document, symbol->offset, symbol->offset + symbol->length);
            nox_set_field(vm, -2, "range");
            nox_set_field(vm, -2, "location");
            nox_append(vm, -2);
        }
        free(symbols.symbols);
        if (loaded) {
            replaceText(&server->documents[document], NULL);  // Only an open file keeps its text.
        }
    }
    free(query);
    respond(server, id, 0, NULL);
}

// A FoldingRange from line [start] to line [end], of [kind] (NULL: code).
static void addFold(NoxVM *vm, int start, int end, const char *kind) {
    nox_new_map(vm);
    setNumber(vm, "startLine", start);
    setNumber(vm, "endLine", end);
    if (kind != NULL) {
        setString(vm, "kind", kind);
    }
    nox_append(vm, -2);
}

typedef struct {
    Server *server;
    int document;
} Folding;

// A pair of brackets on lines of their own folds what is between them; the
// line of the closing one stays in sight.
static void addBracketFold(NoxVM *vm, int open, int close, void *data) {
    Folding *folding = (Folding *)data;
    Document *document = &folding->server->documents[folding->document];
    int start, end, character;
    positionOf(document, open, &start, &character);
    positionOf(document, close, &end, &character);
    if (end - 1 > start) {
        addFold(vm, start, end - 1, NULL);
    }
}

// textDocument/foldingRange: brackets over several lines, and runs of
// line comments.
static void foldingRanges(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    nox_new_list(vm);
    const char *text = document >= 0 ? server->documents[document].text : NULL;
    if (text != NULL) {
        Folding folding = {server, document};
        nox_brackets(vm, text, addBracketFold, &folding);
        int run = -1;  // The first line of the comments that run on to here.
        int line = 0;
        for (const char *at = text; *at != '\0'; line++) {
            const char *start = at + strspn(at, " \t");
            bool comment = start[0] == '/' && start[1] == '/';
            if (comment && run < 0) {
                run = line;
            } else if (!comment && run >= 0) {
                if (line - 1 > run) {
                    addFold(vm, run, line - 1, "comment");
                }
                run = -1;
            }
            const char *next = strchr(at, '\n');
            at = next != NULL ? next + 1 : at + strlen(at);
        }
        if (run >= 0 && line - 1 > run) {
            addFold(vm, run, line - 1, "comment");
        }
    }
    respond(server, id, 0, NULL);
}

// textDocument/hover: the declaration's line and the comment above it, or
// what docs/stdlib.md says of a built-in.
static void hover(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document;
    int offset;
    int name = cursorOf(server, params, &document, &offset) ? nameHolding(server, document, offset) : -1;
    int declaration = name >= 0 ? helpingDeclaration(server, name) : -1;
    Help *doc = name >= 0 && declaration < 0 ? builtInOf(server, name) : NULL;
    if (declaration < 0 && doc == NULL) {
        nox_push_nil(vm);
    } else {
        Name *found = &server->names[name];
        nox_new_map(vm);
        char *help = doc != NULL ? builtInHelp(doc) : NULL;
        pushMarkdown(vm, help != NULL ? help : server->names[declaration].help);
        free(help);
        nox_set_field(vm, -2, "contents");
        pushRange(vm, found->line, found->start, found->end);
        nox_set_field(vm, -2, "range");
    }
    respond(server, id, 0, NULL);
}

// The protocol's kinds of completion item.
enum { ITEM_FUNCTION = 3, ITEM_FIELD = 5, ITEM_VARIABLE = 6, ITEM_MODULE = 9 };

// Adds an item to the list on top of the stack, unless one has its label.
static void addItem(NoxVM *vm, const char *label, int length, int kind, const char *detail, const char *help) {
    char text[256];
    snprintf(text, sizeof(text), "%.*s", length, label);
    for (int i = 0; i < nox_len(vm, -1); i++) {
        nox_push_number(vm, i);
        nox_get_index(vm, -2);
        nox_get_field(vm, -1, "label");
        bool same = strcmp(nox_to_string(vm, -1, NULL), text) == 0;
        nox_pop(vm, 2);
        if (same) {
            return;
        }
    }
    nox_new_map(vm);
    setString(vm, "label", text);
    setNumber(vm, "kind", kind);
    if (detail != NULL) {
        setString(vm, "detail", detail);
    }
    if (help != NULL) {
        pushMarkdown(vm, help);
        nox_set_field(vm, -2, "documentation");
    }
    nox_append(vm, -2);
}

// An item for a declaration among the names.
static void addDeclaration(Server *server, int declaration) {
    Name *name = &server->names[declaration];
    int shown = name->value >= 0 ? name->value : declaration;
    Name *value = &server->names[shown];
    int kind = value->call != NULL ? ITEM_FUNCTION : name->kind == NOX_NAME_FIELD ? ITEM_FIELD : name->module >= 0 || name->moduleName[0] != '\0' ? ITEM_MODULE : ITEM_VARIABLE;
    addItem(server->vm, name->label, name->length, kind, value->call, value->help);
}

// The names of a module that is no file: what the documents say of it,
// and what else a built-in module of the VM has.
static void addModuleNames(Server *server, const char *module) {
    NoxVM *vm = server->vm;
    for (int i = 0; i < server->helpCount; i++) {
        Help *help = &server->helps[i];
        if (module[0] != '\0' && strcmp(help->module, module) == 0) {
            char *text = builtInHelp(help);
            addItem(vm, help->name, (int)strlen(help->name), help->call != NULL ? ITEM_FUNCTION : ITEM_FIELD, help->call, text);
            free(text);
        }
    }
    if (module[0] == '\0' || nox_get_module(vm, module) != NOX_TYPE_MAP) {
        nox_pop(vm, 1);
        return;
    }
    nox_push_nil(vm);
    while (nox_next(vm, -2)) {
        nox_pop(vm, 1);  // The value; the key stays for the next step.
        size_t length = 0;
        const char *key = nox_to_string(vm, -1, &length);
        // The list of items is below the module and the key.
        nox_push_value(vm, -3);
        addItem(vm, key != NULL ? key : "", (int)length, ITEM_FIELD, NULL, NULL);
        nox_pop(vm, 1);
    }
    nox_pop(vm, 1);
}

// The names that may stand at byte [start] of [document], with the cursor
// at [offset], added to the list on top: after `name.` of a module, its
// names; else the variables in scope there, the globals of the program and
// the base functions.
static void addNamesAt(Server *server, int document, int start, int offset) {
    NoxVM *vm = server->vm;
    const char *text = server->documents[document].text;
    if (start > 0 && text[start - 1] == '.') {
        int module = nameHolding(server, document, start - 1);
        int declaration = module >= 0 ? declarationOf(server, module) : -1;
        Name *bound = declaration >= 0 ? &server->names[declaration] : module >= 0 ? &server->names[module] : NULL;
        if (bound != NULL && bound->module >= 0) {
            for (int i = 0; i < server->nameCount; i++) {
                Name *key = &server->names[i];
                if (key->document == bound->module && key->kind == NOX_NAME_FIELD && key->help != NULL) {
                    addDeclaration(server, i);
                }
            }
        } else if (bound != NULL) {
            addModuleNames(server, bound->moduleName);
        }
        return;
    }

    for (int i = 0; i < server->nameCount; i++) {
        Name *name = &server->names[i];
        if (name->help == NULL || name->kind != NOX_NAME_VARIABLE) {
            continue;
        }
        bool local = name->document == document && name->offset < start && (name->scopeEnd < 0 || name->scopeEnd >= offset);
        bool global = name->scopeEnd < 0;
        if (local || global) {
            addDeclaration(server, i);
        }
    }
    for (int i = 0; i < server->helpCount; i++) {
        Help *help = &server->helps[i];
        if (help->module[0] == '\0') {
            char *shown = builtInHelp(help);
            addItem(vm, help->name, (int)strlen(help->name), ITEM_FUNCTION, help->call, shown);
            free(shown);
        }
    }
}

// textDocument/completion: the names that may stand where the cursor is;
// the editor picks among them by what was typed.
static void completion(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document;
    int offset;
    nox_new_list(vm);
    if (cursorOf(server, params, &document, &offset)) {
        const char *text = server->documents[document].text;
        int start = offset;
        while (start > 0 && isNameChar(text[start - 1])) {
            start--;
        }
        addNamesAt(server, document, start, offset);
    }
    respond(server, id, 0, NULL);
}

#define MAX_PARAMETERS 32

// How the function a name stands for is called (`area(w, h)`), to free:
// from its declaration ([declaration]) or, for a built-in, its document
// ([doc]); a built-in called more than one way gives its first. NULL when
// it is no function anyone says how to call.
static char *callLabelOf(Server *server, int name, int *declaration, Help **doc) {
    *declaration = helpingDeclaration(server, name);
    *doc = *declaration < 0 ? builtInOf(server, name) : NULL;
    const char *call = *declaration >= 0 ? server->names[*declaration].call : *doc != NULL ? (*doc)->call : NULL;
    const char *open = call != NULL ? strchr(call, '(') : NULL;
    if (open == NULL) {
        return NULL;
    }
    int end = closingParenthesis(call, (int)(open - call));
    return copyText(call, end >= 0 ? (size_t)(end + 1) : strlen(call));
}

// Where each parameter of a call label is in it, [starts[i], ends[i]);
// returns how many (at most MAX_PARAMETERS).
static int parametersOf(const char *label, int *starts, int *ends) {
    int count = 0;
    int end = (int)(strchr(label, '(') - label);
    while (label[end] != ')' && count < MAX_PARAMETERS) {
        int start = end + 1;
        end = argumentEnd(label, start);
        if (end < 0) {
            break;
        }
        while (start < end && label[start] == ' ') {
            start++;
        }
        if (start < end) {
            starts[count] = start;
            ends[count++] = end;
        }
    }
    return count;
}

// textDocument/signatureHelp: inside the parentheses of a call, how the
// function is called, with the parameter the cursor is at.
static void signatureHelp(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document;
    int offset;
    if (!cursorOf(server, params, &document, &offset)) {
        nox_push_nil(vm);
        respond(server, id, 0, NULL);
        return;
    }
    // Back to the parenthesis the cursor is in, counting the commas on the way.
    const char *text = server->documents[document].text;
    int depth = 0;
    int commas = 0;
    int open = -1;
    for (int i = offset - 1; i >= 0 && open < 0 && text[i] != ';' && text[i] != '{' && text[i] != '}'; i--) {
        char c = text[i];
        if (c == ')' || c == ']') {
            depth++;
        } else if ((c == '(' || c == '[') && depth > 0) {
            depth--;
        } else if (c == '(') {
            open = i;
        } else if (c == '[') {
            break;
        } else if (c == ',' && depth == 0) {
            commas++;
        }
    }
    int name = open > 0 ? nameHolding(server, document, open) : -1;
    int declaration;
    Help *doc;
    char *label = name >= 0 ? callLabelOf(server, name, &declaration, &doc) : NULL;
    if (label == NULL) {
        nox_push_nil(vm);
        respond(server, id, 0, NULL);
        return;
    }
    char *help = doc != NULL ? builtInHelp(doc) : NULL;

    nox_new_map(vm);
    nox_new_list(vm);
    nox_new_map(vm);
    setString(vm, "label", label);
    pushMarkdown(vm, help != NULL ? help : server->names[declaration].help);
    nox_set_field(vm, -2, "documentation");
    // Each parameter as where it is in the label: [start, end].
    nox_new_list(vm);
    int starts[MAX_PARAMETERS];
    int ends[MAX_PARAMETERS];
    int count = parametersOf(label, starts, ends);
    for (int i = 0; i < count; i++) {
        nox_new_map(vm);
        nox_new_list(vm);
        nox_push_number(vm, starts[i]);
        nox_append(vm, -2);
        nox_push_number(vm, ends[i]);
        nox_append(vm, -2);
        nox_set_field(vm, -2, "label");
        nox_append(vm, -2);
    }
    nox_set_field(vm, -2, "parameters");
    nox_append(vm, -2);
    nox_set_field(vm, -2, "signatures");
    setNumber(vm, "activeSignature", 0);
    setNumber(vm, "activeParameter", commas);
    free(label);
    free(help);
    respond(server, id, 0, NULL);
}

/* Semantic tokens, parameter names and links */

// Whether the name declared at byte [offset] is a parameter: in the
// parentheses of `fun name(...)` or of a lambda `fun (...)`.
static bool isParameter(const char *text, int offset) {
    int at = offset;
    while (at > 0 && (isNameChar(text[at - 1]) || isBlank(text[at - 1]) || strchr(",.[]", text[at - 1]) != NULL)) {
        at--;
    }
    if (at == 0 || text[at - 1] != '(') {
        return false;
    }
    int length;
    int word = wordBefore(text, at - 1, &length);
    if (isWord(text, word, length, "fun")) {
        return true;
    }
    int before = wordBefore(text, word, &length);
    return length > 0 && isWord(text, before, length, "fun");
}

// The token type of a name and its modifiers; -1 for a name the program
// does not know.
static int tokenOf(Server *server, int index, int *modifiers) {
    Name *name = &server->names[index];
    *modifiers = isDeclaration(name) ? MODIFIER_DECLARATION : 0;
    if (name->kind == NOX_NAME_MODULE) {
        return TOKEN_NAMESPACE;
    }
    if (name->declDocument < 0) {
        Help *doc = builtInOf(server, index);
        if (doc == NULL) {
            return name->kind == NOX_NAME_FIELD ? TOKEN_PROPERTY : -1;
        }
        *modifiers |= MODIFIER_DEFAULT_LIBRARY;
        return doc->call != NULL ? TOKEN_FUNCTION : name->kind == NOX_NAME_FIELD ? TOKEN_PROPERTY : TOKEN_VARIABLE;
    }
    if (name->module >= 0 || name->moduleName[0] != '\0') {
        if (name->kind == NOX_NAME_VARIABLE) {
            return TOKEN_NAMESPACE;
        }
    }
    int declaration = declarationOf(server, index);
    if (name->kind == NOX_NAME_FIELD) {
        int value = declaration >= 0 ? helpingDeclaration(server, index) : -1;
        return value >= 0 && server->names[value].call != NULL ? TOKEN_FUNCTION : TOKEN_PROPERTY;
    }
    const char *text = server->documents[name->declDocument].text;
    if (text == NULL) {
        return TOKEN_VARIABLE;
    }
    int length;
    int word = wordBefore(text, name->declOffset, &length);
    if (isWord(text, word, length, "fun")) {
        return TOKEN_FUNCTION;
    }
    if (isWord(text, word, length, "class")) {
        return TOKEN_CLASS;
    }
    if (isWord(text, word, length, "def")) {
        *modifiers |= MODIFIER_READONLY;
    }
    return isParameter(text, name->declOffset) ? TOKEN_PARAMETER : TOKEN_VARIABLE;
}

// textDocument/semanticTokens/full: what each name of the document is,
// as the protocol packs it: five numbers a name, each place relative to
// the one before. Keywords, strings and comments are the grammar's.
static void semanticTokens(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    nox_new_map(vm);
    nox_new_list(vm);
    int line = 0;
    int start = 0;
    for (int i = 0; i < server->nameCount && document >= 0; i++) {
        Name *name = &server->names[i];
        int modifiers;
        int type = name->document == document ? tokenOf(server, i, &modifiers) : -1;
        // (The key of `[= area]` is told by its value.)
        if (type < 0 || name->end <= name->start || (name->alone && name->kind == NOX_NAME_FIELD)) {
            continue;
        }
        int numbers[] = {name->line - line, name->line == line ? name->start - start : name->start,
                         name->end - name->start, type, modifiers};
        for (int j = 0; j < 5; j++) {
            nox_push_number(vm, numbers[j]);
            nox_append(vm, -2);
        }
        line = name->line;
        start = name->start;
    }
    nox_set_field(vm, -2, "data");
    respond(server, id, 0, NULL);
}

static void addHint(Server *server, Document *document, int offset, const char *label, int length) {
    NoxVM *vm = server->vm;
    int line;
    int character;
    positionOf(document, offset, &line, &character);
    nox_new_map(vm);
    pushPosition(vm, line, character);
    nox_set_field(vm, -2, "position");
    char text[80];
    snprintf(text, sizeof(text), "%.*s:", length < 70 ? length : 70, label);
    setString(vm, "label", text);
    setNumber(vm, "kind", 2);  // A parameter.
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "paddingRight");
    nox_append(vm, -2);
}

// textDocument/inlayHint: the name of each parameter before its argument
// in calls of the range, where the function takes two or more (one is
// plain from the function's name) and the argument is not a name that
// already says it (`area(w, h)` gets none).
static void inlayHints(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    int first, last;
    readLines(vm, params, &first, &last);
    nox_new_list(vm);
    for (int i = 0; i < server->nameCount && document >= 0; i++) {
        Name *name = &server->names[i];
        if (name->document != document || name->line < first || (last >= 0 && name->line > last) || isDeclaration(name)) {
            continue;
        }
        Document *opened = &server->documents[document];
        const char *text = opened->text;
        int open = name->offset + name->length;
        while (text[open] == ' ') {
            open++;
        }
        int declaration;
        Help *doc;
        char *label = text[open] == '(' ? callLabelOf(server, i, &declaration, &doc) : NULL;
        if (label == NULL) {
            continue;
        }
        int starts[MAX_PARAMETERS];
        int ends[MAX_PARAMETERS];
        int count = parametersOf(label, starts, ends);
        int at = open + 1;
        for (int j = 0; j < count && count >= 2 && at > 0 && strncmp(label + starts[j], "...", 3) != 0; j++) {
            while (isBlank(text[at])) {
                at++;
            }
            int end = argumentEnd(text, at);
            if (end < 0 || end == at || strncmp(text + at, "..", 2) == 0) {
                break;  // `..list` may be any number of them.
            }
            int argument = end;
            while (argument > at && isBlank(text[argument - 1])) {
                argument--;
            }
            int length = ends[j] - starts[j];
            const char *value = (const char *)memchr(label + starts[j], '=', (size_t)length);
            if (value != NULL) {
                length = (int)(value - label) - starts[j];  // Its default is no part of the name.
                while (length > 0 && isBlank(label[starts[j] + length - 1])) {
                    length--;
                }
            }
            if (argument - at != length || strncmp(text + at, label + starts[j], (size_t)length) != 0) {
                addHint(server, opened, at, label + starts[j], length);
            }
            at = text[end] == ',' ? end + 1 : -1;
        }
        free(label);
    }
    respond(server, id, 0, NULL);
}

// textDocument/documentLink: each import's path (or the name it binds),
// to the module's file.
static void documentLinks(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    nox_new_list(vm);
    for (int i = 0; i < server->nameCount && document >= 0; i++) {
        Name *name = &server->names[i];
        if (name->document != document || name->module < 0 || (name->kind != NOX_NAME_MODULE && !isDeclaration(name))) {
            continue;
        }
        nox_new_map(vm);
        pushRange(vm, name->line, name->start, name->end);
        nox_set_field(vm, -2, "range");
        setString(vm, "target", server->documents[name->module].uri);
        nox_append(vm, -2);
    }
    respond(server, id, 0, NULL);
}

/* Quick fixes (textDocument/codeAction) */

// How many letters must be put in, taken out, changed or swapped with the
// next to make [a] [b] (optimal string alignment); more than [most] when
// that is more.
static int editDistance(const char *a, int aLength, const char *b, int bLength, int most) {
    enum { LONGEST = 64 };
    if (aLength >= LONGEST || bLength >= LONGEST || abs(aLength - bLength) > most) {
        return most + 1;
    }
    int rows[3][LONGEST + 1];  // The row before the last, the last, this.
    for (int j = 0; j <= bLength; j++) {
        rows[1][j] = j;
    }
    for (int i = 1; i <= aLength; i++) {
        int *before = rows[0], *last = rows[1], *row = rows[2];
        row[0] = i;
        for (int j = 1; j <= bLength; j++) {
            int cost = a[i - 1] != b[j - 1];
            int best = last[j - 1] + cost;
            best = last[j] + 1 < best ? last[j] + 1 : best;
            best = row[j - 1] + 1 < best ? row[j - 1] + 1 : best;
            if (i > 1 && j > 1 && a[i - 1] == b[j - 2] && a[i - 2] == b[j - 1] && before[j - 2] + 1 < best) {
                best = before[j - 2] + 1;
            }
            row[j] = best;
        }
        memcpy(rows[0], last, sizeof(rows[0]));
        memcpy(rows[1], row, sizeof(rows[1]));
    }
    return rows[1][bLength];
}

// A WorkspaceEdit putting [text] in place of bytes [from, to) of [document].
static void pushEdit(Server *server, int document, int from, int to, const char *text) {
    NoxVM *vm = server->vm;
    nox_new_map(vm);  // WorkspaceEdit
    nox_new_map(vm);  // changes: uri -> edits
    pushEditsOf(vm, server->documents[document].uri);
    nox_new_map(vm);
    pushSpan(server, document, from, to);
    nox_set_field(vm, -2, "range");
    setString(vm, "newText", text);
    nox_append(vm, -2);
    nox_pop(vm, 1);
    nox_set_field(vm, -2, "changes");
}

// Adds a CodeAction fixing [finding] with the WorkspaceEdit on top (which
// it takes) to the list below it.
static void addFix(Server *server, const Finding *finding, const char *title, bool preferred) {
    NoxVM *vm = server->vm;
    nox_new_map(vm);
    setString(vm, "title", title);
    setString(vm, "kind", "quickfix");
    nox_push_bool(vm, preferred);
    nox_set_field(vm, -2, "isPreferred");
    nox_new_list(vm);
    pushDiagnostic(vm, finding);
    nox_append(vm, -2);
    nox_set_field(vm, -2, "diagnostics");
    nox_push_value(vm, -2);
    nox_set_field(vm, -2, "edit");
    nox_append(vm, -3);
    nox_pop(vm, 1);
}

// The bytes [from, to) a fix takes away to drop the declaration `var x;`,
// `var x = value;` or `import x;` whose name is at [name] of [text], with
// its line when it is alone there. False when it is not one so plain: a
// declaration of several names, or a value with a function, a string or a
// comment in it.
static bool plainDeclaration(const char *text, int name, int length, int *from, int *to) {
    int start = name;
    while (start > 0 && (text[start - 1] == ' ' || text[start - 1] == '\t')) {
        start--;
    }
    static const char *const keywords[] = {"var", "def", "import"};
    int keyword = 0;
    for (int i = 0; i < 3 && keyword == 0 && start < name; i++) {
        int size = (int)strlen(keywords[i]);
        if (start >= size && strncmp(text + start - size, keywords[i], (size_t)size) == 0 &&
            (start == size || !isNameChar(text[start - size - 1]))) {
            keyword = size;
        }
    }
    if (keyword == 0) {
        return false;
    }
    start -= keyword;
    int end = name + length;
    int depth = 0;
    while (text[end] != '\0' && (text[end] != ';' || depth > 0)) {
        char c = text[end];
        if (c == '"' || c == '\'' || c == '{' || c == '}' || (c == ',' && depth == 0) ||
            (c == '/' && (text[end + 1] == '/' || text[end + 1] == '*'))) {
            return false;
        }
        depth += (c == '(' || c == '[') - (c == ')' || c == ']');
        end++;
    }
    if (text[end] != ';') {
        return false;
    }
    end++;
    // Alone on its line: the line goes.
    int lineStart = start;
    while (lineStart > 0 && (text[lineStart - 1] == ' ' || text[lineStart - 1] == '\t')) {
        lineStart--;
    }
    int lineEnd = end;
    while (text[lineEnd] == ' ' || text[lineEnd] == '\t' || text[lineEnd] == '\r') {
        lineEnd++;
    }
    if ((lineStart == 0 || text[lineStart - 1] == '\n') && (text[lineEnd] == '\n' || text[lineEnd] == '\0')) {
        *from = lineStart;
        *to = text[lineEnd] == '\n' ? lineEnd + 1 : lineEnd;
    } else {
        // Else the declaration and the blanks after it.
        *from = start;
        *to = end;
        while (text[*to] == ' ' || text[*to] == '\t') {
            (*to)++;
        }
    }
    return true;
}

#define MAX_GUESSES 3

// The quick fixes of [finding] in [document], added to the list on top.
static void addFixes(Server *server, int document, const Finding *finding) {
    NoxVM *vm = server->vm;
    const char *text = server->documents[document].text;
    int found = finding->length > 0 ? nameHolding(server, document, finding->offset) : -1;
    char title[256];
    switch (fixOf(finding)) {
        case FIX_UNUSED: {
            if (found >= 0 && isDeclaration(&server->names[found]) && !server->names[found].fixed) {
                char renamed[80];
                snprintf(renamed, sizeof(renamed), "_%.*s", finding->length, text + finding->offset);
                snprintf(title, sizeof(title), "Rename '%.*s' to '%s'", finding->length, text + finding->offset, renamed);
                pushRenaming(server, found, renamed);
                addFix(server, finding, title, false);
            }
            int from, to;
            if (plainDeclaration(text, finding->offset, finding->length, &from, &to)) {
                snprintf(title, sizeof(title), "Remove '%.*s'", finding->length, text + finding->offset);
                pushEdit(server, document, from, to, "");
                addFix(server, finding, title, true);
            }
            break;
        }
        case FIX_UNREACHABLE: {
            // From the end of what runs, so the line of the code goes too.
            int from = finding->offset;
            while (from > 0 && isBlank(text[from - 1])) {
                from--;
            }
            pushEdit(server, document, from, finding->offset + finding->length, "");
            addFix(server, finding, "Remove the unreachable code", true);
            break;
        }
        case FIX_NAME: {
            if (found < 0 || isDeclaration(&server->names[found])) {
                break;
            }
            // What may stand there, as completion has it, nearest first.
            const char *typed = text + finding->offset;
            int most = finding->length < 3 ? 1 : (finding->length + 1) / 3;
            char guesses[MAX_GUESSES][64];
            int distances[MAX_GUESSES];
            int count = 0;
            nox_new_list(vm);
            addNamesAt(server, document, finding->offset, finding->offset + finding->length);
            for (int i = 0; i < nox_len(vm, -1); i++) {
                nox_push_number(vm, i);
                nox_get_index(vm, -2);
                nox_get_field(vm, -1, "label");
                size_t length = 0;
                const char *label = nox_to_string(vm, -1, &length);
                int distance = editDistance(typed, finding->length, label, (int)length, most);
                bool kept = count < MAX_GUESSES || distance < distances[MAX_GUESSES - 1];
                if (distance > 0 && distance <= most && length < sizeof(guesses[0]) && kept) {
                    // In order of distance; past the last, the farthest goes.
                    int at = count < MAX_GUESSES ? count++ : MAX_GUESSES - 1;
                    while (at > 0 && distances[at - 1] > distance) {
                        distances[at] = distances[at - 1];
                        memcpy(guesses[at], guesses[at - 1], sizeof(guesses[0]));
                        at--;
                    }
                    distances[at] = distance;
                    snprintf(guesses[at], sizeof(guesses[0]), "%s", label);
                }
                nox_pop(vm, 2);
            }
            nox_pop(vm, 1);
            for (int i = 0; i < count; i++) {
                snprintf(title, sizeof(title), "Change to '%s'", guesses[i]);
                pushEdit(server, document, finding->offset, finding->offset + finding->length, guesses[i]);
                addFix(server, finding, title, i == 0 && (count == 1 || distances[1] > distances[0]));
            }
            break;
        }
        case FIX_NONE:
            break;
    }
}

// textDocument/codeAction: the quick fixes of what was found on the lines
// asked about.
static void codeActions(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    int first, last;
    readLines(vm, params, &first, &last);
    nox_new_list(vm);
    if (document >= 0 && server->documents[document].text != NULL) {
        for (int i = 0; i < server->findingCount; i++) {
            Finding *finding = &server->findings[i];
            if (finding->document == document && finding->startLine <= last && finding->endLine >= first) {
                addFixes(server, document, finding);
            }
        }
    }
    respond(server, id, 0, NULL);
}

static void ignore(Server *server, int params, int id) {
    (void)server;
    (void)params;
    (void)id;
}

// The Command pattern: each method of the protocol is a row, a name and
// the function that handles it, so the loop that reads messages knows
// none of them.
static const struct {
    const char *method;
    Handler handle;
} commands[] = {
    {"initialize", initialize},
    {"initialized", ignore},
    {"shutdown", shutdownServer},
    {"textDocument/didOpen", didOpen},
    {"textDocument/didChange", didChange},
    {"textDocument/didClose", didClose},
    {"textDocument/didSave", didSave},
    {"workspace/didChangeWatchedFiles", didSave},
    {"textDocument/definition", definition},
    {"textDocument/references", references},
    {"textDocument/prepareRename", prepareRename},
    {"textDocument/rename", renameName},
    {"textDocument/hover", hover},
    {"textDocument/formatting", formatDocument},
    {"textDocument/documentSymbol", documentSymbols},
    {"textDocument/documentHighlight", highlights},
    {"textDocument/completion", completion},
    {"textDocument/signatureHelp", signatureHelp},
    {"textDocument/codeAction", codeActions},
    {"textDocument/foldingRange", foldingRanges},
    {"workspace/symbol", workspaceSymbols},
    {"textDocument/semanticTokens/full", semanticTokens},
    {"textDocument/inlayHint", inlayHints},
    {"textDocument/documentLink", documentLinks},
    {NULL, NULL},
};

/* The loop */



// Handles one message: decoded, then given to the command of its method.
static int handle(Server *server, const char *body) {
    NoxVM *vm = server->vm;
    nox_set_top(vm, 0);
    if (!decodeMessage(&server->channel, body)) {
        return -1;  // Not a message: nothing to answer to.
    }
    char *method = stringField(vm, 1, "method");
    nox_get_field(vm, 1, "params");  // 2
    nox_get_field(vm, 1, "id");      // 3
    bool isRequest = nox_type(vm, 3) != NOX_TYPE_NIL;
    int code = -1;

    if (method != NULL && strcmp(method, "exit") == 0) {
        code = server->shutdown ? 0 : 1;
    } else if (method != NULL) {
        int i = 0;
        while (commands[i].method != NULL && strcmp(commands[i].method, method) != 0) {
            i++;
        }
        if (commands[i].method != NULL) {
            commands[i].handle(server, 2, 3);
        } else if (isRequest) {
            nox_set_top(vm, 3);
            respond(server, 3, -32601, "Method not found");
        }
    }
    free(method);
    nox_set_top(vm, 0);
    return code;
}

static void quiet(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    (void)vm;
    (void)type;
    (void)chunk;
    (void)line;
    (void)message;
}

int runLanguageServer(void) {
    Server server;
    memset(&server, 0, sizeof(server));
    NoxConfig config;
    nox_init_config(&config);
    config.error = quiet;  // Its compiles only try names (isName).
    server.vm = nox_new(&config);
    if (server.vm == NULL) {
        return 70;
    }
    openLibraries(server.vm);  // Its modules are the ones completion lists.
    // The standard library's document, its lines put together.
    size_t size = 1;
    for (int i = 0; stdlibDocument[i] != NULL; i++) {
        size += strlen(stdlibDocument[i]);
    }
    char *stdlib = (char *)calloc(size, 1);
    for (int i = 0; stdlib != NULL && stdlibDocument[i] != NULL; i++) {
        strcat(stdlib, stdlibDocument[i]);
    }
    if (stdlib != NULL) {
        readHelp(&server, stdlib);
    }
    free(stdlib);
    openChannel(&server.channel, server.vm);

    int code = 1;  // The input ended before exit.
    char *body;
    while ((body = readMessage()) != NULL) {
        int result = handle(&server, body);
        free(body);
        if (result >= 0) {
            code = result;
            break;
        }
        processEvents(&server);
    }

    for (int i = 0; i < server.findingCount; i++) {
        free(server.findings[i].message);
    }
    free(server.findings);
    for (int i = 0; i < server.documentCount; i++) {
        free(server.documents[i].uri);
        free(server.documents[i].path);
        replaceText(&server.documents[i], NULL);
    }
    for (int i = 0; i < server.nameCount; i++) {
        freeName(&server.names[i]);
    }
    free(server.names);
    free(server.documents);
    freeStrings(server.modules, server.moduleCount);
    freeStrings(server.libraries, server.libraryCount);
    for (int i = 0; i < server.helpCount; i++) {
        free(server.helps[i].module);
        free(server.helps[i].name);
        free(server.helps[i].call);
        free(server.helps[i].text);
    }
    free(server.helps);
    closeChannel(&server.channel);
    nox_free(server.vm);
    return code;
}
