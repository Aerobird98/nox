/* nox --lsp: a language server (the Language Server Protocol) for editors.
 *
 * The editor sends the text of its open files, as the user types. The
 * server checks the programs they belong to (nox_check_names), sends back
 * what it finds, and keeps where each name is and what it stands for: what
 * the editor asks is answered from that and the texts. Messages are JSON on
 * standard input and output (protocol.c), read by a VM of the server's own.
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

// A file the server knows: open in the editor, or met by a check.
typedef struct {
    char *uri;
    char *path;
    char *text;       // The editor's while open, else the disk's at the last check; NULL: none.
    LIST(int) lines;  // Where each line of the text starts.
    bool open;
    bool checked;     // The last check met it, in some program,
    bool main;        // as the main script of one.
    bool marked;      // Findings of it are shown, so new ones (even none) must be sent.
} Document;

// One thing a check found: in which file, which bytes of it, and what.
typedef struct {
    int document;
    int severity;  // 1 error, 2 warning.
    int offset, length;
    char *message;
} Finding;

// A name of a checked program (nox_check_names), and what it stands for.
typedef struct {
    NoxNameKind kind;
    int document;
    int offset, length;  // Bytes.
    int declDocument;    // Where what it stands for is declared; -1: in no file.
    int declOffset, declLength;
    int module;  // The file of the module an import binds it to, or -1.
    char moduleName[48];  // That module's name, file or not; "" for none.
    bool fixed;  // Its declaration cannot be renamed alone.
    bool alone;  // The key and the value of a map at once, `[= area]`.
    int scopeEnd;  // A local's declaration: the byte where its scope ends; else -1.
    // The key of a map a module returns, `area = area`: the name its value
    // is, which says what it is; else -1.
    int value;
} Name;

// A script of the program being checked, by the name the check gives it.
typedef struct {
    char *name;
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

typedef struct {
    NoxVM *vm;  // For JSON and the library's own reading of a source.
    Channel channel;  // server->vm's.

    LIST(Document) documents;
    LIST(Finding) findings;
    LIST(Name) names;

    // The program being checked: its scripts, and the folders its modules
    // are looked for in before the libraries.
    LIST(Unit) units;
    char folders[2][NOX_PATH_MAX];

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
    LIST(Help) helps;

    // A file changed: a check is due (the Dirty Flag pattern), once the
    // message is handled. However much changed, one check is enough.
    bool changed;
    bool shutdown;  // The editor asked for it; exit then ends with 0.
} Server;

// The path of a file: URI, or NULL for another kind of URI.
static char *pathOfUri(const char *uri) {
    if (strncmp(uri, "file://", 7) != 0) {
        return NULL;
    }
    char *path = copyText(uri + 7, strlen(uri + 7));
    size_t length = 0;
    for (const char *c = path; *c != '\0'; c++) {
        unsigned byte;
        if (*c == '%' && isxdigit((unsigned char)c[1]) && isxdigit((unsigned char)c[2]) && sscanf(c + 1, "%2x", &byte) == 1) {
            path[length++] = (char)byte;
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
    char *uri = formatText("file://%s", path[0] != '\0' && path[1] == ':' ? "/" : "");
    for (const char *c = path; *c != '\0'; c++) {
        unsigned char byte = (unsigned char)*c;
        if (isalnum(byte) || strchr("-._~/", byte) != NULL) {
            appendText(&uri, "%c", byte);
        } else if (byte == '\\') {
            appendText(&uri, "/");
        } else {
            appendText(&uri, "%%%02X", byte);
        }
    }
    return uri;
}

// The file at [path], made known if it is not yet.
static int documentAt(Server *server, const char *path) {
    for (int i = 0; i < server->documents.count; i++) {
        if (samePath(server->documents.values[i].path, path)) {
            return i;
        }
    }
    Document *document = ADD(Document, server->documents);
    document->path = copyText(path, strlen(path));
    document->uri = uriOfPath(path);
    return server->documents.count - 1;
}

// Gives a file another text (NULL for none).
static void replaceText(Document *document, char *text) {
    free(document->text);
    document->text = text;
    document->lines.count = 0;
    while (text != NULL) {
        *ADD(int, document->lines) = (int)(text - document->text);
        text = strchr(text, '\n');
        text = text != NULL ? text + 1 : NULL;
    }
}

// The text of a file: the editor's, or else the disk's. NULL if there is
// none.
static const char *textOf(Server *server, int index) {
    Document *document = &server->documents.values[index];
    if (document->text == NULL && !document->open) {
        replaceText(document, tryReadFile(document->path));
    }
    return document->text;
}

static bool exists(Server *server, const char *path) {
    for (int i = 0; i < server->documents.count; i++) {
        const Document *document = &server->documents.values[i];
        if (document->open && samePath(document->path, path)) {
            return true;
        }
    }
    return fileExists(path);
}

// Where a byte offset of the text of [document] is, as the protocol
// counts: lines from 0, and columns in UTF-16 units.
static void positionOf(const Document *document, int offset, int *line, int *character) {
    *line = 0;
    *character = 0;
    if (document->text == NULL) {
        return;
    }
    // The last line that starts at or before the offset.
    int end = document->lines.count;
    while (*line + 1 < end) {
        int middle = (*line + end) / 2;
        if (document->lines.values[middle] <= offset) {
            *line = middle;
        } else {
            end = middle;
        }
    }
    const char *text = document->text;
    for (int i = document->lines.values[*line]; i < offset && text[i] != '\0'; i++) {
        unsigned char byte = (unsigned char)text[i];
        if ((byte & 0xC0) != 0x80) {
            // A code point past the 16 bits takes two units.
            *character += byte >= 0xF0 ? 2 : 1;
        }
    }
}

// The byte offset of a position of a text; past the end of its line, that
// end. -1 if there is no text there.
static int offsetAt(const Document *document, int line, int character) {
    if (document->text == NULL || line < 0) {
        return -1;
    }
    if (line >= document->lines.count) {
        return (int)strlen(document->text);
    }
    int offset = document->lines.values[line];
    const char *text = document->text;
    for (int units = 0; units < character && text[offset] != '\0' && text[offset] != '\n';) {
        units += (unsigned char)text[offset] >= 0xF0 ? 2 : 1;
        do {
            offset++;
        } while (((unsigned char)text[offset] & 0xC0) == 0x80);
    }
    return offset;
}

#define BLANKS " \t\r\n"

static bool isBlank(char c) { return c != '\0' && strchr(BLANKS, c) != NULL; }

// How long the first [length] bytes of [text] are without the blanks that
// end them.
static int withoutBlanks(const char *text, int length) {
    while (length > 0 && isBlank(text[length - 1])) {
        length--;
    }
    return length;
}

// Line [line] of a text, without the blanks at either end.
static const char *lineOf(const Document *document, int line, int *length) {
    const char *start = document->text + document->lines.values[line];
    start += strspn(start, " \t\r");
    *length = withoutBlanks(start, (int)strcspn(start, "\n"));
    return start;
}

static bool isComment(const Document *document, int line) {
    int length;
    return strncmp(lineOf(document, line, &length), "//", 2) == 0;
}

/* Checking */

// The file of a script of the program being checked, by the name the check
// gives it; -1 for none. Names come in runs from one script, so a script
// asked for goes to the front.
static int unitNamed(Server *server, const char *name) {
    for (int i = 0; name != NULL && i < server->units.count; i++) {
        Unit unit = server->units.values[i];
        if (strcmp(unit.name, name) == 0) {
            server->units.values[i] = server->units.values[0];
            server->units.values[0] = unit;
            return unit.document;
        }
    }
    return -1;
}

static void addUnit(Server *server, const char *name, int document) {
    if (unitNamed(server, name) < 0) {
        Unit *unit = ADD(Unit, server->units);
        unit->name = copyText(name, strlen(name));
        unit->document = document;
        server->documents.values[document].checked = true;
    }
}

static void clearUnits(Server *server) {
    for (int i = 0; i < server->units.count; i++) {
        free(server->units.values[i].name);
    }
    server->units.count = 0;
}

// The error callback of a check: what it reports, kept for its file.
static void onFinding(NoxVM *vm, NoxErrorType type, const char *chunk, int line, const char *message) {
    Server *server = (Server *)nox_get_userdata(vm);
    int document = unitNamed(server, chunk);
    if (document < 0 || (type != NOX_ERROR_SYNTAX && type != NOX_ERROR_WARNING)) {
        return;
    }
    int offset, length;
    nox_error_span(vm, &offset, &length);
    if (offset < 0) {
        // No place of its own: the whole line.
        const Document *file = &server->documents.values[document];
        int last = file->lines.count;
        offset = file->lines.values[(line < 1 ? 1 : line > last ? last : line) - 1];
        length = (int)strcspn(file->text + offset, "\r\n");
    }
    // A module checked as part of two programs is found the same twice.
    for (int i = 0; i < server->findings.count; i++) {
        const Finding *other = &server->findings.values[i];
        if (other->document == document && other->offset == offset && strcmp(other->message, message) == 0) {
            return;
        }
    }
    Finding *finding = ADD(Finding, server->findings);
    finding->document = document;
    finding->severity = type == NOX_ERROR_SYNTAX ? 1 : 2;
    finding->offset = offset;
    finding->length = length;
    finding->message = copyText(message, strlen(message));
}

// The observer of nox_check_names: each name, kept with its place. Going to
// a declaration, finding the uses of a name, renaming it, the help on it and
// completion all answer from that.
static void onName(NoxVM *vm, const NoxName *found, void *data) {
    (void)vm;
    Server *server = (Server *)data;
    int document = unitNamed(server, found->chunk);
    if (document < 0) {
        return;
    }
    Name *name = ADD(Name, server->names);
    name->kind = found->kind;
    name->document = document;
    name->offset = found->offset;
    name->length = found->length;
    name->declDocument = unitNamed(server, found->declChunk);
    name->declOffset = found->declOffset;
    name->declLength = found->declLength;
    name->module = unitNamed(server, found->module);
    if (found->module != NULL) {
        snprintf(name->moduleName, sizeof(name->moduleName), "%s", found->module);
    }
    name->fixed = found->fixed;
    name->alone = found->alone;
    name->scopeEnd = found->scopeEnd;
    name->value = -1;
}

static bool isDeclaration(const Name *name) {
    return name->declDocument == name->document && name->declOffset == name->offset;
}

// Whether two names stand for the same thing, declared in a file.
static bool sameDeclaration(const Name *a, const Name *b) {
    return a->declDocument >= 0 && a->declDocument == b->declDocument && a->declOffset == b->declOffset;
}

static int compareNames(const void *a, const void *b) {
    const Name *x = (const Name *)a;
    const Name *y = (const Name *)b;
    int order = x->document != y->document ? x->document - y->document : x->offset - y->offset;
    return order != 0 ? order : (int)x->kind - (int)y->kind;
}

// The name of [kind] at byte [offset] of [document] (sorted names), or -1.
static int nameNumbered(const Server *server, NoxNameKind kind, int document, int offset) {
    Name key;
    memset(&key, 0, sizeof(key));
    key.kind = kind;
    key.document = document;
    key.offset = offset;
    const Name *names = server->names.values;
    const Name *found = (const Name *)bsearch(&key, names, (size_t)server->names.count, sizeof(Name), compareNames);
    return found != NULL ? (int)(found - names) : -1;
}

// The declaration a name stands for, among the names, or -1.
static int declarationOf(const Server *server, int name) {
    const Name *found = &server->names.values[name];
    return found->declDocument >= 0 ? nameNumbered(server, found->kind, found->declDocument, found->declOffset) : -1;
}

// What a name stands for: its declaration, and for a key `area = area` of
// a map a module returns, the name its value is. -1 for none.
static int meaningOf(const Server *server, int name) {
    int declaration = declarationOf(server, name);
    int value = declaration >= 0 ? server->names.values[declaration].value : -1;
    return value >= 0 ? value : declaration;
}

// In file order, each once: a module of two programs is told twice. Then
// the keys `area = area` learn the name their value is. (That of `[= area]`
// is a name of its own at the same place, before the key.)
static void sortNames(Server *server) {
    Name *names = server->names.values;
    int count = server->names.count;
    qsort(names, (size_t)count, sizeof(Name), compareNames);
    int kept = 0;
    for (int i = 0; i < count; i++) {
        if (kept == 0 || compareNames(&names[kept - 1], &names[i]) != 0) {
            names[kept++] = names[i];
        }
    }
    server->names.count = kept;

    for (int i = 0; i < kept; i++) {
        Name *key = &names[i];
        if (key->kind != NOX_NAME_FIELD || !isDeclaration(key)) {
            continue;
        }
        if (key->alone) {
            int value = nameNumbered(server, NOX_NAME_VARIABLE, key->document, key->offset);
            key->value = value >= 0 ? declarationOf(server, value) : -1;
        } else if (i + 1 < kept && names[i + 1].document == key->document) {
            const Name *next = &names[i + 1];
            const char *text = server->documents.values[key->document].text;
            int at = key->offset + key->length;
            at += (int)strspn(text + at, " =");
            if (at == next->offset && strchr(",]\n ", text[next->offset + next->length]) != NULL) {
                key->value = declarationOf(server, i + 1);
            }
        }
    }
}

// The loader of a check: the editor's text of a module when it is open,
// else the file's. The program's folders first, then the application's
// libraries.
static bool onLoad(NoxVM *vm, const char *name) {
    Server *server = (Server *)nox_get_userdata(vm);
    for (int i = -2; i < server->libraryCount; i++) {
        char path[NOX_PATH_MAX];
        const char *folder = i < 0 ? server->folders[i + 2] : server->libraries[i];
        if (!modulePath(folder, name, path, sizeof(path)) || !exists(server, path)) {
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

// Checks the program whose main script is the file [root], once: a VM of
// its own, with what the nox command gives scripts and the application's
// modules. Its modules are looked for in the folder of [root], then in that
// of [main].
static void checkProgram(Server *server, int root, int main) {
    const char *text = textOf(server, root);
    if (text == NULL || server->documents.values[root].main) {
        return;
    }
    server->documents.values[root].main = true;
    folderOf(server->documents.values[root].path, server->folders[0], NOX_PATH_MAX);
    folderOf(server->documents.values[main].path, server->folders[1], NOX_PATH_MAX);
    char name[300];
    scriptName(server->documents.values[root].path, name, sizeof(name));
    addUnit(server, name, root);

    NoxConfig config;
    nox_init_config(&config);
    config.reallocate = plainReallocate;
    config.error = onFinding;
    config.load = onLoad;
    config.userData = server;
    NoxVM *vm = nox_new(&config);
    if (vm != NULL) {
        openLibraries(vm);
        for (int i = 0; i < server->moduleCount; i++) {
            // Not a map: the check knows it is there, not what it holds.
            nox_push_bool(vm, true);
            nox_register_module(vm, server->modules[i]);
        }
        nox_check_names(vm, name, text, onName, server);
        nox_free(vm);
    }
    clearUnits(server);
}

// The main script of the program [document] is likely part of: the main.nox
// of its folder, or of the nearest one above that has it; else itself.
static int mainOf(Server *server, int document) {
    char folder[NOX_PATH_MAX], main[NOX_PATH_MAX];
    folderOf(server->documents.values[document].path, folder, sizeof(folder));
    while (folder[0] != '\0') {
        if (modulePath(folder, "main", main, sizeof(main)) && exists(server, main)) {
            return documentAt(server, main);
        }
        folder[strlen(folder) - 1] = '\0';  // Its last slash.
        char *slash = folder + strlen(folder);
        while (slash > folder && slash[-1] != '/' && slash[-1] != '\\') {
            slash--;
        }
        *slash = '\0';
    }
    return document;
}

static void clearFindings(Server *server) {
    for (int i = 0; i < server->findings.count; i++) {
        free(server->findings.values[i].message);
    }
    server->findings.count = 0;
}

static void publish(Server *server, int document);

// Checks every program an open file belongs to, and shows what was found:
// in any module of it, open or not.
static void checkAll(Server *server) {
    clearFindings(server);
    server->names.count = 0;
    for (int i = 0; i < server->documents.count; i++) {
        Document *document = &server->documents.values[i];
        document->checked = document->main = false;
        if (!document->open) {
            replaceText(document, NULL);  // It may have changed on the disk.
        }
    }
    // The programs of the open files; then each file that is in none of
    // them, as a program of its own.
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < server->documents.count; i++) {
            const Document *document = &server->documents.values[i];
            if (document->open && (pass == 0 || !document->checked)) {
                int main = mainOf(server, i);
                checkProgram(server, pass == 0 ? main : i, main);
            }
        }
    }
    sortNames(server);
    for (int i = 0; i < server->documents.count; i++) {
        publish(server, i);
    }
}

/* Reading a source: what a declaration says of itself */

// The word that ends right before byte [offset] of [text], blanks passed
// over: its start, and its length (0 for none).
static int wordBefore(const char *text, int offset, int *length) {
    int end = withoutBlanks(text, offset);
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

// Whether [word] stands before the name at byte [offset] of [text]: what
// declares it.
static bool follows(const char *text, int offset, const char *word) {
    int length;
    int start = wordBefore(text, offset, &length);
    return isWord(text, start, length, word);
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
            at += (int)strcspn(text + at, "\n") - 1;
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

// Where the parameters of the function that the name at byte [offset] of
// [text] declares start, `fun area(w, h)` or `var area = fun (w, h)`; NULL
// when it declares none.
static const char *parametersAfter(const char *text, int offset, int length) {
    const char *at = text + offset + length;
    at += strspn(at, " \t");
    if (*at == '=') {
        at++;
        at += strspn(at, " \t");
        if (!isWord(at, 0, nameLength(at), "fun")) {
            return NULL;
        }
        at += 3;
        at += strspn(at, " \t");
    }
    return *at == '(' ? at : NULL;
}

// How that function is called: the name and the parameters, all on one
// line. To free; NULL for none.
static char *signatureOf(const char *text, int offset, int length) {
    const char *parameters = parametersAfter(text, offset, length);
    int close = parameters != NULL ? closingParenthesis(parameters, 0) : -1;
    if (close < 0 || memchr(parameters, '\n', (size_t)close) != NULL) {
        return NULL;
    }
    return formatText("%.*s%.*s", length, text + offset, close + 1, parameters);
}

// The declarations of a source, from nox_outline.
typedef LIST(NoxSymbol) Symbols;

static void addSymbol(NoxVM *vm, const NoxSymbol *symbol, int index, void *data) {
    (void)vm, (void)index;
    Symbols *symbols = (Symbols *)data;
    *ADD(NoxSymbol, *symbols) = *symbol;
}

static Symbols symbolsOf(NoxVM *vm, const char *text) {
    Symbols symbols = {0, 0, NULL};
    if (text != NULL) {
        nox_outline(vm, text, addSymbol, &symbols);
    }
    return symbols;
}

// The class declared at byte [offset] of [text], or the first called what
// stands there; its index, or -1.
static int classAt(const Symbols *symbols, const char *text, int offset, int length) {
    int named = -1;
    for (int i = 0; i < symbols->count; i++) {
        const NoxSymbol *symbol = &symbols->values[i];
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
// another file ([known] false).
static int parentClass(const Symbols *symbols, const char *text, int index, bool *known) {
    int at = symbols->values[index].offset + symbols->values[index].length;
    at += (int)strspn(text + at, BLANKS);
    *known = true;
    if (!isWord(text, at, nameLength(text + at), "is")) {
        return -1;
    }
    at += 2;
    at += (int)strspn(text + at, BLANKS);
    int length = nameLength(text + at);
    int parent = text[at + length] == '.' ? -1 : classAt(symbols, text, at, length);
    *known = parent >= 0;
    return parent;
}

#define MAX_ANCESTORS 16

// Whether one of the first [count] of [classes] gives the field [member] a value
// to begin with.
static bool isGiven(const Symbols *symbols, const char *text, const NoxSymbol *member, const int *classes, int count) {
    for (int i = 0; i < symbols->count; i++) {
        const NoxSymbol *field = &symbols->values[i];
        const char *name = text + field->offset;
        if (field->kind != NOX_SYMBOL_FIELD || field->length != member->length ||
            strncmp(name, text + member->offset, (size_t)member->length) != 0 ||
            name[field->length + strspn(name + field->length, BLANKS)] != '=') {
            continue;
        }
        for (int j = 0; j < count; j++) {
            if (field->parent == classes[j]) {
                return true;
            }
        }
    }
    return false;
}

// How an object of the class declared at [offset] is made, `Vector(x, y)`:
// what its init takes after self, or a value for each field that no class on
// the way gives an initial one, what it inherits first. To free; NULL when a
// class of another file has a say in it.
static char *makingOf(NoxVM *vm, const char *text, int offset, int length) {
    Symbols symbols = symbolsOf(vm, text);
    int classes[MAX_ANCESTORS];
    int count = 0;
    char *init = NULL;
    bool known = true;
    for (int at = classAt(&symbols, text, offset, length); at >= 0 && init == NULL; at = parentClass(&symbols, text, at, &known)) {
        if (count == MAX_ANCESTORS) {
            known = false;
            break;
        }
        classes[count++] = at;
        for (int i = at + 1; i < symbols.count && init == NULL; i++) {
            const NoxSymbol *member = &symbols.values[i];
            if (member->parent == at && member->kind == NOX_SYMBOL_METHOD && isWord(text, member->offset, member->length, "init")) {
                init = signatureOf(text, member->offset, member->length);
            }
        }
    }

    char *call = NULL;
    if (init != NULL) {
        int self = argumentEnd(init, 5);  // Past `init(`.
        self += init[self] == ',';
        self += (int)strspn(init + self, " ");
        call = formatText("%.*s(%s", length, text + offset, init + self);
        free(init);
    } else if (known && count > 0) {
        call = formatText("%.*s(", length, text + offset);
        const char *between = "";
        for (int i = count - 1; i >= 0; i--) {
            for (int j = classes[i] + 1; j < symbols.count; j++) {
                const NoxSymbol *member = &symbols.values[j];
                if (member->parent == classes[i] && member->kind == NOX_SYMBOL_FIELD && !isGiven(&symbols, text, member, classes, i + 1)) {
                    appendText(&call, "%s%.*s", between, member->length, text + member->offset);
                    between = ", ";
                }
            }
        }
        appendText(&call, ")");
    }
    free(symbols.values);
    return call;
}

static const char *textAt(const Server *server, const Name *name) {
    return server->documents.values[name->document].text + name->offset;
}

// How what [name], a declaration, declares is called (`area(w, h)`), to
// free; NULL when it is not.
static char *callOf(Server *server, const Name *name) {
    const char *text = server->documents.values[name->document].text;
    return follows(text, name->offset, "class") ? makingOf(server->vm, text, name->offset, name->length)
                                                : signatureOf(text, name->offset, name->length);
}

// The help of [name], a declaration, as markdown to free: its line, and the
// `//` comment lines right above it, which say what it is (Nox code says so
// there).
static char *helpOf(const Server *server, const Name *name) {
    const Document *document = &server->documents.values[name->document];
    int line, character, length;
    positionOf(document, name->offset, &line, &character);
    const char *code = lineOf(document, line, &length);
    char *help = formatText("```nox\n%.*s\n```", length, code);
    int first = line;
    while (first > 0 && isComment(document, first - 1)) {
        first--;
    }
    for (int i = first; i < line; i++) {
        const char *comment = lineOf(document, i, &length);
        int slashes = 2 + (length > 2 && comment[2] == ' ');
        appendText(&help, "%s%.*s", i == first ? "\n\n" : "\n", length - slashes, comment + slashes);
    }
    return help;
}

/* Help from documents */

// What the documents say of [name] of [module] ("" for a base function).
static const Help *helpFor(const Server *server, const char *module, const char *name, int length) {
    for (int i = 0; i < server->helps.count; i++) {
        const Help *help = &server->helps.values[i];
        if (strcmp(help->module, module) == 0 && isWord(name, 0, length, help->name)) {
            return help;
        }
    }
    return NULL;
}

// Adds what a document says of [name] of [module], which starts the way it
// is called ([callLength] bytes; 0: it is not); a name told twice (a row
// for each way it is called) has its calls together.
static void addHelp(Server *server, const char *module, const char *name, int length, int callLength, const char *text) {
    Help *help = (Help *)helpFor(server, module, name, length);
    if (help == NULL) {
        help = ADD(Help, server->helps);
        help->module = copyText(module, strlen(module));
        help->name = copyText(name, (size_t)length);
        help->text = copyText(text, strlen(text));
    }
    if (callLength > 0) {
        appendText(&help->call, "%s%.*s", help->call != NULL ? ", " : "", callLength, name);
    }
}

// What a cell of a table says, without its links' targets ([a](b) is a) and
// the blanks at either end.
static char *cellText(const char *cell, int length) {
    int skipped = (int)strspn(cell, " ");
    char *text = copyText(cell + skipped, (size_t)(length > skipped ? length - skipped : 0));
    int at = 0;
    for (const char *c = text; *c != '\0'; c++) {
        if (c[0] == ']' && c[1] == '(') {
            c += strcspn(c, ")");
            if (*c == '\0') {
                break;
            }
        } else if (*c != '[') {
            text[at++] = *c;
        }
    }
    while (at > 0 && text[at - 1] == ' ') {
        at--;
    }
    text[at] = '\0';
    return text;
}

// Where reading a document is: in which module.
typedef struct {
    Server *server;
    char module[64];
    bool inModule;
} HelpReader;

// Reads what a document in markdown says of the names of modules, a line at
// a time. A table row says it: its first cell names one or more in
// backquotes, as `module.name(parameters)`, `name(parameters)` or just
// `name`, and its second says what they are. Without `module.` the name is
// of the module the heading above says: `# The screen module`, `### math`,
// and `## Base functions` for those of no module.
// The documents are docs/stdlib.md, which stdlib_docs.h holds, and those
// the application gives of its own.
static void readHelp(HelpReader *reader, const char *line, int length) {
    int level = 0;
    while (level < length && line[level] == '#') {
        level++;
    }
    if (level == length) {
        return;
    }
    const char *title = line + level + 1;
    int titleLength = length - level - 1;
    char word[64];
    if (level == 1) {
        reader->inModule = sscanf(title, "The %63[a-z0-9_] module", reader->module) == 1;
    } else if (level == 2) {
        reader->inModule = isWord(title, 0, titleLength, "Base functions");
        reader->module[0] = '\0';
    } else if (level == 3 && !(reader->inModule && reader->module[0] == '\0') &&
               sscanf(title, "%63[a-z0-9_]", word) == 1 && (int)strlen(word) == titleLength) {
        reader->inModule = true;
        memcpy(reader->module, word, sizeof(word));
    }
    if (length <= 3 || strncmp(line, "| `", 3) != 0) {
        return;
    }

    const char *end = line + length;
    const char *second = (const char *)memchr(line + 1, '|', (size_t)(length - 1));
    const char *third = second != NULL ? (const char *)memchr(second + 1, '|', (size_t)(end - second - 1)) : NULL;
    if (third == NULL) {
        return;
    }
    char *text = cellText(second + 1, (int)(third - second - 1));
    const char *close = line;
    const char *open;
    while ((open = (const char *)memchr(close + 1, '`', (size_t)(second - close - 1))) != NULL &&
           (close = (const char *)memchr(open + 1, '`', (size_t)(second - open - 1))) != NULL) {
        const char *name = open + 1;
        const char *module = reader->inModule ? reader->module : NULL;
        int size = nameLength(name);
        if (name[size] == '.') {
            snprintf(word, sizeof(word), "%.*s", size, name);
            module = word;
            name += size + 1;
            size = nameLength(name);
        }
        bool called = name[size] == '(' && close[-1] == ')';
        if (module != NULL && size > 0 && (name + size == close || called) && !isdigit((unsigned char)*name)) {
            addHelp(reader->server, module, name, size, called ? (int)(close - name) : 0, text);
        }
    }
    free(text);
}

// The help of a built-in, as markdown, to free.
static char *builtInHelp(const Help *help) {
    return formatText("```nox\n%s%s%s\n```\n\n%s", help->module, help->module[0] != '\0' ? "." : "",
                      help->call != NULL ? help->call : help->name, help->text);
}

// The built-in a name is, when the documents say what it is: a base
// function, or a name of a module that is no file (`math.floor`,
// `screen.put`).
static const Help *builtInOf(const Server *server, const Name *name) {
    if (name->declDocument >= 0 || name->kind == NOX_NAME_MODULE) {
        return NULL;
    }
    return helpFor(server, name->kind == NOX_NAME_FIELD ? name->moduleName : "", textAt(server, name), name->length);
}

// What says what a name is: the declaration it stands for, or the documents
// of a built-in; both NULL when nothing does.
typedef struct {
    const Name *declaration;
    const Help *builtIn;
} Source;

static Source sourceOf(const Server *server, int name) {
    Source source = {NULL, NULL};
    int declaration = meaningOf(server, name);
    if (declaration >= 0 && isDeclaration(&server->names.values[declaration])) {
        source.declaration = &server->names.values[declaration];
    } else {
        source.builtIn = builtInOf(server, &server->names.values[name]);
    }
    return source;
}

/* Messages */

// The setters below set field [key] of the map on top of the stack, as
// setString does. A Position:
static void setPosition(Server *server, const char *key, int document, int offset) {
    NoxVM *vm = server->vm;
    int line, character;
    positionOf(&server->documents.values[document], offset, &line, &character);
    nox_new_map(vm);
    setNumber(vm, "line", line);
    setNumber(vm, "character", character);
    nox_set_field(vm, -2, key);
}

// Pushes the Range of bytes [from, to) of [document].
static void pushRange(Server *server, int document, int from, int to) {
    nox_new_map(server->vm);
    setPosition(server, "start", document, from);
    setPosition(server, "end", document, to);
}

static void setRange(Server *server, const char *key, int document, int from, int to) {
    pushRange(server, document, from, to);
    nox_set_field(server->vm, -2, key);
}

static void setNameRange(Server *server, const char *key, const Name *name) {
    setRange(server, key, name->document, name->offset, name->offset + name->length);
}

static void setMarkdown(NoxVM *vm, const char *key, const char *text) {
    nox_new_map(vm);
    setString(vm, "kind", "markdown");
    setString(vm, "value", text);
    nox_set_field(vm, -2, key);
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
    if (strstr(message, "' is never used.") != NULL) {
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
static void pushDiagnostic(Server *server, const Finding *finding) {
    NoxVM *vm = server->vm;
    nox_new_map(vm);
    setRange(server, "range", finding->document, finding->offset, finding->offset + finding->length);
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
    nox_new_map(vm);
    setString(vm, "jsonrpc", "2.0");
    setString(vm, "method", "textDocument/publishDiagnostics");
    nox_new_map(vm);
    setString(vm, "uri", server->documents.values[document].uri);
    nox_new_list(vm);
    for (int i = 0; i < server->findings.count; i++) {
        if (server->findings.values[i].document == document) {
            pushDiagnostic(server, &server->findings.values[i]);
            nox_append(vm, -2);
        }
    }
    bool found = nox_len(vm, -1) > 0;
    nox_set_field(vm, -2, "diagnostics");
    nox_set_field(vm, -2, "params");
    char *body = encodeTop(&server->channel);
    if (found || server->documents.values[document].marked) {
        sendText(body);
    }
    server->documents.values[document].marked = found;
    free(body);
}

/* Commands (Command pattern: `commands` names the function of each method) */

// The message being handled is at the bottom of the stack: all of it, its
// params, and its id (nil for one that asks nothing). A handler leaves its
// answer on top (nothing for none, a null) and returns NULL, or why it
// refuses.
enum { MESSAGE = 1, PARAMS, ID };
typedef const char *(*Handler)(Server *server);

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

static const char *initialize(Server *server) {
    NoxVM *vm = server->vm;
    // initializationOptions: the modules the application provides, the
    // folders of its modules written in Nox, and the documents of them.
    if (nox_get_field(vm, PARAMS, "initializationOptions") == NOX_TYPE_MAP) {
        server->modules = stringsField(vm, -1, "modules", &server->moduleCount);
        server->libraries = stringsField(vm, -1, "libraries", &server->libraryCount);
        int count;
        char **documents = stringsField(vm, -1, "documents", &count);
        for (int i = 0; i < count; i++) {
            char *text = tryReadFile(documents[i]);
            HelpReader reader = {server, "", false};
            for (const char *line = text; line != NULL && *line != '\0';) {
                int length = (int)strcspn(line, "\n");
                readHelp(&reader, line, length);
                line += length + (line[length] != '\0');
            }
            free(text);
        }
        freeStrings(documents, count);
    }
    decodeMessage(&server->channel, ABILITIES);
    return NULL;
}

static const char *shutdownServer(Server *server) {
    server->shutdown = true;
    return NULL;
}

// The file of a textDocument in the params, made known; -1 for none.
static int documentOf(Server *server) {
    NoxVM *vm = server->vm;
    int document = -1;
    if (nox_get_field(vm, PARAMS, "textDocument") == NOX_TYPE_MAP) {
        char *uri = stringField(vm, -1, "uri");
        char *path = uri != NULL ? pathOfUri(uri) : NULL;
        if (path != NULL) {
            document = documentAt(server, path);
            // The editor's spelling of it, for what is sent back.
            free(server->documents.values[document].uri);
            server->documents.values[document].uri = uri;
            uri = NULL;
        }
        free(path);
        free(uri);
    }
    nox_pop(vm, 1);
    return document;
}

// The same, if it has a text.
static int readableDocument(Server *server) {
    int document = documentOf(server);
    return document >= 0 && server->documents.values[document].text != NULL ? document : -1;
}

static void setText(Server *server, int document, char *text) {
    if (document < 0 || text == NULL) {
        free(text);
        return;
    }
    replaceText(&server->documents.values[document], text);
    server->documents.values[document].open = true;
    server->changed = true;
}

static const char *didOpen(Server *server) {
    int document = documentOf(server);
    nox_get_field(server->vm, PARAMS, "textDocument");
    setText(server, document, stringField(server->vm, -1, "text"));
    return NULL;
}

static const char *didChange(Server *server) {
    NoxVM *vm = server->vm;
    int document = documentOf(server);
    // The whole text, the last change being the one that counts.
    if (nox_get_field(vm, PARAMS, "contentChanges") == NOX_TYPE_LIST && nox_len(vm, -1) > 0) {
        pushItem(vm, nox_len(vm, -1) - 1);
        setText(server, document, stringField(vm, -1, "text"));
    }
    return NULL;
}

static const char *didClose(Server *server) {
    int document = documentOf(server);
    if (document >= 0) {
        // From now on the disk's text is the one that counts.
        server->documents.values[document].open = false;
        server->changed = true;
    }
    return NULL;
}

// A file saved, open or not, may change what other files find in it.
static const char *didSave(Server *server) {
    server->changed = true;
    return NULL;
}

/* Names: where a name is declared, where it is used, renaming it */

// The byte offset of the position that is the field [key] of the map at
// [index]; -1 if it has none.
static int offsetField(Server *server, int index, const char *key, int document) {
    NoxVM *vm = server->vm;
    int offset = -1;
    if (nox_get_field(vm, index, key) == NOX_TYPE_MAP) {
        offset = offsetAt(&server->documents.values[document], numberField(vm, -1, "line"), numberField(vm, -1, "character"));
    }
    nox_pop(vm, 1);
    return offset;
}

// The file and byte offset of the textDocument and position of the params;
// false if there is no such text.
static bool cursorOf(Server *server, int *document, int *offset) {
    *document = documentOf(server);
    *offset = *document >= 0 ? offsetField(server, PARAMS, "position", *document) : -1;
    return *offset >= 0;
}

// The lines the range of the params goes over, as the bytes [from, to] of
// [document]; all of it if they have none.
static void linesAsked(Server *server, int document, int *from, int *to) {
    const char *text = server->documents.values[document].text;
    *from = -1;
    *to = -1;
    if (nox_get_field(server->vm, PARAMS, "range") == NOX_TYPE_MAP) {
        *from = offsetField(server, -1, "start", document);
        *to = offsetField(server, -1, "end", document);
    }
    nox_pop(server->vm, 1);
    while (*from > 0 && text[*from - 1] != '\n') {
        (*from)--;
    }
    *to = *to < 0 ? (int)strlen(text) : *to + (int)strcspn(text + *to, "\n");
}

// The name whose text holds byte [offset] of [document] (or ends there).
static int nameHolding(const Server *server, int document, int offset) {
    for (int i = 0; i < server->names.count; i++) {
        const Name *name = &server->names.values[i];
        if (name->document == document && name->offset <= offset && offset <= name->offset + name->length) {
            return i;
        }
    }
    return -1;
}

// The name at the textDocument and position of the params, or -1.
static int nameAt(Server *server) {
    int document, offset;
    return cursorOf(server, &document, &offset) ? nameHolding(server, document, offset) : -1;
}

static void pushLocation(Server *server, int document, int from, int to) {
    nox_new_map(server->vm);
    setString(server->vm, "uri", server->documents.values[document].uri);
    setRange(server, "range", document, from, to);
}

// textDocument/definition: where the name is declared (for a module's
// `ui.arrange`, its `fun arrange`, not the key the module returns it by);
// for the name of an import (or its path), the module's file.
static const char *definition(Server *server) {
    int found = nameAt(server);
    if (found < 0) {
        return NULL;
    }
    const Name *name = &server->names.values[found];
    int meaning = meaningOf(server, found);
    if (name->module >= 0 && (isDeclaration(name) || name->declDocument < 0)) {
        pushLocation(server, name->module, 0, 0);
    } else if (meaning >= 0) {
        const Name *value = &server->names.values[meaning];
        pushLocation(server, value->document, value->offset, value->offset + value->length);
    } else if (name->declDocument >= 0) {
        pushLocation(server, name->declDocument, name->declOffset, name->declOffset + name->declLength);
    }
    return NULL;
}

// textDocument/references: every name that stands for the same thing, in
// every file.
static const char *references(Server *server) {
    NoxVM *vm = server->vm;
    int found = nameAt(server);
    bool declarations = nox_get_field(vm, PARAMS, "context") != NOX_TYPE_MAP || boolField(vm, -1, "includeDeclaration", true);
    nox_new_list(vm);
    for (int i = 0; i < server->names.count && found >= 0; i++) {
        const Name *name = &server->names.values[i];
        if (sameDeclaration(name, &server->names.values[found]) && (declarations || !isDeclaration(name))) {
            pushLocation(server, name->document, name->offset, name->offset + name->length);
            nox_append(vm, -2);
        }
    }
    return NULL;
}

// textDocument/documentHighlight: those in this document, the declaration
// marked as written.
static const char *highlights(Server *server) {
    NoxVM *vm = server->vm;
    int found = nameAt(server);
    nox_new_list(vm);
    for (int i = 0; i < server->names.count && found >= 0; i++) {
        const Name *name = &server->names.values[i];
        if (sameDeclaration(name, &server->names.values[found]) && name->document == server->names.values[found].document) {
            nox_new_map(vm);
            setNameRange(server, "range", name);
            setNumber(vm, "kind", isDeclaration(name) ? 3 : 2);  // Write, Read.
            nox_append(vm, -2);
        }
    }
    return NULL;
}

// The name at the position, if it can be renamed: what it stands for is
// declared in a file, by a declaration that is only a name. Else why not.
static const char *renameable(Server *server, int *found) {
    *found = nameAt(server);
    for (int i = 0; i < server->names.count && *found >= 0; i++) {
        const Name *name = &server->names.values[i];
        if (isDeclaration(name) && sameDeclaration(name, &server->names.values[*found])) {
            return name->fixed ? "This is the name of the module too: rename it with 'as'" : NULL;
        }
    }
    return "There is no name here that can be renamed";
}

static const char *prepareRename(Server *server) {
    int found;
    const char *why = renameable(server, &found);
    if (why == NULL) {
        const Name *name = &server->names.values[found];
        pushRange(server, name->document, name->offset, name->offset + name->length);
    }
    return why;
}

// Whether [text] is a name a variable can have: the compiler is asked.
static bool isName(Server *server, const char *text) {
    if (text[0] == '\0' || text[nameLength(text)] != '\0') {
        return false;
    }
    // Declared, read and assigned: a keyword fails one way or another, and
    // so does a built-in, which cannot be declared again.
    char *source = formatText("var %s; %s = %s;", text, text, text);
    bool loaded = nox_load(server->vm, "name", source) == NOX_OK;
    free(source);
    return loaded;
}

// Adds an edit to the changes (uri -> edits) of the WorkspaceEdit being
// made, on top: [text] in place of bytes [from, to) of [document].
static void addEdit(Server *server, int document, int from, int to, const char *text) {
    NoxVM *vm = server->vm;
    const char *uri = server->documents.values[document].uri;
    if (nox_get_field(vm, -1, uri) != NOX_TYPE_LIST) {
        nox_pop(vm, 1);
        nox_new_list(vm);
        nox_push_value(vm, -1);
        nox_set_field(vm, -3, uri);
    }
    nox_new_map(vm);
    setRange(server, "range", document, from, to);
    setString(vm, "newText", text);
    nox_append(vm, -2);
    nox_pop(vm, 1);
}

// Pushes a WorkspaceEdit giving every name that stands for the same thing
// as name [found], in every file, the new [text]. A name that is a key and
// its value at once, `[= area]`, stays the other of the two: `[= area =
// text]` or, when it is the key that is renamed, `[= text = area]`.
static void pushRenaming(Server *server, int found, const char *text) {
    NoxVM *vm = server->vm;
    char *asKey = formatText("%s = ", text);
    char *asValue = formatText(" = %s", text);
    nox_new_map(vm);
    nox_new_map(vm);
    for (int i = 0; i < server->names.count; i++) {
        const Name *name = &server->names.values[i];
        if (!sameDeclaration(name, &server->names.values[found])) {
            continue;
        }
        int end = name->offset + name->length;
        if (!name->alone) {
            addEdit(server, name->document, name->offset, end, text);
        } else if (name->kind == NOX_NAME_FIELD) {
            addEdit(server, name->document, name->offset, name->offset, asKey);
        } else {
            addEdit(server, name->document, end, end, asValue);
        }
    }
    nox_set_field(vm, -2, "changes");
    free(asKey);
    free(asValue);
}

// textDocument/rename: every name that stands for the same thing, in
// every file, gets the new text.
static const char *renameName(Server *server) {
    int found;
    const char *why = renameable(server, &found);
    char *text = stringField(server->vm, PARAMS, "newName");
    if (why == NULL && (text == NULL || !isName(server, text))) {
        why = "Not a name a variable can have";
    }
    if (why == NULL) {
        pushRenaming(server, found, text);
    }
    free(text);
    return why;
}

/* The text: its form, its outline, what folds */

// textDocument/formatting: the whole text, as nox_format writes it; no
// change if it is that already or cannot be read as tokens (the findings
// tell what is wrong).
static const char *formatDocument(Server *server) {
    NoxVM *vm = server->vm;
    int document = readableDocument(server);
    nox_new_list(vm);
    if (document < 0) {
        return NULL;
    }
    const char *text = server->documents.values[document].text;
    bool formatted = nox_format(vm, text);
    if (formatted && strcmp(text, nox_to_string(vm, -1, NULL)) != 0) {
        nox_new_map(vm);
        setRange(server, "range", document, 0, (int)strlen(text));
        nox_push_value(vm, -2);
        nox_set_field(vm, -2, "newText");
        nox_append(vm, -3);
    }
    nox_pop(vm, 1);
    return NULL;
}

// Pushes the map of a symbol, with its name and kind.
static void pushSymbolNamed(NoxVM *vm, const char *text, const NoxSymbol *symbol) {
    // The protocol's numbers of NOX_SYMBOL_FUNCTION, CLASS, METHOD, FIELD,
    // VARIABLE and CONSTANT.
    static const int kinds[] = {12, 5, 6, 8, 13, 14};
    nox_new_map(vm);
    nox_push_lstring(vm, text + symbol->offset, (size_t)symbol->length);
    nox_set_field(vm, -2, "name");
    setNumber(vm, "kind", kinds[symbol->kind]);
}

// Pushes a list of DocumentSymbols, those in symbol [parent] (-1: in none),
// each with those in it as its children.
static void pushSymbols(Server *server, int document, const Symbols *symbols, int parent) {
    NoxVM *vm = server->vm;
    nox_new_list(vm);
    for (int i = parent + 1; i < symbols->count; i++) {
        const NoxSymbol *symbol = &symbols->values[i];
        if (symbol->parent == parent) {
            pushSymbolNamed(vm, server->documents.values[document].text, symbol);
            setRange(server, "range", document, symbol->start, symbol->end);
            setRange(server, "selectionRange", document, symbol->offset, symbol->offset + symbol->length);
            pushSymbols(server, document, symbols, i);
            nox_set_field(vm, -2, "children");
            nox_append(vm, -2);
        }
    }
}

// textDocument/documentSymbol: the outline of the document, its classes
// holding their members.
static const char *documentSymbols(Server *server) {
    int document = readableDocument(server);
    Symbols symbols = symbolsOf(server->vm, document >= 0 ? server->documents.values[document].text : NULL);
    pushSymbols(server, document, &symbols, -1);
    free(symbols.values);
    return NULL;
}

// Whether [length] bytes of [text] hold [part], in any case of its letters.
static bool holds(const char *text, int length, const char *part) {
    for (int at = 0; at + (int)strlen(part) <= length; at++) {
        int same = 0;
        while (part[same] != '\0' && tolower((unsigned char)text[at + same]) == tolower((unsigned char)part[same])) {
            same++;
        }
        if (part[same] == '\0') {
            return true;
        }
    }
    return false;
}

// workspace/symbol: the declarations of every file the server has met
// (those open and the modules they import) whose names hold what was
// typed (any case), for "go to symbol in workspace".
static const char *workspaceSymbols(Server *server) {
    NoxVM *vm = server->vm;
    char *query = stringField(vm, PARAMS, "query");
    nox_new_list(vm);
    for (int document = 0; document < server->documents.count; document++) {
        const char *path = server->documents.values[document].path;
        if (strlen(path) < 4 || strcmp(path + strlen(path) - 4, ".nox") != 0) {
            continue;
        }
        const char *text = textOf(server, document);
        Symbols symbols = symbolsOf(vm, text);
        for (int i = 0; i < symbols.count; i++) {
            const NoxSymbol *symbol = &symbols.values[i];
            if (query != NULL && !holds(text + symbol->offset, symbol->length, query)) {
                continue;
            }
            pushSymbolNamed(vm, text, symbol);
            if (symbol->parent >= 0) {
                const NoxSymbol *parent = &symbols.values[symbol->parent];
                nox_push_lstring(vm, text + parent->offset, (size_t)parent->length);
                nox_set_field(vm, -2, "containerName");
            }
            pushLocation(server, document, symbol->offset, symbol->offset + symbol->length);
            nox_set_field(vm, -2, "location");
            nox_append(vm, -2);
        }
        free(symbols.values);
    }
    free(query);
    return NULL;
}

// Adds a FoldingRange from line [start] to line [end], of [kind] (NULL:
// code), to the list on top.
static void addFold(NoxVM *vm, int start, int end, const char *kind) {
    nox_new_map(vm);
    setNumber(vm, "startLine", start);
    setNumber(vm, "endLine", end);
    if (kind != NULL) {
        setString(vm, "kind", kind);
    }
    nox_append(vm, -2);
}

// A pair of brackets on lines of their own folds what is between them; the
// line of the closing one stays in sight.
static void addBracketFold(NoxVM *vm, int open, int close, void *data) {
    const Document *document = (const Document *)data;
    int start, end, character;
    positionOf(document, open, &start, &character);
    positionOf(document, close, &end, &character);
    if (end - 1 > start) {
        addFold(vm, start, end - 1, NULL);
    }
}

// textDocument/foldingRange: brackets over several lines, and runs of
// line comments.
static const char *foldingRanges(Server *server) {
    NoxVM *vm = server->vm;
    int found = readableDocument(server);
    nox_new_list(vm);
    if (found < 0) {
        return NULL;
    }
    Document *document = &server->documents.values[found];
    nox_brackets(vm, document->text, addBracketFold, document);
    int run = 0;  // How many lines of comments there are right above.
    for (int line = 0; line <= document->lines.count; line++) {
        if (line < document->lines.count && isComment(document, line)) {
            run++;
            continue;
        }
        if (run > 1) {
            addFold(vm, line - run, line - 1, "comment");
        }
        run = 0;
    }
    return NULL;
}

/* Help: what a name is (hover), what may come next (completion), how a
 * function is called (signature help) */

// The help of what a source says, as markdown, to free; NULL for nothing.
static char *helpFrom(const Server *server, Source source) {
    return source.declaration != NULL ? helpOf(server, source.declaration) : source.builtIn != NULL ? builtInHelp(source.builtIn)
                                                                                                    : NULL;
}

// textDocument/hover: the declaration's line and the comment above it, or
// what docs/stdlib.md says of a built-in.
static const char *hover(Server *server) {
    int name = nameAt(server);
    char *help = name >= 0 ? helpFrom(server, sourceOf(server, name)) : NULL;
    if (help != NULL) {
        nox_new_map(server->vm);
        setMarkdown(server->vm, "contents", help);
        setNameRange(server, "range", &server->names.values[name]);
        free(help);
    }
    return NULL;
}

// The protocol's kinds of completion item.
enum { ITEM_FUNCTION = 3, ITEM_FIELD = 5, ITEM_VARIABLE = 6, ITEM_MODULE = 9 };

// Adds an item to the list on top of the stack, unless one has its label;
// frees [detail] and [help].
static void addItem(NoxVM *vm, const char *label, int length, int kind, char *detail, char *help) {
    bool known = false;
    for (int i = 0; i < nox_len(vm, -1) && !known; i++) {
        pushItem(vm, i);
        nox_get_field(vm, -1, "label");
        known = isWord(label, 0, length, nox_to_string(vm, -1, NULL));
        nox_pop(vm, 2);
    }
    if (!known) {
        nox_new_map(vm);
        nox_push_lstring(vm, label, (size_t)length);
        nox_set_field(vm, -2, "label");
        setNumber(vm, "kind", kind);
        if (detail != NULL) {
            setString(vm, "detail", detail);
        }
        if (help != NULL) {
            setMarkdown(vm, "documentation", help);
        }
        nox_append(vm, -2);
    }
    free(detail);
    free(help);
}

// An item for a declaration among the names: for a key `area = area`, what
// the name its value is says.
static void addDeclaration(Server *server, const Name *name) {
    const Name *value = name->value >= 0 ? &server->names.values[name->value] : name;
    char *call = callOf(server, value);
    int kind = call != NULL ? ITEM_FUNCTION : name->kind == NOX_NAME_FIELD ? ITEM_FIELD : name->moduleName[0] != '\0' ? ITEM_MODULE : ITEM_VARIABLE;
    addItem(server->vm, textAt(server, name), name->length, kind, call, helpOf(server, value));
}

// Items for what the documents say of [module] ("": the base functions).
static void addBuiltIns(Server *server, const char *module) {
    for (int i = 0; i < server->helps.count; i++) {
        const Help *help = &server->helps.values[i];
        if (strcmp(help->module, module) == 0) {
            char *call = help->call != NULL ? copyText(help->call, strlen(help->call)) : NULL;
            int kind = call != NULL || module[0] == '\0' ? ITEM_FUNCTION : ITEM_FIELD;
            addItem(server->vm, help->name, (int)strlen(help->name), kind, call, builtInHelp(help));
        }
    }
}

// The names of a module that is no file: what the documents say of it,
// and what else a built-in module of the VM has.
static void addModuleNames(Server *server, const char *module) {
    NoxVM *vm = server->vm;
    addBuiltIns(server, module);
    if (nox_get_module(vm, module) == NOX_TYPE_MAP) {
        nox_push_nil(vm);
        while (nox_next(vm, -2)) {
            nox_pop(vm, 1);  // The value; the key stays for the next step.
            size_t length = 0;
            const char *key = nox_to_string(vm, -1, &length);
            nox_push_value(vm, -3);  // The list of items is below the module and the key.
            addItem(vm, key != NULL ? key : "", (int)length, ITEM_FIELD, NULL, NULL);
            nox_pop(vm, 1);
        }
    }
    nox_pop(vm, 1);
}

// The names that may stand at byte [start] of [document], with the cursor
// at [offset], added to the list on top: after `name.` of a module, its
// names; else the variables in scope there, the globals of the program and
// the base functions.
static void addNamesAt(Server *server, int document, int start, int offset) {
    const char *text = server->documents.values[document].text;
    int module = -1;  // The file of the module whose names they are.
    bool member = start > 0 && text[start - 1] == '.';
    if (member) {
        int owner = nameHolding(server, document, start - 1);
        if (owner < 0) {
            return;
        }
        int declaration = declarationOf(server, owner);
        const Name *bound = &server->names.values[declaration >= 0 ? declaration : owner];
        if (bound->module < 0) {
            if (bound->moduleName[0] != '\0') {
                addModuleNames(server, bound->moduleName);
            }
            return;
        }
        module = bound->module;
    }
    for (int i = 0; i < server->names.count; i++) {
        const Name *name = &server->names.values[i];
        bool shown = member ? name->kind == NOX_NAME_FIELD && name->document == module
                            : name->kind == NOX_NAME_VARIABLE &&
                                  (name->scopeEnd < 0 || (name->document == document && name->offset < start && name->scopeEnd >= offset));
        if (shown && isDeclaration(name)) {
            addDeclaration(server, name);
        }
    }
    if (!member) {
        addBuiltIns(server, "");
    }
}

// textDocument/completion: the names that may stand where the cursor is;
// the editor picks among them by what was typed.
static const char *completion(Server *server) {
    int document, offset;
    nox_new_list(server->vm);
    if (cursorOf(server, &document, &offset)) {
        const char *text = server->documents.values[document].text;
        int start = offset;
        while (start > 0 && isNameChar(text[start - 1])) {
            start--;
        }
        addNamesAt(server, document, start, offset);
    }
    return NULL;
}

#define MAX_PARAMETERS 32

// How a function is called: `area(w, h)`, and where each parameter is in
// that.
typedef struct {
    char *label;  // To free; NULL when it is no function anyone says how to call.
    int count;    // At most MAX_PARAMETERS.
    int starts[MAX_PARAMETERS];
    int ends[MAX_PARAMETERS];
} Call;

// Of a built-in called more than one way the first.
static Call callFrom(Server *server, Source source) {
    Call call;
    call.count = 0;
    call.label = source.declaration != NULL ? callOf(server, source.declaration) : NULL;
    if (source.builtIn != NULL && source.builtIn->call != NULL) {
        call.label = copyText(source.builtIn->call, strlen(source.builtIn->call));
    }
    if (call.label == NULL) {
        return call;
    }
    int end = (int)strcspn(call.label, "(");
    while (end >= 0 && call.label[end] != ')' && call.label[end] != '\0' && call.count < MAX_PARAMETERS) {
        int start = end + 1;
        end = argumentEnd(call.label, start);
        start += (int)strspn(call.label + start, " ");
        if (start < end) {
            call.starts[call.count] = start;
            call.ends[call.count++] = end;
        }
    }
    int close = closingParenthesis(call.label, (int)strcspn(call.label, "("));
    if (close >= 0) {
        call.label[close + 1] = '\0';
    }
    return call;
}

// The parenthesis of the call that byte [offset] of [text] is in, and how
// many commas are between; -1 for none.
static int openCall(const char *text, int offset, int *commas) {
    int depth = 0;
    *commas = 0;
    for (int i = offset - 1; i >= 0 && strchr(";{}", text[i]) == NULL; i--) {
        char c = text[i];
        if (c == ')' || c == ']') {
            depth++;
        } else if ((c == '(' || c == '[') && depth > 0) {
            depth--;
        } else if (c == '(' || c == '[') {
            return c == '(' ? i : -1;
        } else if (c == ',' && depth == 0) {
            (*commas)++;
        }
    }
    return -1;
}

// textDocument/signatureHelp: inside the parentheses of a call, how the
// function is called, with the parameter the cursor is at.
static const char *signatureHelp(Server *server) {
    NoxVM *vm = server->vm;
    int document, offset, commas;
    if (!cursorOf(server, &document, &offset)) {
        return NULL;
    }
    int open = openCall(server->documents.values[document].text, offset, &commas);
    int name = open > 0 ? nameHolding(server, document, open) : -1;
    if (name < 0) {
        return NULL;
    }
    Source source = sourceOf(server, name);
    Call call = callFrom(server, source);
    if (call.label == NULL) {
        return NULL;
    }
    char *help = helpFrom(server, source);
    nox_new_map(vm);
    nox_new_list(vm);
    nox_new_map(vm);
    setString(vm, "label", call.label);
    setMarkdown(vm, "documentation", help);
    // Each parameter as where it is in the label: [start, end].
    nox_new_list(vm);
    for (int i = 0; i < call.count; i++) {
        nox_new_map(vm);
        nox_new_list(vm);
        nox_push_number(vm, call.starts[i]);
        nox_append(vm, -2);
        nox_push_number(vm, call.ends[i]);
        nox_append(vm, -2);
        nox_set_field(vm, -2, "label");
        nox_append(vm, -2);
    }
    nox_set_field(vm, -2, "parameters");
    nox_append(vm, -2);
    nox_set_field(vm, -2, "signatures");
    setNumber(vm, "activeSignature", 0);
    setNumber(vm, "activeParameter", commas);
    free(help);
    free(call.label);
    return NULL;
}

/* What the names of a text are: their colours, their parameters, links */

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
    return isWord(text, word, length, "fun") || (length > 0 && follows(text, word, "fun"));
}

// The token type of a name and its modifiers; -1 for a name the program
// does not know.
static int tokenOf(const Server *server, int index, int *modifiers) {
    const Name *name = &server->names.values[index];
    *modifiers = isDeclaration(name) ? MODIFIER_DECLARATION : 0;
    if (name->kind == NOX_NAME_MODULE || (name->kind == NOX_NAME_VARIABLE && name->moduleName[0] != '\0')) {
        return TOKEN_NAMESPACE;
    }
    bool field = name->kind == NOX_NAME_FIELD;
    Source source = sourceOf(server, index);
    if (source.builtIn != NULL) {
        *modifiers |= MODIFIER_DEFAULT_LIBRARY;
        return source.builtIn->call != NULL ? TOKEN_FUNCTION : field ? TOKEN_PROPERTY : TOKEN_VARIABLE;
    }
    if (source.declaration == NULL) {
        // (The self of a field's initial value is declared by no name.)
        return field ? TOKEN_PROPERTY : name->declDocument >= 0 ? TOKEN_VARIABLE : -1;
    }
    // What the declaration itself says.
    const char *text = server->documents.values[source.declaration->document].text;
    int offset = source.declaration->offset;
    if (follows(text, offset, "class")) {
        return TOKEN_CLASS;
    }
    if (parametersAfter(text, offset, source.declaration->length) != NULL) {
        return TOKEN_FUNCTION;
    }
    if (follows(text, offset, "def")) {
        *modifiers |= MODIFIER_READONLY;
    }
    return field ? TOKEN_PROPERTY : isParameter(text, offset) ? TOKEN_PARAMETER : TOKEN_VARIABLE;
}

// textDocument/semanticTokens/full: what each name of the document is,
// as the protocol packs it: five numbers a name, each place relative to
// the one before. Keywords, strings and comments are the grammar's.
static const char *semanticTokens(Server *server) {
    NoxVM *vm = server->vm;
    int document = documentOf(server);
    int line = 0;
    int character = 0;
    nox_new_map(vm);
    nox_new_list(vm);
    for (int i = 0; i < server->names.count; i++) {
        const Name *name = &server->names.values[i];
        int modifiers;
        int type = name->document == document ? tokenOf(server, i, &modifiers) : -1;
        // (The key of `[= area]` is told by its value.)
        if (type < 0 || (name->alone && name->kind == NOX_NAME_FIELD)) {
            continue;
        }
        int lastLine = line;
        int lastCharacter = character;
        positionOf(&server->documents.values[document], name->offset, &line, &character);
        int numbers[] = {line - lastLine, line == lastLine ? character - lastCharacter : character, name->length, type, modifiers};
        for (int j = 0; j < 5; j++) {
            nox_push_number(vm, numbers[j]);
            nox_append(vm, -2);
        }
    }
    nox_set_field(vm, -2, "data");
    return NULL;
}

// Adds the names of the parameters of [call] before the arguments that
// start at byte [at] of [document], but for an argument that is a name
// which already says it: `area(w, h)` gets none.
static void addHints(Server *server, int document, int at, const Call *call) {
    NoxVM *vm = server->vm;
    const char *text = server->documents.values[document].text;
    for (int i = 0; i < call->count; i++) {
        const char *parameter = call->label + call->starts[i];
        at += (int)strspn(text + at, BLANKS);
        int end = argumentEnd(text, at);
        // Any number of them may stand for `...`, or come from `..list`.
        if (end <= at || strncmp(parameter, "...", 3) == 0 || strncmp(text + at, "..", 2) == 0) {
            return;
        }
        int length = call->ends[i] - call->starts[i];
        const char *value = (const char *)memchr(parameter, '=', (size_t)length);
        length = withoutBlanks(parameter, value != NULL ? (int)(value - parameter) : length);
        if (withoutBlanks(text + at, end - at) != length || strncmp(text + at, parameter, (size_t)length) != 0) {
            char *label = formatText("%.*s:", length, parameter);
            nox_new_map(vm);
            setPosition(server, "position", document, at);
            setString(vm, "label", label);
            setNumber(vm, "kind", 2);  // A parameter.
            setBool(vm, "paddingRight", true);
            nox_append(vm, -2);
            free(label);
        }
        if (text[end] != ',') {
            return;
        }
        at = end + 1;
    }
}

// textDocument/inlayHint: the name of each parameter before its argument
// in calls of the range, where the function takes two or more (one is
// plain from the function's name).
static const char *inlayHints(Server *server) {
    int from, to;
    int document = readableDocument(server);
    nox_new_list(server->vm);
    if (document < 0) {
        return NULL;
    }
    linesAsked(server, document, &from, &to);
    const char *text = server->documents.values[document].text;
    for (int i = 0; i < server->names.count; i++) {
        const Name *name = &server->names.values[i];
        if (name->document != document || name->offset < from || name->offset > to || isDeclaration(name)) {
            continue;
        }
        int open = name->offset + name->length;
        open += (int)strspn(text + open, " ");
        if (text[open] == '(') {
            Call call = callFrom(server, sourceOf(server, i));
            if (call.count > 1) {
                addHints(server, document, open + 1, &call);
            }
            free(call.label);
        }
    }
    return NULL;
}

// textDocument/documentLink: each import's path (or the name it binds),
// to the module's file.
static const char *documentLinks(Server *server) {
    NoxVM *vm = server->vm;
    int document = documentOf(server);
    nox_new_list(vm);
    for (int i = 0; i < server->names.count; i++) {
        const Name *name = &server->names.values[i];
        if (name->document == document && name->module >= 0 && (name->kind == NOX_NAME_MODULE || isDeclaration(name))) {
            nox_new_map(vm);
            setNameRange(server, "range", name);
            setString(vm, "target", server->documents.values[name->module].uri);
            nox_append(vm, -2);
        }
    }
    return NULL;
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

// Adds a CodeAction to the list below the WorkspaceEdit on top, which it
// takes: that mends [finding]. Frees [title].
static void addFix(Server *server, const Finding *finding, char *title, bool preferred) {
    NoxVM *vm = server->vm;
    nox_new_map(vm);
    setString(vm, "title", title);
    setString(vm, "kind", "quickfix");
    setBool(vm, "isPreferred", preferred);
    nox_new_list(vm);
    pushDiagnostic(server, finding);
    nox_append(vm, -2);
    nox_set_field(vm, -2, "diagnostics");
    nox_push_value(vm, -2);
    nox_set_field(vm, -2, "edit");
    nox_append(vm, -3);
    nox_pop(vm, 1);
    free(title);
}

// The same, with an edit that puts [text] in place of bytes [from, to).
static void addChange(Server *server, const Finding *finding, char *title, bool preferred, int from, int to, const char *text) {
    nox_new_map(server->vm);
    nox_new_map(server->vm);
    addEdit(server, finding->document, from, to, text);
    nox_set_field(server->vm, -2, "changes");
    addFix(server, finding, title, preferred);
}

// The bytes [from, to) a fix takes away to drop the declaration `var x;`,
// `var x = value;` or `import x;` whose name is at [name] of [text], with
// its line when it is alone there. False when it is not one so plain: a
// declaration of several names, or a value with a function, a string or a
// comment in it.
static bool plainDeclaration(const char *text, int name, int length, int *from, int *to) {
    int size;
    int start = wordBefore(text, name, &size);
    if (!isWord(text, start, size, "var") && !isWord(text, start, size, "def") && !isWord(text, start, size, "import")) {
        return false;
    }
    int end = name + length;
    for (int depth = 0; text[end] != ';'; end++) {
        char c = text[end];
        depth += (c == '(' || c == '[') - (c == ')' || c == ']');
        if (c == '\0' || strchr("\"'{}", c) != NULL || (c == ',' && depth == 0) || (c == '/' && strchr("/*", text[end + 1]) != NULL)) {
            return false;
        }
    }
    int line = start;
    while (line > 0 && strchr(" \t", text[line - 1]) != NULL) {
        line--;
    }
    end++;
    end += (int)strspn(text + end, " \t\r");
    bool alone = (line == 0 || text[line - 1] == '\n') && (text[end] == '\n' || text[end] == '\0');
    *from = alone ? line : start;
    *to = end + (alone && text[end] == '\n');
    return true;
}

#define MAX_GUESSES 3

// The quick fixes of a name nothing declares: what may stand there, as
// completion has it, the nearest first.
static void addGuesses(Server *server, const Finding *finding) {
    NoxVM *vm = server->vm;
    const char *typed = server->documents.values[finding->document].text + finding->offset;
    int end = finding->offset + finding->length;
    int most = finding->length < 3 ? 1 : (finding->length + 1) / 3;
    char *guesses[MAX_GUESSES];
    int count = 0;
    int nearest = 0;  // How many are as near as the first.
    nox_new_list(vm);
    addNamesAt(server, finding->document, finding->offset, end);
    for (int distance = 1; distance <= most; distance++) {
        for (int i = 0; i < nox_len(vm, -1) && count < MAX_GUESSES; i++) {
            pushItem(vm, i);
            char *label = stringField(vm, -1, "label");
            nox_pop(vm, 1);
            if (editDistance(typed, finding->length, label, (int)strlen(label), most) == distance) {
                guesses[count++] = label;
            } else {
                free(label);
            }
        }
        nearest = nearest == 0 ? count : nearest;
    }
    nox_pop(vm, 1);
    for (int i = 0; i < count; i++) {
        addChange(server, finding, formatText("Change to '%s'", guesses[i]), nearest == 1 && i == 0, finding->offset, end, guesses[i]);
        free(guesses[i]);
    }
}

// The quick fixes of [finding], added to the list on top.
static void addFixes(Server *server, const Finding *finding) {
    const char *text = server->documents.values[finding->document].text;
    int end = finding->offset + finding->length;
    int found = nameHolding(server, finding->document, finding->offset);
    const Name *name = found >= 0 ? &server->names.values[found] : NULL;
    int from, to;
    switch (fixOf(finding)) {
        case FIX_UNUSED:
            if (name != NULL && isDeclaration(name) && !name->fixed) {
                char *renamed = formatText("_%.*s", finding->length, text + finding->offset);
                pushRenaming(server, found, renamed);
                addFix(server, finding, formatText("Rename '%s' to '%s'", renamed + 1, renamed), false);
                free(renamed);
            }
            if (plainDeclaration(text, finding->offset, finding->length, &from, &to)) {
                char *title = formatText("Remove '%.*s'", finding->length, text + finding->offset);
                addChange(server, finding, title, true, from, to, "");
            }
            break;
        case FIX_UNREACHABLE:
            // From the end of what runs, so the line of the code goes too.
            from = withoutBlanks(text, finding->offset);
            addChange(server, finding, formatText("Remove the unreachable code"), true, from, end, "");
            break;
        case FIX_NAME:
            if (name != NULL && !isDeclaration(name)) {
                addGuesses(server, finding);
            }
            break;
        case FIX_NONE:
            break;
    }
}

// textDocument/codeAction: the quick fixes of what was found on the lines
// asked about.
static const char *codeActions(Server *server) {
    int from, to;
    int document = readableDocument(server);
    nox_new_list(server->vm);
    if (document < 0) {
        return NULL;
    }
    linesAsked(server, document, &from, &to);
    for (int i = 0; i < server->findings.count; i++) {
        const Finding *finding = &server->findings.values[i];
        if (finding->document == document && finding->offset <= to && finding->offset + finding->length >= from) {
            addFixes(server, finding);
        }
    }
    return NULL;
}

// Each method of the protocol is a row, a name and the function that
// handles it, so the loop that reads messages knows none of them.
static const struct {
    const char *method;
    Handler handle;
} commands[] = {
    {"initialize", initialize},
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
};

/* The loop */

// Answers the request being handled by what its command left on the stack,
// or tells [why] it is refused. (The text is put together here: JSON cannot
// hold a nil in a map, and "result": null is what some answers are.)
static void respond(Server *server, int code, const char *why) {
    NoxVM *vm = server->vm;
    char *result;
    if (why != NULL) {
        result = formatText("\"error\":{\"code\":%d,\"message\":\"%s\"}", code, why);
    } else {
        if (nox_get_top(vm) == ID) {
            nox_push_nil(vm);
        }
        char *value = encodeTop(&server->channel);
        result = formatText("\"result\":%s", value);
        free(value);
    }
    nox_push_value(vm, ID);
    char *id = encodeTop(&server->channel);
    char *body = formatText("{\"jsonrpc\":\"2.0\",\"id\":%s,%s}", id, result);
    sendText(body);
    free(body);
    free(id);
    free(result);
}

// Handles one message by the command of its method, and answers it if it
// is a request. What the server ends with, or -1 to go on.
static int handle(Server *server, const char *body) {
    NoxVM *vm = server->vm;
    nox_set_top(vm, 0);
    char *method = decodeMessage(&server->channel, body) ? stringField(vm, MESSAGE, "method") : NULL;
    if (method == NULL) {
        return -1;  // Nothing to do, or to answer.
    }
    nox_get_field(vm, MESSAGE, "params");
    bool request = nox_get_field(vm, MESSAGE, "id") != NOX_TYPE_NIL;
    bool exits = strcmp(method, "exit") == 0;
    Handler command = NULL;
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++) {
        if (strcmp(commands[i].method, method) == 0) {
            command = commands[i].handle;
        }
    }
    free(method);
    const char *why = command != NULL ? command(server) : "Method not found";
    if (request) {
        respond(server, command != NULL ? -32803 : -32601, why);
    }
    return !exits ? -1 : server->shutdown ? 0 : 1;
}

int runLanguageServer(void) {
    Server server;
    memset(&server, 0, sizeof(server));
    NoxConfig config;
    nox_init_config(&config);
    config.error = onFinding;  // What isName compiles is no script: none is kept.
    config.userData = &server;
    server.vm = nox_new(&config);
    if (server.vm == NULL) {
        return 70;
    }
    openLibraries(server.vm);  // Its modules are the ones completion lists.
    HelpReader reader = {&server, "", false};
    for (int i = 0; stdlibDocument[i] != NULL; i++) {
        readHelp(&reader, stdlibDocument[i], (int)strcspn(stdlibDocument[i], "\n"));
    }
    openChannel(&server.channel, server.vm);

    int code = -1;
    while (code < 0) {
        char *body = readMessage();
        code = body != NULL ? handle(&server, body) : 1;  // The input ended before exit.
        free(body);
        if (server.changed && code < 0) {
            server.changed = false;
            checkAll(&server);
        }
    }

    clearFindings(&server);
    free(server.findings.values);
    for (int i = 0; i < server.documents.count; i++) {
        Document *document = &server.documents.values[i];
        replaceText(document, NULL);
        free(document->lines.values);
        free(document->path);
        free(document->uri);
    }
    free(server.documents.values);
    free(server.names.values);
    free(server.units.values);
    freeStrings(server.modules, server.moduleCount);
    freeStrings(server.libraries, server.libraryCount);
    for (int i = 0; i < server.helps.count; i++) {
        free(server.helps.values[i].module);
        free(server.helps.values[i].name);
        free(server.helps.values[i].call);
        free(server.helps.values[i].text);
    }
    free(server.helps.values);
    closeChannel(&server.channel);
    nox_free(server.vm);
    return code;
}
