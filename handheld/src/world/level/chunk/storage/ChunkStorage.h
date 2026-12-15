#ifndef NET_MINECRAFT_WORLD_LEVEL_CHUNK_STORAGE__ChunkStorage_H__
#define NET_MINECRAFT_WORLD_LEVEL_CHUNK_STORAGE__ChunkStorage_H__

//package net.minecraft.world.level.chunk.storage;

class Level;
class LevelChunk;

/**@todo: load, save* threw exceptions - I think we need to substitute
		  it for something else since it hasn't very good support on
		  all embedded devices */

/*was-interface*/
class ChunkStorage {
public:
    virtual ~ChunkStorage() {}
    virtual LevelChunk* load(Level* level, int x, int z) {
		return NULL;
	}
	virtual void save(Level* level, LevelChunk* levelChunk) {}
	virtual void saveEntities(Level* level, LevelChunk* levelChunk) {}
	virtual void saveAll(Level* level, std::vector<LevelChunk*>& levelChunks) {
		for (unsigned int i = 0; i < levelChunks.size(); ++i) save(level, levelChunks[i]);
	}
    
	virtual void tick() {}
	virtual void flush() {}

	// Quit-save plumbing (Saving world screen): queue only edited chunks
	// gradually (a few per tick so the IO queue never overflows into
	// synchronous writes), report whether the IO queue has drained,
	// count edited chunks still waiting to be written.
	virtual int saveEditedOnly(Level* level, std::vector<LevelChunk*>& levelChunks) { return 0; }
	virtual int beginQuitSave(Level* level, std::vector<LevelChunk*>& levelChunks) { return 0; }
	virtual int queueQuitBatch(int maxChunks) { return 0; }
	virtual int quitSavePendingCount() { return 0; }
	virtual void resetQuitSave() {}
	virtual int countEditedUnsaved(std::vector<LevelChunk*>& levelChunks) { return 0; }
	virtual bool ioIdle() { return true; }
	// Open (or create) the world's chunk file ONCE, before generation
	// starts. False = refused (unreadable): the caller must not enter
	// the world and must not write anything for it.
	virtual bool openWorldFile() { return true; }
	// Exit teardown: stop the background IO thread after its final
	// flush. Returns false only on timeout (caller must not return
	// from main with the thread still running).
	virtual bool stopIoThread() { return true; }
	// Leave-save diagnostics for perf_log (written by pollLeaveSave,
	// throttled): IO thread alive, chunk write counters, last/max ms.
	virtual void getIoLeaveStats(int& alive, int& written, int& failed, int& maxWriteMs, int& lastMs, int& lastOk,
		int& depth, int& busy, int& msSinceDone, int& timeoutWakes) {
		alive = 0; written = 0; failed = 0; maxWriteMs = 0; lastMs = 0; lastOk = 0;
		depth = 0; busy = 0; msSinceDone = 0; timeoutWakes = 0;
	}
	virtual void getIoBusyDesc(char* buf, size_t bufLen) {
		if (bufLen) buf[0] = '\0';
	}
};

#endif /*NET_MINECRAFT_WORLD_LEVEL_CHUNK_STORAGE__ChunkStorage_H__*/
