#ifndef nox_utf8_h
#define nox_utf8_h

#include <stdint.h>

// What a hexadecimal digit is worth; -1 for any other character.
static inline int noxHexDigit(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

// Writes the character [code] as UTF-8 into [bytes] (room for 4) and
// returns how many bytes it takes.
static inline int noxEncodeUtf8(uint32_t code, char *bytes) {
    if (code < 0x80) {
        bytes[0] = (char)code;
        return 1;
    }
    int count = code < 0x800 ? 2 : code < 0x10000 ? 3
                                                  : 4;
    // The last bytes hold six bits each; the first says how many follow.
    for (int i = count - 1; i > 0; i--) {
        bytes[i] = (char)(0x80 | (code & 0x3F));
        code >>= 6;
    }
    static const uint8_t first[] = {0, 0, 0xC0, 0xE0, 0xF0};
    bytes[0] = (char)(first[count] | code);
    return count;
}

#endif
