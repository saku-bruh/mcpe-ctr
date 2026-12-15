#include "RegionFile.h"
#include "../../../platform/log.h"
#include "../../../platform/time.h"
#include <errno.h>
#include <stdarg.h>
#include <sys/stat.h>
#include <unistd.h>

// Open/create audit lines to exit_log.txt: a chunks.dat must NEVER be
// silently recreated over an existing world (the old open() fell back
// to "w+b" on ANY r+b failure, truncating the file). Every open logs
// path/mode/errno so a wipe-class event is attributable after the fact.
#ifdef __3DS__
static void regionOpenLog(const char* fmt, ...) {
	char buf[320];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	FILE* f = fopen("sdmc:/3ds/minecraftpe/exit_log.txt", "a");
	if (f) { fputs(buf, f); fputc('\n', f); fclose(f); }
}
#else
static inline void regionOpenLog(const char*, ...) {}
#endif

// TEST-ONLY fault injection (never in release builds: define
// MCPE_FAULT_INJECT=1|2|3 for a test CIA only).
//   1: r+b always fails (EIO)
//   2: r+b fails twice, then succeeds (retry path)
//   3: header fread always fails (full-size file refuse path)
// (Helpers are defined after the SECTOR_* constants below.)

// Push buffered bytes to the storage driver. fflush alone may leave
// data in the FS cache; fsync asks for a card-level sync. libctru/
// newlib fsync may be an unsupported stub (ENOSYS/EINVAL): latch that
// once and fall back to fflush-only rather than failing every write.
// A real fsync failure (e.g. EIO) still fails the write.
// forceSync=true (offset publish): always fsync -- it also persists
// all data written before it to the same file, which is what makes
// the publish atomic. forceSync=false (chunk data): an fsync within
// the last 200 ms already covers everything written before it by
// the time the following publish fsyncs, so skip the redundant
// card sync (two fsyncs per chunk write dominated autosave bursts
// and occasionally stalled seconds on SD card GC pauses).
static bool flushRegionFile(FILE* file, bool forceSync = true)
{
	if (fflush(file) != 0)
		return false;
	static bool fsyncUnsupported = false;
	if (fsyncUnsupported)
		return true;
	static double s_lastFsyncS = -1.0;
	const double nowS = getTimeS();
	if (!forceSync && s_lastFsyncS >= 0.0 && nowS - s_lastFsyncS < 0.2)
		return true;
	errno = 0;
	if (fsync(fileno(file)) != 0) {
		if (errno == ENOSYS || errno == EINVAL) {
			fsyncUnsupported = true;
		} else {
			LOGI("RegionFile: fsync failed (errno %d)\n", errno);
			return false;
		}
	} else {
		s_lastFsyncS = nowS;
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

static FILE* regionFaultFopenRB(const char* path, int& errOut) {
#ifdef MCPE_FAULT_INJECT
	if (MCPE_FAULT_INJECT == 1) { errOut = EIO; return NULL; }
	if (MCPE_FAULT_INJECT == 2) {
		static int failLeft = -1;
		if (failLeft < 0) failLeft = 2;
		if (failLeft > 0) { failLeft--; errOut = EIO; return NULL; }
	}
#endif
	errno = 0;
	FILE* f = fopen(path, "r+b");
	errOut = errno;
	return f;
}

static bool regionFaultFreadHeader(FILE* f, int* dest) {
#ifdef MCPE_FAULT_INJECT
	if (MCPE_FAULT_INJECT == 3)
		return false;
#endif
	return fread(dest, sizeof(int), SECTOR_INTS, f) == (size_t)SECTOR_INTS;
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

	// Is the file there at all? Creation is permitted ONLY when it is
	// verifiably absent (stat -> ENOENT). The old code fell back to
	// "w+b" on ANY r+b failure -- a transient error (EMFILE, SD busy,
	// still-open handle) silently truncated an existing world to an
	// empty offset table (observed once: 21 MB chunks.dat -> 4096 B).
	struct stat st;
	errno = 0;
	const bool statOk = (::stat(filename.c_str(), &st) == 0);
	const int statErrno = errno;
	const bool verifiablyAbsent = !statOk && statErrno == ENOENT;
	const long long fileSize = statOk ? (long long)st.st_size : -1;

	int openErrno = 0;
	file = regionFaultFopenRB(filename.c_str(), openErrno);
	if (!file && !verifiablyAbsent) {
		// Transient failure on an existing file: retry briefly, then
		// refuse. NEVER create/truncate here -- ensureRegionOpen()
		// then fails, reads report chunks missing (regenerated in
		// memory) and every write is a no-op: the file on disk and
		// the world survive untouched.
		for (int i = 0; i < 10 && !file; ++i) {
			usleep(100 * 1000);
			file = regionFaultFopenRB(filename.c_str(), openErrno);
		}
	}
	regionOpenLog("[EXIT] RegionFile open: path=%s mode=%s errno=%d statErrno=%d size=%lld absent=%d ok=%d",
		filename.c_str(), file ? "r+b" : (verifiablyAbsent ? "create" : "FAIL"),
		openErrno, statErrno, fileSize, verifiablyAbsent ? 1 : 0, file ? 1 : 0);

	if (!file) {
		if (!verifiablyAbsent) {
			LOGE("RegionFile: REFUSING to create/open %s (errno %d): unreadable existing file, no writes\n",
				filename.c_str(), openErrno);
			regionOpenLog("[EXIT] RegionFile: REFUSED create/open path=%s errno=%d (file may exist; never truncated)", filename.c_str(), openErrno);
			return false;
		}
		// Verifiably absent: safe to create (nothing exists to wipe).
		// A sibling level.dat means an existing world whose chunk
		// file is missing (or a just-created world: createLevel
		// writes level.dat before the first chunk open, so level.dat
		// presence alone cannot distinguish them) -- log it either way.
		{
			std::string levelDat = filename;
			size_t slash = levelDat.rfind('/');
			if (slash != std::string::npos)
				levelDat = levelDat.substr(0, slash + 1) + "level.dat";
			struct stat lst;
			if (::stat(levelDat.c_str(), &lst) == 0)
				regionOpenLog("[EXIT] RegionFile: creating %s but sibling level.dat exists (existing world missing chunks.dat, or new world)", filename.c_str());
		}
		file = fopen(filename.c_str(), "w+b");
		if (!file) {
			LOGE("RegionFile: Failed to create chunk file %s (errno %d)\n", filename.c_str(), errno);
			regionOpenLog("[EXIT] RegionFile: create FAILED path=%s errno=%d", filename.c_str(), errno);
			return false;
		}
		regionOpenLog("[EXIT] RegionFile: CREATED new %s", filename.c_str());
		setBuffer();
		logAssert(fwrite(offsets, sizeof(int), SECTOR_INTS, file), SECTOR_INTS);
		sectorFree[0] = false;
		return true;
	}

	// Opened r+b. A short header (< one sector) on a NON-EMPTY file is
	// damage: keep the original aside (.bad) before anything writes,
	// then create a fresh file. (A 0-byte file has nothing to keep.)
	if (fileSize > 0 && fileSize < SECTOR_BYTES) {
		fclose(file);
		file = NULL;
		std::string bad = filename + ".bad";
		for (int n = 1; n < 10; ++n) {
			struct stat bst;
			if (::stat(bad.c_str(), &bst) != 0)
				break;
			char suffix[32];
			snprintf(suffix, sizeof(suffix), ".bad%d", n);
			bad = filename + suffix;
		}
		if (rename(filename.c_str(), bad.c_str()) != 0) {
			LOGE("RegionFile: short header in %s and aside-rename failed (errno %d): refusing to write\n", filename.c_str(), errno);
			regionOpenLog("[EXIT] RegionFile: short header path=%s size=%lld aside FAILED errno=%d; refusing", filename.c_str(), fileSize, errno);
			return false;
		}
		regionOpenLog("[EXIT] RegionFile: short header size=%lld path=%s kept aside as %s; creating fresh", fileSize, filename.c_str(), bad.c_str());
		file = fopen(filename.c_str(), "w+b");
		if (!file) {
			regionOpenLog("[EXIT] RegionFile: create after aside FAILED path=%s errno=%d", filename.c_str(), errno);
			return false;
		}
		setBuffer();
		logAssert(fwrite(offsets, sizeof(int), SECTOR_INTS, file), SECTOR_INTS);
		sectorFree[0] = false;
		return true;
	}

	setBuffer();
	// Read offset table. "Treat as empty" is allowed ONLY for a
	// 0-byte file (create-then-crash before the header write; there
	// is nothing to lose). For a full-size (or unknown-size) file a
	// failed header read is a transient SD error until proven
	// otherwise: retry the read, then REFUSE (close + fail). The old
	// code treated it as empty, marked every sector free, and the
	// next writes landed on top of the real chunks.
	bool headerOk = regionFaultFreadHeader(file, offsets);
	if (!headerOk && fileSize != 0) {
		for (int i = 0; i < 5 && !headerOk; ++i) {
			usleep(100 * 1000);
			fseek(file, 0, SEEK_SET);
			clearerr(file);
			memset(offsets, 0, SECTOR_INTS * sizeof(int));
			headerOk = regionFaultFreadHeader(file, offsets);
		}
		if (!headerOk) {
			LOGE("RegionFile: REFUSING %s: offset table unreadable after retries (size %lld)\n", filename.c_str(), fileSize);
			regionOpenLog("[EXIT] RegionFile: REFUSED header read path=%s size=%lld; closed, no writes", filename.c_str(), fileSize);
			fclose(file);
			file = NULL;
			return false;
		}
		regionOpenLog("[EXIT] RegionFile: header read recovered after retry path=%s size=%lld", filename.c_str(), fileSize);
	}
	if (!headerOk)
	{
		// 0-byte file only.
		LOGI("RegionFile: incomplete offset table in %s, treating as empty\n", filename.c_str());
		regionOpenLog("[EXIT] RegionFile: incomplete offset table path=%s size=%lld; 0-byte file, treating as empty", filename.c_str(), fileSize);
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
	return true;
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
	// Coalesced fsync (see flushRegionFile): the publish fsync that
	// follows in writeChunkBytes always syncs, covering this data.
	return flushRegionFile(file, false);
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
