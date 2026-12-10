#ifndef nox_number_h
#define nox_number_h

// Numbers to text and back in the notation of scripts, with '.' for the
// decimal point whatever C locale the application has chosen: setlocale()
// in the host, or uselocale() in one of its threads, changes what the C
// library reads and writes ("1,5" in a Hungarian locale), but a script
// means the same number everywhere. Safe to call from many threads.

#include <stddef.h>

// strtod() in the "C" locale.
double noxStringToNumber(const char *chars, char **end);

// snprintf() of [number] with "%.*g" (conversion 'g') or "%.*f" (conversion
// 'f') and the given precision, in the "C" locale: same return value.
int noxFormatDouble(char *out, size_t size, char conversion, int precision, double number);

#endif
