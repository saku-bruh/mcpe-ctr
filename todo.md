- sound (NDSP/CSND backend exists in SoundSystemCtr; needs hardware verification)
- controller input not be ignored (needs hardware verification)
- run at more than 40 fps — DONE in Azahar (O3DS mode, locked 60): removed the
  O3DS 30 FPS cap, chunk rebuilds are ~6x cheaper (buried-block skip +
  brightness cache), main-menu world-list swipe is dt-integrated at render
  rate. Real-hardware 60 FPS still needs an on-device check with the debug
  overlay / perf_log.txt (gfx_debug:1 in options.txt).
