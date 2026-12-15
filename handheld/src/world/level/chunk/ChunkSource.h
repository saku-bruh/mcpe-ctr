#ifndef NET_MINECRAFT_WORLD_LEVEL_CHUNK__ChunkSource_H__
#define NET_MINECRAFT_WORLD_LEVEL_CHUNK__ChunkSource_H__

//package net.minecraft.world.level.chunk;

#include <string>
#include "../biome/Biome.h"

class ProgressListener;
class LevelChunk;

class ChunkSource
{
public:
	bool isChunkCache;

	ChunkSource()
	:	isChunkCache(false)
	{}

	virtual ~ChunkSource(){}

	virtual bool hasChunk(int x, int y) = 0;

    virtual LevelChunk* getChunk(int x, int z) = 0;

    virtual LevelChunk* create(int x, int z) = 0;

    virtual void postProcess(ChunkSource* parent, int x, int z) = 0;

    //virtual bool save(bool force, ProgressListener* progressListener) = 0;

    virtual bool tick() = 0;

    virtual bool shouldSave() = 0;
	virtual void saveAll(bool onlyUnsaved) {}
	virtual void flush() {}
	// Quit-save plumbing (see ChunkStorage): queue edited chunks only,
	// poll IO drain without blocking, count edited chunks left unsaved.
	virtual int beginQuitSave() { return 0; }
	virtual int queueQuitBatch(int maxChunks) { return 0; }
	virtual int quitSavePendingCount() { return 0; }
	virtual void resetQuitSave() {}
	virtual int countEditedUnsaved() { return 0; }
	virtual bool ioIdle() { return true; }
	virtual bool openWorldFile() { return true; }
	virtual bool stopIoThread() { return true; }
	virtual void getIoLeaveStats(int& alive, int& written, int& failed, int& maxWriteMs, int& lastMs, int& lastOk,
		int& depth, int& busy, int& msSinceDone, int& timeoutWakes) {
		alive = 0; written = 0; failed = 0; maxWriteMs = 0; lastMs = 0; lastOk = 0;
		depth = 0; busy = 0; msSinceDone = 0; timeoutWakes = 0;
	}
	virtual void getIoBusyDesc(char* buf, size_t bufLen) {
		if (bufLen) buf[0] = '\0';
	}
	// Deferred post-load light enqueue (ChunkCache): pending count
	// and bounded flush for the quit-save drain.
	virtual int pendingLightCount() { return 0; }
	virtual int flushPendingLight(float budgetS) { (void)budgetS; return 0; }
	virtual void clearEditedFlags() {}

	virtual Biome::MobList getMobsAt(const MobCategory& mobCategory, int x, int y, int z) = 0;

    /**
     * Returns some stats that are rendered when the user holds F3.
     */
    virtual std::string gatherStats() = 0;
};

#endif /*NET_MINECRAFT_WORLD_LEVEL_CHUNK__ChunkSource_H__*/
