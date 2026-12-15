#if !defined(DEMO_MODE) && !defined(APPLE_DEMO_PROMOTION)

#ifndef NET_MINECRAFT_WORLD_LEVEL_STORAGE__ExternalFileLevelStorage_H__
#define NET_MINECRAFT_WORLD_LEVEL_STORAGE__ExternalFileLevelStorage_H__

//package net.minecraft.world.level.storage;

#include <atomic>
#include <vector>
#include <list>
#include <deque>
#include <string>
#ifdef __3DS__
#include <pthread.h>
#endif

//#include "com/mojang/nbt/CompoundTag.h"
#include "LevelStorage.h"
#include "../chunk/storage/ChunkStorage.h"

class Player;
class Dimension;
class RegionFile;


typedef struct UnsavedLevelChunk
{
	int				pos;
	RakNet::TimeMS	addedToList;
	LevelChunk*		chunk;
} UnsavedLevelChunk;

typedef std::list<UnsavedLevelChunk> UnsavedChunkList;

// Save timing stats (filled by the background writer; read by perf_log).
struct ExternalFileSaveStats {
	float serializeMsTotal;
	float writeMsTotal;
	float maxWriteMs;
	int chunksWritten;
	int chunksFailed;
	float lastWriteMs;
	int lastWriteOk;
	ExternalFileSaveStats() : serializeMsTotal(0), writeMsTotal(0), maxWriteMs(0), chunksWritten(0), chunksFailed(0), lastWriteMs(0), lastWriteOk(0) {}
};
ExternalFileSaveStats getExternalFileSaveStats();

/*public*/
class ExternalFileLevelStorage:
		public LevelStorage,
		public ChunkStorage
		//public PlayerIO
{
public:
    ExternalFileLevelStorage(const std::string& levelId, const std::string& fullPath);
	virtual ~ExternalFileLevelStorage();

    LevelData* prepareLevel(Level* level);

	//throws LevelConflictException
    void checkSession() {}

    ChunkStorage* createChunkStorage(Dimension* dimension) { return this; }

    void saveLevelData(LevelData& levelData, std::vector<Player*>* players);
    // PlayerIO getPlayerIO() { return this; }
	// CompoundTag loadPlayerDataTag(std::string playerName) { return NULL; }

    void closeAll() {}

	static bool readLevelData(const std::string& directory, LevelData& dest);
	static bool readPlayerData(const std::string& filename, LevelData& dest);
	static bool writeLevelData(const std::string& datFileName, LevelData& dest, const std::vector<Player*>* players);
	static void saveLevelData(const std::string& directory, LevelData& levelData, std::vector<Player*>* players);

    int savePendingUnsavedChunks(int maxCount);
    int savePendingUnsavedChunks(int maxCount, RakNet::TimeMS minAgeMs, bool editedOnly = false);

	//
	// ChunkStorage methods
	//
	virtual LevelChunk* load(Level* level, int x, int z);
	void save(Level* level, LevelChunk* levelChunk);
	// @note, loadEntities and saveEntities dont use second parameter
	void loadEntities(Level* level, LevelChunk* levelChunk);
	void saveEntities(Level* level, LevelChunk* levelChunk);
	void saveGame(Level* level);
    void saveAll(Level* level, std::vector<LevelChunk*>& levelChunks);
	virtual int saveEditedOnly(Level* level, std::vector<LevelChunk*>& levelChunks);
	virtual int beginQuitSave(Level* level, std::vector<LevelChunk*>& levelChunks);
	virtual int queueQuitBatch(int maxChunks);
	virtual int quitSavePendingCount();
	virtual void resetQuitSave();
	virtual int countEditedUnsaved(std::vector<LevelChunk*>& levelChunks);
	virtual bool ioIdle();
	virtual bool openWorldFile();
	virtual bool stopIoThread() override;
	// Human-readable current in-flight IO job ("CHUNK(7,11)@4200ms",
	// "LEVEL_DAT@12ms", "none") for leave diagnostics.
	virtual void getIoBusyDesc(char* buf, size_t bufLen);
	virtual void getIoLeaveStats(int& alive, int& written, int& failed, int& maxWriteMs, int& lastMs, int& lastOk,
		int& depth, int& busy, int& msSinceDone, int& timeoutWakes);

	virtual void tick();
	virtual void flush();
private:
	std::string levelId;
	std::string levelPath;
	LevelData* loadedLevelData;
	RegionFile* regionFile;
	// Sticky: once opening chunks.dat has been refused (unreadable
	// existing file), it stays refused for this storage object and
	// ALL writes for this world are blocked. Without stickiness a
	// later successful retry would save freshly generated chunks
	// over the real ones. Set under regionMutex; read lock-free in
	// write entry points, hence atomic.
	std::atomic<bool> regionRefused;
	// Fast path for ensureRegionOpen(): once true, saves never touch
	// regionMutex at all (the IO thread holds it for whole SD writes;
	// the main thread waiting on it per poll froze quit-to-title on
	// hardware). Set under regionMutex after a successful open.
	std::atomic<bool> regionOpenReady;
	RegionFile* entitiesFile;

	Level* level;
	int tickCount;
	int loadedStorageVersion;
	UnsavedChunkList unsavedChunkList;
	// Gradual quit-save pending list (edited chunks, fed a few per tick
	// by SavingWorldScreen). Built by beginQuitSave, drained by
	// queueQuitBatch; cleared by resetQuitSave on retry.
	std::vector<LevelChunk*> quitSavePending;
	bool quitSaveInit;
	int lastSavedEntitiesTick;
	int autosaveScanCursor;
	RakNet::TimeMS lastChunkSaveMs;
	RakNet::TimeMS lastAutosaveMs;
	bool autosaveFlushActive;
	void trackUnsavedChunk(LevelChunk* chunk, int pos, RakNet::TimeMS now);
	void scanUnsavedChunks(int maxCount, RakNet::TimeMS now);
	// S2-3: collect not-yet-on-disk neighbours of seed edited chunks
	// (tracked, or unsaved in the grid), mark them edited so quit-save
	// retry accounting (countEditedUnsaved) sees them, and append
	// them to out (deduped against out and seeds). With moveTracked,
	// tracked neighbours are also moved off unsavedChunkList (the
	// gradual beginQuitSave path); otherwise they stay reachable by
	// the tracked pass in saveEditedOnly.
	void collectNeighbourChunks(std::vector<LevelChunk*>& levelChunks,
		const std::vector<LevelChunk*>& seeds,
		std::vector<LevelChunk*>& out, bool moveTracked);

	// Serialize one chunk into a freshly allocated buffer (game thread).
	// Layout matches the old BitStream writes byte for byte.
	static unsigned char* serializeChunk(LevelChunk* chunk, float* serializeMsOut);
	// Serialize level.dat payload (version+size+data) for queued writes.
	static bool buildLevelDataBytes(LevelData& levelData, const std::vector<Player*>* players, unsigned char** outBuf, int& outLen);
	bool ensureRegionOpen();
	bool writeChunkSync(int x, int z, const unsigned char* buf, int len);
	bool writeFileSync(const std::string& path, const unsigned char* buf, int len);

#ifdef __3DS__
	// Background I/O: one thread owns all SD writes. The game thread copies
	// chunk data into job buffers and queues them (bounded); the IO thread
	// writes. regionMutex serializes RegionFile access (loads vs writes).
	struct IoJob {
		enum Kind { CHUNK, FILE_WRITE, LEVEL_DAT } kind;
		int x, z;
		unsigned char* buf;
		int len;
		std::string path, path2, path3;
		IoJob() : kind(CHUNK), x(0), z(0), buf(NULL), len(0) {}
	};
	struct IoCompletion { int x, z; bool isChunk; bool ok; };

	pthread_t ioThread;
	bool ioThreadStarted;
	bool ioStop;
	bool ioBusy;
	// Current in-flight job identity for leave diagnostics (set under
	// ioMutex when a job is popped, cleared on completion). HW: two
	// quits waited 3.5-4.2 s on ioBusy with an empty quit queue; the
	// leaveprog line now names the job so the next log identifies it.
	int ioBusyKind;
	int ioBusyX, ioBusyZ;
	std::string ioBusyPath;
	std::atomic<unsigned int> ioBusyStartMs;
	// Diagnostics for the leave-save log: last job completion time
	// (RakNet ms) and count of IO-thread waits that timed out with
	// work already queued (a caught lost wakeup). Atomics: written
	// by the IO thread, read by the game thread.
	std::atomic<unsigned int> ioLastDoneMs;
	std::atomic<int> ioTimeoutWakes;
	std::atomic<bool> ioThreadDone;
	// Set when a stopIoThread() call times out: the detached thread
	// may still be running, so every later stop attempt must also
	// report failure (ioThreadStarted is cleared on timeout, which
	// would otherwise make a second call falsely succeed).
	std::atomic<bool> ioStopTimedOut;
	pthread_mutex_t ioMutex;
	pthread_mutex_t regionMutex;
	pthread_cond_t ioCond;
	std::deque<IoJob> ioQueue;
	std::deque<IoCompletion> ioDone;

	static void* ioThreadEntry(void* param);
	void ioThreadMain();
	void processIoJob(const IoJob& job, bool& ok);
	bool queueJob(const IoJob& job);       // takes buf ownership on success
	bool queueChunkWrite(int x, int z, unsigned char* buf, int len);
	bool queueChunkWriteWait(int x, int z, unsigned char* buf, int len);
	// waitForSlot=true (all save() callers): queue full -> wait for a
	// free slot, never drop, never sync-overtake a queued snapshot of
	// the same chunk. false (leave poll only): non-blocking try.
	bool saveInternal(Level* level, LevelChunk* levelChunk, bool waitForSlot);
	bool queueFileWrite(const std::string& path, unsigned char* buf, int len);
	bool queueLevelDat(const std::string& tmpPath, const std::string& datPath,
		const std::string& oldPath, unsigned char* buf, int len);
	void drainIoCompletions();
	void flushIoAndWait();
#endif
};

#endif /*NET_MINECRAFT_WORLD_LEVEL_STORAGE__ExternalFileLevelStorage_H__*/

#endif /*DEMO_MODE*/
