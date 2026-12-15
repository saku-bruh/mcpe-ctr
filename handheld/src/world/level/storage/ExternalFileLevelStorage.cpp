#if !defined(DEMO_MODE) && !defined(APPLE_DEMO_PROMOTION)

#include "LevelData.h"
#include "RegionFile.h"
#include "ExternalFileLevelStorage.h"
#include "FolderMethods.h"
#include "../chunk/LevelChunk.h"
#include "../Level.h"
#include "../LevelConstants.h"
#include "../tile/TreeTile.h"
#include "../../entity/EntityFactory.h"
#include "../../../nbt/NbtIo.h"
#include "../../../util/RakDataIO.h"
#include "../../../raknet/GetTime.h"
#include "../tile/entity/TileEntity.h"
#include <cstring>
#include <errno.h>
#include <new>
#include <stdarg.h>
#include <sys/time.h>

// Exit-save stage lines to exit_log.txt (same file Minecraft.cpp's
// exitSaveLog writes; LOGI is invisible in Azahar). saveEditedOnly /
// saveAll are quit-only paths, so these lines only appear on exit.
#if defined(__3DS__) && defined(MCPE_DEBUG_LOGS)
static void exitSaveLogS(const char* fmt, ...) {
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	FILE* f = fopen("sdmc:/3ds/minecraftpe/exit_log.txt", "a");
	if (f) { fputs(buf, f); fputc('\n', f); fclose(f); }
}
#else
static inline void exitSaveLogS(const char*, ...) {}
#endif

static const int ChunkVersion_Light = 1;
static const int ChunkVersion_Entity = 2;

static bool g_externalFileAutosaveEnabled = true;
static const RakNet::TimeMS AutosaveIntervalMs = 20 * 60 * 1000;
// Background-save cadence (the old Procedural/Lazy SD options are merged
// into the single Autosave toggle): queue at most one aged chunk every 2 s.
// Serialization is an 82 KB memcpy on the game thread; the SD write happens
// on the IO thread, so this no longer stalls the render loop.
static const RakNet::TimeMS ChunkWriteSpacingMs = 2000;
static const RakNet::TimeMS ChunkWriteMinAgeMs = 30000;
static const int AutosaveScanPerTick = 8;

void setExternalFileAutosaveEnabled(bool enabled)
{
	g_externalFileAutosaveEnabled = enabled;
}

bool isExternalFileAutosaveEnabled()
{
	return g_externalFileAutosaveEnabled;
}

// Save timing stats (one world at a time; reset per storage). serializeMs is
// game-thread memcpy time, writeMs is IO-thread SD write time.
static ExternalFileSaveStats g_saveStats;
ExternalFileSaveStats getExternalFileSaveStats()
{
	return g_saveStats;
}
static void addSerializeStats(float ms) { g_saveStats.serializeMsTotal += ms; }

const char* const fnLevelDatOld = "level.dat_old";
const char* const fnLevelDatNew = "level.dat_new";
const char* const fnLevelDat    = "level.dat";
const char* const fnPlayerDat   = "player.dat";

//
// Helpers for converting old levels to newer
//
class LevelConverters
{
public:
	// Replacing old Cloth (id based) with new Cloth (data based)
	static bool v1_ClothIdToClothData(LevelChunk* c) {
		bool changed = false;
		unsigned char* blocks = c->getBlockData();
		unsigned char newTile = Tile::cloth->id;

		for (int i = 0; i < 16*16*128; ++i) {
			unsigned char oldTile = blocks[i];
			//Tile::cloth_00 to Tile::cloth_61
			if (oldTile >= 101 && oldTile <= 115) {
				int color = 0xf - (oldTile - 101);
				blocks[i] = newTile;
				c->data.set(i, color);
				changed = true;
			}
		}
		return changed;
	}

	// Replacing unavailable blocks with "Update!" blocks
	static bool ReplaceUnavailableBlocks(LevelChunk* c) {
		//int st = getTimeMs();
		
		bool changed = false;
		unsigned char* blocks = c->getBlockData();

		for (int i = 0; i < 16*16*128; ++i) {
			unsigned char oldTile = blocks[i];
			unsigned char newTile = Tile::transformToValidBlockId(oldTile);
			if (oldTile != newTile) {
				blocks[i] = newTile;
				changed = true;
			}
		}

		//int et = getTimeMs();
		//LOGI("time: %d\n", et - st);
		return changed;
	}

	//static bool ConvertPlayerDatToLevelDat() {
	//	return false;
	//}
};


ExternalFileLevelStorage::ExternalFileLevelStorage(const std::string& levelId, const std::string& fullPath)
:	levelId(levelId),
	levelPath(fullPath),
	loadedLevelData(NULL),
	regionFile(NULL),
	regionRefused(false),
	regionOpenReady(false),
	entitiesFile(NULL),
	tickCount(0),
	lastSavedEntitiesTick(-999999),
	level(NULL),
	loadedStorageVersion(SharedConstants::StorageVersion),
	autosaveScanCursor(0),
	lastChunkSaveMs(0),
	lastAutosaveMs(0),
	autosaveFlushActive(false),
	quitSaveInit(false)
#ifdef __3DS__
	, ioThreadStarted(false), ioStop(false), ioBusy(false), ioBusyKind(0), ioBusyX(0), ioBusyZ(0), ioBusyStartMs(0), ioLastDoneMs(0), ioTimeoutWakes(0), ioThreadDone(false), ioStopTimedOut(false)
#endif
{
#ifdef __3DS__
	pthread_mutex_init(&ioMutex, NULL);
	pthread_mutex_init(&regionMutex, NULL);
	pthread_cond_init(&ioCond, NULL);
	ioStop = false;
	ioBusy = false;
#if defined(MCPE_TEST_FAIL_IO_CREATE)
	// TEST ONLY: simulate pthread_create failure on hardware.
	ioThreadStarted = false;
	LOGE("[SAVE] TEST: IO thread creation forced to fail\n");
#else
	ioThreadStarted = (pthread_create(&ioThread, NULL, &ExternalFileLevelStorage::ioThreadEntry, this) == 0);
	if (ioThreadStarted)
		ioLastDoneMs = (unsigned int)RakNet::GetTimeMS();
#endif
	if (!ioThreadStarted)
		LOGE("[SAVE] IO thread create failed; chunk saves will be synchronous\n");
#endif
	g_saveStats = ExternalFileSaveStats();
	createFolderIfNotExists(levelPath.c_str());

	std::string datFileName   = levelPath + "/" + fnLevelDat;
	std::string levelFileName = levelPath + "/" + fnPlayerDat;
	loadedLevelData = new LevelData();
	if (readLevelData(levelPath, *loadedLevelData))
	{
		loadedStorageVersion = loadedLevelData->getStorageVersion();
		readPlayerData(levelFileName, *loadedLevelData);
	} else {
		delete loadedLevelData;
		loadedLevelData = NULL;
	}
}

ExternalFileLevelStorage::~ExternalFileLevelStorage()
{
#ifdef __3DS__
	flushIoAndWait();
	if (!stopIoThread()) {
		// DELETER BUG if seen: the delete sites must stop the IO
		// thread FIRST and skip delete on timeout (see
		// deleteLevelStorageChecked in Minecraft.cpp) -- a return
		// here cannot leak the object (members + operator delete
		// still run under the detached thread). Log loudly; the
		// guarded sites make this unreachable in practice.
		LOGE("ExternalFileLevelStorage: IO thread still running in destructor (unguarded delete!)\n");
		exitSaveLogS("[EXIT] storage: ERROR destructor reached with IO thread still running");
	}
#endif
	delete regionFile;
	delete loadedLevelData;
}

void ExternalFileLevelStorage::saveLevelData(LevelData& levelData, std::vector<Player*>* players) {
	if (regionRefused) {
		LOGE("ExternalFileLevelStorage: saveLevelData BLOCKED (region refused) for %s\n", levelPath.c_str());
		return;
	}
#ifdef __3DS__
	if (ioThreadStarted) {
		unsigned char* buf = NULL;
		int len = 0;
		levelData.setStorageVersion(SharedConstants::StorageVersion);
		if (buildLevelDataBytes(levelData, players, &buf, len)) {
			std::string directory = levelPath + "/";
			IoJob job;
			job.kind = IoJob::LEVEL_DAT;
			job.buf = buf;
			job.len = len;
			job.path = directory + fnLevelDatNew;
			job.path2 = directory + fnLevelDat;
			job.path3 = directory + fnLevelDatOld;
			if (queueJob(job)) {
				// The write-new-then-rename sequence runs on the IO thread;
				// ownership of buf transferred to the job.
				return;
			}
			// Queue full: fall through to the synchronous path.
			delete[] buf;
		}
	}
#endif
	ExternalFileLevelStorage::saveLevelData(levelPath, levelData, players);
}

// Serialize level.dat (version + size + payload) into a freshly allocated
// buffer. Caller owns *outBuf. No file IO.
bool ExternalFileLevelStorage::buildLevelDataBytes(LevelData& levelData, const std::vector<Player*>* players, unsigned char** outBuf, int& outLen)
{
	RakNet::BitStream data;
	if (levelData.getStorageVersion() == 1) {
		levelData.v1_write(data);
	} else {
		RakDataOutput buf(data);
		CompoundTag* tag = NULL;
		if (players && !players->empty())
			tag = levelData.createTag(*players);
		else
			tag = levelData.createTag();
		NbtIo::write(tag, &buf);
		tag->deleteChildren();
		delete tag;
	}
	int version = levelData.getStorageVersion();
	int size = data.GetNumberOfBytesUsed();
	outLen = (int)sizeof(int) * 2 + size;
	*outBuf = new unsigned char[outLen];
	memcpy(*outBuf, &version, sizeof(int));
	memcpy(*outBuf + sizeof(int), &size, sizeof(int));
	memcpy(*outBuf + sizeof(int) * 2, data.GetData(), size);
	return true;
}

void ExternalFileLevelStorage::saveLevelData( const std::string& levelPath, LevelData& levelData, std::vector<Player*>* players )
{
	std::string directory = levelPath + "/";
    std::string tmpFile = directory + fnLevelDatNew;
    std::string datFile = directory + fnLevelDat;
    std::string oldFile = directory + fnLevelDatOld;

	levelData.setStorageVersion(SharedConstants::StorageVersion);
	if (!writeLevelData(tmpFile, levelData, players))
        return;

    // Remove old backup
    remove(oldFile.c_str());

    // If it exists, move the previous save to backup (and possibly delete it)
    if (exists(datFile.c_str())) {
        if (rename(datFile.c_str(), oldFile.c_str())) {
            LOGE("Error@saveLevelData: Couldn't move savefile to level.dat_old\n");
            return;
        }
        remove(datFile.c_str());
    }
    // Move the new save to level.dat
    if (rename(tmpFile.c_str(), datFile.c_str())) {
        LOGE("Error@saveLevelData: Couldn't move new file to level.dat\n");
        return;
    }

    // Remove the temporary save, if the rename didn't do it
    remove(tmpFile.c_str());
}

LevelData* ExternalFileLevelStorage::prepareLevel(Level* _level)
{
	level = _level;
	return loadedLevelData;
}

bool ExternalFileLevelStorage::readLevelData(const std::string& directory, LevelData& levelData)
{
    // Try to load level.dat
    std::string datFilename = directory + "/" + fnLevelDat;
	FILE* file = fopen(datFilename.c_str(), "rb");

    // If that fails, try to load level.dat_old
    if (!file) {
        datFilename = directory + "/" + fnLevelDatOld;
        file = fopen(datFilename.c_str(), "rb");
    }

    if (!file)
        return false;

	int version = 0;
	int size = 0;
	unsigned char* data = NULL;
	bool ok = false;

	do {
		if (fread(&version, sizeof(version), 1, file) != 1)
		{
			break;
		}
		if (fread(&size, sizeof(size), 1, file) != 1)
		{
			break;
		}

		int left = getRemainingFileSize(file);
		if (size > left || size <= 0)
			break;

		data = new unsigned char[size];
		if (fread(data, 1, size, file) != size)
		{
			break;
		}

		if (version == 1) {
			RakNet::BitStream bitStream(data, size, false);
			levelData.v1_read(bitStream, version);
			ok = true;
		} else if (version >= 2) {
			//LOGI("---> Trying to load level with version %d\n", version);
			RakNet::BitStream bitStream(data, size, false);
			RakDataInput stream(bitStream);
			//LOGI("dat: %s\n", datFileName.c_str());
			CompoundTag* tag = NbtIo::read(&stream);
			if (tag) {
				levelData.getTagData(tag);
				tag->deleteChildren();
				delete tag;
				ok = true;
			}
			//LOGI("<--- Finished reading level tag: %p\n", tag);
		}
	} while (false);

	fclose(file);
	delete [] data;

    return ok;
}

bool ExternalFileLevelStorage::writeLevelData(const std::string& datFileName, LevelData& levelData, const std::vector<Player*>* players)
{
	LOGI("Writing down level seed as: %ld\n", levelData.getSeed());

	unsigned char* buf = NULL;
	int len = 0;
	if (!buildLevelDataBytes(levelData, players, &buf, len))
		return false;

	FILE* file = fopen(datFileName.c_str(), "wb");
	if (!file) {
		delete[] buf;
        return false;
	}
	bool ok = fwrite(buf, 1, len, file) == (size_t)len;
	fclose(file);
	delete[] buf;

	return ok;
}

bool ExternalFileLevelStorage::readPlayerData(const std::string& filename, LevelData& dest)
{
	FILE* fp = fopen(filename.c_str(), "rb");
	if (!fp)
		return false;

	do {
		int version;
		if (fread(&version, 4, 1, fp) != 1)
			break;

		int size;
		if (fread(&size, 4, 1, fp) != 1)
			break;

		if (version == 1) {
			if (fread(&dest.playerData, 1, sizeof(dest.playerData), fp) != size)
				break;

			// Fix coordinates
			Vec3& pos = dest.playerData.pos;
			if (pos.x < 0.5f) pos.x = 0.5f;
			if (pos.z < 0.5f) pos.z = 0.5f;
			if (pos.x > (LEVEL_WIDTH - 0.5f)) pos.x = LEVEL_WIDTH - 0.5f;
			if (pos.z > (LEVEL_DEPTH - 0.5f)) pos.z = LEVEL_DEPTH - 0.5f;
			if (pos.y < 0) pos.y = 64;

			dest.playerDataVersion = version;
		}
	} while (false);

	fclose(fp);
	return true;
}

void ExternalFileLevelStorage::trackUnsavedChunk(LevelChunk* chunk, int pos, RakNet::TimeMS now)
{
	UnsavedChunkList::iterator prev = unsavedChunkList.begin();
	for ( ; prev != unsavedChunkList.end(); ++prev)
	{
		if ((*prev).pos == pos)
		{
			(*prev).addedToList = now;
			(*prev).chunk = chunk;
			chunk->unsaved = false;
			return;
		}
	}

	UnsavedLevelChunk unsaved;
	unsaved.pos = pos;
	unsaved.addedToList = now;
	unsaved.chunk = chunk;
	unsavedChunkList.push_back(unsaved);
	chunk->unsaved = false;
}

void ExternalFileLevelStorage::scanUnsavedChunks(int maxCount, RakNet::TimeMS now)
{
	if (!level) return;
	const int total = CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH;
	for (int i = 0; i < maxCount; ++i)
	{
		int pos = autosaveScanCursor++;
		if (autosaveScanCursor >= total) autosaveScanCursor = 0;
		int x = pos % CHUNK_CACHE_WIDTH;
		int z = pos / CHUNK_CACHE_WIDTH;
		if (!level->hasChunk(x, z))
			continue;
		LevelChunk* chunk = level->getChunk(x, z);
		if (chunk && chunk->unsaved)
			trackUnsavedChunk(chunk, pos, now);
	}
}

void ExternalFileLevelStorage::tick()
{
	tickCount++;
	if (!level) return;

	RakNet::TimeMS now = RakNet::GetTimeMS();

#ifdef __3DS__
	if (lastAutosaveMs == 0)
		lastAutosaveMs = now;
#ifdef __3DS__
	drainIoCompletions();
#endif
	if (!g_externalFileAutosaveEnabled)
	{
		autosaveFlushActive = false;
		lastAutosaveMs = now;
		return;
	}

	scanUnsavedChunks(AutosaveScanPerTick, now);

	// Queue one aged chunk per spacing interval; the SD write itself runs
	// on the IO thread (serializeChunk is just an 82 KB memcpy here).
	if (now - lastChunkSaveMs >= ChunkWriteSpacingMs)
	{
		lastChunkSaveMs = now;
		savePendingUnsavedChunks(1, ChunkWriteMinAgeMs);
	}
	if (now - lastAutosaveMs >= AutosaveIntervalMs)
	{
		scanUnsavedChunks(CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH, now);
		saveEntities(level, NULL);
		level->saveLevelData();
		lastAutosaveMs = now;
	}
#else
	if ((tickCount % 50) == 0)
	{
		scanUnsavedChunks(CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH, now);
		savePendingUnsavedChunks(2, 0);
	}
	if (tickCount - lastSavedEntitiesTick > (60 * SharedConstants::TicksPerSecond))
		saveEntities(level, NULL);
#endif
}

static const int CHUNK_SAVE_BYTES = CHUNK_BLOCK_COUNT + 3 * (CHUNK_BLOCK_COUNT / 2) + CHUNK_COLUMNS;

unsigned char* ExternalFileLevelStorage::serializeChunk(LevelChunk* chunk, float* serializeMsOut)
{
	const float t0 = getTimeS();
	unsigned char* buf = new (std::nothrow) unsigned char[CHUNK_SAVE_BYTES];
	if (!buf) {
		if (serializeMsOut)
			*serializeMsOut = 0;
		return NULL;
	}
	unsigned char* p = buf;
	memcpy(p, chunk->getBlockData(), CHUNK_BLOCK_COUNT); p += CHUNK_BLOCK_COUNT;
	memcpy(p, chunk->data.data, CHUNK_BLOCK_COUNT / 2); p += CHUNK_BLOCK_COUNT / 2;
	memcpy(p, chunk->skyLight.data, CHUNK_BLOCK_COUNT / 2); p += CHUNK_BLOCK_COUNT / 2;
	memcpy(p, chunk->blockLight.data, CHUNK_BLOCK_COUNT / 2); p += CHUNK_BLOCK_COUNT / 2;
	memcpy(p, chunk->updateMap, CHUNK_COLUMNS);
	if (serializeMsOut)
		*serializeMsOut = (getTimeS() - t0) * 1000.0f;
	return buf;
}

bool ExternalFileLevelStorage::ensureRegionOpen()
{
	// Fast path (the hot one during leave-save polls): once open,
	// never touch regionMutex -- the IO thread holds it for whole
	// SD writes and the main thread must not wait on it.
	if (regionOpenReady && !regionRefused)
		return true;
	if (regionRefused)
		return false;
#ifdef __3DS__
	pthread_mutex_lock(&regionMutex);
#endif
	if (regionRefused)
	{
		// Sticky refusal: never retry (each retry used to burn ~1s
		// and a later success would have saved generated chunks over
		// the real ones). This world is read-only-refused until the
		// storage object dies.
#ifdef __3DS__
		pthread_mutex_unlock(&regionMutex);
#endif
		return false;
	}
	if (!regionFile)
	{
		regionFile = new RegionFile(levelPath);
		if (!regionFile->open())
		{
			delete regionFile;
			regionFile = NULL;
			regionRefused = true;
			LOGE("ExternalFileLevelStorage: chunks.dat open REFUSED for %s (sticky; all writes for this world blocked)\n", levelPath.c_str());
			exitSaveLogS("[EXIT] storage: region open REFUSED (sticky) path=%s", levelPath.c_str());
#ifdef __3DS__
			pthread_mutex_unlock(&regionMutex);
#endif
			return false;
		}
		regionOpenReady = true;
	}
#ifdef __3DS__
	pthread_mutex_unlock(&regionMutex);
#endif
	return true;
}

void ExternalFileLevelStorage::getIoBusyDesc(char* buf, size_t bufLen)
{
#ifdef __3DS__
	pthread_mutex_lock(&ioMutex);
	const bool busy = ioBusy;
	const int kind = ioBusyKind;
	const int bx = ioBusyX, bz = ioBusyZ;
	const std::string path = ioBusyPath;
	const unsigned int startMs = ioBusyStartMs.load();
	pthread_mutex_unlock(&ioMutex);
	if (!busy) {
		snprintf(buf, bufLen, "none");
		return;
	}
	const unsigned int ageMs = (unsigned int)RakNet::GetTimeMS() - startMs;
	if (kind == (int)IoJob::CHUNK)
		snprintf(buf, bufLen, "CHUNK(%d,%d)@%ums", bx, bz, ageMs);
	else if (kind == (int)IoJob::LEVEL_DAT)
		snprintf(buf, bufLen, "LEVEL_DAT@%ums", ageMs);
	else
		snprintf(buf, bufLen, "FILE_WRITE(%s)@%ums", path.c_str(), ageMs);
#else
	(void)buf; (void)bufLen;
	if (bufLen) buf[0] = '\0';
#endif
}

void ExternalFileLevelStorage::getIoLeaveStats(int& alive, int& written, int& failed, int& maxWriteMs, int& lastMs, int& lastOk,
	int& depth, int& busy, int& msSinceDone, int& timeoutWakes)
{
#ifdef __3DS__
	alive = ioThreadStarted ? 1 : 0;
#else
	alive = 0;
#endif
	written = g_saveStats.chunksWritten;
	failed = g_saveStats.chunksFailed;
	maxWriteMs = (int)g_saveStats.maxWriteMs;
	lastMs = (int)g_saveStats.lastWriteMs;
	lastOk = g_saveStats.lastWriteOk;
#ifdef __3DS__
	pthread_mutex_lock(&ioMutex);
	depth = (int)ioQueue.size();
	busy = ioBusy ? 1 : 0;
	pthread_mutex_unlock(&ioMutex);
	msSinceDone = (int)((unsigned int)RakNet::GetTimeMS() - ioLastDoneMs.load());
	timeoutWakes = ioTimeoutWakes.load();
#else
	depth = 0; busy = 0; msSinceDone = 0; timeoutWakes = 0;
#endif
}

bool ExternalFileLevelStorage::openWorldFile()
{
	// Called once, before generation starts (Minecraft::prepareLevel).
	// False means: do not enter this world; nothing will be written.
	return ensureRegionOpen();
}

bool ExternalFileLevelStorage::writeChunkSync(int x, int z, const unsigned char* buf, int len)
{
	if (!regionFile)
		return false;
#ifdef __3DS__
	pthread_mutex_lock(&regionMutex);
#endif
#ifdef MCPE_TEST_SLOW_WRITE_MS
	usleep(MCPE_TEST_SLOW_WRITE_MS * 1000);
#endif
	bool ok = regionFile->writeChunkBytes(x, z, buf, len);
#ifdef __3DS__
	pthread_mutex_unlock(&regionMutex);
#endif
	return ok;
}

bool ExternalFileLevelStorage::writeFileSync(const std::string& path, const unsigned char* buf, int len)
{
	// Write to a temp sibling, then rename over the target: a crash or
	// power loss mid-write must never leave a truncated live save file
	// (entities.dat was previously "wb" in place). The temp name is
	// never a live file, so truncating IT is harmless.
	const std::string tmp = path + ".tmpw";
	FILE* fp = fopen(tmp.c_str(), "wb");
	if (!fp)
		return false;
	bool ok = fwrite(buf, 1, len, fp) == (size_t)len;
	if (fclose(fp) != 0)
		ok = false;
	if (!ok) {
		remove(tmp.c_str());
		return false;
	}
	if (rename(tmp.c_str(), path.c_str()) != 0) {
		// Some FS drivers refuse rename-over-existing: drop the old
		// file (new content is already complete on disk) and retry.
		remove(path.c_str());
		if (rename(tmp.c_str(), path.c_str()) != 0) {
			remove(tmp.c_str());
			return false;
		}
	}
	return true;
}

void ExternalFileLevelStorage::save(Level* level, LevelChunk* levelChunk)
{
	// Default for EVERY caller except the leave-save poll: wait for
	// a free IO slot (or write synchronously when no IO thread) --
	// never drop the snapshot, never overtake a queued older
	// snapshot of the same chunk with a synchronous write.
	(void)saveInternal(level, levelChunk, true);
}

bool ExternalFileLevelStorage::saveInternal(Level* level, LevelChunk* levelChunk, bool waitForSlot)
{
	if (!ensureRegionOpen())
		return false;

	float serializeMs = 0;
	unsigned char* buf = NULL;
	for (int attempt = 0; attempt < 10 && !buf; ++attempt) {
		buf = serializeChunk(levelChunk, &serializeMs);
		if (!buf) {
#ifdef __3DS__
			usleep(50 * 1000);
#endif
		}
	}
	addSerializeStats(serializeMs);
	if (!buf) {
		// Allocation failed even after retries (low memory): leave
		// unsaved=true so callers that keep the chunk alive retry.
		// (Eviction destroys the chunk after save() returns; the
		// retry loop above is the mitigation -- plain new[] never
		// returned null, hence nothrow in serializeChunk.)
		LOGE("[SAVE] serializeChunk allocation failed for chunk (%d,%d); unsaved kept\n", levelChunk->x, levelChunk->z);
		g_saveStats.chunksFailed++;
		return false;
	}

#ifdef __3DS__
	if (ioThreadStarted && (waitForSlot
			? queueChunkWriteWait(levelChunk->x, levelChunk->z, buf, CHUNK_SAVE_BYTES)
			: queueChunkWrite(levelChunk->x, levelChunk->z, buf, CHUNK_SAVE_BYTES)))
	{
		// Snapshot queued; IO thread owns buf now. If the write fails, the
		// completion path re-dirties the chunk. Edits made after this copy
		// set unsaved=true again and are re-tracked by the scan, so no
		// update can be lost.
		levelChunk->unsaved = false;
#if defined(MCPE_TEST_DOUBLE_EDIT)
		// TEST ONLY: after the FIRST snapshot is queued, immediately
		// edit that same chunk again (second block). Its newest
		// version must end up on disk (ordering test).
		{
			static bool s_doubleDone = false;
			if (!s_doubleDone) {
				s_doubleDone = true;
				level->setTile(levelChunk->x * 16 + 9, 20, levelChunk->z * 16 + 9, 0);
				levelChunk->edited = true;
				levelChunk->unsaved = true;
#ifdef MCPE_DEBUG_LOGS
				FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
				if (f) { fprintf(f, "EDIT2 chunk=%d,%d local=9,20,9\n", levelChunk->x, levelChunk->z); fclose(f); }
#endif
			}
		}
#endif
		return true;
	}
	if (ioThreadStarted) {
		// Try-mode only (wait mode queued above): IO queue full.
		// Drop nothing -- the leave poll keeps the chunk pending and
		// retries next poll. Never sync-write here: that would both
		// block the main thread on SD and overtake the queued older
		// snapshot of this same chunk.
		delete[] buf;
		return false;
	}
#endif
	if (writeChunkSync(levelChunk->x, levelChunk->z, buf, CHUNK_SAVE_BYTES))
	{
		levelChunk->unsaved = false;
		g_saveStats.chunksWritten++;
		delete[] buf;
		return true;
	}
	g_saveStats.chunksFailed++;
	delete[] buf;
	return false;
}

static void readDataLayerSkipIfZero(RakNet::BitStream* chunkData, DataLayer& layer, int byteCount, unsigned char* scratch)
{
	std::memset(scratch, 0, byteCount);
	chunkData->Read((char*)scratch, byteCount);
	const unsigned int* words = (const unsigned int*)scratch;
	const int wordCount = byteCount / (int)sizeof(unsigned int);
	bool nonZero = false;
	for (int i = 0; i < wordCount; ++i) {
		if (words[i] != 0) {
			nonZero = true;
			break;
		}
	}
	if (!nonZero) {
		for (int i = wordCount * (int)sizeof(unsigned int); i < byteCount; ++i) {
			if (scratch[i] != 0) {
				nonZero = true;
				break;
			}
		}
	}
	if (nonZero) {
		layer.forceAllocate();
		memcpy(layer.data, scratch, byteCount);
	}
}

LevelChunk* ExternalFileLevelStorage::load(Level* level, int x, int z)
{
	if (!ensureRegionOpen())
		return NULL;

	RakNet::BitStream* chunkData = NULL;
#ifdef __3DS__
	pthread_mutex_lock(&regionMutex);
#endif
	bool readOk = regionFile->readChunk(x, z, &chunkData);
#ifdef __3DS__
	pthread_mutex_unlock(&regionMutex);
#endif
	if (!readOk)
	{
		//LOGI("Failed to read data for %d, %d\n", x, z);
		return NULL;
	}

	// Exact-size validation: a damaged/truncated chunks.dat must read as
	// "chunk missing" (regenerated by the caller), never as short
	// garbage fed to the BitStream readers below.
	{
		const int expectedBytes = (loadedStorageVersion >= ChunkVersion_Light)
			? CHUNK_SAVE_BYTES
			: (CHUNK_BLOCK_COUNT + CHUNK_BLOCK_COUNT / 2 + CHUNK_COLUMNS);
		if ((int)chunkData->GetNumberOfBytesUsed() != expectedBytes)
		{
			LOGE("Chunk %d,%d has %d bytes, expected %d -- treating as missing\n",
				x, z, (int)chunkData->GetNumberOfBytesUsed(), expectedBytes);
			delete chunkData;
			return NULL;
		}
	}

	chunkData->ResetReadPointer();

	unsigned char* blockIds = new unsigned char[CHUNK_BLOCK_COUNT];
	chunkData->Read((char*)blockIds, CHUNK_BLOCK_COUNT);

	LevelChunk* levelChunk = new LevelChunk(level, blockIds, x, z);
	// Keep all-zero DataLayers pointing at SHARED_EMPTY_ARRAY instead of
	// allocating 16 KB per layer per chunk on low-memory 3DS hardware.
	const int layerBytes = CHUNK_BLOCK_COUNT / 2;
	unsigned char* layerScratch = new unsigned char[layerBytes];
	readDataLayerSkipIfZero(chunkData, levelChunk->data, layerBytes, layerScratch);
	if (loadedStorageVersion >= ChunkVersion_Light) {
		readDataLayerSkipIfZero(chunkData, levelChunk->skyLight, layerBytes, layerScratch);
		readDataLayerSkipIfZero(chunkData, levelChunk->blockLight, layerBytes, layerScratch);
	}
	delete[] layerScratch;
	chunkData->Read((char*)levelChunk->updateMap, CHUNK_COLUMNS);
	// This will be difficult to maintain.. Storage version could be per chunk
	// too (but probably better to just read all -> write all, so that all
	// chunks got same version anyway)
	//if (loadedStorageVersion >= ChunkVersion_Entity) {
	//	int dictSize;
	//	chunkData->Read(dictSize);

	//	RakDataInput dis(*chunkData);
	//	Tag* tmp = Tag::readNamedTag(&dis);
	//	if (tmp && tmp->getId() == Tag::TAG_Compound) {
	//		CompoundTag* tag = (CompoundTag*) tmp;

	//		delete tmp;
	//	}
	//}

	// BitStream owns a copy (readChunk scratch is reused); its destructor frees it.
	delete chunkData;

	//bool dbg = (x == 7 && z == 9);

	//int t = 0;
	//for (int i = 0; i < CHUNK_COLUMNS; ++i) {
	//	char bits = levelChunk->updateMap[i];
	//	t += (bits != 0);
	//	int xx = x * 16 + i%16;
	//	int zz = z * 16 + i/16;
	//	if (dbg && xx == 125 && zz == 152) {
	//		LOGI("xz: %d, %d: %d\n", xx, zz, bits);
	//		for (int j = 0; j < 8; ++j) {
	//			if (bits & (1 << j)) {
	//				LOGI("%d - %d\n", j << 4, ((j+1) << 4) - 1);
	//			}
	//		}
	//	}
	//}

	//
	// Convert LevelChunks here if necessary
	//
	//LOGI("level version: %d: upd: %d - (%d, %d)\n", loadedStorageVersion, t, x, z);
	bool changed = false;

	// Loaded level has old Cloth types (one Tile* per color)
	if (loadedStorageVersion == 1)
		changed |= LevelConverters::v1_ClothIdToClothData(levelChunk);

	// Loaded level is newer than our level - replace all unavailable block types
	//if (loadedStorageVersion > SharedConstants::StorageVersion)
		changed |= LevelConverters::ReplaceUnavailableBlocks(levelChunk);

	levelChunk->recalcHeightmap();
	levelChunk->unsaved = changed;
	levelChunk->terrainPopulated = true;
	levelChunk->createdFromSave = true;

	return levelChunk;
}

void ExternalFileLevelStorage::saveEntities( Level* level, LevelChunk* levelChunk )
{
	if (regionRefused) {
		LOGE("ExternalFileLevelStorage: saveEntities BLOCKED (region refused) for %s\n", levelPath.c_str());
		return;
	}
	lastSavedEntitiesTick = tickCount;
	int count = 0;
	float st = getTimeS();

	// Version 1: Save ALL Entities for all chunks in one structure
	EntityList& entities = level->entities;

	ListTag* entityTags = new ListTag();
	for (unsigned int i = 0; i < entities.size(); ++i) {
		Entity* e = entities[i];

		CompoundTag* tag = new CompoundTag();
		if (e->save(tag)) {
			count++;
			entityTags->add(tag);
		} else
			delete tag;
	}

	// Version 1: Save ALL TileEntities for all chunks in one structure
	TileEntityList& tileEntities = level->tileEntities;
	//TileEntityList keep, dontKeep;
	//partitionTileEntities

	ListTag* tileEntityTags = new ListTag();
	for (unsigned int i = 0; i < tileEntities.size(); ++i) {
		TileEntity* e = tileEntities[i];
		if (!e->shouldSave()) continue;

		CompoundTag* tag = new CompoundTag();
		if (e->save(tag)) {
			count++;
			tileEntityTags->add(tag);
		} else
			delete tag;
	}

	CompoundTag base;
	base.put("Entities", entityTags);
	base.put("TileEntities", tileEntityTags);

	RakNet::BitStream stream;
	RakDataOutput dos(stream);
	NbtIo::write(&base, &dos);
	int numBytes = stream.GetNumberOfBytesUsed();

	// Assemble the file image (header + version + size + payload) and hand
	// the SD write to the IO thread when available.
	{
		const int totalLen = 4 + (int)sizeof(int) * 2 + numBytes;
		unsigned char* fileBuf = new unsigned char[totalLen];
		int version = 1;
		memcpy(fileBuf, "ENT\0", 4);
		memcpy(fileBuf + 4, &version, sizeof(int));
		memcpy(fileBuf + 8, &numBytes, sizeof(int));
		memcpy(fileBuf + 12, stream.GetData(), numBytes);
		bool queued = false;
#ifdef __3DS__
		queued = ioThreadStarted && queueFileWrite(levelPath + "/entities.dat", fileBuf, totalLen);
#endif
		if (!queued) {
			writeFileSync(levelPath + "/entities.dat", fileBuf, totalLen);
			delete[] fileBuf;
		}
	}

	base.deleteChildren();

	float tt = getTimeS() - st;
	LOGI("Time to save %d entities: %f s. Size: %d bytes\n", count, tt, numBytes);
}

void ExternalFileLevelStorage::loadEntities(Level* level, LevelChunk* chunk) {
	lastSavedEntitiesTick = tickCount;
	FILE* fp = fopen((levelPath + "/entities.dat").c_str(), "rb");
	if (fp) {
		char header[5];
		int version, numBytes;
		fread(header, 1, 4, fp);
		fread(&version, sizeof(int), 1, fp);
		fread(&numBytes, sizeof(int), 1, fp);

		int left = getRemainingFileSize(fp);
		if (numBytes <= left && numBytes > 0) {
			unsigned char* buf = new unsigned char[numBytes];

			fread(buf, 1, numBytes, fp);

			RakNet::BitStream stream(buf, numBytes, false);
			RakDataInput dis(stream);

			CompoundTag* tag = NbtIo::read(&dis);
			if (tag) {
				//
				// Read Entity:es
				//
				if (tag->contains("Entities", Tag::TAG_List)) {
					ListTag* entityTags = tag->getList("Entities");
					for (int i = 0; i < entityTags->size(); ++i) {
						Tag* _et = entityTags->get(i);
						if (!_et || _et->getId() != Tag::TAG_Compound) {
							LOGE("Entity tag is either NULL or not a compoundTag: %p : %d!\n", _et, _et?_et->getId() : -1);
							continue;
						}
						CompoundTag* et = (CompoundTag*)_et;
						if (Entity* e = EntityFactory::loadEntity(et, level)) {
							level->addEntity(e);
						}
					}
				}
				//
				// Read TileEntity:s
				//
				if (tag->contains("TileEntities", Tag::TAG_List)) {
					ListTag* tileEntityTags = tag->getList("TileEntities");
					for (int i = 0; i < tileEntityTags->size(); ++i) {
						Tag* _et = tileEntityTags->get(i);
						if (!_et || _et->getId() != Tag::TAG_Compound) {
							LOGE("TileEntity tag is either NULL or not a compoundTag: %p : %d!\n", _et, _et?_et->getId() : -1);
							continue;
						}
						CompoundTag* et = (CompoundTag*)_et;
						if (TileEntity* e = TileEntity::loadStatic(et)) {
							
							LevelChunk* chunk = level->getChunkAt(e->x, e->z);
							if (chunk && !chunk->hasTileEntityAt(e)) {
								LOGI("Adding TileEntity %d to %d, %d, %d\n", e->type, e->x, e->y, e->z);
								chunk->addTileEntity(e);
							} else {
								if (!chunk)
									LOGE("Couldn't find chunk at %d, %d to add %d\n", e->x, e->z, e->type);
								else
									LOGE("Already have TileEntity at %d, %d to add %d\n", e->x, e->z, e->type);
								delete e;
							}
						}
					}
				}

				tag->deleteChildren();
				delete tag;
			}

			delete[] buf;
		}
		LOGI("header: %s, version: %d, bytes: %d (remaining: %d)\n", header, version, numBytes, left);

		//fread(stream.GetData(), 1, numBytes, fp);
		fclose(fp);
	}
}

void ExternalFileLevelStorage::saveGame(Level* level) {
	saveEntities(level, NULL);
}

int ExternalFileLevelStorage::savePendingUnsavedChunks(int maxCount)
{
	return savePendingUnsavedChunks(maxCount, 0);
}

int ExternalFileLevelStorage::savePendingUnsavedChunks(int maxCount, RakNet::TimeMS minAgeMs, bool editedOnly)
{
	// Quit path (editedOnly): drop tracked entries for generated-but-
	// unedited chunks -- they regenerate deterministically and must never
	// be force-written en masse at quit (~21 MB synchronous stall).
	// NOTE: tracked chunks have unsaved==false (trackUnsavedChunk clears
	// it; list membership IS the pending state), so never purge on
	// !unsaved -- that would drop every tracked chunk still pending.
	// The old quit double-write is avoided by ordering in saveEditedOnly
	// (tracked list first, then grid chunks that are still unsaved).
	for (UnsavedChunkList::iterator it = unsavedChunkList.begin(); it != unsavedChunkList.end(); )
	{
		LevelChunk* c = (*it).chunk;
		if (!c || (editedOnly && !c->edited))
			it = unsavedChunkList.erase(it);
		else
			++it;
	}

	if (maxCount < 0)
		maxCount = unsavedChunkList.size();

	int saved = 0;
	RakNet::TimeMS now = RakNet::GetTimeMS();
	while (saved < maxCount && !unsavedChunkList.empty())
	{
		UnsavedChunkList::iterator it = unsavedChunkList.begin();
		UnsavedChunkList::iterator remove = unsavedChunkList.end();
		UnsavedLevelChunk* oldest = NULL;

		for ( ; it != unsavedChunkList.end(); ++it)
		{
			if (minAgeMs != 0 && now - (*it).addedToList < minAgeMs)
				continue;
			if (!oldest || (*it).addedToList < oldest->addedToList)
			{
				oldest = &(*it);
				remove = it;
			}
		}

		if (!oldest)
			break;

		LevelChunk* chunk = oldest->chunk;
		UnsavedLevelChunk entry = *oldest;
		unsavedChunkList.erase(remove);
		// Tracked chunks carry unsaved==false; raise it so the failure
		// check below works for synchronous writes too (save() clears it
		// on success, including queued-async snapshots).
		chunk->unsaved = true;
		save(level, chunk);
		saved++;
		// Synchronous write failed (queued writes clear unsaved and report
		// failures via completions instead): keep the chunk pending.
		if (chunk->unsaved)
		{
			unsavedChunkList.push_back(entry);
			break;
		}
	}
	return saved;
}

// S2-3: shared neighbour collection for both quit paths. Neighbours
// of edited chunks must persist too when they are not on disk yet:
// decoration features (trees placed +-8 blocks from a chunk centre,
// snow, water) write across chunk borders during population, so an
// unsaved neighbour that regenerates next session would decorate
// INTO the just-saved edited chunk (e.g. a felled border tree's
// canopy growing back) -- "regenerate identically" is not true there.
// Neighbours already on disk (clean, untracked) are skipped.
void ExternalFileLevelStorage::collectNeighbourChunks(
	std::vector<LevelChunk*>& levelChunks,
	const std::vector<LevelChunk*>& seeds,
	std::vector<LevelChunk*>& out, bool moveTracked)
{
	for (size_t e = 0; e < seeds.size(); ++e) {
		if (!seeds[e])
			continue;
		const int ex = seeds[e]->x;
		const int ez = seeds[e]->z;
		for (int dx = -1; dx <= 1; ++dx) {
			for (int dz = -1; dz <= 1; ++dz) {
				if (dx == 0 && dz == 0)
					continue;
				const int nx = ex + dx;
				const int nz = ez + dz;
				LevelChunk* neighbour = NULL;
				// Tracked neighbour: still not on disk (tracked
				// chunks have unsaved==false; list membership is
				// the pending state).
				for (UnsavedChunkList::iterator it = unsavedChunkList.begin(); it != unsavedChunkList.end(); ++it) {
					if ((*it).chunk && (*it).chunk->x == nx && (*it).chunk->z == nz) {
						neighbour = (*it).chunk;
						if (moveTracked)
							unsavedChunkList.erase(it);
						break;
					}
				}
				if (!neighbour) {
					// Unsaved grid neighbour not yet tracked.
					for (unsigned int i = 0; i < levelChunks.size(); ++i) {
						LevelChunk* c = levelChunks[i];
						if (c && c->unsaved && c->x == nx && c->z == nz) {
							neighbour = c;
							break;
						}
					}
				}
				if (!neighbour)
					continue;
				bool dup = false;
				for (size_t j = 0; j < seeds.size() && !dup; ++j)
					if (seeds[j] == neighbour) dup = true;
				for (size_t j = 0; j < out.size() && !dup; ++j)
					if (out[j] == neighbour) dup = true;
				if (dup)
					continue;
				// Mark edited so pollLeaveSave's retry accounting
				// (countEditedUnsaved) sees a failed neighbour write
				// and the quit-save rebuild re-adds it.
				neighbour->edited = true;
				out.push_back(neighbour);
			}
		}
	}
}

int ExternalFileLevelStorage::saveEditedOnly( Level* level, std::vector<LevelChunk*>& levelChunks ) {
	// S2-3: seed neighbours from EVERY edited chunk (including ones
	// already written by the background saver during play -- edited
	// stays true until the load-complete sweep) and mark not-yet-on-
	// disk neighbours edited BEFORE the tracked purge below, so the
	// tracked/grid passes after this save them too. This path
	// (START+SELECT / destructor) previously had no neighbour step.
	{
		std::vector<LevelChunk*> seeds;
		for (unsigned int i = 0; i < levelChunks.size(); ++i) {
			LevelChunk* c = levelChunks[i];
			if (c && c->edited)
				seeds.push_back(c);
		}
		for (size_t i = 0; i < quitSavePending.size(); ++i)
			seeds.push_back(quitSavePending[i]);
		std::vector<LevelChunk*> neighbours;
		collectNeighbourChunks(levelChunks, seeds, neighbours, false);
		// Instrumentation: distinguish a true player-edit set from
		// freshly generated chunks still carrying edited=true (the
		// "edited includes every generated chunk" slow-save suspect).
		int editedTotal = 0, editedUnsavedGrid = 0;
		for (unsigned int i = 0; i < levelChunks.size(); ++i) {
			LevelChunk* c = levelChunks[i];
			if (c && c->edited) {
				editedTotal++;
				if (c->unsaved)
					editedUnsavedGrid++;
			}
		}
		exitSaveLogS("[EXIT] saveEditedOnly: entry pendingQuit=%d tracked=%d gridChunks=%d editedTotal=%d editedUnsavedGrid=%d seeds=%d neighbours=%d",
			(int)quitSavePending.size(), (int)unsavedChunkList.size(),
			(int)levelChunks.size(), editedTotal, editedUnsavedGrid,
			(int)seeds.size(), (int)neighbours.size());
	}
	// S2-1: drain quitSavePending FIRST. beginQuitSave moved tracked
	// edited chunks off unsavedChunkList into quitSavePending, and
	// tracked chunks have unsaved==false -- so neither the tracked
	// pass below nor the edited&&unsaved grid pass would ever see
	// them, and an exit during "Saving world..." (START+SELECT,
	// HOME close -> ~Minecraft -> saveAll) silently dropped every
	// chunk still pending there. Raise unsaved so save()'s failure
	// detection works; one retry on synchronous failure, then keep
	// the chunk pending rather than dropping it.
	int queued = 0;
	if (!quitSavePending.empty()) {
		std::vector<LevelChunk*> pending = quitSavePending;
		quitSavePending.clear();
		for (size_t i = 0; i < pending.size(); ++i) {
			LevelChunk* c = pending[i];
			if (!c)
				continue;
			c->unsaved = true;
			save(level, c);
			queued++;
			if (c->unsaved)
				save(level, c); // one retry; not double-counted above
			if (c->unsaved)
				quitSavePending.push_back(c);
		}
	}
	// Tracked edited chunks NEXT (list membership is their pending
	// state; their unsaved flag is false). Writing the grid list first
	// and the tracked list second was the old quit double-write.
	queued += savePendingUnsavedChunks(-1, 0, true);
	// Then grid edited chunks not yet tracked (still unsaved).
	for (unsigned int i = 0; i < levelChunks.size(); ++i) {
		LevelChunk* c = levelChunks[i];
		if (c && c->edited && c->unsaved) {
			save(level, c);
			queued++;
		}
	}
	return queued;
}

int ExternalFileLevelStorage::beginQuitSave( Level* level, std::vector<LevelChunk*>& levelChunks ) {
	if (quitSaveInit)
		return (int)quitSavePending.size();
	quitSaveInit = true;
	// NOTE: quitSavePending is NOT cleared here. On a retry rebuild
	// (resetQuitSave only clears quitSaveInit) chunks still pending
	// must survive: tracked chunks have unsaved==false and are no
	// longer in unsavedChunkList, so clearing would silently drop
	// them (the old first-poll data-loss bug in the no-IO-thread
	// mode). The passes below dedupe against the existing list;
	// failed writes reappear via edited&&unsaved.

// (MCPE_TEST_EDIT_N marking lives in ChunkCache::beginQuitSave,
// which can see all cache slots; levelChunks here is already
// shouldSave-filtered and would miss clean loaded chunks.)

	// Tracked edited chunks first (list membership is their pending
	// state; moving them here also takes them off the background
	// saver's list so nothing double-writes during the quit save).
	for (UnsavedChunkList::iterator it = unsavedChunkList.begin(); it != unsavedChunkList.end(); ) {
		LevelChunk* c = (*it).chunk;
		if (c && c->edited) {
			// Dedupe vs still-pending chunks (retry rebuilds keep
			// the list; formerly this pass could double-add).
			bool dup = false;
			for (size_t j = 0; j < quitSavePending.size(); ++j) {
				if (quitSavePending[j] == c) { dup = true; break; }
			}
			if (!dup)
				quitSavePending.push_back(c);
			it = unsavedChunkList.erase(it);
		} else {
			++it;
		}
	}
	// Then grid edited chunks not yet tracked (still unsaved).
	for (unsigned int i = 0; i < levelChunks.size(); ++i) {
		LevelChunk* c = levelChunks[i];
		if (!c || !c->edited || !c->unsaved)
			continue;
		bool dup = false;
		for (size_t j = 0; j < quitSavePending.size(); ++j) {
			if (quitSavePending[j] == c) { dup = true; break; }
		}
		if (!dup)
			quitSavePending.push_back(c);
	}

	// Neighbours of edited chunks (see collectNeighbourChunks).
	// S2-3: seed from EVERY edited chunk in the grid, not only those
	// still pending above -- an edited chunk already written by the
	// background saver during play still has edited==true (only the
	// load-complete sweep clears it), and its unsaved neighbours must
	// persist too or they regenerate and decorate into it. Neighbours
	// are marked edited by the helper so a failed neighbour write is
	// seen by pollLeaveSave's retry accounting and re-added here on
	// rebuild. Only original edited chunks seed (no expansion).
	{
		std::vector<LevelChunk*> seeds = quitSavePending;
		for (unsigned int i = 0; i < levelChunks.size(); ++i) {
			LevelChunk* c = levelChunks[i];
			if (!c || !c->edited)
				continue;
			bool dup = false;
			for (size_t j = 0; j < seeds.size(); ++j) {
				if (seeds[j] == c) { dup = true; break; }
			}
			if (!dup)
				seeds.push_back(c);
		}
		collectNeighbourChunks(levelChunks, seeds, quitSavePending, true);
	}
	return (int)quitSavePending.size();
}

int ExternalFileLevelStorage::queueQuitBatch(int maxChunks) {
	int queued = 0;
	while (queued < maxChunks && !quitSavePending.empty()) {
#ifdef __3DS__
		// Keep headroom under IO_QUEUE_MAX (8) so save() queues async
		// instead of falling back to a synchronous write in this tick.
		if (ioThreadStarted) {
			pthread_mutex_lock(&ioMutex);
			int depth = (int)ioQueue.size() + (ioBusy ? 1 : 0);
			pthread_mutex_unlock(&ioMutex);
			if (depth >= 6)
				break;
		}
#endif
		LevelChunk* chunk = quitSavePending.front();
		quitSavePending.erase(quitSavePending.begin());
		// Raise unsaved so a synchronous-write failure is detectable
		// (saveInternal clears it on success, queued or sync).
		// Try-mode: a full IO queue means "not yet", never a sync
		// write on the main thread and never a drop (reinserted
		// below while unsaved stays true).
		chunk->unsaved = true;
		saveInternal(level, chunk, false);
		queued++;
		if (chunk->unsaved) {
			// Synchronous write failed: put it back at the head and
			// stop; pollLeaveSave bounds total retries.
			quitSavePending.insert(quitSavePending.begin(), chunk);
			break;
		}
	}
	return queued;
}

int ExternalFileLevelStorage::quitSavePendingCount() {
	return (int)quitSavePending.size();
}

void ExternalFileLevelStorage::resetQuitSave() {
	// Retry rebuild only: keep quitSavePending intact (see
	// beginQuitSave). Clearing it dropped tracked chunks forever.
	quitSaveInit = false;
}

int ExternalFileLevelStorage::countEditedUnsaved( std::vector<LevelChunk*>& levelChunks ) {
	int n = 0;
	for (unsigned int i = 0; i < levelChunks.size(); ++i) {
		LevelChunk* c = levelChunks[i];
		if (c && c->edited && c->unsaved)
			n++;
	}
	return n;
}

bool ExternalFileLevelStorage::ioIdle()
{
#ifdef __3DS__
	if (!ioThreadStarted)
		return true;
	pthread_mutex_lock(&ioMutex);
	bool idle = ioQueue.empty() && !ioBusy;
	pthread_mutex_unlock(&ioMutex);
	return idle;
#else
	return true;
#endif
}

void ExternalFileLevelStorage::saveAll( Level* level, std::vector<LevelChunk*>& levelChunks ) {
	// Quit path: write only EDITED chunks (queued; flushed below). Unedited
	// generated chunks are deterministic -- forcing ~21 MB of writes here
	// was the quit-to-title hang; they persist during play via the
	// background saver instead, and regenerate identically otherwise.
	int numChunks = saveEditedOnly(level, levelChunks);
    LOGI("Saving %d edited chunks.\n", numChunks);
	exitSaveLogS("[EXIT] storage saveAll: saveEditedOnly queued %d chunks", numChunks);
#ifdef __3DS__
	// Quit path: nothing may still be in flight when the caller proceeds
	// (world unload / process exit). Blocks until the queue drains.
	exitSaveLogS("[EXIT] storage saveAll: IO drain begin");
	{
		const RakNet::TimeMS drainT0 = RakNet::GetTimeMS();
		flushIoAndWait();
		exitSaveLogS("[EXIT] storage saveAll: IO drain done in %dms", (int)(RakNet::GetTimeMS() - drainT0));
	}
#endif
}

void ExternalFileLevelStorage::flush()
{
#ifdef __3DS__
	flushIoAndWait();
#else
	(void)0;
#endif
}

#ifdef __3DS__
// ---------------------------------------------------------------------------
// Background I/O thread. Owns all SD writes (chunk snapshots, entities.dat,
// level.dat write+rename). Bounded queue (8 jobs); when full, callers fall
// back to synchronous writes so saves are never lost or blocked long.
// ---------------------------------------------------------------------------
static const int IO_QUEUE_MAX = 8;

// Timed cond wait: rechecks the predicate every 250ms so a missed
// broadcast (main thread descheduled between predicate check and
// wait while the IO thread drained the queue and went idle) can
// never hang a saver forever. Broadcasts still wake us promptly.
static bool ioCondWaitMs(pthread_cond_t* cond, pthread_mutex_t* mutex, int ms)
{
	struct timeval tv;
	gettimeofday(&tv, NULL);
	struct timespec ts;
	ts.tv_sec = tv.tv_sec;
	ts.tv_nsec = tv.tv_usec * 1000 + ms * 1000000;
	while (ts.tv_nsec >= 1000000000L) {
		ts.tv_nsec -= 1000000000L;
		ts.tv_sec++;
	}
	return pthread_cond_timedwait(cond, mutex, &ts) == ETIMEDOUT;
}

void* ExternalFileLevelStorage::ioThreadEntry(void* param)
{
	((ExternalFileLevelStorage*)param)->ioThreadMain();
	return NULL;
}

void ExternalFileLevelStorage::ioThreadMain()
{
	for (;;)
	{
#ifdef MCPE_TEST_IO_STOP_STALL_MS
		if (ioStop) {
			// TEST ONLY: simulate a wedged IO thread at stop time so
			// stopIoThread's 5s bound fires (deleter must leak, not
			// delete). Sleeps once, then proceeds to exit normally.
			static bool s_stalled = false;
			if (!s_stalled) {
				s_stalled = true;
				usleep(MCPE_TEST_IO_STOP_STALL_MS * 1000);
			}
		}
#endif
		pthread_mutex_lock(&ioMutex);
		while (ioQueue.empty() && !ioStop) {
			// Timed wait (100ms): a plain cond_wait here once lost a
			// wakeup in testing (producer signalled, this thread
			// slept on with jobs queued; with correct mutex use
			// that "shouldn't happen" -- libctru/newlib condvar
			// enqueue race suspected, unproven). Timed recheck
			// makes a lost wakeup cost 100ms, not a hang. Counter
			// records timeouts that expired with work queued.
			if (ioCondWaitMs(&ioCond, &ioMutex, 100) && !ioQueue.empty())
				ioTimeoutWakes++;
		}
		if (ioQueue.empty() && ioStop)
		{
			pthread_mutex_unlock(&ioMutex);
			break;
		}
		IoJob job = ioQueue.front();
		ioQueue.pop_front();
		ioBusy = true;
		ioBusyKind = (int)job.kind;
		ioBusyX = job.x;
		ioBusyZ = job.z;
		ioBusyPath = job.path;
		ioBusyStartMs.store((unsigned int)RakNet::GetTimeMS());
		// A queue slot just freed: wake wait-for-slot savers promptly
		// (they also re-check on every completion broadcast).
		pthread_cond_broadcast(&ioCond);
		pthread_mutex_unlock(&ioMutex);

		bool ok = false;
		processIoJob(job, ok);
		ioLastDoneMs = (unsigned int)RakNet::GetTimeMS();
#ifdef MCPE_TEST_WAIT_LOG
		{
			static int s_jobsDone = 0;
			if ((++s_jobsDone % 10) == 0)
				exitSaveLogS("[EXIT] ioThread: %d jobs done (kind=%d ok=%d)", s_jobsDone, (int)job.kind, ok ? 1 : 0);
		}
#endif

		pthread_mutex_lock(&ioMutex);
		ioBusy = false;
		ioBusyStartMs.store(0);
		if (job.buf)
		{
			// Timing stats (chunk writes only).
			if (job.kind == IoJob::CHUNK)
			{
				if (ok) g_saveStats.chunksWritten++;
				else g_saveStats.chunksFailed++;
			}
			delete[] job.buf;
		}
		IoCompletion done;
		done.x = job.x;
		done.z = job.z;
		done.isChunk = (job.kind == IoJob::CHUNK);
		done.ok = ok;
		ioDone.push_back(done);
		pthread_cond_broadcast(&ioCond);
		pthread_mutex_unlock(&ioMutex);
	}
	ioThreadDone = true;
}

void ExternalFileLevelStorage::processIoJob(const IoJob& job, bool& ok)
{
	ok = false;
	const float t0 = getTimeS();
	switch (job.kind)
	{
	case IoJob::CHUNK:
	{
		pthread_mutex_lock(&regionMutex);
#ifdef MCPE_TEST_SLOW_WRITE_MS
		// TEST ONLY: simulate a slow SD write (held under regionMutex,
		// like writeChunkBytes+fsync on real hardware).
		usleep(MCPE_TEST_SLOW_WRITE_MS * 1000);
#endif
		if (regionFile)
			ok = regionFile->writeChunkBytes(job.x, job.z, job.buf, job.len);
		pthread_mutex_unlock(&regionMutex);
		const float ms = (getTimeS() - t0) * 1000.0f;
		pthread_mutex_lock(&ioMutex);
		g_saveStats.writeMsTotal += ms;
		g_saveStats.lastWriteMs = ms;
		g_saveStats.lastWriteOk = ok ? 1 : 0;
		if (ms > g_saveStats.maxWriteMs)
			g_saveStats.maxWriteMs = ms;
		pthread_mutex_unlock(&ioMutex);
		break;
	}
	case IoJob::FILE_WRITE:
		ok = writeFileSync(job.path, job.buf, job.len);
		break;
	case IoJob::LEVEL_DAT:
	{
		bool wrote = writeFileSync(job.path, job.buf, job.len);
		if (wrote)
		{
			remove(job.path3.c_str());
			if (exists(job.path2.c_str()))
			{
				if (rename(job.path2.c_str(), job.path3.c_str()))
					LOGE("Error@saveLevelData(queue): Couldn't move savefile to level.dat_old\n");
				remove(job.path2.c_str());
			}
			if (rename(job.path.c_str(), job.path2.c_str()))
			{
				LOGE("Error@saveLevelData(queue): Couldn't move new file to level.dat\n");
				wrote = false;
			}
			remove(job.path.c_str());
		}
		ok = wrote;
		break;
	}
	default:
		ok = false;
		break;
	}
}

bool ExternalFileLevelStorage::queueJob(const IoJob& job)
{
	if (!ioThreadStarted)
		return false;
	pthread_mutex_lock(&ioMutex);
	if ((int)ioQueue.size() >= IO_QUEUE_MAX)
	{
		pthread_mutex_unlock(&ioMutex);
		return false;
	}
	ioQueue.push_back(job);
#ifndef MCPE_TEST_SKIP_SIGNAL
	pthread_cond_signal(&ioCond);
#endif
	pthread_mutex_unlock(&ioMutex);
	return true;
}

bool ExternalFileLevelStorage::queueChunkWrite(int x, int z, unsigned char* buf, int len)
{
	IoJob job;
	job.kind = IoJob::CHUNK;
	job.x = x;
	job.z = z;
	job.buf = buf;
	job.len = len;
	return queueJob(job);
}

bool ExternalFileLevelStorage::queueChunkWriteWait(int x, int z, unsigned char* buf, int len)
{
	IoJob job;
	job.kind = IoJob::CHUNK;
	job.x = x;
	job.z = z;
	job.buf = buf;
	job.len = len;
	pthread_mutex_lock(&ioMutex);
	while ((int)ioQueue.size() >= IO_QUEUE_MAX) {
#ifdef MCPE_TEST_WAIT_LOG
		exitSaveLogS("[EXIT] queueWait: full (size=%d busy=%d), waiting", (int)ioQueue.size(), ioBusy ? 1 : 0);
#endif
		ioCondWaitMs(&ioCond, &ioMutex, 250);
#ifdef MCPE_TEST_WAIT_LOG
		exitSaveLogS("[EXIT] queueWait: woke (size=%d busy=%d)", (int)ioQueue.size(), ioBusy ? 1 : 0);
#endif
	}
	ioQueue.push_back(job);
#ifndef MCPE_TEST_SKIP_SIGNAL
	pthread_cond_signal(&ioCond);
#endif
	pthread_mutex_unlock(&ioMutex);
	return true;
}

bool ExternalFileLevelStorage::queueFileWrite(const std::string& path, unsigned char* buf, int len)
{
	IoJob job;
	job.kind = IoJob::FILE_WRITE;
	job.buf = buf;
	job.len = len;
	job.path = path;
	return queueJob(job);
}

bool ExternalFileLevelStorage::queueLevelDat(const std::string& tmpPath, const std::string& datPath,
	const std::string& oldPath, unsigned char* buf, int len)
{
	IoJob job;
	job.kind = IoJob::LEVEL_DAT;
	job.buf = buf;
	job.len = len;
	job.path = tmpPath;
	job.path2 = datPath;
	job.path3 = oldPath;
	return queueJob(job);
}

void ExternalFileLevelStorage::drainIoCompletions()
{
	if (!ioThreadStarted)
		return;
	std::deque<IoCompletion> done;
	pthread_mutex_lock(&ioMutex);
	done.swap(ioDone);
	pthread_mutex_unlock(&ioMutex);
	for (size_t i = 0; i < done.size(); ++i)
	{
		// Failed chunk writes re-dirty the chunk (looked up by coords, so a
		// chunk deleted in the meantime is simply skipped). Successful
		// writes need no action: edits after the snapshot already set
		// unsaved=true / re-tracked the chunk on the game thread.
		if (done[i].isChunk && !done[i].ok && level)
		{
			LevelChunk* chunk = level->getChunk(done[i].x, done[i].z);
			if (chunk)
				chunk->unsaved = true;
		}
	}
}

void ExternalFileLevelStorage::flushIoAndWait()
{
	if (!ioThreadStarted)
		return;
	pthread_mutex_lock(&ioMutex);
	while (!ioQueue.empty() || ioBusy)
		ioCondWaitMs(&ioCond, &ioMutex, 100);
	pthread_mutex_unlock(&ioMutex);
	drainIoCompletions();
}

bool ExternalFileLevelStorage::stopIoThread()
{
	if (ioStopTimedOut.load())
		return false; // a previous stop timed out; thread may still run
	if (!ioThreadStarted)
		return true;
	pthread_mutex_lock(&ioMutex);
	ioStop = true;
	pthread_cond_broadcast(&ioCond);
	pthread_mutex_unlock(&ioMutex);
	// Bounded wait for the thread to finish its current job and
	// exit (ioThreadMain sets ioThreadDone on the way out). The
	// timed waits in ioThreadMain guarantee it wakes within 100ms
	// even if a broadcast is lost; a single in-flight SD write is
	// the only long pole. Never join unbounded during exit.
	for (int waited = 0; waited < 5000 && !ioThreadDone.load(); waited += 10)
		usleep(10 * 1000);
	if (!ioThreadDone.load()) {
		LOGE("[SAVE] IO thread stop TIMEOUT after 5000ms (still running)\n");
		exitSaveLogS("[EXIT] storage: IO thread stop TIMEOUT");
		ioStopTimedOut = true;
		pthread_detach(ioThread);
		ioThreadStarted = false;
		return false;
	}
	pthread_join(ioThread, NULL);
	ioThreadStarted = false;
	return true;
}
#else
bool ExternalFileLevelStorage::stopIoThread() { return true; }
#endif /* __3DS__ */

#endif /*DEMO_MODE*/
