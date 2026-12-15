#include "Chunk.h"
#include "../Minecraft.h"
#include "Tesselator.h"
#include "TileRenderer.h"
#include "culling/Culler.h"
#include "../../world/entity/Entity.h"
#include "../../world/level/tile/Tile.h"
#include "../../world/level/Region.h"
#include "../../world/level/Level.h"
#include "../../world/level/chunk/LevelChunk.h"
#include "../../util/Mth.h"
//#include "../../platform/time.h"
#ifdef __3DS__
#include <stdint.h>
#include <memory>
#include <3ds.h>
#endif

// A/B toggles for the rebuild optimisations below (default on).
#ifndef MCPE_BURIED_SKIP
#define MCPE_BURIED_SKIP 1
#endif
#ifndef MCPE_FAST_FACES
#define MCPE_FAST_FACES 1
#endif

/*static*/ int Chunk::updates = 0;
/*static*/ float Chunk::s_rebuildMsWindow = 0.0f;
/*static*/ int Chunk::s_rebuildCountWindow = 0;
/*static*/ float Chunk::s_rebuildScanMsWindow = 0.0f;
/*static*/ float Chunk::s_rebuildEmitMsWindow = 0.0f;
/*static*/ float Chunk::s_rebuildUploadMsWindow = 0.0f;
/*static*/ float Chunk::s_packMaxMsWindow = 0.0f;
/*static*/ int Chunk::s_accumPeakBytesWindow = 0;
/*static*/ float Chunk::s_dirtyVisSumMs = 0.0f;
/*static*/ float Chunk::s_dirtyVisMaxMs = 0.0f;
/*static*/ int Chunk::s_dirtyVisCount = 0;

#ifdef __3DS__
// Preview simplification starts ~32 blocks out (inside the fogged band at
// every fog step) and a preview-built chunk is rebuilt in full once the
// player comes within 26 blocks. (Was 72/56, which could never run: the
// eviction threshold sat below the preview start.)
static const float kFarTerrainPreviewStartSqr = 32.0f * 32.0f;
static const float kFarTerrainPreviewFullSqr  = 26.0f * 26.0f;
static const int   kFarTerrainSurfaceDepth    = 5;

static int getPreviewHeight(Level* level, ChunkBuildSource* src, int x, int z)
{
	return src ? src->heightmap(x, z) : (level ? level->getHeightmap(x, z) : 0);
}

static bool shouldSkipForFarTerrainPreview(Level* level, ChunkBuildSource* src, Tile* tile, int x, int y, int z)
{
	if (tile == NULL) return false;
	// Only simplify ordinary opaque block terrain. Keep liquids, torches, plants,
	// ladders, fences, tile-entity-ish shapes, etc. so interactable/silhouette
	// geometry is not randomly removed from far chunks.
	if (tile->getRenderShape() != Tile::SHAPE_BLOCK) return false;
	if (!tile->isSolidRender()) return false;
	if (Tile::lightEmission[tile->id] > 0) return false;

	const int h  = getPreviewHeight(level, src, x, z);
	const int hx = getPreviewHeight(level, src, x - 1, z);
	const int hX = getPreviewHeight(level, src, x + 1, z);
	const int hz = getPreviewHeight(level, src, x, z - 1);
	const int hZ = getPreviewHeight(level, src, x, z + 1);

	int minNeighbour = hx;
	if (hX < minNeighbour) minNeighbour = hX;
	if (hz < minNeighbour) minNeighbour = hz;
	if (hZ < minNeighbour) minNeighbour = hZ;

	// Keep the top few blocks of each column so the far chunk still reads as a
	// terrain preview. Also keep columns near low neighboring heightmap values,
	// which preserves cliffs, mountain edges and ravines that are open to sky.
	const int keepBelowOwnSurface = h - kFarTerrainSurfaceDepth;
	const int keepNearOpenProfile = minNeighbour - kFarTerrainSurfaceDepth;
	if (y >= keepBelowOwnSurface) return false;
	if (y >= keepNearOpenProfile) return false;

	return true;
}
#endif
//static Stopwatch swRebuild;
//int* _layerChunks[3] = {0, 0, 0}; //Chunk::NumLayers];
//int _layerChunkCount[3] = {0, 0, 0};

Chunk::Chunk( Level* level_, int x, int y, int z, int size, int lists_, GLuint* ptrBuf/*= NULL*/)
:	level(level_),
	visible(false),
	compiled(false),
    _empty(true),
	xs(size), ys(size), zs(size),
	dirty(false),
	occlusion_visible(true),
	occlusion_querying(false),
	inDirtyQueue(false),
	inPriorityQueue(false),
	inMeshQueue(false),
	meshMainOnly(false),
	meshMainOnlyGenEdit(0),
	workerWaitTick(0),
	meshEvicted(false),
	sectionVisible(true),
	_bfsSeen(false),
	_genEdit(0),
	_genDirty(0),
	_dirtySinceTick(0),
	solidCached(false),
	solidValue(false),
	lists(lists_),
	vboBuffers(ptrBuf),
	_farTerrainPreview(false),
	_builtWithFarTerrainPreview(false),
	bb(0,0,0,1,1,1),
	t(Tesselator::instance)
{
	for (int l = 0; l < NumLayers; l++) {
		empty[l] = false;
	}

	radius = Mth::sqrt((float)(xs * xs + ys * ys + zs * zs)) * 0.5f;

	this->x = -999;
	setPos(x, y, z);
}

void Chunk::setPos( int x, int y, int z )
{
	if (x == this->x && y == this->y && z == this->z) return;

	reset();
	this->x = x;
	this->y = y;
	this->z = z;
	xm = x + xs / 2;
	ym = y + ys / 2;
	zm = z + zs / 2;

	const float xzg = 1.0f;
	const float yp = 2.0f;
	const float yn = 0.0f;
	bb.set(x-xzg, y-yn, z-xzg, x + xs+xzg, y + ys+yp, z + zs+xzg);

	//glNewList(lists + 2, GL_COMPILE);
	//ItemRenderer.renderFlat(AABB.newTemp(xRenderOffs - g, yRenderOffs - g, zRenderOffs - g, xRenderOffs + xs + g, yRenderOffs + ys + g, zRenderOffs + zs + g));
	//glEndList();
	setDirty();
}

void Chunk::translateToPos()
{
	glTranslatef2((float)x, (float)y, (float)z);
}

void Chunk::setRenderContext(const Entity* player, bool farTerrainPreview)
{
#ifdef __3DS__
	_farTerrainPreview = farTerrainPreview && player != NULL && distanceToSqr(player) > kFarTerrainPreviewStartSqr;
#else
	(void)player;
	(void)farTerrainPreview;
	_farTerrainPreview = false;
#endif
}

bool Chunk::needsFullRebuildFor(const Entity* player) const
{
#ifdef __3DS__
	return _builtWithFarTerrainPreview && !dirty && compiled && player != NULL &&
		distanceToSqr(player) < kFarTerrainPreviewFullSqr;
#else
	(void)player;
	return false;
#endif
}


// MCPE_SECOND_CORE: main-thread build source. fillGrid() is the original
// direct block-array copy (3x3 LevelChunks); used by the worker/hash
// capture builds through srcOverride (production main path keeps the
// inline pack loops in rebuildStep below, zero behavioural change).
struct MainBuildSource : ChunkBuildSource
{
	Level* level;
	Region region;
	unsigned char* blocks_[3][3];
	int x0, z0;
	bool blocksInit;
	MainBuildSource(Level* lv, int px, int py, int pz, int sx, int sy, int sz)
		: level(lv), region(lv, px - 1, py - 1, pz - 1, px + sx + 1, py + sy + 1, pz + sz + 1),
		  x0(px), z0(pz), blocksInit(false)
	{
	}
	void ensureBlocks()
	{
		if (blocksInit)
			return;
		blocksInit = true;
		for (int dx = -1; dx <= 1; dx++)
			for (int dz = -1; dz <= 1; dz++) {
				LevelChunk* lc = level ? level->getChunk((x0 >> 4) + dx, (z0 >> 4) + dz) : NULL;
				blocks_[dx + 1][dz + 1] = lc ? lc->getBlockData() : NULL;
			}
	}
	LevelSource* levelSource() { return &region; }
	void fillGrid(ChunkBuildScratch& scratch, int bx0, int by0, int bz0)
	{
		ensureBlocks();
		for (int gx = 0; gx < 18; gx++) {
			const int wx = bx0 - 1 + gx;
			const int ncx = (wx >> 4) - (bx0 >> 4) + 1;
			const int lx = wx & 15;
			for (int gz = 0; gz < 18; gz++) {
				const int wz = bz0 - 1 + gz;
				const int ncz = (wz >> 4) - (bz0 >> 4) + 1;
				unsigned char* nb = (ncx >= 0 && ncx < 3 && ncz >= 0 && ncz < 3) ? blocks_[ncx][ncz] : NULL;
				const int lz = wz & 15;
				if (nb == NULL) {
					for (int gy = 0; gy < 18; gy++)
						scratch.grid[((gx * 18) + gy) * 18 + gz] = 0;
				} else {
					const int nbase = (lx << 11) | (lz << 7);
					for (int gy = 0; gy < 18; gy++) {
						const int wy = by0 - 1 + gy;
						scratch.grid[((gx * 18) + gy) * 18 + gz] = (wy >= 0 && wy < 128) ? nb[nbase + wy] : (uint8_t)0;
					}
				}
			}
		}
	}
	int tileAt(int x, int y, int z)
	{
		ensureBlocks();
		if (y < 0 || y >= 128) return 0;
		const int cx = (x >> 4) - (x0 >> 4) + 1;
		const int cz = (z >> 4) - (z0 >> 4) + 1;
		unsigned char* b = NULL;
		if (cx >= 0 && cx < 3 && cz >= 0 && cz < 3)
			b = blocks_[cx][cz];
		else if (level) {
			LevelChunk* lc = level->getChunk(x >> 4, z >> 4);
			b = lc ? lc->getBlockData() : NULL;
		}
		return b ? b[((x & 15) << 11) | ((z & 15) << 7) | y] : 0;
	}
	int heightmap(int x, int z) { return level ? level->getHeightmap(x, z) : 0; }
};

ChunkBuildSource* makeMainChunkBuildSource(Level* level, int x, int y, int z, int sx, int sy, int sz)
{
	return new MainBuildSource(level, x, y, z, sx, sy, sz);
}

bool Chunk::rebuildFromSource(ChunkBuildSource& src, BuildScratch& s, bool farPreview)
{
	_farTerrainPreview = farPreview;
	int code;
	do {
		code = rebuildStep(s, 1e9f, &src);
	} while (code == 0);
	return code != 0;
}

void Chunk::finishWorkerInstall(BuildScratch& s, bool skyLit_, bool builtFarPreview, bool solidCached_, bool solidValue_)
{
	uploadAllLayers(s);
	skyLit = skyLit_;
	// Record the SNAPSHOT's preview flag, not the chunk's current context.
	_builtWithFarTerrainPreview = builtFarPreview;
	// Pack-time solidity computed on the worker (from the snapshot grid)
	// is valid here: installs only happen when _genEdit is unchanged.
	if (solidCached_) {
		solidCached = true;
		solidValue = solidValue_;
	}
	compiled = true;
	meshEvicted = false;
	accountDirtyVisible();
}

void Chunk::rebuild()
{
	BuildScratch s;
	while (!rebuildStep(s, 1e9f)) {
	}
}

void Chunk::uploadAllLayers(BuildScratch& s)
{
#ifdef __3DS__
	const u64 upT0 = svcGetSystemTick();
	int accumBytes = 0;
	for (int l = 0; l < NumLayers; l++)
		accumBytes += (int)(s.accum[l].size() * sizeof(VERTEX));
	if (accumBytes > s_accumPeakBytesWindow)
		s_accumPeakBytesWindow = accumBytes;
#endif
	bool anyRendered = false;
	for (int l = 0; l < NumLayers; l++) {
		if (!s.layerRendered[l] || s.accum[l].empty()) {
			releaseLayerVbo(l);
			empty[l] = true;
			s.accum[l].clear();
			continue;
		}
		if (vboBuffers != NULL && vboBuffers[l] == 0) {
			glGenBuffers2(1, &vboBuffers[l]);
		}
		glBindBuffer2(GL_ARRAY_BUFFER, vboBuffers[l]);
		glBufferData2(GL_ARRAY_BUFFER, (int)(s.accum[l].size() * sizeof(VERTEX)), s.accum[l].data(), GL_STATIC_DRAW);
		renderChunk[l] = RenderChunk(vboBuffers[l], (int)s.accum[l].size());
		renderChunk[l].pos.x = (float)this->x;
		renderChunk[l].pos.y = (float)this->y;
		renderChunk[l].pos.z = (float)this->z;
		empty[l] = false;
		anyRendered = true;
		s.accum[l].clear();
		// Hand oversized buffers back after the swap (peak from a
		// monster section must not stay resident on low-heap worlds).
		if (s.accum[l].capacity() > 32768)
			s.accum[l].shrink_to_fit();
	}
	_empty = !anyRendered;
#ifdef __3DS__
	s_rebuildUploadMsWindow += (float)(svcGetSystemTick() - upT0) * 1000.0f / (float)SYSCLOCK_ARM11;
#endif
}

int Chunk::rebuildStep(BuildScratch& s, float budgetMs, ChunkBuildSource* srcOverride)
{
#ifndef USE_VBO
	(void)s;
	(void)budgetMs;
	rebuildLegacy();
	return 1;
#else
	const int x0 = x;
	const int y0 = y;
	const int z0 = z;
	const int x1 = x + xs;
	const int y1 = y + ys;
	const int z1 = z + zs;
	if (s.owner != this) {
		if (!dirty)
			return 1;
		s.owner = this;
		s.packed = false;
		s.alignedPath = false;
		s.anyFastBlock = false;
		s.gridsBuilt = false;
		s.layer = 0;
		s.idx = 0;
		for (int l = 0; l < NumLayers; l++) {
			s.layerCount[l] = 0;
			s.accum[l].clear();
			s.layerRendered[l] = false;
			// NOTE: empty[]/_empty untouched here -- the old mesh
			// keeps drawing until ALL layers are generated and
			// swapped together at completion (uploadAllLayers).
		}
		s.genEdit = _genEdit;
		s.genDirty = _genDirty;
		if (srcOverride ? srcOverride->usesGlobalTouchedSky() : true)
			LevelChunk::touchedSky = false;
		else
			srcOverride->resetTouchedSky();
		updates++;
#ifdef __3DS__
		s.startTick = svcGetSystemTick();
#endif
	}
	if (!dirty) {
		// Cleaned externally mid-build: abandon partial work (the
		// old VBOs are untouched; accumulators are discarded).
		s.owner = NULL;
		return 1;
	}
	if (s.genEdit != _genEdit) {
		// Real block edit / relocation mid-build: restart from pack
		// (accumulators discarded; old mesh still on screen).
		s.packed = false;
		s.layer = 0;
		s.idx = 0;
		for (int l = 0; l < NumLayers; l++) {
			s.layerCount[l] = 0;
			s.accum[l].clear();
			s.layerRendered[l] = false;
		}
		s.genEdit = _genEdit;
		s.genDirty = _genDirty;
		if (srcOverride ? srcOverride->usesGlobalTouchedSky() : true)
			LevelChunk::touchedSky = false;
		else
			srcOverride->resetTouchedSky();
		updates++;
#ifdef __3DS__
		s.startTick = svcGetSystemTick();
#endif
	}
#ifdef __3DS__
	const u64 stepT0 = svcGetSystemTick();
	const u64 deadline = stepT0 + (u64)(budgetMs * (float)SYSCLOCK_ARM11 / 1000.0f);
#endif

	if (!s.packed) {
#ifdef __3DS__
		const u64 scanT0 = svcGetSystemTick();
#endif
		for (int l = 0; l < NumLayers; l++)
			s.layerCount[l] = 0;
	// Fast-path grids/tables shared by the packing and emission phases below.

	if (xs == 16 && ys == 16 && zs == 16 && (x0 & 15) == 0 && (z0 & 15) == 0 && y0 >= 0 && y0 < 128) {
		LevelChunk* lc = srcOverride ? NULL : level->getChunk(x0 >> 4, z0 >> 4);
		unsigned char* blocks = srcOverride ? (unsigned char*)1 : (lc ? lc->getBlockData() : NULL);
		if (blocks != NULL) {
			if (!srcOverride) {
				// Cache section solidity for the visibility BFS
				// while the tile data is being read here anyway
				// (early-out on first non-solid tile). Worker packs
				// compute the same value from the snapshot grid below
				// (blocks is a sentinel there, never dereferenced).
				bool allSolid = true;
				const int leavesId = ((Tile*)Tile::leaves)->id;
				const int leavesCarriedId = ((Tile*)Tile::leaves_carried)->id;
				for (int lx = 0; lx < 16 && allSolid; lx++)
					for (int lz = 0; lz < 16 && allSolid; lz++) {
						const int base = (lx << 11) | (lz << 7) | y0;
						for (int dy = 0; dy < 16; dy++) {
							const int id = blocks[base + dy];
							if (id == 0 || !Tile::solid[id] || id == leavesId || id == leavesCarriedId) {
								allSolid = false;
								break;
							}
						}
					}
				solidValue = allSolid;
				solidCached = true;
			}
			// Buried-block skip: a full-cube opaque block whose 6 neighbours are
			// also full-cube opaque emits no faces at all (every shouldRenderFace
			// fails), yet tesselateInWorld still pays updateShape + getColor +
			// 6x (shouldRenderFace + getBrightness) for it. Underground chunks are
			// mostly such blocks. Precompute the 18x18x18 tile-id grid (this chunk
			// plus a 1-block halo from the 3x3 neighbouring LevelChunks) and an
			// opaque-cube table, then skip those blocks during packing.
			s.alignedPath = true;
			for (int id = 1; id < 256; id++) {
				Tile* t = Tile::tiles[id];
				s.solidRender[id] = t != NULL && t->isSolidRender();
				// Trapdoor excluded: its singleton bounds start as a full
				// cube (ctor) and only become the thin slab after the
				// first updateShape() call, so the bounds test below
				// would wrongly admit it to the full-cube fast path on
				// first join (rendered as a solid cube until toggled).
				s.fastBlock[id] = t != NULL && t->getRenderShape() == Tile::SHAPE_BLOCK
					&& t != (Tile*)Tile::trapdoor
					&& t->xx0 == 0.0f && t->yy0 == 0.0f && t->zz0 == 0.0f
					&& t->xx1 == 1.0f && t->yy1 == 1.0f && t->zz1 == 1.0f;
				s.opaqueCube[id] = s.fastBlock[id] && s.solidRender[id];
			}
			s.opaqueCube[0] = false;
			s.fastBlock[0] = false;
			s.solidRender[0] = false;
			if (srcOverride) {
				srcOverride->fillGrid(s, x0, y0, z0);
				// Solidity from the snapshot grid (same predicate as the
				// main path above); lands on the temp chunk and is copied
				// to the real chunk by finishWorkerInstall on install.
				bool allSolid = true;
				const int leavesId = ((Tile*)Tile::leaves)->id;
				const int leavesCarriedId = ((Tile*)Tile::leaves_carried)->id;
				for (int lx = 0; lx < 16 && allSolid; lx++)
					for (int lz = 0; lz < 16 && allSolid; lz++)
						for (int ly = 0; ly < 16; ly++) {
							const int id = s.grid[(((lx + 1) * 18) + (ly + 1)) * 18 + (lz + 1)];
							if (id == 0 || !Tile::solid[id] || id == leavesId || id == leavesCarriedId) {
								allSolid = false;
								break;
							}
						}
				solidValue = allSolid;
				solidCached = true;
			} else {
				for (int dx = -1; dx <= 1; dx++)
					for (int dz = -1; dz <= 1; dz++)
						s.neighChunks[dx + 1][dz + 1] = level->getChunk((x0 >> 4) + dx, (z0 >> 4) + dz);
				unsigned char* neighBlocks[3][3];
				for (int i = 0; i < 3; i++)
					for (int j = 0; j < 3; j++)
						neighBlocks[i][j] = s.neighChunks[i][j] ? s.neighChunks[i][j]->getBlockData() : NULL;
				for (int gx = 0; gx < 18; gx++) {
					const int wx = x0 - 1 + gx;
					const int ncx = (wx >> 4) - (x0 >> 4) + 1;
					const int lx = wx & 15;
					for (int gz = 0; gz < 18; gz++) {
						const int wz = z0 - 1 + gz;
						const int ncz = (wz >> 4) - (z0 >> 4) + 1;
						unsigned char* nb = (ncx >= 0 && ncx < 3 && ncz >= 0 && ncz < 3) ? neighBlocks[ncx][ncz] : NULL;
						const int lz = wz & 15;
						if (nb == NULL) {
							for (int gy = 0; gy < 18; gy++)
								s.grid[((gx * 18) + gy) * 18 + gz] = 0;
						} else {
							const int nbase = (lx << 11) | (lz << 7);
							for (int gy = 0; gy < 18; gy++) {
								const int wy = y0 - 1 + gy;
								s.grid[((gx * 18) + gy) * 18 + gz] = (wy >= 0 && wy < 128) ? nb[nbase + wy] : (uint8_t)0;
							}
						}
					}
				}
			}
			for (int lx = 0; lx < 16; lx++) {
				for (int lz = 0; lz < 16; lz++) {
					for (int ly = 0; ly < 16; ly++) {
						int tileId = s.grid[(((lx + 1) * 18) + (ly + 1)) * 18 + (lz + 1)];
						if (tileId == 0) continue;
						Tile* tile = Tile::tiles[tileId];
						if (tile == NULL) continue;
						if (_farTerrainPreview && shouldSkipForFarTerrainPreview(level, srcOverride, tile, x0 + lx, y0 + ly, z0 + lz)) continue;
						if (MCPE_BURIED_SKIP && s.opaqueCube[tileId]) {
							const int gx = lx + 1, gy = ly + 1, gz = lz + 1;
							if (s.opaqueCube[s.grid[(((gx - 1) * 18) + gy) * 18 + gz]]
								&& s.opaqueCube[s.grid[(((gx + 1) * 18) + gy) * 18 + gz]]
								&& s.opaqueCube[s.grid[((gx * 18) + (gy - 1)) * 18 + gz]]
								&& s.opaqueCube[s.grid[((gx * 18) + (gy + 1)) * 18 + gz]]
								&& s.opaqueCube[s.grid[((gx * 18) + gy) * 18 + (gz - 1)]]
								&& s.opaqueCube[s.grid[((gx * 18) + gy) * 18 + (gz + 1)]])
								continue;
						}
						if (s.fastBlock[tileId]) s.anyFastBlock = true;
						int rl = tile->getRenderLayer();
						if ((unsigned)rl >= (unsigned)NumLayers) continue;
						int n = s.layerCount[rl];
						if (n >= 4096) continue;
						s.packedList[rl][n] = (uint16_t)((lx << 8) | (ly << 4) | lz);
						s.tilePtr[rl][n] = tile;
						s.layerCount[rl] = n + 1;
					}
				}
			}
		}
	} else {
		for (int xx = x0; xx < x1; xx++) {
			int lx = xx - x0;
			int xLocal = xx & 15;
			for (int zz = z0; zz < z1; zz++) {
				LevelChunk* lc = NULL;
				unsigned char* blocks = NULL;
				if (!srcOverride) {
					lc = level->getChunk(xx >> 4, zz >> 4);
					if (lc == NULL) continue;
					blocks = lc->getBlockData();
					if (blocks == NULL) continue;
				}

				int lz = zz - z0;
				int base = (xLocal << 11) | ((zz & 15) << 7) | y0;
				for (int yy = y0; yy < y1; yy++) {
					int tileId = srcOverride ? srcOverride->tileAt(xx, yy, zz) : (blocks[base + (yy - y0)] & 0xff);
					if (tileId == 0) continue;
					Tile* tile = Tile::tiles[tileId];
					if (tile == NULL) continue;
					if (_farTerrainPreview && shouldSkipForFarTerrainPreview(level, srcOverride, tile, xx, yy, zz)) continue;
					int rl = tile->getRenderLayer();
					if ((unsigned)rl >= (unsigned)NumLayers) continue;
					int n = s.layerCount[rl];
					if (n >= 4096) continue;
					s.packedList[rl][n] = (uint16_t)((lx << 8) | ((yy - y0) << 4) | lz);
					s.tilePtr[rl][n] = tile;
					s.layerCount[rl] = n + 1;
				}
			}
		}
	}

	s.gridsBuilt = MCPE_FAST_FACES && s.alignedPath && s.anyFastBlock && !Minecraft::useAmbientOcclusion;
#ifdef __3DS__
		if (!srcOverride) {
			const float packMs = (float)(svcGetSystemTick() - scanT0) * 1000.0f / (float)SYSCLOCK_ARM11;
			s_rebuildScanMsWindow += packMs;
			if (packMs > s_packMaxMsWindow)
				s_packMaxMsWindow = packMs;
		}
#endif
		s.packed = true;
		s.layer = 0;
		s.idx = 0;
		for (int l = 0; l < NumLayers; l++) {
			// Cap the pre-size: overshoot is only a reallocation risk
			// on low-heap devices (My World ~3.3MB free); vectors grow
			// on demand beyond this during takeBatch appends.
			int want = s.layerCount[l] * 12 + 1024;
			if (want > 8192)
				want = 8192;
			s.accum[l].reserve(want);
		}
	}

	// Source selection: production path constructs the same Region as
	// before (inside MainBuildSource, lazily cached blocks unused there);
	// worker/hash pass an overriding source (snapshot or main capture).
	std::unique_ptr<MainBuildSource> mainSrcHolder;
	if (!srcOverride)
		mainSrcHolder.reset(new MainBuildSource(level, x0, y0, z0, xs, ys, zs));
	ChunkBuildSource& src = srcOverride ? *srcOverride : *mainSrcHolder;
	LevelSource& region = *src.levelSource();
	TileRenderer tileRenderer(&region);
	Tesselator& t = MCPE_TESSELLATOR();

	auto fastEmitBlock = [&](Tile* tt, int wx, int wy, int wz) -> bool {
		const int col = tt->getColor(&region, wx, wy, wz);
		float r = ((col >> 16) & 0xff) / 255.0f;
		float g = ((col >> 8) & 0xff) / 255.0f;
		float b = ((col) & 0xff) / 255.0f;
		float r11 = r, g11 = g, b11 = b;
		if (tt == (Tile*)Tile::grass) {
			r = g = b = 1.0f;
		}
		const float r10 = 0.5f * r, r2 = 0.8f * r, r3 = 0.6f * r;
		const float g10 = 0.5f * g, g2 = 0.8f * g, g3 = 0.6f * g;
		const float b10 = 0.5f * b, b2 = 0.8f * b, b3 = 0.6f * b;
		const float xf = (float)wx, yf = (float)wy, zf = (float)wz;
		const int gx = wx - x0 + 1, gy = wy - y0 + 1, gz = wz - z0 + 1;
		const int data = region.getData(wx, wy, wz);
		auto faceVisible = [&](int face, int nid) -> bool {
			switch (face) {
				case 0: if (wy == 0) return false; break;
				case 1: if (nid == Tile::topSnow->id) return false; break;
				case 2: if (wz == 0) return false; break;
				case 3: if (wz == 255) return false; break;
				case 4: if (wx == 0) return false; break;
				case 5: if (wx == 255) return false; break;
			}
			if (nid == 0) return true;
			return !s.solidRender[nid];
		};
		bool changed = false;
		{
			const int nid = s.grid[((gx * 18) + (gy - 1)) * 18 + gz];
			if (faceVisible(0, nid)) {
				const float br = region.getBrightness(wx, wy - 1, wz);
				t.color(r10 * br, g10 * br, b10 * br);
				tileRenderer.renderFaceDown(tt, xf, yf, zf, tt->getTexture(0, data));
				changed = true;
			}
		}
		{
			const int nid = s.grid[((gx * 18) + (gy + 1)) * 18 + gz];
			if (faceVisible(1, nid)) {
				const float br = region.getBrightness(wx, wy + 1, wz);
				t.color(r11 * br, g11 * br, b11 * br);
				tileRenderer.renderFaceUp(tt, xf, yf, zf, tt->getTexture(1, data));
				changed = true;
			}
		}
		{
			const int nid = s.grid[((gx * 18) + gy) * 18 + (gz - 1)];
			if (faceVisible(2, nid)) {
				const float br = region.getBrightness(wx, wy, wz - 1);
				t.color(r2 * br, g2 * br, b2 * br);
				tileRenderer.renderNorth(tt, xf, yf, zf, tt->getTexture(2, data));
				changed = true;
			}
		}
		{
			const int nid = s.grid[((gx * 18) + gy) * 18 + (gz + 1)];
			if (faceVisible(3, nid)) {
				const float br = region.getBrightness(wx, wy, wz + 1);
				t.color(r2 * br, g2 * br, b2 * br);
				tileRenderer.renderSouth(tt, xf, yf, zf, tt->getTexture(3, data));
				changed = true;
			}
		}
		{
			const int nid = s.grid[(((gx - 1) * 18) + gy) * 18 + gz];
			if (faceVisible(4, nid)) {
				const float br = region.getBrightness(wx - 1, wy, wz);
				t.color(r3 * br, g3 * br, b3 * br);
				tileRenderer.renderWest(tt, xf, yf, zf, tt->getTexture(4, data));
				changed = true;
			}
		}
		{
			const int nid = s.grid[(((gx + 1) * 18) + gy) * 18 + gz];
			if (faceVisible(5, nid)) {
				const float br = region.getBrightness(wx + 1, wy, wz);
				t.color(r3 * br, g3 * br, b3 * br);
				tileRenderer.renderEast(tt, xf, yf, zf, tt->getTexture(5, data));
				changed = true;
			}
		}
		return changed;
	};

	while (s.layer < NumLayers) {
		const int l = s.layer;
		const int n = s.layerCount[l];
		if (n <= 0) {
			// Swap-time handles release/empty for this layer.
			s.layer++;
			s.idx = 0;
			continue;
		}
		const u64 emitT0 = svcGetSystemTick();
		t.begin();
		t.offset((float)(-this->x), (float)(-this->y), (float)(-this->z));
		bool sliceRendered = false;
		while (s.idx < n) {
			uint16_t p = s.packedList[l][s.idx];
			int lx = (p >> 8) & 0xF;
			int ly = (p >> 4) & 0xF;
			int lz = p & 0xF;
			Tile* tile = s.tilePtr[l][s.idx];
			if (s.gridsBuilt && s.fastBlock[tile->id])
				sliceRendered |= fastEmitBlock(tile, x0 + lx, y0 + ly, z0 + lz);
			else
				sliceRendered |= tileRenderer.tesselateInWorld(tile, x0 + lx, y0 + ly, z0 + lz);
			s.idx++;
			if ((s.idx & 31) == 0 && svcGetSystemTick() > deadline)
				break;
		}
		t.takeBatch(s.accum[l]);
		// Restore offset (legacy path does this after end()): takeBatch
		// does not reset it, and a leaked (-x,-y,-z) chunk offset shifts
		// every later vertex batch that assumes offset 0 — hand, HUD
		// crosshair/hearts — toward the top-left until some other path
		// happens to reset it (2DS report: crosshair jump indoors).
		t.offset(0, 0, 0);
		s.layerRendered[l] |= sliceRendered;
		if (!srcOverride) s_rebuildEmitMsWindow += (float)(svcGetSystemTick() - emitT0) * 1000.0f / (float)SYSCLOCK_ARM11;
#ifdef MCPE_TEST_LIGHT_MIDBUILD
		{
			static bool s_lightDone = false;
			if (!s_lightDone && s.idx > 0 && s.idx < n) {
				s_lightDone = true;
				setDirty(); // light-only: genDirty bumps, genEdit does not
#ifdef MCPE_DEBUG_LOGS
				FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
				if (f) { fprintf(f, "MIDBUILD_LIGHT chunk=%d,%d\n", x, z); fclose(f); }
#endif
			}
		}
#endif
#ifdef MCPE_TEST_MIDBUILD_EDIT
		{
			static bool s_midDone = false;
			if (!s_midDone && s.idx > 0 && s.idx < n) {
				s_midDone = true;
				level->setTile(x + 8, y + 8, z + 8, 0);
				noteEdit();
#ifdef MCPE_DEBUG_LOGS
				FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
				if (f) { fprintf(f, "MIDBUILD_EDIT chunk=%d,%d\n", x, z); fclose(f); }
#endif
			}
		}
#endif
		if (s.idx < n)
			return 0; // resumable: continue next step
		s.layer++;
		s.idx = 0;
	}
	if (s.genEdit != _genEdit)
		return 0; // edited during final slices: restart next step, no upload
	// All layers generated: swap every layer's mesh in one step
	// (old VBOs/empty flags were untouched until now). Worker/hash
	// capture builds (srcOverride) keep accum for the caller instead.
	if (!srcOverride)
		uploadAllLayers(s);
#ifdef __3DS__
	if (!srcOverride) {
		s_rebuildMsWindow += (float)(svcGetSystemTick() - s.startTick) * 1000.0f / (float)SYSCLOCK_ARM11;
		s_rebuildCountWindow++;
	}
#endif
	// Same completion flags as the legacy monolithic path.
	skyLit = src.usesGlobalTouchedSky() ? LevelChunk::touchedSky : src.snapshotTouchedSky();
	_builtWithFarTerrainPreview = _farTerrainPreview;
	compiled = true;
	meshEvicted = false;
	s.owner = NULL;
	// Light-only changes during the build: mesh is current enough to
	// show, but leave the chunk dirty for one more pass.
	return s.genDirty != _genDirty ? 2 : 1;
#endif
}


// Legacy monolithic rebuild: ONLY the non-VBO fallback (rebuildStep
// delegates here when USE_VBO is undefined). On 3DS the resumable
// rebuildStep above is the single mesh generator (identical vertex
// output by construction: same pack order, same emission, slices
// concatenated in order, one upload per layer at completion).
#ifndef USE_VBO
void Chunk::rebuildLegacy()
{
	if (!dirty) return;
	//if (!visible) return;
	updates++;
#ifdef __3DS__
	const u64 _rebuildT0 = svcGetSystemTick();
#endif

	int x0 = x;
	int y0 = y;
	int z0 = z;
	int x1 = x + xs;
	int y1 = y + ys;
	int z1 = z + zs;
	for (int l = 0; l < NumLayers; l++) {
		empty[l] = true;
	}
    _empty = true;

	LevelChunk::touchedSky = false;

	int r = 1;
	Region region(level, x0 - r, y0 - r, z0 - r, x1 + r, y1 + r, z1 + r);
	TileRenderer tileRenderer(&region);

#ifdef __3DS__
	static uint16_t s_packed[NumLayers][4096];
	static Tile*    s_tilePtr[NumLayers][4096];
	int             layerCount[NumLayers] = {0, 0, 0};
	// Fast-path grids/tables shared by the packing and emission phases below.
	static uint8_t s_grid[18 * 18 * 18];
	static bool    s_opaqueCube[256];
	static bool    s_fastBlock[256];
	static bool    s_solidRender[256];
	LevelChunk*    s_neighChunks[3][3] = {};
	bool           s_alignedPath = false;
	bool           s_anyFastBlock = false;
	bool           s_gridsBuilt = false;

	if (xs == 16 && ys == 16 && zs == 16 && (x0 & 15) == 0 && (z0 & 15) == 0 && y0 >= 0 && y0 < 128) {
		LevelChunk* lc = level->getChunk(x0 >> 4, z0 >> 4);
		unsigned char* blocks = lc ? lc->getBlockData() : NULL;
		if (blocks != NULL) {
			{
				// Cache section solidity for the visibility BFS
				// while the tile data is being read here anyway
				// (early-out on first non-solid tile).
				bool allSolid = true;
				const int leavesId = ((Tile*)Tile::leaves)->id;
				const int leavesCarriedId = ((Tile*)Tile::leaves_carried)->id;
				for (int lx = 0; lx < 16 && allSolid; lx++)
					for (int lz = 0; lz < 16 && allSolid; lz++) {
						const int base = (lx << 11) | (lz << 7) | y0;
						for (int dy = 0; dy < 16; dy++) {
							const int id = blocks[base + dy];
							if (id == 0 || !Tile::solid[id] || id == leavesId || id == leavesCarriedId) {
								allSolid = false;
								break;
							}
						}
					}
				solidValue = allSolid;
				solidCached = true;
			}
			// Buried-block skip: a full-cube opaque block whose 6 neighbours are
			// also full-cube opaque emits no faces at all (every shouldRenderFace
			// fails), yet tesselateInWorld still pays updateShape + getColor +
			// 6x (shouldRenderFace + getBrightness) for it. Underground chunks are
			// mostly such blocks. Precompute the 18x18x18 tile-id grid (this chunk
			// plus a 1-block halo from the 3x3 neighbouring LevelChunks) and an
			// opaque-cube table, then skip those blocks during packing.
			s_alignedPath = true;
			for (int id = 1; id < 256; id++) {
				Tile* t = Tile::tiles[id];
				s_solidRender[id] = t != NULL && t->isSolidRender();
				// Trapdoor excluded (see aligned-path site above).
				s_fastBlock[id] = t != NULL && t->getRenderShape() == Tile::SHAPE_BLOCK
					&& t != (Tile*)Tile::trapdoor
					&& t->xx0 == 0.0f && t->yy0 == 0.0f && t->zz0 == 0.0f
					&& t->xx1 == 1.0f && t->yy1 == 1.0f && t->zz1 == 1.0f;
				s_opaqueCube[id] = s_fastBlock[id] && s_solidRender[id];
			}
			s_opaqueCube[0] = false;
			s_fastBlock[0] = false;
			s_solidRender[0] = false;
			{
				for (int dx = -1; dx <= 1; dx++)
					for (int dz = -1; dz <= 1; dz++)
						s_neighChunks[dx + 1][dz + 1] = level->getChunk((x0 >> 4) + dx, (z0 >> 4) + dz);
				unsigned char* neighBlocks[3][3];
				for (int i = 0; i < 3; i++)
					for (int j = 0; j < 3; j++)
						neighBlocks[i][j] = s_neighChunks[i][j] ? s_neighChunks[i][j]->getBlockData() : NULL;
				for (int gx = 0; gx < 18; gx++) {
					const int wx = x0 - 1 + gx;
					const int ncx = (wx >> 4) - (x0 >> 4) + 1;
					const int lx = wx & 15;
					for (int gz = 0; gz < 18; gz++) {
						const int wz = z0 - 1 + gz;
						const int ncz = (wz >> 4) - (z0 >> 4) + 1;
						unsigned char* nb = (ncx >= 0 && ncx < 3 && ncz >= 0 && ncz < 3) ? neighBlocks[ncx][ncz] : NULL;
						const int lz = wz & 15;
						if (nb == NULL) {
							for (int gy = 0; gy < 18; gy++)
								s_grid[((gx * 18) + gy) * 18 + gz] = 0;
						} else {
							const int nbase = (lx << 11) | (lz << 7);
							for (int gy = 0; gy < 18; gy++) {
								const int wy = y0 - 1 + gy;
								s_grid[((gx * 18) + gy) * 18 + gz] = (wy >= 0 && wy < 128) ? nb[nbase + wy] : (uint8_t)0;
							}
						}
					}
				}
			}
			for (int lx = 0; lx < 16; lx++) {
				for (int lz = 0; lz < 16; lz++) {
					int base = (lx << 11) | (lz << 7) | y0;
					const uint32_t* w = (const uint32_t*)(blocks + base);
					if ((w[0] | w[1] | w[2] | w[3]) == 0) continue;
					for (int ly = 0; ly < 16; ly++) {
						int tileId = blocks[base + ly] & 0xff;
						if (tileId == 0) continue;
						Tile* tile = Tile::tiles[tileId];
						if (tile == NULL) continue;
						if (_farTerrainPreview && shouldSkipForFarTerrainPreview(level, NULL, tile, x0 + lx, y0 + ly, z0 + lz)) continue;
						if (MCPE_BURIED_SKIP && s_opaqueCube[tileId]) {
							const int gx = lx + 1, gy = ly + 1, gz = lz + 1;
							if (s_opaqueCube[s_grid[(((gx - 1) * 18) + gy) * 18 + gz]]
								&& s_opaqueCube[s_grid[(((gx + 1) * 18) + gy) * 18 + gz]]
								&& s_opaqueCube[s_grid[((gx * 18) + (gy - 1)) * 18 + gz]]
								&& s_opaqueCube[s_grid[((gx * 18) + (gy + 1)) * 18 + gz]]
								&& s_opaqueCube[s_grid[((gx * 18) + gy) * 18 + (gz - 1)]]
								&& s_opaqueCube[s_grid[((gx * 18) + gy) * 18 + (gz + 1)]])
								continue;
						}
						if (s_fastBlock[tileId]) s_anyFastBlock = true;
						int rl = tile->getRenderLayer();
						if ((unsigned)rl >= (unsigned)NumLayers) continue;
						int n = layerCount[rl];
						if (n >= 4096) continue;
						s_packed[rl][n] = (uint16_t)((lx << 8) | (ly << 4) | lz);
						s_tilePtr[rl][n] = tile;
						layerCount[rl] = n + 1;
					}
				}
			}
		}
	} else {
		for (int xx = x0; xx < x1; xx++) {
			int lx = xx - x0;
			int xLocal = xx & 15;
			for (int zz = z0; zz < z1; zz++) {
				LevelChunk* lc = level->getChunk(xx >> 4, zz >> 4);
				if (lc == NULL) continue;
				unsigned char* blocks = lc->getBlockData();
				if (blocks == NULL) continue;

				int lz = zz - z0;
				int base = (xLocal << 11) | ((zz & 15) << 7) | y0;
				for (int yy = y0; yy < y1; yy++) {
					int tileId = blocks[base + (yy - y0)] & 0xff;
					if (tileId == 0) continue;
					Tile* tile = Tile::tiles[tileId];
					if (tile == NULL) continue;
					if (_farTerrainPreview && shouldSkipForFarTerrainPreview(level, NULL, tile, xx, yy, zz)) continue;
					int rl = tile->getRenderLayer();
					if ((unsigned)rl >= (unsigned)NumLayers) continue;
					int n = layerCount[rl];
					if (n >= 4096) continue;
					s_packed[rl][n] = (uint16_t)((lx << 8) | ((yy - y0) << 4) | lz);
					s_tilePtr[rl][n] = tile;
					layerCount[rl] = n + 1;
				}
			}
		}
	}

#ifdef __3DS__
	s_rebuildScanMsWindow += (float)(svcGetSystemTick() - _rebuildT0) * 1000.0f / (float)SYSCLOCK_ARM11;
#endif
	// Fast emission uses the tile grid (already built for the buried skip)
	// plus on-demand Region lookups (brightness results are cached in the
	// Region; block data is fetched once per block instead of once per face).
	// Building full 18^3 data/brightness grids up front measured SLOWER than
	// it saved, so we deliberately do not build them.
	s_gridsBuilt = MCPE_FAST_FACES && s_alignedPath && s_anyFastBlock && !Minecraft::useAmbientOcclusion;

	// Fast full-cube face emission: replicates TileRenderer::tesselateBlockInWorld
	// (non-AO) output exactly -- same colour arithmetic (including the grass
	// up-face quirk), same shouldRenderFace rules (world-edge specials and the
	// topSnow up-face suppression) -- but reads tile/data/brightness from the
	// precomputed grids instead of per-face LevelSource virtual calls.
	auto fastEmitBlock = [&](Tile* tt, int wx, int wy, int wz) -> bool {
		const int col = tt->getColor(&region, wx, wy, wz);
		float r = ((col >> 16) & 0xff) / 255.0f;
		float g = ((col >> 8) & 0xff) / 255.0f;
		float b = ((col) & 0xff) / 255.0f;
		float r11 = r, g11 = g, b11 = b;
		if (tt == (Tile*)Tile::grass) {
			r = g = b = 1.0f;
		}
		const float r10 = 0.5f * r, r2 = 0.8f * r, r3 = 0.6f * r;
		const float g10 = 0.5f * g, g2 = 0.8f * g, g3 = 0.6f * g;
		const float b10 = 0.5f * b, b2 = 0.8f * b, b3 = 0.6f * b;
		const float xf = (float)wx, yf = (float)wy, zf = (float)wz;
		const int gx = wx - x0 + 1, gy = wy - y0 + 1, gz = wz - z0 + 1;
		const int data = region.getData(wx, wy, wz);
		auto faceVisible = [&](int face, int nid) -> bool {
			switch (face) {
				case 0: if (wy == 0) return false; break;
				case 1: if (nid == Tile::topSnow->id) return false; break;
				case 2: if (wz == 0) return false; break;
				case 3: if (wz == 255) return false; break;
				case 4: if (wx == 0) return false; break;
				case 5: if (wx == 255) return false; break;
			}
			if (nid == 0) return true;
			return !s_solidRender[nid];
		};
		bool changed = false;
		{
			const int nid = s_grid[((gx * 18) + (gy - 1)) * 18 + gz];
			if (faceVisible(0, nid)) {
				const float br = region.getBrightness(wx, wy - 1, wz);
				t.color(r10 * br, g10 * br, b10 * br);
				tileRenderer.renderFaceDown(tt, xf, yf, zf, tt->getTexture(0, data));
				changed = true;
			}
		}
		{
			const int nid = s_grid[((gx * 18) + (gy + 1)) * 18 + gz];
			if (faceVisible(1, nid)) {
				const float br = region.getBrightness(wx, wy + 1, wz);
				t.color(r11 * br, g11 * br, b11 * br);
				tileRenderer.renderFaceUp(tt, xf, yf, zf, tt->getTexture(1, data));
				changed = true;
			}
		}
		{
			const int nid = s_grid[((gx * 18) + gy) * 18 + (gz - 1)];
			if (faceVisible(2, nid)) {
				const float br = region.getBrightness(wx, wy, wz - 1);
				t.color(r2 * br, g2 * br, b2 * br);
				tileRenderer.renderNorth(tt, xf, yf, zf, tt->getTexture(2, data));
				changed = true;
			}
		}
		{
			const int nid = s_grid[((gx * 18) + gy) * 18 + (gz + 1)];
			if (faceVisible(3, nid)) {
				const float br = region.getBrightness(wx, wy, wz + 1);
				t.color(r2 * br, g2 * br, b2 * br);
				tileRenderer.renderSouth(tt, xf, yf, zf, tt->getTexture(3, data));
				changed = true;
			}
		}
		{
			const int nid = s_grid[(((gx - 1) * 18) + gy) * 18 + gz];
			if (faceVisible(4, nid)) {
				const float br = region.getBrightness(wx - 1, wy, wz);
				t.color(r3 * br, g3 * br, b3 * br);
				tileRenderer.renderWest(tt, xf, yf, zf, tt->getTexture(4, data));
				changed = true;
			}
		}
		{
			const int nid = s_grid[(((gx + 1) * 18) + gy) * 18 + gz];
			if (faceVisible(5, nid)) {
				const float br = region.getBrightness(wx + 1, wy, wz);
				t.color(r3 * br, g3 * br, b3 * br);
				tileRenderer.renderEast(tt, xf, yf, zf, tt->getTexture(5, data));
				changed = true;
			}
		}
		return changed;
	};

	for (int l = 0; l < NumLayers; l++) {
		int n = layerCount[l];
		if (n <= 0) {
			releaseLayerVbo(l);
			continue;
		}
		bool rendered = false;
		bool started = false;
#ifdef __3DS__
		const u64 _emitT0 = svcGetSystemTick();
#endif

		for (int i = 0; i < n; i++) {
			if (!started) {
				started = true;
#ifndef USE_VBO
				glNewList(lists + l, GL_COMPILE);
				glPushMatrix2();
				translateToPos();
				float ss = 1.000001f;
				glTranslatef2(-zs / 2.0f, -ys / 2.0f, -zs / 2.0f);
				glScalef2(ss, ss, ss);
				glTranslatef2(zs / 2.0f, ys / 2.0f, zs / 2.0f);
#endif
				t.begin();
				t.offset((float)(-this->x), (float)(-this->y), (float)(-this->z));
			}
			uint16_t p = s_packed[l][i];
			int lx = (p >> 8) & 0xF;
			int ly = (p >> 4) & 0xF;
			int lz = p & 0xF;
			Tile* tile = s_tilePtr[l][i];
			if (s_gridsBuilt && s_fastBlock[tile->id])
				rendered |= fastEmitBlock(tile, x0 + lx, y0 + ly, z0 + lz);
			else
				rendered |= tileRenderer.tesselateInWorld(tile, x0 + lx, y0 + ly, z0 + lz);
		}

		if (started) {
#ifdef USE_VBO
#ifdef __3DS__
			if (vboBuffers != NULL && vboBuffers[l] == 0) {
				glGenBuffers2(1, &vboBuffers[l]);
			}
#endif
#ifdef __3DS__
			const u64 _upT0 = svcGetSystemTick();
#endif
			renderChunk[l] = t.end(true, vboBuffers[l]);
			renderChunk[l].pos.x = (float)this->x;
			renderChunk[l].pos.y = (float)this->y;
			renderChunk[l].pos.z = (float)this->z;
#ifdef __3DS__
			s_rebuildEmitMsWindow += (float)(_upT0 - _emitT0) * 1000.0f / (float)SYSCLOCK_ARM11;
			s_rebuildUploadMsWindow += (float)(svcGetSystemTick() - _upT0) * 1000.0f / (float)SYSCLOCK_ARM11;
#endif
#else
			t.end(false, -1);
			glPopMatrix2();
			glEndList();
#endif
			t.offset(0, 0, 0);
		}
		if (rendered) {
			empty[l] = false;
			_empty = false;
		} else {
			releaseLayerVbo(l);
		}
	}
#else
    bool doRenderLayer[NumLayers] = {true, false, false};
	for (int l = 0; l < NumLayers; l++) {
        if (!doRenderLayer[l]) continue;
		bool renderNextLayer = false;
		bool rendered = false;

		bool started = false;
        int cindex = -1;

		for (int y = y0; y < y1; y++) {
			for (int z = z0; z < z1; z++) {
				for (int x = x0; x < x1; x++) {
                    ++cindex;
					int tileId = region.getTile(x, y, z);
					if (tileId > 0) {
						if (!started) {
							started = true;

#ifndef USE_VBO
							glNewList(lists + l, GL_COMPILE);
							glPushMatrix2();
							translateToPos();
							float ss = 1.000001f;
							glTranslatef2(-zs / 2.0f, -ys / 2.0f, -zs / 2.0f);
							glScalef2(ss, ss, ss);
							glTranslatef2(zs / 2.0f, ys / 2.0f, zs / 2.0f);
#endif
							t.begin();
							t.offset((float)(-this->x), (float)(-this->y), (float)(-this->z));
						}

						Tile* tile = Tile::tiles[tileId];
						int renderLayer = tile->getRenderLayer();

						if (renderLayer > l) {
							renderNextLayer = true;
                            doRenderLayer[renderLayer] = true;
						} else if (renderLayer == l) {
							rendered |= tileRenderer.tesselateInWorld(tile, x, y, z);
						}
					}
				}
			}
		}

		if (started) {

#ifdef USE_VBO
			renderChunk[l] = t.end(true, vboBuffers[l]);
			renderChunk[l].pos.x = (float)this->x;
			renderChunk[l].pos.y = (float)this->y;
			renderChunk[l].pos.z = (float)this->z;
#else
			t.end(false, -1);
			glPopMatrix2();
			glEndList();
#endif
			t.offset(0, 0, 0);
		} else {
			rendered = false;
		}
		if (rendered) {
            empty[l] = false;
            _empty = false;
        }
		if (!renderNextLayer) break;
	}
#endif

	skyLit = LevelChunk::touchedSky;
	_builtWithFarTerrainPreview = _farTerrainPreview;
	compiled = true;
#ifdef __3DS__
	{
		const u64 _dt = svcGetSystemTick() - _rebuildT0;
		s_rebuildMsWindow += (float)_dt * 1000.0f / (float)SYSCLOCK_ARM11;
		s_rebuildCountWindow++;
	}
	meshEvicted = false;
#endif
	return;
}
#endif // USE_VBO (rebuildLegacy fallback above)

float Chunk::distanceToSqr( const Entity* player ) const
{
	float xd = (float) (player->x - xm);
	float yd = (float) (player->y - ym);
	float zd = (float) (player->z - zm);
	return xd * xd + yd * yd + zd * zd;
}

float Chunk::squishedDistanceToSqr( const Entity* player ) const
{
	float xd = (float) (player->x - xm);
	float yd = (float) (player->y - ym) * 2;
	float zd = (float) (player->z - zm);
	return xd * xd + yd * yd + zd * zd;
}

void Chunk::releaseLayerVbo(int layer)
{
#ifdef USE_VBO
	if (vboBuffers != NULL && vboBuffers[layer] != 0) {
		glDeleteBuffers(1, &vboBuffers[layer]);
#ifdef __3DS__
		vboBuffers[layer] = 0;
#else
		glGenBuffers2(1, &vboBuffers[layer]);
#endif
	}
	renderChunk[layer].vertexCount = 0;
	renderChunk[layer].vboId = -1;
#else
	(void)layer;
#endif
}

void Chunk::reset()
{
	// Relocation/reuse invalidates any in-progress resumable build
	// (generation bump makes rebuildStep restart from a fresh pack).
	_genEdit++;
	for (int i = 0; i < NumLayers; i++) {
		empty[i] = true;
#ifdef __3DS__
		releaseLayerVbo(i);
#endif
	}
	visible = false;
	compiled = false;
	_builtWithFarTerrainPreview = false;
	sectionVisible = true;
	solidCached = false;
    _empty = true;
}

int Chunk::getList( int layer )
{
	if (!visible) return -1;
	if (!empty[layer]) return lists + layer;
	return -1;
}

RenderChunk& Chunk::getRenderChunk( int layer )
{
	return renderChunk[layer];
}

int Chunk::getAllLists( int displayLists[], int p, int layer )
{
	if (!visible) return p;
	if (!empty[layer]) displayLists[p++] = (lists + layer);
	return p;
}

void Chunk::cull( Culler* culler )
{
	visible = culler->isVisible(bb);
}

void Chunk::renderBB()
{
	//glCallList(lists + 2);
}

bool Chunk::isEmpty()
{
	return compiled && _empty;//empty[0] && empty[1] && empty[2];
//	if (!compiled) return false;
//	return empty[0] && empty[1];
}

void Chunk::setDirty()
{
	if (!dirty) {
#ifdef __3DS__
		_dirtySinceTick = svcGetSystemTick();
#endif
	}
	dirty = true;
	solidCached = false;
	_genDirty++;
}

void Chunk::accountDirtyVisible()
{
#ifdef __3DS__
	if (!_dirtySinceTick)
		return;
	const float ms = (float)(svcGetSystemTick() - _dirtySinceTick) * 1000.0f / (float)SYSCLOCK_ARM11;
	s_dirtyVisSumMs += ms;
	if (ms > s_dirtyVisMaxMs)
		s_dirtyVisMaxMs = ms;
	s_dirtyVisCount++;
	_dirtySinceTick = 0;
#endif
}

// A section is "solid" when every block is a full opaque cube: no face of
// it can be seen from outside, and visibility does not propagate through
// it. Leaves/glass/water/air are non-solid (conservative). Cached until
// the section is dirtied again.
bool Chunk::computeSolid()
{
	if (solidCached)
		return solidValue;
	bool allSolid = true;
	// Direct local tile reads (one chunk lookup instead of one
	// global getTile per tile); early-out on first non-solid.
	LevelChunk* lc = (level && xs == 16 && ys == 16 && zs == 16 && y >= 0 && y + ys <= 128)
		? level->getChunk(x >> 4, z >> 4) : NULL;
	unsigned char* blocks = lc ? lc->getBlockData() : NULL;
	if (blocks != NULL) {
		const int leavesId = ((Tile*)Tile::leaves)->id;
		const int leavesCarriedId = ((Tile*)Tile::leaves_carried)->id;
		for (int dy = 0; dy < ys && allSolid; dy++) {
			for (int dz = 0; dz < zs && allSolid; dz++) {
				const int base = (dz << 7) | (y + dy);
				for (int dx = 0; dx < xs; dx++) {
					const int id = blocks[(dx << 11) | base];
					if (id == 0 || !Tile::solid[id] || id == leavesId || id == leavesCarriedId) {
						allSolid = false;
						break;
					}
				}
			}
		}
	} else {
		for (int dy = 0; dy < ys && allSolid; dy++) {
			for (int dz = 0; dz < zs && allSolid; dz++) {
				for (int dx = 0; dx < xs; dx++) {
					const int id = level->getTile(x + dx, y + dy, z + dz);
					if (id == 0 || !Tile::solid[id]
						|| Tile::tiles[id] == (Tile*)Tile::leaves
						|| Tile::tiles[id] == (Tile*)Tile::leaves_carried) {
						allSolid = false;
						break;
					}
				}
			}
		}
	}
	solidValue = allSolid;
	solidCached = true;
	return allSolid;
}

void Chunk::setClean()
{
	dirty = false;
}

bool Chunk::isDirty()
{
	return dirty;
}

void Chunk::resetUpdates()
{
	updates = 0;
	//swRebuild.reset();
}
