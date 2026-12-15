#ifndef NET_MINECRAFT_WORLD_LEVEL_CHUNK__ChunkCache_H__
#define NET_MINECRAFT_WORLD_LEVEL_CHUNK__ChunkCache_H__

//package net.minecraft.world.level.chunk;

#include "ChunkSource.h"
#include "storage/ChunkStorage.h"
#include "EmptyLevelChunk.h"
#include "../Level.h"
#include "../LevelConstants.h"
#include "../../../platform/time.h"

class ChunkCache: public ChunkSource {
    //static const int CHUNK_CACHE_WIDTH = CHUNK_CACHE_WIDTH; // WAS 32;
    static const int MAX_SAVES = 2;
public:
    ChunkCache(Level* level_, ChunkStorage* storage_, ChunkSource* source_)
	:	xLast(-999999999),
		zLast(-999999999),
		last(NULL),
		level(level_),
		storage(storage_),
		source(source_)
	{
		isChunkCache = true;
        //emptyChunk = new EmptyLevelChunk(level_, emptyChunkBlocks, 0, 0);
		emptyChunk = new EmptyLevelChunk(level_, NULL, 0, 0);
		memset(chunks, 0, sizeof(LevelChunk*) * CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH);
    }

	~ChunkCache() {
		delete source;
		delete emptyChunk;

		for (int i = 0; i < CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH; i++)
		{
			if (chunks[i])
			{
				chunks[i]->deleteBlockData();
				delete chunks[i];
			}
		}
	}

    bool fits(int x, int z) {
        return (x >= 0 && z >= 0 && x < CHUNK_CACHE_WIDTH && z < CHUNK_CACHE_WIDTH);
    }

    bool hasChunk(int x, int z) {
		// with a fixed world size, chunks outside the fitting area are always available (emptyChunks)
        if (!fits(x, z)) return true;

        if (x == xLast && z == zLast && last != NULL) {
            return true;
        }
        int xs = x & (CHUNK_CACHE_WIDTH - 1);
        int zs = z & (CHUNK_CACHE_WIDTH - 1);
        int slot = xs + zs * CHUNK_CACHE_WIDTH;
        return chunks[slot] != NULL && (chunks[slot] == emptyChunk || chunks[slot]->isAt(x, z));
    }

    LevelChunk* create(int x, int z) {
        return getChunk(x, z);
    }

	// Load-stage timing (read from save vs generate from seed), accumulated
	// across getChunk calls; reported at the end of prepareLevel.
	static double& statReadMs() { static double v = 0; return v; }
	static double& statGenMs() { static double v = 0; return v; }
	static int& statReadCount() { static int v = 0; return v; }
	static int& statGenCount() { static int v = 0; return v; }
	// Deferred post-load light-enqueue processing (busy ms + chunks done).
	static double& statEnqueueMs() { static double v = 0; return v; }
	static int& statEnqueueCount() { static int v = 0; return v; }
	static void resetLoadStats() { statReadMs() = 0; statGenMs() = 0; statReadCount() = 0; statGenCount() = 0; statEnqueueMs() = 0; statEnqueueCount() = 0; }

    LevelChunk* getChunk(int x, int z) {
		//static Stopwatch sw;
		//sw.start();

		if (x == xLast && z == zLast && last != NULL) {
            return last;
        }
		if (!fits(x, z)) return emptyChunk;
        //if (!level->isFindingSpawn && !fits(x, z)) return emptyChunk;
        int xs = x & (CHUNK_CACHE_WIDTH - 1);
        int zs = z & (CHUNK_CACHE_WIDTH - 1);
        int slot = xs + zs * CHUNK_CACHE_WIDTH;
        if (!hasChunk(x, z)) {
            if (chunks[slot] != NULL) {
#if defined(MCPE_DEBUG_LOGS) && defined(MCPE_TEST_EVICT_LOG)
                LOGE("[TEST] evict chunk (%d,%d) edited=%d unsaved=%d\n", chunks[slot]->x, chunks[slot]->z, chunks[slot]->edited ? 1 : 0, chunks[slot]->unsaved ? 1 : 0);
                {
                    FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
                    if (f) { fprintf(f, "EVICT_SAVE chunk=%d,%d edited=%d unsaved=%d\n", chunks[slot]->x, chunks[slot]->z, chunks[slot]->edited ? 1 : 0, chunks[slot]->unsaved ? 1 : 0); fclose(f); }
                }
#endif
                chunks[slot]->unload();
                save(chunks[slot]);
                saveEntities(chunks[slot]);
            }

            const float loadT0 = getTimeS();
            LevelChunk* newChunk = load(x, z);
            const float loadT1 = getTimeS();
			bool updateLights = false;
            if (newChunk == NULL) {
                if (source == NULL) {
                    newChunk = emptyChunk;
                } else {
                    newChunk = source->getChunk(x, z);
                }
                statGenMs() += (double)(getTimeS() - loadT1) * 1000.0;
                statGenCount()++;
            } else {
                statReadMs() += (double)(loadT1 - loadT0) * 1000.0;
                statReadCount()++;
				//return emptyChunk;
				updateLights = true;
            }
            chunks[slot] = newChunk;
            newChunk->lightLava();

			// Skip the whole loop when light updates are disabled (prepareLevel
			// load path): every updateLight() call would return immediately
			// (~33k wasted calls per chunk). Stored light comes from the save.
			// Otherwise DEFER the per-column enqueue loop to tick(): run
			// synchronously here it cost tens of ms inside whatever tick
			// happened to load the chunk (HW trapdoor-area spikes:
			// tickmax 84-122 ms with all sub-timers idle). The saved
			// light is already correct; this pass only re-derives it for
			// border consistency, so spreading it over ticks (bounded
			// in tick()) changes nothing visible.
			if (updateLights && level->isUpdateLightsEnabled())
			{
				_pendingLight.push_back(PendingLight(x, z));
			}

            if (chunks[slot] != NULL) {
                chunks[slot]->load();
            }

            if (!chunks[slot]->terrainPopulated && hasChunk(x + 1, z + 1) && hasChunk(x, z + 1) && hasChunk(x + 1, z)) postProcess(this, x, z);
            if (hasChunk(x - 1, z) && !getChunk(x - 1, z)->terrainPopulated && hasChunk(x - 1, z + 1) && hasChunk(x, z + 1) && hasChunk(x - 1, z)) postProcess(this, x - 1, z);
            if (hasChunk(x, z - 1) && !getChunk(x, z - 1)->terrainPopulated && hasChunk(x + 1, z - 1) && hasChunk(x, z - 1) && hasChunk(x + 1, z)) postProcess(this, x, z - 1);
            if (hasChunk(x - 1, z - 1) && !getChunk(x - 1, z - 1)->terrainPopulated && hasChunk(x - 1, z - 1) && hasChunk(x, z - 1) && hasChunk(x - 1, z)) postProcess(this, x - 1, z - 1);
        }
        xLast = x;
        zLast = z;
        last = chunks[slot];

		//sw.stop();
		//sw.printEvery(500000, "ChunkCache::load: ");

        return chunks[slot];
    }

	Biome::MobList getMobsAt(const MobCategory& mobCategory, int x, int y, int z) {
		return source->getMobsAt(mobCategory, x, y, z);
	}

    void postProcess(ChunkSource* parent, int x, int z) {
		if (!fits(x, z)) return;
        LevelChunk* chunk = getChunk(x, z);
        if (!chunk->terrainPopulated) {
            chunk->terrainPopulated = true;
            if (source != NULL) {
                source->postProcess(parent, x, z);
				chunk->clearUpdateMap();
				// Population edits (trees/water/snow via setTile) are not
				// player edits: only later changes set `edited` again.
				chunk->edited = false;
            }
        }
    }

    //bool save(bool force, ProgressListener progressListener) {
    //    int saves = 0;
    //    int count = 0;
    //    if (progressListener != NULL) {
    //        for (int i = 0; i < chunks.length; i++) {
    //            if (chunks[i] != NULL && chunks[i].shouldSave(force)) {
    //                count++;
    //            }
    //        }
    //    }
    //    int cc = 0;
    //    for (int i = 0; i < chunks.length; i++) {
    //        if (chunks[i] != NULL) {
    //            if (force && !chunks[i].dontSave) saveEntities(chunks[i]);
    //            if (chunks[i].shouldSave(force)) {
    //                save(chunks[i]);
    //                chunks[i].unsaved = false;
    //                if (++saves == MAX_SAVES && !force) return false;
    //                if (progressListener != NULL) {
    //                    if (++cc % 10 == 0) {
    //                        progressListener.progressStagePercentage(cc * 100 / count);
    //                    }
    //                }
    //            }
    //        }
    //    }

    //    if (force) {
    //        if (storage == NULL) return true;
    //        storage.flush();
    //    }
    //    return true;
    //}

    // Deferred per-column light enqueue for chunks loaded in
    // getChunk() (see there). Coordinates only: safe if the chunk
    // is evicted meanwhile (entry dropped; reload re-enqueues).
    struct PendingLight {
        int x, z;
        int cx, cz, cy;
        bool started;
        PendingLight(int x_, int z_) : x(x_), z(z_), cx(0), cz(0), cy(0), started(false) {}
    };
    std::vector<PendingLight> _pendingLight;

    // Process deferred light-enqueue columns for up to budgetS
    // seconds; returns entries still pending. Busy time accumulates
    // into statEnqueueMs (per finished chunk: statEnqueueCount).
    int processPendingLightBudget(float budgetS) {
        const float t0 = getTimeS();
        while (!_pendingLight.empty()) {
            PendingLight& p = _pendingLight.front();
            if (!level->hasChunkAt(p.x * 16, Level::DEPTH / 2, p.z * 16)) {
                _pendingLight.erase(_pendingLight.begin());
                continue;
            }
            bool done = false;
            while (!done) {
                const int wx = p.x * 16 + p.cx;
                const int wz = p.z * 16 + p.cz;
                if (!p.started) {
                    p.cy = level->getHeightmap(wx, wz);
                    p.started = true;
                }
                for (; p.cy >= 0; p.cy--) {
                    level->updateLight(LightLayer::Sky, wx, p.cy, wz, wx, p.cy, wz);
                    level->updateLight(LightLayer::Block, wx - 1, p.cy, wz - 1, wx + 1, p.cy, wz + 1);
                    if (getTimeS() - t0 > budgetS) {
                        statEnqueueMs() += (double)(getTimeS() - t0) * 1000.0;
                        return (int)_pendingLight.size();
                    }
                }
                p.cz++;
                p.started = false;
                if (p.cz >= 16) {
                    p.cz = 0;
                    p.cx++;
                    if (p.cx >= 16)
                        done = true;
                }
            }
            _pendingLight.erase(_pendingLight.begin());
            statEnqueueCount()++;
        }
        statEnqueueMs() += (double)(getTimeS() - t0) * 1000.0;
        return 0;
    }

    void processPendingLight() { processPendingLightBudget(0.004f); }

    bool tick() {
        if (storage != NULL) storage->tick();
        processPendingLight();
        return source->tick();
    }

    bool shouldSave() {
        return true;
    }

    std::string gatherStats() {
        return "ChunkCache: 1024";
    }
	
	void flush() {
		if (storage != NULL) storage->flush();
	}

	// TEST ONLY helper (called only under MCPE_TEST_EDIT_AT_LOAD):
	// actually edit the first N cached chunks (clear centre block)
	// so eviction/quit saves of them are observable afterwards.
	void testEditFirstN(int n) {
		int marked = 0;
		for (int slot = 0; slot < CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH && marked < n; ++slot) {
			LevelChunk* c = chunks[slot];
			if (!c || c == emptyChunk)
				continue;
			// y=20: deep enough that neighbour population decoration
			// (trees/snow at the surface) cannot overwrite the edit.
			level->setTile(c->x * 16 + 8, 20, c->z * 16 + 8, 0);
			c->edited = true;
			c->unsaved = true;
			marked++;
#ifdef MCPE_DEBUG_LOGS
			FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
			if (f) { fprintf(f, "EDIT chunk=%d,%d local=8,20,8\n", c->x, c->z); fclose(f); }
#endif
		}
	}

	// TEST ONLY (MCPE_TEST_EVICT_NOW): saturate the IO queue with
	// slow writes of the first marked chunks, then evict-save one
	// more marked chunk and destroy it -- exactly the getChunk slot
	// replacement sequence -- under a full queue.
	void testSaturateAndEvict() {
		int queued = 0;
		LevelChunk* victim = NULL;
		int victimSlot = -1;
		for (int slot = 0; slot < CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH; ++slot) {
			LevelChunk* c = chunks[slot];
			if (!c || c == emptyChunk || !c->edited)
				continue;
			if (queued < 8) {
				save(c);
				queued++;
			} else if (!victim) {
				victim = c;
				victimSlot = slot;
			}
		}
		if (victim) {
#ifdef MCPE_DEBUG_LOGS
			FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
			if (f) { fprintf(f, "EVICT_SAVE chunk=%d,%d edited=%d unsaved=%d\n", victim->x, victim->z, 1, victim->unsaved ? 1 : 0); fclose(f); }
#endif
			victim->unload();
			save(victim);
			saveEntities(victim);
			delete victim;
			chunks[victimSlot] = NULL;
		}
	}

	void saveAll(bool onlyUnsaved) {
		if (storage != NULL) {
#if defined(MCPE_TEST_EDIT_N)
			testEditFirstN(MCPE_TEST_EDIT_N);
#endif
			// Iterate cache slots directly. The old gather called
			// level->getChunk(x, z) for x,z in 0..15 -- WORLD chunk
			// coords, not slots -- so every miss loaded or GENERATED
			// a chunk (~24ms+ each, plus decoration/light work and an
			// evict-save of the slot's previous occupant): up to 256
			// generations at exit, the >55s START+SELECT freeze.
			// beginQuitSave/gatherUnsavedChunks already iterate slots
			// for exactly this reason; do the same here.
			std::vector<LevelChunk*> out;
			for (int slot = 0; slot < CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH; ++slot) {
				LevelChunk* chunk = chunks[slot];
				if (!chunk || chunk == emptyChunk)
					continue;
				if (onlyUnsaved && !chunk->shouldSave(false))
					continue;
				out.push_back(chunk);
			}
			storage->saveAll(level, out);
		}
	}

	// Quit-save plumbing (Saving world screen; see ChunkStorage).
	int beginQuitSave() {
		if (!storage) return 0;
#if defined(MCPE_TEST_EDIT_N)
		// TEST ONLY: actually edit the first N cached chunks (clear one
		// block in each centre) so a quit-save that drops/slows them is
		// observable in write counts and on reload. Slot iteration is
		// required: gatherUnsavedChunks only returns shouldSave chunks.
		testEditFirstN(MCPE_TEST_EDIT_N);
#endif
		std::vector<LevelChunk*> chunks;
		gatherUnsavedChunks(chunks);
		return storage->beginQuitSave(level, chunks);
	}

	int queueQuitBatch(int maxChunks) {
		return storage ? storage->queueQuitBatch(maxChunks) : 0;
	}

	int quitSavePendingCount() {
		return storage ? storage->quitSavePendingCount() : 0;
	}

	void resetQuitSave() {
		if (storage) storage->resetQuitSave();
	}

	int countEditedUnsaved() {
		if (!storage) return 0;
		std::vector<LevelChunk*> chunks;
		gatherUnsavedChunks(chunks);
		return storage->countEditedUnsaved(chunks);
	}

	bool ioIdle() { return !storage || storage->ioIdle(); }

	bool openWorldFile() { return !storage || storage->openWorldFile(); }
	bool stopIoThread() { return !storage || storage->stopIoThread(); }

	void getIoLeaveStats(int& alive, int& written, int& failed, int& maxWriteMs, int& lastMs, int& lastOk,
		int& depth, int& busy, int& msSinceDone, int& timeoutWakes) {
		if (storage) storage->getIoLeaveStats(alive, written, failed, maxWriteMs, lastMs, lastOk, depth, busy, msSinceDone, timeoutWakes);
		else { alive = 0; written = 0; failed = 0; maxWriteMs = 0; lastMs = 0; lastOk = 0; depth = 0; busy = 0; msSinceDone = 0; timeoutWakes = 0; }
	}
	void getIoBusyDesc(char* buf, size_t bufLen) {
		if (storage) storage->getIoBusyDesc(buf, bufLen);
		else if (bufLen) buf[0] = '\0';
	}
	// Quit drain (Level::saveGame): process deferred light-enqueue
	// columns with a slice budget; returns entries still pending.
	int pendingLightCount() { return (int)_pendingLight.size(); }
	int flushPendingLight(float budgetS) { return processPendingLightBudget(budgetS); }
private:
	// Iterate cache slots directly: level->getChunk would trigger loads
	// (with light loops) for any slot holding a different coord.
	void gatherUnsavedChunks(std::vector<LevelChunk*>& out) {
		for (int slot = 0; slot < CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH; ++slot) {
			LevelChunk* chunk = chunks[slot];
			if (chunk && chunk != emptyChunk && chunk->shouldSave(false))
				out.push_back(chunk);
		}
	}

public:
	// Generation/population writes blocks through the same setTile paths
	// as gameplay, so clear `edited` once a chunk is fully populated;
	// only post-generation edits count as edited for the quit save.
	void clearEditedFlags() {
		for (int slot = 0; slot < CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH; ++slot) {
			if (chunks[slot])
				chunks[slot]->edited = false;
		}
	}
private:

    LevelChunk* load(int x, int z) {
        if (storage == NULL) return emptyChunk;
		if (x < 0 || x >= CHUNK_CACHE_WIDTH || z < 0 || z >= CHUNK_CACHE_WIDTH)
		{
			return emptyChunk;
		}
        //try {
            LevelChunk* levelChunk = storage->load(level, x, z);
            if (levelChunk != NULL) {
                levelChunk->lastSaveTime = level->getTime();
            }
            return levelChunk;
        //} catch (Exception e) {
        //    e.printStackTrace();
        //    return emptyChunk;
        //}
    }

    void saveEntities(LevelChunk* levelChunk) {
        if (storage == NULL) return;
        //try {
            storage->saveEntities(level, levelChunk);
        //} catch (Error e) {
        //    e.printStackTrace();
        //}
    }

    void save(LevelChunk* levelChunk) {
        if (storage == NULL) return;
        //try {
            levelChunk->lastSaveTime = level->getTime();
            storage->save(level, levelChunk);
        //} catch (IOException e) {
        //    e.printStackTrace();
        //}
    }

public:
	int xLast;
    int zLast;
private:
	//unsigned char emptyChunkBlocks[LevelChunk::ChunkBlockCount];
    LevelChunk* emptyChunk;
    ChunkSource* source;
    ChunkStorage* storage;
    LevelChunk* chunks[CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH];
    Level* level;

    LevelChunk* last;

};

#endif /*NET_MINECRAFT_WORLD_LEVEL_CHUNK__ChunkCache_H__*/
