#ifndef CTR_FRAME_TIMING_H
#define CTR_FRAME_TIMING_H

#ifdef __3DS__
#include <3ds.h>

// Lightweight per-frame timing for the 3DS performance overlay.
// Call markStart(STAGE) before and markEnd(STAGE) after each pipeline step.
// The overlay reads lastMs[] which holds the previous frame's timings.
struct CtrFrameTiming {
	enum Stage {
		INPUT = 0,
		GPU_WAIT,   // present / swap
		NET,
		LR_TICK,    // levelRenderer tick
		LVL_TICK,   // level tick
		TICK,
		LIGHTS,
		SOUND,
		PICK,
		UDC,        // updateDirtyChunks
		SETUP,
		TERRAIN0,
		TERRAIN1,
		ENTITIES,
		PARTICLES,
		WATER,
		HAND,
		GUI,
		PRESENT,
		STAGE_COUNT
	};

	static const char* names[STAGE_COUNT];
	static float curMs[STAGE_COUNT];   // accumulating current frame
	static float lastMs[STAGE_COUNT];  // snapshotted previous frame
	static float winMaxMs[STAGE_COUNT]; // max lastMs since last perf-log reset
	static u64   stageStart[STAGE_COUNT];
	static float totalMs;
	static int   fps;

	// Frame-time percentiles + missed 33.3ms deadlines (locked-30
	// verification): ring of recent frame totals, miss tally by
	// worst stage. Consumed/reset by the perf-log writer per window.
	static float frameRing[240];
	static int   ringPos;
	static int   ringCount;
	static int   miss33Count;
	static int   missStageCount[STAGE_COUNT];
	static void frameStats(float& avg, float& p95, float& p99, float& max);
	static int consumeMiss33(const char*& worstStageName);

	// Internal FPS counter
	static float _fpsAcc;
	static int   _fpsFrames;
	static u64   _lastFrameTick;

	static inline float ticksToMs(u64 ticks) {
		return (float)ticks * 1000.0f / (float)SYSCLOCK_ARM11;
	}

	// Milliseconds spent in the current frame so far (since the
	// previous endFrame). Used to size per-frame work budgets from
	// the time really left.
	static inline float frameElapsedMs() {
		return ticksToMs(svcGetSystemTick() - _lastFrameTick);
	}

	static inline u64 frameStartTick() {
		return _lastFrameTick;
	}

	// Idle ticks accumulated by the main loop this frame interval
	// (vblank wait inside swap + pacing sleep), consumed by the
	// rebuild-budget estimator so frame-time EMA measures busy
	// time only.
	static s64 idleTicksAcc;
	static inline void addIdleTicks(s64 t) { idleTicksAcc += t; }
	static inline s64 takeIdleTicks() { s64 v = idleTicksAcc; idleTicksAcc = 0; return v; }

	static inline void markStart(Stage s) {
		stageStart[s] = svcGetSystemTick();
	}

	static inline void markEnd(Stage s) {
		u64 elapsed = svcGetSystemTick() - stageStart[s];
		curMs[s] += ticksToMs(elapsed);
	}

	// Call once per frame at the very end
	static void endFrame() {
		u64 now = svcGetSystemTick();
		totalMs = ticksToMs(now - _lastFrameTick);
		_lastFrameTick = now;

		// Copy current -> last, reset current
		for (int i = 0; i < STAGE_COUNT; i++) {
			lastMs[i] = curMs[i];
			curMs[i] = 0;
			if (lastMs[i] > winMaxMs[i]) winMaxMs[i] = lastMs[i];
		}

		frameRing[ringPos] = totalMs;
		ringPos = (ringPos + 1) % 240;
		if (ringCount < 240) ringCount++;
		if (totalMs > 34.5f) { // two vblanks at 59.83Hz = 33.43ms; margin above
			miss33Count++;
			int worst = 0;
			for (int i = 1; i < STAGE_COUNT; i++)
				if (lastMs[i] > lastMs[worst]) worst = i;
			missStageCount[worst]++;
		}

		// FPS counter
		_fpsAcc += totalMs * 0.001f;
		_fpsFrames++;
		if (_fpsAcc >= 1.0f) {
			fps = _fpsFrames;
			_fpsFrames = 0;
			_fpsAcc -= 1.0f;
		}
	}

	static void init() {
		for (int i = 0; i < STAGE_COUNT; i++) {
			curMs[i] = 0;
			lastMs[i] = 0;
			winMaxMs[i] = 0;
			stageStart[i] = 0;
		}
		totalMs = 0;
		fps = 0;
		_fpsAcc = 0;
		_fpsFrames = 0;
		_lastFrameTick = svcGetSystemTick();
	}
};

#else // !__3DS__

// No-op stub for non-3DS platforms
struct CtrFrameTiming {
	enum Stage {
		INPUT = 0, GPU_WAIT, NET, LR_TICK, LVL_TICK, TICK, LIGHTS, SOUND,
		PICK, UDC, SETUP, TERRAIN0, TERRAIN1, ENTITIES, PARTICLES, WATER,
		HAND, GUI, PRESENT, STAGE_COUNT
	};
	static inline void markStart(Stage) {}
	static inline void markEnd(Stage) {}
	static inline void endFrame() {}
	static inline void init() {}
	static inline void frameStats(float& avg, float& p95, float& p99, float& max) { avg = p95 = p99 = max = 0; }
	static inline int consumeMiss33(const char*& worstStageName) { worstStageName = "-"; return 0; }
	static inline float frameElapsedMs() { return 0; }
	static inline unsigned long long frameStartTick() { return 0; }
	static inline void addIdleTicks(long long) {}
	static inline long long takeIdleTicks() { return 0; }
};

#endif // __3DS__
#endif // CTR_FRAME_TIMING_H
