#ifndef nox_profile_h
#define nox_profile_h

#include "common.h"

// What nox_profile_start has measured so far (see profile.c). The VM has
// one only while it profiles.
typedef struct sProfile Profile;

// Forgets the profile, if there is one: when the VM ends while profiling.
void noxFreeProfile(VM *vm);

#endif
