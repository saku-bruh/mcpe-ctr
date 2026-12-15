// MCPE_SECOND_CORE: see MeshWorker.h and notes/SECOND-CORE.md.
// This file runs on the main thread (takeSnapshot, hash test) and on the
// worker thread (buildFromSnapshot). The worker path touches ONLY the
// MeshSnapshot, its own Tesselator/ChunkScratch, and read-only Tile
// tables (tiles in the shape-mutating set never reach it).

#include "MeshWorker.h"
#include "../../world/level/Level.h"
#include "../../world/level/chunk/LevelChunk.h"
#include "../../world/level/tile/Tile.h"
#include "../../world/level/material/Material.h"
#include "../../world/phys/AABB.h"
#include <string.h>

namespace MeshWorker
{

// First sky-touching cell of the last snapshot build (hash diagnostics).
static int s_lastTouchX = 0, s_lastTouchY = 0, s_lastTouchZ = 0;

// ---------------------------------------------------------------- tiles
// Tiles whose tesselation writes shared Tile objects (xx0..zz1 via
// setShape): updateShape() overrides in BedTile, DoorTile, FenceTile,
// SignTile, StairTile, StemTile, StoneSlabTile, ThinFenceTile,
// TrapDoorTile; direct tt->setShape() calls in TileRenderer for
// FenceTile/FenceGateTile. LadderTile::getAABB/getTileAABB also mutate
// (conservative include). Identified by render shape (no RTTI in this
// build) plus singleton-pointer checks for the SHAPE_BLOCK slab and the
// SHAPE_INVISIBLE sign.
bool tileMutatesShape(int tileId)
{
	if (tileId <= 0 || tileId >= 256)
		return false;
	Tile* t = Tile::tiles[tileId];
	if (t == NULL)
		return false;
	if (t == (Tile*)Tile::stoneSlab || t == (Tile*)Tile::stoneSlabHalf
		|| t == (Tile*)Tile::trapdoor || t == (Tile*)Tile::sign
		|| t == (Tile*)Tile::wallSign)
		return true;
	switch (t->getRenderShape()) {
	case Tile::SHAPE_DOOR:
	case Tile::SHAPE_STAIRS:
	case Tile::SHAPE_FENCE:
	case Tile::SHAPE_BED:
	case Tile::SHAPE_STEM:
	case Tile::SHAPE_FENCE_GATE:
	case Tile::SHAPE_LADDER:
	case Tile::SHAPE_IRON_FENCE:
	case Tile::SHAPE_INVISIBLE:
		return true;
	default:
		return false;
	}
}

bool snapshotHasMutatingTile(const MeshSnapshot& snap)
{
	for (int lx = 1; lx <= 16; lx++)
		for (int ly = 1; ly <= 16; ly++)
			for (int lz = 1; lz <= 16; lz++) {
				// snap ly: y-(y0-2); section rows are ly 2..17
				if (tileMutatesShape(snap.tile[MeshSnapshot::index(lx, ly + 1, lz)]))
					return true;
			}
	return false;
}

// Cached mutating-tile table (built once on the main thread; takeSnapshot
// is main-thread only). Folding the check into the copy loop below saves a
// separate 4096-cell scan (~0.5 ms in Azahar guest ticks).
static bool s_mutatingTable[256];
static bool s_mutatingTableInit = false;
static void initMutatingTable()
{
	if (s_mutatingTableInit)
		return;
	for (int i = 0; i < 256; i++)
		s_mutatingTable[i] = tileMutatesShape(i);
	s_mutatingTableInit = true;
}

// ------------------------------------------------------------- snapshot
bool takeSnapshot(Level* level, int x0, int y0, int z0, bool farPreview, MeshSnapshot& out)
{
	if (level == NULL)
		return false;
	initMutatingTable();
	memset(out.skyBit, 0, sizeof(out.skyBit)); // bits are OR-ed below; all other arrays fully overwritten below
	out.x0 = x0;
	out.y0 = y0;
	out.z0 = z0;
	out.farPreview = farPreview;
	out.skyDarken = level->skyDarken;
	for (int i = 0; i < 16; i++)
		out.brightnessRamp[i] = (level->dimension != NULL)
			? level->dimension->brightnessRamp[i]
			: (float)i / 15.0f;

	LevelChunk* neigh[3][3];
	for (int dx = -1; dx <= 1; dx++)
		for (int dz = -1; dz <= 1; dz++)
			neigh[dx + 1][dz + 1] = level->getChunk((x0 >> 4) + dx, (z0 >> 4) + dz);

	// Bulk-copy path (core2-2): direct nibble-array reads replicating
	// LevelChunk::getData/getRawBrightness exactly, instead of ~20k
	// per-cell calls + 324 Level::getHeightmap hash lookups. Measured
	// 2.8 ms/snapshot before (TESTER3 core-bench), target <0.5 ms.
	const int skyDarken = level->skyDarken;
	for (int gx = 0; gx < MCPE_SNAP_XZ; gx++) {
		const int wx = x0 - 1 + gx;
		const int ncx = (wx >> 4) - (x0 >> 4) + 1;
		const int lx = wx & 15;
		for (int gz = 0; gz < MCPE_SNAP_XZ; gz++) {
			const int wz = z0 - 1 + gz;
			const int ncz = (wz >> 4) - (z0 >> 4) + 1;
			const int lz = wz & 15;
			LevelChunk* lc = (ncx >= 0 && ncx < 3 && ncz >= 0 && ncz < 3) ? neigh[ncx][ncz] : NULL;
			unsigned char* blocks = lc ? lc->getBlockData() : NULL;
			const unsigned char* dataP = lc ? lc->data.data : NULL;
			const unsigned char* skyP = lc ? lc->skyLight.data : NULL;
			const unsigned char* blockP = lc ? lc->blockLight.data : NULL;
			const int base = (lx << 11) | (lz << 7);
			for (int gy = 0; gy < MCPE_SNAP_Y; gy++) {
				const int wy = y0 - 2 + gy;
				const int idx = MeshSnapshot::index(gx, gy, gz);
				if (blocks == NULL || wy < 0 || wy >= Level::DEPTH) {
					out.tile[idx] = 0;
					out.data[idx] = 0;
					out.rawBright[idx] = (wy >= 0 && wy < Level::DEPTH && lc == NULL)
						? (int8_t)Level::MAX_BRIGHTNESS : 0;
					continue;
				}
				const int pos = base | wy;
				const int slot = pos >> 1;
				const int shift = (pos & 1) << 2;
				out.tile[idx] = blocks[pos];
				// Folded mutating-tile check (centre 16^3 only): abort the
				// whole snapshot; caller leaves the section to main.
				if (gx >= 1 && gx <= 16 && gz >= 1 && gz <= 16 && gy >= 2 && gy <= 17
					&& s_mutatingTable[out.tile[idx]])
					return false;
				out.data[idx] = (uint8_t)((dataP[slot] >> shift) & 0xF);
				const int skyNib = (skyP[slot] >> shift) & 0xF;
				const int blockNib = (blockP[slot] >> shift) & 0xF;
				int light = skyNib - skyDarken;
				if (blockNib > light) light = blockNib;
				if (light < 0) light = 0;
				else if (light > 15) light = 15;
				out.rawBright[idx] = (int8_t)light;
				if (skyNib > 0)
					out.skyBit[idx >> 3] |= (uint8_t)(1u << (idx & 7));
			}
			// Heightmap straight from the already-fetched chunk (same
			// values Level::getHeightmap returns once Region fetched it).
			out.heightmap[gx * MCPE_SNAP_XZ + gz] =
				lc ? (int16_t)(lc->heightmap[(lz << 4) | lx] & 0xff) : 0;
		}
	}
	return true;
}

// ------------------------------------------------------- snapshot source
// Replicates Region semantics over a MeshSnapshot (Region.cpp rules):
// x/z clipped to [x0-1, x0+16]; y<0 tile 0 / brightness 0; y>=DEPTH tile 0
// / brightness MAX-skyDarken; slab/farmland propagation over neighbours.
class SnapshotSource : public LevelSource
{
public:
	const MeshSnapshot* snap;
	mutable bool touchedSky;
	mutable int outOfRange;
	mutable int firstTouchX, firstTouchY, firstTouchZ;

	explicit SnapshotSource(const MeshSnapshot* s)
		: snap(s), touchedSky(false), outOfRange(0), firstTouchX(0), firstTouchY(0), firstTouchZ(0) {}

	bool inXZ(int x, int z) const
	{
		return x >= snap->x0 - 1 && x <= snap->x0 + 16
			&& z >= snap->z0 - 1 && z <= snap->z0 + 16;
	}
	bool stored(int x, int y, int z, int& idx) const
	{
		const int lx = x - (snap->x0 - 1);
		const int ly = y - (snap->y0 - 2);
		const int lz = z - (snap->z0 - 1);
		if (lx < 0 || lx >= MCPE_SNAP_XZ || ly < 0 || ly >= MCPE_SNAP_Y || lz < 0 || lz >= MCPE_SNAP_XZ) {
			outOfRange++;
			return false;
		}
		idx = MeshSnapshot::index(lx, ly, lz);
		return true;
	}

	int getTile(int x, int y, int z)
	{
		if (y < 0 || y >= Level::DEPTH) return 0;
		if (!inXZ(x, z)) return 0;
		int idx;
		return stored(x, y, z, idx) ? snap->tile[idx] : 0;
	}
	bool isEmptyTile(int x, int y, int z)
	{
		return Tile::tiles[getTile(x, y, z)] == NULL;
	}
	int getData(int x, int y, int z)
	{
		if (y < 0 || y >= Level::DEPTH) return 0;
		if (!inXZ(x, z)) return 0;
		int idx;
		return stored(x, y, z, idx) ? snap->data[idx] : 0;
	}
	int computeRawBrightness(int x, int y, int z, bool propagate)
	{
		if (x < -Level::MAX_LEVEL_SIZE || z < -Level::MAX_LEVEL_SIZE
			|| x >= Level::MAX_LEVEL_SIZE || z > Level::MAX_LEVEL_SIZE)
			return Level::MAX_BRIGHTNESS;
		if (propagate) {
			const int id = getTile(x, y, z);
			if (id == Tile::stoneSlabHalf->id || id == Tile::farmland->id) {
				int br = computeRawBrightness(x, y + 1, z, false);
				int br1 = computeRawBrightness(x + 1, y, z, false);
				int br2 = computeRawBrightness(x - 1, y, z, false);
				int br3 = computeRawBrightness(x, y, z + 1, false);
				int br4 = computeRawBrightness(x, y, z - 1, false);
				if (br1 > br) br = br1;
				if (br2 > br) br = br2;
				if (br3 > br) br = br3;
				if (br4 > br) br = br4;
				return br;
			}
		}
		if (y < 0) return 0;
		if (y >= Level::DEPTH) {
			int br = Level::MAX_BRIGHTNESS - snap->skyDarken;
			return br < 0 ? 0 : br;
		}
		if (!inXZ(x, z)) return Level::MAX_BRIGHTNESS;
		int idx;
		if (!stored(x, y, z, idx)) return Level::MAX_BRIGHTNESS;
		if (snap->skyBit[idx >> 3] & (1u << (idx & 7))) {
			if (!touchedSky) {
				firstTouchX = x; firstTouchY = y; firstTouchZ = z;
			}
			touchedSky = true;
		}
		return snap->rawBright[idx];
	}
	int getRawBrightness(int x, int y, int z) { return computeRawBrightness(x, y, z, true); }
	float getBrightness(int x, int y, int z)
	{
		int r = computeRawBrightness(x, y, z, true);
		if (r < 0) r = 0;
		if (r > 15) r = 15;
		return snap->brightnessRamp[r];
	}
	const Material* getMaterial(int x, int y, int z)
	{
		const int t = getTile(x, y, z);
		if (t == 0) return Material::air;
		return Tile::tiles[t]->material;
	}
	bool isSolidBlockingTile(int x, int y, int z)
	{
		Tile* tile = Tile::tiles[getTile(x, y, z)];
		if (tile == NULL) return false;
		return tile->material->isSolidBlocking() && tile->isCubeShaped();
	}
	bool isSolidRenderTile(int x, int y, int z)
	{
		Tile* tile = Tile::tiles[getTile(x, y, z)];
		if (tile == NULL) return false;
		return tile->isSolidRender();
	}
	Biome* getBiome(int, int) { return NULL; } // only commented-out callers
};

class SnapshotBuildSource : public ChunkBuildSource
{
public:
	SnapshotSource source;
	explicit SnapshotBuildSource(const MeshSnapshot* s) : source(s) {}
	LevelSource* levelSource() { return &source; }
	void fillGrid(ChunkBuildScratch& scratch, int x0, int y0, int z0)
	{
		(void)x0; (void)y0; (void)z0;
		const MeshSnapshot* snap = source.snap;
		for (int gx = 0; gx < 18; gx++)
			for (int gy = 0; gy < 18; gy++)
				for (int gz = 0; gz < 18; gz++)
					scratch.grid[((gx * 18) + gy) * 18 + gz] =
						snap->tile[MeshSnapshot::index(gx, gy + 1, gz)];
	}
	int tileAt(int x, int y, int z) { return source.getTile(x, y, z); }
	int heightmap(int x, int z)
	{
		const int lx = x - (source.snap->x0 - 1);
		const int lz = z - (source.snap->z0 - 1);
		if (lx < 0 || lx >= MCPE_SNAP_XZ || lz < 0 || lz >= MCPE_SNAP_XZ) {
			source.outOfRange++;
			return 0;
		}
		return source.snap->heightmap[lx * MCPE_SNAP_XZ + lz];
	}
	bool usesGlobalTouchedSky() const { return false; }
	bool snapshotTouchedSky() const { return source.touchedSky; }
	void resetTouchedSky() { source.touchedSky = false; }
	bool isWorker() const { return true; }
};

// ------------------------------------------------------------ builds
static void fillResult(Chunk& tmp, ChunkBuildScratch& scratch, int layerCapVerts, MeshResult& out)
{
	out.overflow = false;
	for (int l = 0; l < 3; l++) {
		out.counts[l] = (int)scratch.accum[l].size();
		out.rendered[l] = scratch.layerRendered[l];
		if (out.counts[l] > layerCapVerts)
			out.overflow = true;
	}
	out.skyLit = tmp.skyLit;
	out.solidCached = tmp.solidCached;
	out.solidValue = tmp.solidValue;
}

bool buildFromSnapshot(const MeshSnapshot& snap, Tesselator& tess, ChunkBuildScratch& scratch,
	int layerCapVerts, MeshResult& out, int& outOfRangeProbes)
{
	GLuint dummy[3] = {0, 0, 0};
	Chunk tmp(NULL, snap.x0, snap.y0, snap.z0, 16, 0, dummy);
	SnapshotBuildSource src(&snap);
	src.source.touchedSky = false;
	Tesselator::setCurrentForThread(&tess);
	const bool ok = tmp.rebuildFromSource(src, scratch, snap.farPreview);
	fillResult(tmp, scratch, layerCapVerts, out);
	outOfRangeProbes = src.source.outOfRange;
	if (outOfRangeProbes > 0)
		out.overflow = true;
	s_lastTouchX = src.source.firstTouchX;
	s_lastTouchY = src.source.firstTouchY;
	s_lastTouchZ = src.source.firstTouchZ;
	return ok && !out.overflow;
}

bool buildFromLevelCapture(Level* level, int x0, int y0, int z0, bool farPreview,
	Tesselator& tess, ChunkBuildScratch& scratch, int layerCapVerts, MeshResult& out)
{
	GLuint dummy[3] = {0, 0, 0};
	Chunk tmp(level, x0, y0, z0, 16, 0, dummy);
	ChunkBuildSource* src = makeMainChunkBuildSource(level, x0, y0, z0, 16, 16, 16);
	Tesselator::setCurrentForThread(&tess);
	const bool ok = tmp.rebuildFromSource(*src, scratch, farPreview);
	delete src;
	fillResult(tmp, scratch, layerCapVerts, out);
	return ok && !out.overflow;
}

unsigned hashVerts(const void* verts, int vertCount)
{
	unsigned h = 2166136261u;
	const unsigned char* p = (const unsigned char*)verts;
	const int bytes = vertCount * (int)sizeof(VERTEX);
	for (int i = 0; i < bytes; i++) {
		h ^= (unsigned)p[i];
		h *= 16777619u;
	}
	return h;
}

HashStats& hashStats()
{
	static HashStats s;
	return s;
}

void resetHashStats()
{
	hashStats() = HashStats();
}

bool hashTestSection(Level* level, int x0, int y0, int z0, bool farPreview,
	ChunkBuildScratch& scratchMain, ChunkBuildScratch& scratchSnap,
	MeshResult& outSnapResult)
{
	HashStats& st = hashStats();
	static Tesselator* s_hashTess = NULL;
	if (s_hashTess == NULL)
		s_hashTess = Tesselator::makeWorkerInstance((MCPE_MESH_MAX_VERTS + 1024) * (int)sizeof(VERTEX));
	MeshSnapshot snap;
	if (!takeSnapshot(level, x0, y0, z0, farPreview, snap)) {
		st.skippedMutating++;
		return false;
	}
	MeshResult ra, rb;
	int oor = 0;
	const bool oka = buildFromLevelCapture(level, x0, y0, z0, farPreview,
		*s_hashTess, scratchMain, MCPE_MESH_MAX_VERTS, ra);
	// Deliberate-overflow test (once): a 1-vertex cap must overflow the
	// snapshot build, record no usable counts, and make us fall back.
	static bool s_overflowTestDone = false;
	int snapCap = MCPE_MESH_MAX_VERTS;
	if (!s_overflowTestDone && st.compared == 0 && st.mismatches == 0 && st.overflows == 0) {
		s_overflowTestDone = true;
		snapCap = 1;
		LOGI("[CORE2-HASH] deliberate overflow test on section %d,%d,%d\n", x0, y0, z0);
	}
	const bool okb = buildFromSnapshot(snap, *s_hashTess, scratchSnap, snapCap, rb, oor);
	outSnapResult = rb;
	st.outOfRangeProbes += oor;
	if (!oka || !okb) {
		st.overflows++;
		return false;
	}
	st.compared++;
	bool same = (ra.skyLit == rb.skyLit);
	for (int l = 0; l < 3; l++) {
		if (ra.counts[l] > st.maxLayerVerts) st.maxLayerVerts = ra.counts[l];
		if (ra.counts[l] != rb.counts[l] || ra.rendered[l] != rb.rendered[l])
			same = false;
		else if (ra.counts[l] > 0
			&& memcmp(scratchMain.accum[l].data(), scratchSnap.accum[l].data(),
				(size_t)ra.counts[l] * sizeof(VERTEX)) != 0)
			same = false;
	}
	if (!same) {
		st.mismatches++;
		LOGI("[CORE2-HASH] mismatch section %d,%d,%d counts main=%d/%d/%d snap=%d/%d/%d sky %d/%d oor=%d\n",
			x0, y0, z0, ra.counts[0], ra.counts[1], ra.counts[2],
			rb.counts[0], rb.counts[1], rb.counts[2], (int)ra.skyLit, (int)rb.skyLit, oor);
#if MCPE_SECOND_CORE_HASH && defined(MCPE_DEBUG_LOGS)
		FILE* f = fopen("sdmc:/3ds/minecraftpe/perf_log.txt", "a");
		if (f) {
			fprintf(f, "mwHashMisLine x=%d y=%d z=%d sky=%d/%d oor=%d touch=%d,%d,%d cnt=%d/%d/%d vs %d/%d/%d",
				x0, y0, z0, (int)ra.skyLit, (int)rb.skyLit, oor, s_lastTouchX, s_lastTouchY, s_lastTouchZ,
				ra.counts[0], ra.counts[1], ra.counts[2], rb.counts[0], rb.counts[1], rb.counts[2]);
			for (int l = 0; l < 3; l++) {
				const int n = ra.counts[l] < rb.counts[l] ? ra.counts[l] : rb.counts[l];
				int fd = -1;
				for (int vi = 0; vi < n; vi++) {
					if (memcmp(&scratchMain.accum[l][vi], &scratchSnap.accum[l][vi], sizeof(VERTEX)) != 0) { fd = vi; break; }
				}
				if (fd >= 0) {
					const VERTEX& va = scratchMain.accum[l][fd];
					const VERTEX& vb = scratchSnap.accum[l][fd];
					fprintf(f, " L%d@%d A(%.2f,%.2f,%.2f,u%.3f,v%.3f,c%08x) B(%.2f,%.2f,%.2f,u%.3f,v%.3f,c%08x)",
						l, fd, va.x, va.y, va.z, va.u, va.v, va.color,
						vb.x, vb.y, vb.z, vb.u, vb.v, vb.color);
				}
			}
			fprintf(f, "\n");
			fclose(f);
		}
#endif
	}
	return same;
}

#if MCPE_SECOND_CORE
// ------------------------------------------------------------ worker
#include <3ds.h>
#include <stdlib.h>
#include <malloc.h>

namespace
{

const int MW_SLOTS = 2;
const int MW_LAYER_CAP = 8192; // verts/layer (measured max was 6492)
const int MW_TESS_VERTS = MW_LAYER_CAP + 1024; // margin so the cap check fires before tess truncation
const int MW_STACK = 128 * 1024;
// Core-1 share: user builds request MCPE_CORE1_PERCENT (build option,
// default 30; the 50% variant exists for hardware comparison). The RSF
// MaxCpu cap is derived from the same option in CMake, so request and
// cap can never disagree. Hardware lesson (2026-12-14): the 80% variant
// hung early on a real 2DS (core 1 also runs system services). The
// 80/50/30 cascade exists only behind MCPE_TEST_APT_CASCADE.
#ifdef MCPE_TEST_APT_CASCADE
const u32 MW_APT_PERCENTS[] = {80, 50, 30};
#else
#ifndef MCPE_CORE1_PERCENT
#define MCPE_CORE1_PERCENT 30
#endif
const u32 MW_APT_PERCENTS[] = {MCPE_CORE1_PERCENT};
#endif

// ARM11 weakly-ordered: slot state transitions publish data through
// volatile ints + semaphores; explicit barriers make the payload
// writes visible in order across cores.
static inline void mwDmb()
{
	// ARM11 (ARMv6K) has no DMB instruction encoding here: CP15 data
	// memory barrier (c7/c10/5) is the equivalent sequencer.
	__asm__ volatile("mcr p15, 0, %0, c7, c10, 5" :: "r"(0) : "memory");
}

// Diagnostic state log (not gated by gfx_debug): the 2DS run must tell
// us what core/percent was really accepted.
static void mwLogState(const char* what, int state, int aptReq, int aptRc, int aptPct, int heapDeltaKB)
{
#ifdef MCPE_DEBUG_LOGS
	FILE* f = fopen("sdmc:/3ds/minecraftpe/core2_log.txt", "a");
	if (f) {
		fprintf(f, "[CORE2] %s state=%d aptReq=%d aptFirstRc=%d aptAccepted=%d heapDeltaKB=%d\n",
			what, state, aptReq, aptRc, aptPct, heapDeltaKB);
		fclose(f);
	}
#endif
}

enum SlotState { SLOT_FREE = 0, SLOT_FULL = 1, SLOT_BUILDING = 2, SLOT_DONE = 3 };

struct MeshSlot
{
	MeshSnapshot snap;
	MeshResult result;
	volatile int state;
	Chunk* chunk;
	Level* level;
	unsigned int genEdit;
	unsigned int genDirty;
	int epoch;
	int cat; // 0 near-first 1 near-update 2 far-first 3 far-update
	int x, y, z;
	u64 enqueueTick;
	MeshSlot() : state(SLOT_FREE), chunk(NULL), level(NULL), genEdit(0), genDirty(0), epoch(0), cat(0), x(0), y(0), z(0), enqueueTick(0)
	{
	}
};

MeshSlot g_slots[MW_SLOTS];
ChunkBuildScratch g_scratches[MW_SLOTS]; // per-slot: accum stays valid while DONE
LightSemaphore g_jobSem;
LightSemaphore g_resultSem;
volatile bool g_stop = false;
unsigned long long g_lastBuiltTick = 0; // main-thread written (pollResults)
volatile int g_epoch = 0;
Thread g_thread = NULL;
int g_state = 0; // 0 off, 1 core0, 2 core1, 3 failed
int g_enqueueIdx = 0; // main-thread ring order
WorkerStats g_stats;
int g_heapBeforeKB = 0;
int g_heapAfterKB = 0;
int g_heapMinKB = 0x7fffffff; // lowest fordblks seen (main-thread sampled)
Tesselator* g_tess = NULL;

float tickMs(u64 dt)
{
	return (float)dt * 1000.0f / (float)SYSCLOCK_ARM11;
}

int heapFreeKB()
{
	struct mallinfo mi = mallinfo();
	return (int)(mi.fordblks / 1024);
}

void sampleHeapMin()
{
	const int f = heapFreeKB();
	if (f < g_heapMinKB)
		g_heapMinKB = f;
}

void workerEntry(void* arg)
{
	(void)arg;
	Tesselator::setCurrentForThread(g_tess);
	int nextIdx = 0;
	while (!g_stop) {
		LightSemaphore_Acquire(&g_jobSem, 1);
		if (g_stop)
			break;
		MeshSlot& slot = g_slots[nextIdx];
		ChunkBuildScratch& scratch = g_scratches[nextIdx];
		nextIdx = (nextIdx + 1) % MW_SLOTS;
		if (slot.state != SLOT_FULL)
			continue; // should not happen (ring order); defensive
		mwDmb(); // acquire-side: snapshot writes visible before we read them
		slot.state = SLOT_BUILDING;
		const u64 t0 = svcGetSystemTick();
		int oor = 0;
#ifdef MCPE_TEST_WORKER_OVERFLOW
		// Test-only: every job overflows (1-vert cap) so the main-only
		// marking path is exercised on real sections, not just possibly
		// empty first jobs.
		const int jobCap = 1;
#else
		const int jobCap = MW_LAYER_CAP;
#endif
		buildFromSnapshot(slot.snap, *g_tess, scratch, jobCap, slot.result, oor);
		g_stats.workerMsSum += tickMs(svcGetSystemTick() - t0);
		mwDmb(); // release-side: accum/result visible before DONE flag
		slot.state = SLOT_DONE;
		LightSemaphore_Release(&g_resultSem, 1);
	}
	threadExit(0);
}

} // anonymous namespace

bool ensureStarted()
{
	if (g_state == 1 || g_state == 2)
		return true;
	if (g_state == 3)
		return false;
	g_stats.aptRequested = (int)MW_APT_PERCENTS[0];
	g_heapBeforeKB = heapFreeKB();
	g_heapMinKB = g_heapBeforeKB;
	g_enqueueIdx = 0; // clean (re)start: ring must match workerEntry's nextIdx=0
	g_tess = Tesselator::makeWorkerInstance(MW_TESS_VERTS * (int)sizeof(VERTEX));
	if (g_tess == NULL) {
		g_heapAfterKB = heapFreeKB();
		g_stats.heapDeltaKB = g_heapAfterKB - g_heapBeforeKB;
		g_state = 3;
		LOGI("[CORE2] worker alloc failed (heapFree before=%dKB after=%dKB); staying on main path\n",
			g_heapBeforeKB, g_heapAfterKB);
		return false;
	}
	LightSemaphore_Init(&g_jobSem, 0, MW_SLOTS + 1);
	LightSemaphore_Init(&g_resultSem, 0, MW_SLOTS + 1);
	g_stop = false;
	// Core 1 needs a non-zero APT cpu-time limit first (svc.h/thread.h).
	// User builds try 30 only (MW_APT_PERCENTS above); the 80/50/30
	// cascade is behind MCPE_TEST_APT_CASCADE for emulator experiments.
	// No core-0 fallback: if core 1 is unavailable the worker stays OFF
	// and every section builds on the main thread exactly as build A.
	g_stats.aptRc = 0;
	g_stats.aptAccepted = 0;
	for (unsigned pi = 0; pi < sizeof(MW_APT_PERCENTS) / sizeof(MW_APT_PERCENTS[0]); pi++) {
		const int rc = (int)APT_SetAppCpuTimeLimit(MW_APT_PERCENTS[pi]);
		if (pi == 0)
			g_stats.aptRc = rc;
		if (R_FAILED(rc))
			continue;
		u32 accepted = MW_APT_PERCENTS[pi];
		u32 got = 0;
		if (R_SUCCEEDED(APT_GetAppCpuTimeLimit(&got)) && got != 0)
			accepted = got;
		g_stats.aptAccepted = (int)accepted;
		g_thread = threadCreate(workerEntry, NULL, MW_STACK, 0x3C, 1, false);
		if (g_thread != NULL) {
			g_state = 2;
			break;
		}
		// threadCreate on core 1 failed despite accepted limit: try the
		// next lower percentage (some firmwares gate creation on it).
		g_stats.aptAccepted = 0;
	}
	g_heapAfterKB = heapFreeKB();
	sampleHeapMin();
	g_stats.heapDeltaKB = g_heapAfterKB - g_heapBeforeKB;
	if (g_state == 0) {
		g_state = 3;
		delete g_tess;
		g_tess = NULL;
		mwLogState("core1 unavailable, main path", g_state, g_stats.aptRequested, g_stats.aptRc,
			g_stats.aptAccepted, g_stats.heapDeltaKB);
		LOGI("[CORE2] worker thread create failed on core1 (aptRc=%d heap %d->%dKB); main path\n",
			g_stats.aptRc, g_heapBeforeKB, g_heapAfterKB);
		return false;
	}
	g_lastBuiltTick = svcGetSystemTick();
	mwLogState("worker started", g_state, g_stats.aptRequested, g_stats.aptRc, g_stats.aptAccepted, g_stats.heapDeltaKB);
	LOGI("[CORE2] worker started state=%d aptReq=%d aptRc=%d aptAccepted=%d heap %d->%dKB\n",
		g_state, g_stats.aptRequested, g_stats.aptRc, g_stats.aptAccepted, g_heapBeforeKB, g_heapAfterKB);
	return true;
}

int workerState() { return g_state; }

bool anySlotFree()
{
	for (int i = 0; i < MW_SLOTS; i++)
		if (g_slots[i].state == SLOT_FREE)
			return true;
	return false;
}

unsigned long long lastBuiltTick() { return g_lastBuiltTick; }
int workerEpoch() { return g_epoch; }

bool tryEnqueue(Level* level, Chunk* chunk, int cat)
{
	if (level == NULL || chunk == NULL || chunk->inMeshQueue)
		return false;
	if (chunk->meshMainOnly) {
		if (chunk->editGen() != chunk->meshMainOnlyGenEdit)
			chunk->meshMainOnly = false; // edited since overflow: offer again
		else
			return false; // main-thread only until next edit
	}
	if (!ensureStarted())
		return false;
	const int idx = g_enqueueIdx;
	MeshSlot& slot = g_slots[idx];
	if (slot.state != SLOT_FREE)
		return false;
	const u64 t0 = svcGetSystemTick();
	if (!takeSnapshot(level, chunk->x, chunk->y, chunk->z, chunk->farTerrainPreviewContext(), slot.snap)) {
		g_stats.skippedShape++; // includes folded mutating-tile rejection
		return false;
	}
	const float snapMs = tickMs(svcGetSystemTick() - t0);
	g_stats.snapMsSum += snapMs;
	if (snapMs > g_stats.snapMsMax) g_stats.snapMsMax = snapMs;
	slot.chunk = chunk;
	slot.level = level;
	slot.genEdit = chunk->editGen();
	slot.genDirty = chunk->dirtyGen();
	slot.epoch = g_epoch;
	slot.cat = cat;
	slot.x = chunk->x;
	slot.y = chunk->y;
	slot.z = chunk->z;
	slot.enqueueTick = svcGetSystemTick();
	slot.result = MeshResult();
#ifdef MCPE_TEST_WORKER_STALE
	// Test-only: simulate an edit landing during the worker build so
	// pollResults must stale-drop and requeue (section must still appear
	// via the main path).
	chunk->noteEdit();
	LOGI("[CORE2-TEST] forced stale drop for section %d,%d,%d\n", slot.x, slot.y, slot.z);
#endif
	mwDmb(); // release-side: snapshot+fields visible before FULL flag
	slot.state = SLOT_FULL;
	chunk->inMeshQueue = true;
	g_enqueueIdx = (g_enqueueIdx + 1) % MW_SLOTS;
	LightSemaphore_Release(&g_jobSem, 1);
	return true;
}

int pollResults(Level* level, int maxInstall, float maxMs, std::vector<Chunk*>* redirtyOut)
{
	if (g_state != 1 && g_state != 2)
		return 0;
	sampleHeapMin();
	int installed = 0;
	const u64 t0 = svcGetSystemTick();
	while (installed < maxInstall
		&& LightSemaphore_TryAcquire(&g_resultSem, 1) == 0) {
		int slotIdx = -1;
		for (int i = 0; i < MW_SLOTS; i++)
			if (g_slots[i].state == SLOT_DONE) { slotIdx = i; break; }
		if (slotIdx < 0)
			break;
		MeshSlot& slot = g_slots[slotIdx];
		mwDmb(); // acquire-side: DONE observed -> result/accum visible
		const u64 up0 = svcGetSystemTick();
		Chunk* c = NULL;
		bool epochOk = (slot.epoch == g_epoch && slot.level == level);
		bool ok = false;
		if (epochOk) {
			c = slot.chunk;
			ok = c != NULL && c->level == level
				&& c->x == slot.x && c->y == slot.y && c->z == slot.z
				&& c->editGen() == slot.genEdit
				&& !c->meshEvicted && c->inMeshQueue;
		}
		if (ok && !slot.result.overflow) {
			// Old mesh stays drawn until this single main-thread swap.
			c->finishWorkerInstall(g_scratches[slotIdx], slot.result.skyLit, slot.snap.farPreview,
				slot.result.solidCached, slot.result.solidValue);
			c->inMeshQueue = false;
			if (c->dirtyGen() != slot.genDirty) {
				// Light changed mid-build: mesh is showable but stale
				// light — leave dirty for one more main pass (mirrors
				// rebuildStep return 2; never setClean here).
				if (redirtyOut != NULL)
					redirtyOut->push_back(c);
			} else {
				c->setClean();
				c->inDirtyQueue = false;
			}
			g_stats.built++;
			g_lastBuiltTick = svcGetSystemTick();
			if (slot.cat >= 0 && slot.cat < 4)
				g_stats.catBuilt[slot.cat]++;
			installed++;
		} else {
			if (slot.result.overflow && epochOk) {
				g_stats.overflowDrops++;
				// Mark main-only until next edit: re-offering this
				// section would overflow every time and never draw.
				if (c != NULL && c->level == level) {
					c->meshMainOnly = true;
					c->meshMainOnlyGenEdit = c->editGen();
				}
			} else {
				g_stats.staleDrops++;
			}
			if (c != NULL && c->inMeshQueue && c->level == level)
				c->inMeshQueue = false; // main path rebuilds it
			// Every drop of a still-live chunk goes back through the
			// dirty queue (LR dedups via inDirtyQueue), so a stale or
			// overflowed section can never be stranded unqueued.
			if (epochOk && c != NULL && c->level == level && c->isDirty() && redirtyOut != NULL)
				redirtyOut->push_back(c);
		}
		g_stats.uploadMsSum += tickMs(svcGetSystemTick() - up0);
		mwDmb();
		slot.state = SLOT_FREE;
		slot.chunk = NULL;
		if (tickMs(svcGetSystemTick() - t0) > maxMs)
			break;
	}
	return installed;
}

void invalidateAll()
{
	g_epoch++;
	mwDmb();
	// World-leave memory release: drop retained vertex capacity of
	// slots the worker is not writing (FREE/DONE only — never BUILDING
	// or FULL). DONE results are epoch-stale after the bump above and
	// will be dropped without reading accum.
	for (int i = 0; i < MW_SLOTS; i++) {
		if (g_slots[i].state == SLOT_FREE || g_slots[i].state == SLOT_DONE) {
			for (int l = 0; l < 3; l++) {
				std::vector<VERTEX>& acc = g_scratches[i].accum[l];
				acc.clear();
				acc.shrink_to_fit();
			}
		}
	}
}

bool stopWorker(int timeoutMs)
{
	if (g_thread == NULL)
		return true;
	g_stop = true;
	mwDmb();
	LightSemaphore_Release(&g_jobSem, 1);
	Thread th = g_thread;
	const Result rc = threadJoin(th, (u64)timeoutMs * 1000000ull);
	const bool joined = R_SUCCEEDED(rc);
	g_thread = NULL;
	if (!joined) {
		// Timed out: the thread may still write slots/scratches. Never
		// restart this session (state=3) and never touch them again;
		// memory is leaked on purpose. Caller escalates (svcExitProcess).
		threadDetach(th);
		g_state = 3;
		mwLogState("stop TIMEOUT (detached, state=3)", g_state, g_stats.aptRequested, g_stats.aptRc,
			g_stats.aptAccepted, g_stats.heapDeltaKB);
		LOGI("[CORE2] worker stop join timed out after %dms; detached, state=3 (slots/scratches leaked)\n", timeoutMs);
		return false;
	}
	threadFree(th);
	g_state = 0;
	for (int i = 0; i < MW_SLOTS; i++) {
		g_slots[i].state = SLOT_FREE;
		g_slots[i].chunk = NULL;
	}
	delete g_tess;
	g_tess = NULL;
	mwLogState("worker stopped clean", g_state, g_stats.aptRequested, g_stats.aptRc, g_stats.aptAccepted, g_stats.heapDeltaKB);
	return true;
}

int queuedCount()
{
	int n = 0;
	for (int i = 0; i < MW_SLOTS; i++)
		if (g_slots[i].state != SLOT_FREE)
			n++;
	return n;
}

WorkerStats drainStats()
{
	WorkerStats out = g_stats;
	const int aptRequested = g_stats.aptRequested;
	const int aptRc = g_stats.aptRc;
	const int aptAccepted = g_stats.aptAccepted;
	const int heapDelta = g_stats.heapDeltaKB;
	g_stats = WorkerStats();
	g_stats.aptRequested = aptRequested;
	g_stats.aptRc = aptRc;
	g_stats.aptAccepted = aptAccepted;
	g_stats.heapDeltaKB = heapDelta;
	g_stats.heapMinKB = (g_heapMinKB == 0x7fffffff) ? heapFreeKB() : g_heapMinKB;
	g_heapMinKB = g_stats.heapMinKB;
	return out;
}

#endif // MCPE_SECOND_CORE

} // namespace MeshWorker
