#ifndef nox_profile_h
#define nox_profile_h

#include "common.h"

// What nox_profile_start has measured so far (see profile.c). The VM has
// one only while it profiles.
typedef struct sProfile Profile;

// The compiler tells the profile every line it marks in [module], so that
// a line that never runs is known as well as one that does.
void noxProfileLine(VM *vm, const char *module, int line);

// Forgets the profile, if there is one: when the VM ends while profiling.
void noxFreeProfile(VM *vm);

#endif
