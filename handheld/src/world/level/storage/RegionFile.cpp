#include "RegionFile.h"
#include "../../../platform/log.h"
#include <errno.h>
#include <unistd.h>

// Push buffered bytes to the storage driver. fflush alone may leave
// data in the FS cache; fsync asks for a card-level sync. libctru/
// newlib fsync may be an unsupported stub (ENOSYS/EINVAL): latch that
// once and fall back to fflush-only rather than failing every write.
// A real fsync failure (e.g. EIO) still fails the write.
static bool flushRegionFile(FILE* file)
{
	if (fflush(file) != 0)
		return false;
	static bool fsyncUnsupported = false;
	if (!fsyncUnsupported) {
		errno = 0;
		if (fsync(fileno(file)) != 0) {
			if (errno == ENOSYS || errno == EINVAL) {
				fsyncUnsupported = true;
			} else {
				LOGI("RegionFile: fsync failed (errno %d)\n", errno);
				return false;
			}
		}
	}
	return true;
}

const int SECTOR_BYTES = 4096;
const int SECTOR_INTS = SECTOR_BYTES / 4;
const int SECTOR_COLS = 32;

static const char* const REGION_DAT_NAME = "chunks.dat";

static void logAssert(int actual, int expected) {
	if (actual != expected) {
		LOGI("ERROR: I/O operation failed (%d vs %d)\n", actual, expected);
	}
}

RegionFile::RegionFile(const std::string& basePath)
:	file(NULL),
	ioBuffer(NULL),
	readScratch(NULL),
	readScratchCap(0)
{
	filename = basePath;
	filename += "/";
	filename += REGION_DAT_NAME;

	offsets = new int[SECTOR_INTS];

	emptyChunk = new int[SECTOR_INTS];
	memset(emptyChunk, 0, SECTOR_INTS * sizeof(int));
	ioBuffer = new char[SECTOR_BYTES * 16];
}

RegionFile::~RegionFile()
{
	close();
	delete [] offsets;
	delete [] emptyChunk;
	delete [] ioBuffer;
	delete [] readScratch;
}

void RegionFile::setBuffer()
{
	if (file && ioBuffer)
		setvbuf(file, ioBuffer, _IOFBF, SECTOR_BYTES * 16);
}

bool RegionFile::open()
{
	close();
	sectorFree.clear();

	memset(offsets, 0, SECTOR_INTS * sizeof(int));

	// attempt to open file
	file = fopen(filename.c_str(), "r+b");
	if (file)
	{
		setBuffer();
		// Read offset table. A truncated header (interrupted first
		// write / damaged file) must not leave a half-garbage table:
		// treat it as empty -- every chunk then reads as missing and
		// regenerates, and writes rebuild the table sector by sector.
		if (fread(offsets, sizeof(int), SECTOR_INTS, file) != (size_t)SECTOR_INTS)
		{
			LOGI("RegionFile: incomplete offset table in %s, treating as empty\n", filename.c_str());
			memset(offsets, 0, SECTOR_INTS * sizeof(int));
		}

		// mark initial sector as blocked
		sectorFree[0] = false;

		// setup blocked sectors
		for (int sector = 0; sector < SECTOR_INTS; sector++)
		{
			int offset = offsets[sector];
			if (offset)
			{
				int base = offset >> 8;
				int count = offset & 0xff;

				for (int i = 0; i < count; i++)
				{
					sectorFree[base + i] = false;
				}
			}
		}
	}
	else
	{
		// new world
		file = fopen(filename.c_str(), "w+b");
		if (!file)
		{
			LOGI("Failed to create chunk file %s\n", filename.c_str());
			return false;
		}
		setBuffer();

		// write sector header (all zeroes)
		logAssert(fwrite(offsets, sizeof(int), SECTOR_INTS, file), SECTOR_INTS);

		// mark initial sector as blocked
		sectorFree[0] = false;
	}

	return file != NULL;
}

void RegionFile::close()
{
	if (file)
	{
		fclose(file);
		file = NULL;
	}
}

bool RegionFile::readChunk(int x, int z, RakNet::BitStream** destChunkData)
{
	// Damaged chunks.dat hardening: never trust the offset table or the
	// length header. Any inconsistency reads as "chunk missing" (the
	// caller generates it) instead of crashing or allocating garbage.
	if (!file || x < 0 || z < 0 || x >= SECTOR_COLS || z >= SECTOR_COLS)
		return false;

	int offset = offsets[x + z * SECTOR_COLS];

	if (offset == 0)
	{
		// not written to file yet
		return false;
	}

	int sectorNum = offset >> 8;
	int sectorCount = offset & 0xff;
	if (sectorNum <= 0 || sectorCount <= 0)
		return false;

	const long sectorOff = (long)sectorNum * SECTOR_BYTES;
	if (fseek(file, 0, SEEK_END) != 0)
		return false;
	const long fileSize = ftell(file);
	if (fileSize < 0 || sectorOff + (long)sizeof(int) > fileSize)
		return false;

	if (fseek(file, sectorOff, SEEK_SET) != 0)
		return false;
	int rawLength = 0;
	if (fread(&rawLength, sizeof(int), 1, file) != 1 || rawLength < (int)sizeof(int))
		return false;
	int length = rawLength - (int)sizeof(int);
	// Must fit the sectors the table claims AND the bytes actually in
	// the file (a power-off mid-write can leave either short). This
	// also bounds the scratch allocation below.
	if (length > sectorCount * SECTOR_BYTES - (int)sizeof(int))
		return false;
	if (sectorOff + rawLength > fileSize)
		return false;

	// Reuse one scratch buffer across reads (grown on demand); the
	// BitStream copies out of it (copyData=true), so callers can keep
	// delete[]-ing GetData() as before. Avoids an 82 KB alloc per chunk.
	if (length > readScratchCap) {
		delete[] readScratch;
		readScratchCap = length;
		readScratch = new unsigned char[readScratchCap];
	}
	if (fread(readScratch, 1, length, file) != (size_t)length)
		return false;
	*destChunkData = new RakNet::BitStream(readScratch, length, true);

	return true;
}

bool RegionFile::writeChunk(int x, int z, RakNet::BitStream& chunkData)
{
	return writeChunkBytes(x, z, chunkData.GetData(), (int)chunkData.GetNumberOfBytesUsed());
}

bool RegionFile::writeChunkBytes(int x, int z, const unsigned char* data, int dataLen)
{
	int size = dataLen + sizeof(int);

	int offset = offsets[x + z * SECTOR_COLS];
	int sectorNum = offset >> 8;
	int sectorCount = offset & 0xff;
	int sectorsNeeded = (size / SECTOR_BYTES) + 1;

	if (sectorsNeeded > 256)
	{
		LOGI("ERROR: Chunk is too big to be saved to file\n");
		return false;
	}

	// Always relocate (never overwrite in place): write the data to a
	// free slot, flush, THEN publish the offset entry and flush again.
	// A power-off anywhere in here leaves either the old entry pointing
	// at intact old data, or the new entry pointing at complete new
	// data -- never an entry pointing at missing/torn data (the old
	// offset-first / overwrite-in-place order could do both).
	// find an available slot with enough run length (the chunk's own
	// current sectors stay marked blocked, so they are never picked)
	int slot = 0;
	int runLength = 0;
	bool extendFile = false;
	while (runLength < sectorsNeeded)
	{
		if (sectorFree.find(slot + runLength) == sectorFree.end())
		{
			extendFile = true;
			break;
		}
		if (sectorFree[slot + runLength] == true)
		{
			runLength++;
		}
		else
		{
			slot = slot + runLength + 1;
			runLength = 0;
		}
	}

	if (extendFile)
	{
		for (int i = runLength; i < sectorsNeeded; i++)
			sectorFree[slot + i] = true;
	}
	for (int i = 0; i < sectorsNeeded; i++)
	{
		sectorFree[slot + i] = false;
	}

	// 1) data first, flushed to the card
	if (!writeRaw(slot, data, dataLen))
	{
		LOGI("ERROR: RegionFile data write failed for chunk %d,%d\n", x, z);
		for (int i = 0; i < sectorsNeeded; i++)
			sectorFree[slot + i] = true;
		return false;
	}

	// 2) then the offset entry, flushed. Save the old entry first: if
	// the publish fails, restore it -- otherwise offsets[] would name
	// the new slot while the slot is marked free below (another chunk
	// could reuse it and reads would return the wrong chunk).
	const int oldOffsetEntry = offsets[x + z * SECTOR_COLS];
	offsets[x + z * SECTOR_COLS] = (slot << 8) | sectorsNeeded;
	if (fseek(file, (x + z * SECTOR_COLS) * sizeof(int), SEEK_SET) != 0 ||
		fwrite(&offsets[x + z * SECTOR_COLS], sizeof(int), 1, file) != 1 ||
		!flushRegionFile(file))
	{
		LOGI("ERROR: RegionFile offset write failed for chunk %d,%d\n", x, z);
		offsets[x + z * SECTOR_COLS] = oldOffsetEntry;
		// The data is on disk but no reader will look at it; the old
		// entry still points at the intact old copy.
		for (int i = 0; i < sectorsNeeded; i++)
			sectorFree[slot + i] = true;
		return false;
	}

	// 3) only now release the old sectors for reuse
	if (sectorNum != 0)
	{
		for (int i = 0; i < sectorCount; i++)
			sectorFree[sectorNum + i] = true;
	}

	return true;
}

bool RegionFile::writeRaw(int sector, const unsigned char* data, int dataLen)
{
	if (fseek(file, sector * SECTOR_BYTES, SEEK_SET) != 0)
		return false;
	int size = dataLen + sizeof(int);
	if (fwrite(&size, sizeof(int), 1, file) != 1)
		return false;
	if (fwrite(data, 1, dataLen, file) != (size_t)dataLen)
		return false;
	// Push to the card before the caller publishes the offset entry.
	return flushRegionFile(file);
}

bool RegionFile::write(int sector, RakNet::BitStream& chunkData)
{
	fseek(file, sector * SECTOR_BYTES, SEEK_SET);
	//LOGI("writing %d B to sector %d\n", chunkData.GetNumberOfBytesUsed(), sector);
	int size = chunkData.GetNumberOfBytesUsed() + sizeof(int);
	logAssert(fwrite(&size, sizeof(int), 1, file), 1);
	logAssert(fwrite(chunkData.GetData(), 1, chunkData.GetNumberOfBytesUsed(), file), chunkData.GetNumberOfBytesUsed());

	return true;
}
