- sound (NDSP/CSND backend exists in SoundSystemCtr; needs hardware verification)
- controller input not be ignored (needs hardware verification)
- run at more than 40 fps — DONE in Azahar (O3DS mode, locked 60, incl. TAS-movie
  walking): removed the O3DS 30 FPS cap, chunk rebuilds ~5-6x cheaper
  (buried-block skip + brightness cache + fast faces), single-rebuild-per-frame
  budgets, striped minimap rebuilds, dt-integrated menu swipe. Real-hardware
  60 FPS still needs an on-device check: install the CIA, set gfx_debug:1 in
  options.txt, play a few minutes, then read perf_log.txt from the SD card
  (uDCmax/rebuildMs per window; aim: no window forcing fps below 60).
