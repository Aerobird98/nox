/* What the servers of the nox command for editors share: messages of JSON,
   each after a Content-Length header, on standard input and output. The
   language server (lsp.c) and the debug adapter (dap.c) speak them; a VM
   of the server's own reads and writes the JSON with its json module. */

#ifndef nox_cli_protocol_h
#define nox_cli_protocol_h

#include <stdbool.h>
#include <stddef.h>

#include "nox.h"

// The VM that reads and writes the messages, and its json functions.
typedef struct {
    NoxVM *vm;
    NoxHandle *decode;
    NoxHandle *encode;
} Channel;

// Sets standard input and output up for messages (binary on Windows: a
// byte counted is a byte read) and makes [vm] the channel's.
void openChannel(Channel *channel, NoxVM *vm);
void closeChannel(Channel *channel);

// The body of the next message, to free; NULL when the input has ended.
char *readMessage(void);
// Pushes the message [body] decoded; false (and nothing pushed) if it is
// no JSON map.
bool decodeMessage(const Channel *channel, const char *body);
// The value on top of the channel's stack as JSON text to free, popped;
// "null" for nil.
char *encodeTop(const Channel *channel);
// Writes one message: [body] after its header.
void sendText(const char *body);

// Fields of the map at [index]: a string copied (NULL if none), a number
// (-1 if none) and a boolean ([otherwise] if none). The setters set a field
// of the map on top.
char *stringField(NoxVM *vm, int index, const char *key);
int numberField(NoxVM *vm, int index, const char *key);
bool boolField(NoxVM *vm, int index, const char *key, bool otherwise);
// The items of the list field [key] of the map at [index] as text, copied
// (a NULL-ended array, NULL if none), and how many there are in [count];
// freeStrings lets them go.
char **stringsField(NoxVM *vm, int index, const char *key, int *count);
void freeStrings(char **strings, int count);
void setString(NoxVM *vm, const char *key, const char *value);
void setNumber(NoxVM *vm, const char *key, double value);
void setBool(NoxVM *vm, const char *key, bool value);
// Pushes item [i] of the list on top.
void pushItem(NoxVM *vm, int i);

// Whether two paths name the same file: slashes either way, and on Windows
// in any case.
bool samePath(const char *a, const char *b);

#endif
