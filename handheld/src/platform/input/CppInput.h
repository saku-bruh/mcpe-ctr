#ifndef CPP_INPUT_H__
#define CPP_INPUT_H__

// Circle Pad Pro (CPP) camera-stick input over ir:USER, for Old 3DS
// (New 3DS uses the built-in C-Stick via irrst instead; the two
// services are mutually exclusive, so CPP is only attempted when
// irrst is unavailable/unused). Background thread only: the main
// thread never blocks on IR. Without an accessory attached the
// thread cycles connect attempts with bounded waits and feeds
// zeros -- no hang, no delay, no error surfaced to gameplay.
// Accessory itself is UNTESTED on hardware (none available);
// Azahar's ir:USER emulation exercises the connect/read/stop paths.

void cppInputStart();   // idempotent; spawns the worker once
void cppInputStop();    // bounded (<=1.5 s poll, then detach-leak)
bool cppInputStarted();
void cppInputRead(int& dx, int& dy); // circle-pad units (-156..156)

#endif
