#ifndef nox_debugger_h
#define nox_debugger_h

#include "common.h"

// What nox_debug_attach keeps (see debugger.c). The VM has one only while
// a debugger is attached.
typedef struct sDebugger Debugger;

// Forgets the debugger, if there is one: when it is detached, or the VM
// ends with it attached.
void noxFreeDebugger(VM *vm);

// Writes down the error being raised (vm->lastError) into vm->report, as
// nox_set_report says; called where it is raised, before the functions
// unwind, on a stack window of its own.
void noxWriteReport(VM *vm);
void noxFreeReport(VM *vm);

#endif
