- sound (NDSP/CSND backend exists in SoundSystemCtr; needs hardware verification)
- controller input not be ignored (needs hardware verification)
- run at more than 40 fps — DONE in Azahar (O3DS mode, locked 60, incl. TAS-movie
  walking): removed the O3DS 30 FPS cap, chunk rebuilds ~5-6x cheaper
  (buried-block skip + brightness cache + fast faces), single-rebuild-per-frame
  budgets, fog-derived VBO eviction (bounds linear RAM; fog end clamped so
  evicted chunks are always fully fogged), striped minimap rebuilds,
  dt-integrated menu swipe.
- Real-hardware check (install CIA, set gfx_debug:1 in options.txt, play a few
  minutes incl. creating a NEW world, then read perf_log.txt from SD):
  * heapUsed/heapFree/linFree trends (heapFree=fordblks omits unclaimed sbrk
    heap — watch heapUsed growth + linFree floor staying well above 0)
  * uDCmax/tickmax windows and rebuilds/rebuildMs (pass: fps stays 60)
  * new-world creation peak memory (no holes in the fresh spawn view)
  * sky depth: both eyes / 3D slider on — terrain must cover the sky quad,
    no stale-depth rejection or ghosting between frames
  * HOME/power menu: open it mid-game (previous build crashed the console in
    libctru's GSP thread there) and resume
