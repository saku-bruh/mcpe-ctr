#ifndef CPP_INPUT_H__
#define CPP_INPUT_H__

// Circle Pad Pro (CPP) camera-stick input over ir:USER, for Old 3DS
// (New 3DS uses the built-in C-Stick via irrst instead; the two
// services are mutually exclusive, so CPP is only attempted when
// irrst is unavailable/unused). OPT-IN ONLY: the worker (and its
// allocations: one 0x1000 shared page + 1 KB of packet buffers) runs
// solely while the user has selected the Circle Pad Pro control
// scheme; deselecting or exiting stops the thread and frees them.
// Background thread only: the main thread never blocks on IR except
// the bounded stop join on deselect/exit. Without an accessory the
// connect attempts back off (2 s doubling to 30 s) and feed zeros --
// no hang, no delay, no error surfaced to gameplay.
// Accessory itself is UNTESTED on hardware (none available);
// Azahar's ir:USER emulation exercised the connect/read/stop paths.

#ifdef MCPE_CIRCLE_PAD_PRO
void cppInputStart();   // idempotent, non-blocking; spawns the worker once
void cppInputStop();    // ASYNC: flags + detaches, never blocks the caller
bool cppInputStarted();
void cppInputRead(int& dx, int& dy); // circle-pad units (-156..156)

#else
inline void cppInputStart() {}
inline void cppInputStop() {}
inline bool cppInputStarted() { return false; }
inline void cppInputRead(int& dx, int& dy) { dx = dy = 0; }
#endif

#endif
