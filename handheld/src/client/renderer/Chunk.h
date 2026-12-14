#ifndef NET_MINECRAFT_CLIENT_RENDERER__Chunk_H__
#define NET_MINECRAFT_CLIENT_RENDERER__Chunk_H__

//package net.minecraft.client.renderer;

#include "RenderChunk.h"
#include "Tesselator.h"
#include "../../world/phys/AABB.h"
#include <vector>

class Level;
class Entity;
class Culler;
class Tesselator;
class Tile;
class LevelChunk;
class LevelSource;
class Chunk;

// MCPE_SECOND_CORE: resumable-build scratch (part-C BuildScratch layout:
// pack lists/grid/tables + CPU accumulators). One instance serves the
// main-thread scheduler, one per worker slot. Defined at namespace scope
// so ChunkBuildSource can name it; Chunk::BuildScratch aliases it.
struct ChunkBuildScratch {
	Chunk* owner = NULL;
	bool packed = false;
	bool alignedPath = false;
	bool anyFastBlock = false;
	bool gridsBuilt = false;
	int layer = 0;
	int idx = 0;
	unsigned int genEdit = 0;
	unsigned int genDirty = 0;
	int layerCount[3] = {0, 0, 0};
	uint16_t packedList[3][4096];
	Tile* tilePtr[3][4096];
	uint8_t grid[18 * 18 * 18];
	bool opaqueCube[256];
	bool fastBlock[256];
	bool solidRender[256];
	LevelChunk* neighChunks[3][3];
	std::vector<VERTEX> accum[3];
	bool layerRendered[3] = {false, false, false};
	unsigned long long startTick = 0; // svc ticks at build start (total-ms accounting)
};

// MCPE_SECOND_CORE: source of block data for one build. Main adapter
// wraps Level+Region; worker adapter wraps a MeshSnapshot. The pack
// phase reads only scratch.grid (filled once per source in fillGrid());
// tileAt() serves only the unaligned path.
struct ChunkBuildSource
{
	virtual ~ChunkBuildSource() {}
	virtual LevelSource* levelSource() = 0;
	virtual void fillGrid(ChunkBuildScratch& scratch, int x0, int y0, int z0) = 0;
	virtual int tileAt(int x, int y, int z) = 0;
	virtual int heightmap(int x, int z) = 0;
	// Sky-touch accounting: main uses LevelChunk::touchedSky (unchanged);
	// worker source keeps its own flag (snapshot sky bits).
	virtual bool usesGlobalTouchedSky() const { return true; }
	virtual bool snapshotTouchedSky() const { return false; }
	virtual void resetTouchedSky() {}
	virtual bool isWorker() const { return false; }
};

// MCPE_SECOND_CORE: factory for the main-thread source (Chunk.cpp owns
// the type). Caller deletes. Used by the hash test.
ChunkBuildSource* makeMainChunkBuildSource(Level* level, int x, int y, int z, int sx, int sy, int sz);

// @note: TileEntity stuff is stripped away
class Chunk
{
    static const int NumLayers = 3;
public:
    Chunk(Level* level_, int x, int y, int z, int size, int lists_, GLuint* ptrBuf = NULL);

    void setPos(int x, int y, int z);

	void setRenderContext(const Entity* player, bool farTerrainPreview);
	// Rebuild cost accumulated over a perf_log window (reset by the logger).
	static float s_rebuildMsWindow;
	static int s_rebuildCountWindow;
	// Rebuild phase split (window sums, ms): block scan/pack,
	// face emission (incl. brightness), VBO upload.
	static float s_rebuildScanMsWindow;
	static float s_rebuildEmitMsWindow;
	static float s_rebuildUploadMsWindow;
	static float s_packMaxMsWindow;
	static int s_accumPeakBytesWindow;
	// Dirty-to-visible latency window stats (ms).
	static float s_dirtyVisSumMs;
	static float s_dirtyVisMaxMs;
	static int s_dirtyVisCount;
	bool needsFullRebuildFor(const Entity* player) const;
	void rebuild();
	// Resumable rebuild state (one in-flight build at a time, owned by
	// LevelRenderer's scheduler; also usable by a future worker-thread
	// mesher: pack+emit fill `accum`, uploadBuiltLayer() uploads).
	// Generation (pack+emit into accumulators) is kept separate from
	// upload so a worker can generate while the main thread uploads.
	typedef ChunkBuildScratch BuildScratch;
	// Advance generation by at most budgetMs (clock-checked between
	// emission slices). Returns: 0 = not done (resume next step),
	// 1 = done and uploaded (caller may setClean), 2 = done and
	// uploaded but light changed mid-build (leave dirty + queued
	// for one more pass). The old mesh/empty flags/VBOs stay
	// untouched until ALL layers are generated, then swap together.
	int rebuildStep(BuildScratch& s, float budgetMs, ChunkBuildSource* srcOverride = NULL);
	// MCPE_SECOND_CORE: single-shot build from an arbitrary source into
	// scratch.accum (worker/hash). Returns true when generation finished
	// (accum/layerRendered/skyLit on the temp chunk are valid; NO upload).
	bool rebuildFromSource(ChunkBuildSource& src, BuildScratch& s, bool farPreview);
	// MCPE_SECOND_CORE: install a completed scratch build (all layers
	// swap in one main-thread call, old mesh untouched until then).
	void finishWorkerInstall(BuildScratch& s, bool skyLit_, bool builtFarPreview, bool solidCached_, bool solidValue_);
	bool farTerrainPreviewContext() const { return _farTerrainPreview; }
	// (return-code semantics above)
	// Build-generation counters: _genEdit bumps on real block edits
	// (LevelRenderer::tileChanged/setTilesDirty), relocation and
	// reset; _genDirty bumps on any setDirty (incl. light-only).
	// A resumable build snapshots both at pack time: edit-gen change
	// restarts it, dirty-gen-only change finishes but stays dirty.
	void noteEdit() { _genEdit++; }
	unsigned int editGen() const { return _genEdit; }
	unsigned int dirtyGen() const { return _genDirty; }
	void accountDirtyVisible();
	void setDirty();
	void setClean();
	bool isDirty();
	// true когда чанк уже хотя бы раз построил свой меш (rebuild завершился).
	// Используется LevelRenderer'ом, чтобы во время движения приоритезировать
	// «первое построение» (без меша игрок видит пустую дырку) над апдейтами.
	bool isCompiled() const { return compiled; }
	void reset();

    float distanceToSqr(const Entity* player) const;
    float squishedDistanceToSqr(const Entity* player) const;

	//@todo @fix
    int getAllLists(int displayLists[], int p, int layer);
	int getList(int layer);

	RenderChunk& getRenderChunk(int layer);

	bool isEmpty();
    void cull(Culler* culler);

    void renderBB();
	static void resetUpdates();

private:
	void translateToPos();
	void releaseLayerVbo(int layer);
	void rebuildLegacy();
	void uploadAllLayers(BuildScratch& s);
public:
	Level* level;

	static int updates;// = 0;

	int x, y, z, xs, ys, zs;
	bool empty[NumLayers];
	int xm, ym, zm;
	float radius;
	AABB bb;

	int id;
	bool visible;
	bool occlusion_visible;
	bool occlusion_querying;
	int occlusion_id;
	bool skyLit;
	bool inDirtyQueue;
	bool inPriorityQueue;
	// MCPE_SECOND_CORE: a mesh job for this section is queued/building on
	// the worker; scheduler scans skip it until install/drop.
	bool inMeshQueue;
	// MCPE_SECOND_CORE: set after a worker capture overflow — this section
	// stays main-thread-only until its next block edit (editGen changes).
	bool meshMainOnly;
	unsigned int meshMainOnlyGenEdit;
	// Mesh VBOs released to save linear RAM (LevelRenderer eviction sweep);
	// chunk stays dirty-but-unqueued until it comes back into range.
	bool meshEvicted;
	// Cave/section culling: BFS visibility from the camera section (see
	// LevelRenderer::updateSectionVisibility). Default true (safe).
	bool sectionVisible;
	bool _bfsSeen;
	unsigned int _genEdit;
	unsigned int _genDirty;
	unsigned long long _dirtySinceTick;
	bool solidCached;
	bool solidValue;
	bool computeSolid();

	RenderChunk renderChunk[NumLayers];
private:
	Tesselator& t;
	int lists;
	GLuint* vboBuffers;
	bool compiled;
	bool dirty;
	bool _farTerrainPreview;
	bool _builtWithFarTerrainPreview;
    bool _empty;
};

#endif /*NET_MINECRAFT_CLIENT_RENDERER__Chunk_H__*/
