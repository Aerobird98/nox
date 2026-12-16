/* nox --lsp: a language server (the Language Server Protocol) for editors.
 *
 * The editor sends the text of the files it has open, as the user types;
 * the server checks the program they belong to with nox_check and sends
 * back where its syntax errors and findings are, so the editor can mark
 * them. Messages are JSON, each after a Content-Length header, on standard
 * input and output; the json module of a VM of the server's own reads and
 * writes them.
 *
 * The same check tells every name it compiled and where what it stands
 * for is declared (nox_check_names, an Observer), which is what going to
 * a declaration, finding the uses of a name and renaming it answer from.
 *
 * Two patterns of Game Programming Patterns hold it together:
 *
 * - Command: each method of the protocol is a row of `commands`, a name
 *   and the function that handles it, so the loop that reads messages
 *   knows none of them.
 * - Event Queue: a handler that changes a file does not check the program
 *   itself; it posts a check to `events`, which the loop works off once
 *   the message is handled. Posting what is already waiting does nothing,
 *   so a burst of changes is checked once (the book's "aggregating").
 *
 * A file is checked as part of its program: the main.nox of its folder,
 * when there is one, else itself. What is found in any module of it is
 * shown in that module's file too, open or not. A module the application
 * provides (a game engine's screen, say) is named to the server by the
 * editor (initializationOptions.modules) and taken as there, with names
 * unknown.
 */

#include "lsp.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"
#include "nox.h"

#ifdef _WIN32
    #include <fcntl.h>
    #include <io.h>
#endif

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
    int startLine, startCharacter, endLine, endCharacter;
    char *message;
} Finding;

// A name of a checked program (nox_check_names): where it is, and where
// what it stands for is declared. Lines from 0, columns in UTF-16 units.
typedef struct {
    int document;
    int offset;
    int line, start, end;
    int declDocument;  // -1: declared nowhere in a file.
    int declOffset;
    int declLine, declStart, declEnd;
    int module;  // The file of the module an import binds it to, or -1.
    bool fixed;  // Its declaration cannot be renamed alone.
} Name;

// A script of the program being checked: the name the check reports it by.
typedef struct {
    char name[300];
    int document;
} Unit;

typedef enum { EVENT_CHECK } EventType;

#define MAX_EVENTS 8
#define MAX_UNITS 1024

typedef struct {
    NoxVM *vm;  // For JSON, and nothing else.
    NoxHandle *decode;
    NoxHandle *encode;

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

    // The modules the application provides, from the editor.
    char **modules;
    int moduleCount;

    EventType events[MAX_EVENTS];
    int eventCount;

    bool shutdown;  // The editor asked for it; exit then ends with 0.
} Server;

static void *grow(void *items, int *capacity, int count, size_t size) {
    if (count < *capacity) {
        return items;
    }
    *capacity = *capacity < 8 ? 8 : *capacity * 2;
    void *grown = realloc(items, (size_t)*capacity * size);
    if (grown == NULL) {
        fprintf(stderr, "nox --lsp: out of memory\n");
        exit(70);
    }
    return grown;
}

static char *copyText(const char *text, size_t length) {
    char *copy = (char *)malloc(length + 1);
    if (copy == NULL) {
        fprintf(stderr, "nox --lsp: out of memory\n");
        exit(70);
    }
    memcpy(copy, text, length);
    copy[length] = '\0';
    return copy;
}

// Whether two paths name the same file: slashes either way, and on Windows
// in any case.
static bool samePath(const char *a, const char *b) {
    for (; *a != '\0' && *b != '\0'; a++, b++) {
        char x = *a == '\\' ? '/' : *a;
        char y = *b == '\\' ? '/' : *b;
#ifdef _WIN32
        x = (char)tolower((unsigned char)x);
        y = (char)tolower((unsigned char)y);
#endif
        if (x != y) {
            return false;
        }
    }
    return *a == *b;
}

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

// The observer of nox_check_names: each name, kept with its place.
static void onName(NoxVM *vm, const NoxName *found, void *data) {
    (void)vm;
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
    name.fixed = found->fixed;

    server->names = (Name *)grow(server->names, &server->nameCapacity, server->nameCount, sizeof(Name));
    server->names[server->nameCount++] = name;
}

static int compareNames(const void *a, const void *b) {
    const Name *x = (const Name *)a;
    const Name *y = (const Name *)b;
    if (x->document != y->document) {
        return x->document < y->document ? -1 : 1;
    }
    return x->offset < y->offset ? -1 : x->offset > y->offset;
}

// In file order, each once: a module of two programs is told twice.
static void sortNames(Server *server) {
    qsort(server->names, (size_t)server->nameCount, sizeof(Name), compareNames);
    int kept = 0;
    for (int i = 0; i < server->nameCount; i++) {
        if (kept == 0 || compareNames(&server->names[kept - 1], &server->names[i]) != 0) {
            server->names[kept++] = server->names[i];
        }
    }
    server->nameCount = kept;
}

// The loader of a check: the editor's text of a module when it is open,
// else the file, found the way the nox command finds it.
static bool onLoad(NoxVM *vm, const char *name) {
    Server *server = (Server *)nox_get_userdata(vm);
    char path[NOX_PATH_MAX];
    if (!modulePath(server->folder, name, path, sizeof(path))) {
        return false;
    }
    int document = documentAt(server, path);
    const char *text = textOf(server, document);
    if (text == NULL) {
        return false;
    }
    addUnit(server, name, document);
    nox_push_string(vm, text);
    return true;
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
    server->nameCount = 0;

    // Which files were checked, as part of some program.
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

// Writes one message: [body] after its header.
static void sendText(const char *body) {
    fprintf(stdout, "Content-Length: %zu\r\n\r\n%s", strlen(body), body);
    fflush(stdout);
}

// The value on top of the stack as JSON text, popped; "null" for nil.
static char *encodeTop(Server *server) {
    NoxVM *vm = server->vm;
    if (nox_type(vm, -1) == NOX_TYPE_NIL) {
        nox_pop(vm, 1);
        return copyText("null", 4);
    }
    nox_push_ref(vm, server->encode);
    nox_push_value(vm, -2);
    char *text = NULL;
    if (nox_call(vm, 1) == NOX_OK) {
        size_t length = 0;
        const char *chars = nox_to_string(vm, -1, &length);
        text = copyText(chars != NULL ? chars : "null", chars != NULL ? length : 4);
        nox_pop(vm, 1);
    } else {
        text = copyText("null", 4);
    }
    nox_pop(vm, 1);
    return text;
}

// Sends the message whose fields are on top of the stack, with [key] set to
// [value] (JSON text) after them, and pops it. JSON cannot hold a nil in a
// map, and "result": null is what some answers are.
static void sendWith(Server *server, const char *key, const char *value) {
    char *fields = encodeTop(server);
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

static void setString(NoxVM *vm, const char *key, const char *value) {
    nox_push_string(vm, value);
    nox_set_field(vm, -2, key);
}

static void setNumber(NoxVM *vm, const char *key, double value) {
    nox_push_number(vm, value);
    nox_set_field(vm, -2, key);
}

// Answers the request with the id at [id] by the value on top of the stack
// (popped), or by an error when [code] is not 0.
static void respond(Server *server, int id, int code, const char *error) {
    NoxVM *vm = server->vm;
    char *result = code == 0 ? encodeTop(server) : NULL;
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
        nox_append(vm, -2);
    }
    nox_set_field(vm, -2, "diagnostics");
    nox_set_field(vm, -2, "params");
    char *body = encodeTop(server);
    sendText(body);
    free(body);
}

/* Events */

// Posts an event for after the message (see the top of the file).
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

// The string field [key] of the map at [index], copied, or NULL.
static char *stringField(NoxVM *vm, int index, const char *key) {
    char *text = NULL;
    if (nox_get_field(vm, index, key) == NOX_TYPE_STRING) {
        size_t length = 0;
        const char *chars = nox_to_string(vm, -1, &length);
        text = copyText(chars, length);
    }
    nox_pop(vm, 1);
    return text;
}

static void initialize(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    // initializationOptions.modules: what the application provides.
    if (nox_get_field(vm, params, "initializationOptions") == NOX_TYPE_MAP &&
        nox_get_field(vm, -1, "modules") == NOX_TYPE_LIST) {
        int count = nox_len(vm, -1);
        server->modules = (char **)calloc((size_t)count + 1, sizeof(char *));
        for (int i = 0; i < count && server->modules != NULL; i++) {
            nox_push_number(vm, i);
            nox_get_index(vm, -2);
            if (nox_is_string(vm, -1)) {
                size_t length = 0;
                const char *name = nox_to_string(vm, -1, &length);
                server->modules[server->moduleCount++] = copyText(name, length);
            }
            nox_pop(vm, 1);
        }
    }
    nox_set_top(vm, params > id ? params : id);

    nox_new_map(vm);
    nox_new_map(vm);
    setNumber(vm, "textDocumentSync", 1);  // The whole text on every change.
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "definitionProvider");
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "referencesProvider");
    nox_new_map(vm);
    nox_push_bool(vm, true);
    nox_set_field(vm, -2, "prepareProvider");
    nox_set_field(vm, -2, "renameProvider");
    nox_set_field(vm, -2, "capabilities");
    nox_new_map(vm);
    setString(vm, "name", "nox");
    setString(vm, "version", NOX_VERSION_STRING);
    nox_set_field(vm, -2, "serverInfo");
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

// The number field [key] of the map at [index], or -1.
static int numberField(NoxVM *vm, int index, const char *key) {
    int number = nox_get_field(vm, index, key) == NOX_TYPE_NUMBER ? (int)nox_to_number(vm, -1) : -1;
    nox_pop(vm, 1);
    return number;
}

// The name at the textDocument and position of the params, or -1.
static int nameAt(Server *server, int params) {
    NoxVM *vm = server->vm;
    int document = documentOf(server, params);
    int line = -1;
    int character = -1;
    if (nox_get_field(vm, params, "position") == NOX_TYPE_MAP) {
        line = numberField(vm, -1, "line");
        character = numberField(vm, -1, "character");
    }
    nox_pop(vm, 1);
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

// textDocument/definition: where the name is declared; for the name of an
// import (or its path), the module's file.
static void definition(Server *server, int params, int id) {
    int found = nameAt(server, params);
    Name *name = found >= 0 ? &server->names[found] : NULL;
    if (name == NULL) {
        nox_push_nil(server->vm);
    } else if (name->module >= 0 && (isDeclaration(name) || name->declDocument < 0)) {
        pushLocation(server, name->module, 0, 0, 0);
    } else if (name->declDocument >= 0) {
        pushLocation(server, name->declDocument, name->declLine, name->declStart, name->declEnd);
    } else {
        nox_push_nil(server->vm);
    }
    respond(server, id, 0, NULL);
}

// textDocument/references: every name that stands for the same thing.
static void references(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    int found = nameAt(server, params);
    bool withDeclaration = true;
    if (nox_get_field(vm, params, "context") == NOX_TYPE_MAP) {
        withDeclaration = nox_get_field(vm, -1, "includeDeclaration") != NOX_TYPE_BOOL || nox_to_bool(vm, -1);
        nox_pop(vm, 1);
    }
    nox_pop(vm, 1);

    nox_new_list(vm);
    for (int i = 0; i < server->nameCount && found >= 0; i++) {
        Name *name = &server->names[i];
        if (sameDeclaration(name, &server->names[found]) && (withDeclaration || !isDeclaration(name))) {
            pushLocation(server, name->document, name->line, name->start, name->end);
            nox_append(vm, -2);
        }
    }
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

// textDocument/rename: every name that stands for the same thing, in
// every file, gets the new text.
static void renameName(Server *server, int params, int id) {
    NoxVM *vm = server->vm;
    char *text = stringField(vm, params, "newName");
    int found = renameable(server, params, id);
    if (found >= 0 && (text == NULL || !isName(server, text))) {
        respond(server, id, -32602, "Not a name a variable can have");
    } else if (found >= 0) {
        nox_new_map(vm);  // WorkspaceEdit
        nox_new_map(vm);  // changes: uri -> edits
        for (int i = 0; i < server->nameCount; i++) {
            Name *name = &server->names[i];
            if (!sameDeclaration(name, &server->names[found])) {
                continue;
            }
            const char *uri = server->documents[name->document].uri;
            if (nox_get_field(vm, -1, uri) != NOX_TYPE_LIST) {
                nox_pop(vm, 1);
                nox_new_list(vm);
                nox_push_value(vm, -1);
                nox_set_field(vm, -3, uri);
            }
            nox_new_map(vm);
            pushRange(vm, name->line, name->start, name->end);
            nox_set_field(vm, -2, "range");
            setString(vm, "newText", text);
            nox_append(vm, -2);
            nox_pop(vm, 1);
        }
        nox_set_field(vm, -2, "changes");
        respond(server, id, 0, NULL);
    }
    free(text);
}

static void ignore(Server *server, int params, int id) {
    (void)server;
    (void)params;
    (void)id;
}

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
    {NULL, NULL},
};

/* The loop */

static bool startsWithNoCase(const char *text, const char *prefix) {
    for (; *prefix != '\0'; text++, prefix++) {
        if (tolower((unsigned char)*text) != tolower((unsigned char)*prefix)) {
            return false;
        }
    }
    return true;
}

// The body of the next message, to free; NULL when the input has ended.
static char *readMessage(void) {
    long length = -1;
    char line[512];
    for (;;) {
        if (fgets(line, sizeof(line), stdin) == NULL) {
            return NULL;
        }
        if (line[0] == '\r' || line[0] == '\n') {
            if (length >= 0) {
                break;
            }
            continue;
        }
        if (startsWithNoCase(line, "Content-Length:")) {
            length = strtol(line + 15, NULL, 10);
        }
    }
    char *body = (char *)malloc((size_t)length + 1);
    if (body == NULL || fread(body, 1, (size_t)length, stdin) != (size_t)length) {
        free(body);
        return NULL;
    }
    body[length] = '\0';
    return body;
}

// Handles one message: decoded, then given to the command of its method.
static int handle(Server *server, const char *body) {
    NoxVM *vm = server->vm;
    nox_set_top(vm, 0);
    nox_push_ref(vm, server->decode);
    nox_push_string(vm, body);
    if (nox_call(vm, 1) != NOX_OK || !nox_is_map(vm, 1)) {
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
#ifdef _WIN32
    // The headers end with \r\n, and a byte counted is a byte read.
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    Server server;
    memset(&server, 0, sizeof(server));
    NoxConfig config;
    nox_init_config(&config);
    config.error = quiet;  // Its compiles only try names (isName).
    server.vm = nox_new(&config);
    if (server.vm == NULL) {
        return 70;
    }
    nox_open_libs(server.vm);
    nox_get_module(server.vm, "json");
    nox_get_field(server.vm, -1, "decode");
    server.decode = nox_ref(server.vm, -1);
    nox_get_field(server.vm, -2, "encode");
    server.encode = nox_ref(server.vm, -1);
    nox_set_top(server.vm, 0);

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
    free(server.names);
    free(server.documents);
    for (int i = 0; i < server.moduleCount; i++) {
        free(server.modules[i]);
    }
    free(server.modules);
    nox_unref(server.vm, server.decode);
    nox_unref(server.vm, server.encode);
    nox_free(server.vm);
    return code;
}
