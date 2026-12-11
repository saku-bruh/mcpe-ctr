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

static const int ChunkVersion_Light = 1;
static const int ChunkVersion_Entity = 2;

static bool g_externalFileAutosaveEnabled = true;
static bool g_externalFileProceduralAutosaveEnabled = true;
static bool g_externalFileLazySDSavesEnabled = true;
static const RakNet::TimeMS AutosaveIntervalMs = 20 * 60 * 1000;

// 3DS SD writes can steal noticeable time from the render loop.  Lazy SD Saves
// keeps autosave ON, but spreads scans/writes farther apart so one dirty chunk
// is handled in smaller, less frequent pieces.  Turning the option OFF restores
// the previous cadence.
static RakNet::TimeMS getAutosaveChunkWriteSpacingMs() { return g_externalFileLazySDSavesEnabled ? 2000 : 1000; }
static RakNet::TimeMS getProceduralChunkWriteSpacingMs() { return g_externalFileLazySDSavesEnabled ? 30000 : 15000; }
static RakNet::TimeMS getProceduralChunkMinAgeMs() { return g_externalFileLazySDSavesEnabled ? 60000 : 30000; }
static int getAutosaveScanPerTick() { return g_externalFileLazySDSavesEnabled ? 1 : 4; }

void setExternalFileAutosaveEnabled(bool enabled)
{
	g_externalFileAutosaveEnabled = enabled;
}

bool isExternalFileAutosaveEnabled()
{
	return g_externalFileAutosaveEnabled;
}

void setExternalFileProceduralAutosaveEnabled(bool enabled)
{
	g_externalFileProceduralAutosaveEnabled = enabled;
}

bool isExternalFileProceduralAutosaveEnabled()
{
	return g_externalFileProceduralAutosaveEnabled;
}

void setExternalFileLazySDSavesEnabled(bool enabled)
{
	g_externalFileLazySDSavesEnabled = enabled;
}

bool isExternalFileLazySDSavesEnabled()
{
	return g_externalFileLazySDSavesEnabled;
}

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
	entitiesFile(NULL),
	tickCount(0),
	lastSavedEntitiesTick(-999999),
	level(NULL),
	loadedStorageVersion(SharedConstants::StorageVersion),
	autosaveScanCursor(0),
	lastChunkSaveMs(0),
	lastAutosaveMs(0),
	autosaveFlushActive(false)
{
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
	delete regionFile;
	delete loadedLevelData;
}

void ExternalFileLevelStorage::saveLevelData(LevelData& levelData, std::vector<Player*>* players) {
	ExternalFileLevelStorage::saveLevelData(levelPath, levelData, players);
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
	//return true;

	// Write level info
	FILE* file = fopen(datFileName.c_str(), "wb");
	if (!file)
        return false;

    //if (levelData.getStorageVersion() == 1) {
	RakNet::BitStream data;
	if (levelData.getStorageVersion() == 1)
		levelData.v1_write(data);
	else {
		RakDataOutput buf(data);
		//LOGI("---> Trying to write level with version %d\n", version);
		CompoundTag* tag = NULL;
		if (players && !players->empty())
			tag = levelData.createTag(*players);
		else
			tag = levelData.createTag();

		NbtIo::write(tag, &buf);
		tag->deleteChildren();
		delete tag;
		//LOGI("<--- Finished writing level data. Size: %d\n", fdout.bytesWritten);
	}

	int version = levelData.getStorageVersion(); // 1
	fwrite(&version, sizeof(version), 1, file);
	int size = data.GetNumberOfBytesUsed();
	fwrite(&size, sizeof(size), 1, file);

	fwrite(data.GetData(), 1, size, file);
	fclose(file);

	return true;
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
	if (!g_externalFileAutosaveEnabled)
	{
		autosaveFlushActive = false;
		lastAutosaveMs = now;
		return;
	}

	scanUnsavedChunks(getAutosaveScanPerTick(), now);

	if (g_externalFileProceduralAutosaveEnabled)
	{
		autosaveFlushActive = false;
		if (now - lastChunkSaveMs >= getProceduralChunkWriteSpacingMs())
		{
			lastChunkSaveMs = now;
			savePendingUnsavedChunks(1, getProceduralChunkMinAgeMs());
		}
		if (now - lastAutosaveMs >= AutosaveIntervalMs)
		{
			scanUnsavedChunks(CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH, now);
			saveEntities(level, NULL);
			level->saveLevelData();
			lastAutosaveMs = now;
		}
		return;
	}

	if (!autosaveFlushActive && now - lastAutosaveMs >= AutosaveIntervalMs)
	{
		scanUnsavedChunks(CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH, now);
		autosaveFlushActive = true;
		lastAutosaveMs = now;
	}
	if (autosaveFlushActive && now - lastChunkSaveMs >= getAutosaveChunkWriteSpacingMs())
	{
		lastChunkSaveMs = now;
		if (savePendingUnsavedChunks(1, 0) == 0)
		{
			saveEntities(level, NULL);
			level->saveLevelData();
			autosaveFlushActive = false;
		}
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

void ExternalFileLevelStorage::save(Level* level, LevelChunk* levelChunk)
{
	if (!regionFile)
	{
		regionFile = new RegionFile(levelPath);
		if (!regionFile->open())
		{
			delete regionFile;
			regionFile = NULL;
			return;
		}
	}

	// Write chunk
	RakNet::BitStream chunkData;
	chunkData.Write((const char*)levelChunk->getBlockData(), CHUNK_BLOCK_COUNT);
	chunkData.Write((const char*)levelChunk->data.data, CHUNK_BLOCK_COUNT / 2);

	chunkData.Write((const char*)levelChunk->skyLight.data, CHUNK_BLOCK_COUNT / 2);
	chunkData.Write((const char*)levelChunk->blockLight.data, CHUNK_BLOCK_COUNT / 2);

	chunkData.Write((const char*)levelChunk->updateMap, CHUNK_COLUMNS);

	if (regionFile->writeChunk(levelChunk->x, levelChunk->z, chunkData))
		levelChunk->unsaved = false;

	// Write entities

	//LOGI("Saved chunk (%d, %d)\n", levelChunk->x, levelChunk->z);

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
	if (!regionFile)
	{
		regionFile = new RegionFile(levelPath);
		if (!regionFile->open())
		{
			delete regionFile;
			regionFile = NULL;
			return NULL;
		}
	}

	RakNet::BitStream* chunkData = NULL;
	if (!regionFile->readChunk(x, z, &chunkData))
	{
		//LOGI("Failed to read data for %d, %d\n", x, z);
		return NULL;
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

	delete [] chunkData->GetData();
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

	FILE* fp = fopen((levelPath + "/entities.dat").c_str(), "wb");
	if (fp) {
		int version = 1;
		fwrite("ENT\0", 1, 4, fp);
		fwrite(&version, sizeof(int), 1, fp);
		fwrite(&numBytes, sizeof(int), 1, fp);
		fwrite(stream.GetData(), 1, numBytes, fp);
		fclose(fp);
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

int ExternalFileLevelStorage::savePendingUnsavedChunks(int maxCount, RakNet::TimeMS minAgeMs)
{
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
		unsavedChunkList.erase(remove);
		save(level, chunk);
		saved++;
	}
	return saved;
}

void ExternalFileLevelStorage::saveAll( Level* level, std::vector<LevelChunk*>& levelChunks ) {
    ChunkStorage::saveAll(level, levelChunks);
	int numChunks = savePendingUnsavedChunks(-1);
    LOGI("Saving %d additional chunks.\n", numChunks);
}

#endif /*DEMO_MODE*/
