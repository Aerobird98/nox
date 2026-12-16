#ifndef nox_clock_h
#define nox_clock_h

// Seconds on a clock that only goes forward, from a start of its own: the
// finest the system offers (lib_time.c). time.clock() reads it, and so does
// the profiler.
double noxSteadySeconds(void);

#endif
