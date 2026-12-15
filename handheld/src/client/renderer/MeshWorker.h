#ifndef NET_MINECRAFT_CLIENT_RENDERER__MeshWorker_H__
#define NET_MINECRAFT_CLIENT_RENDERER__MeshWorker_H__

// MCPE_SECOND_CORE: snapshot taking (main thread), snapshot meshing
// (worker thread, snapshot-only — never Level/GL), and the hash-test
// capture builds. See ~/mcpe-ctr-work/notes/SECOND-CORE.md.

#include "MeshSnapshot.h"
#include "Tesselator.h"
#include "Chunk.h"

class Level;

namespace MeshWorker
{

// True for tile ids whose meshing mutates shared Tile state
// (updateShape()/setShape() in TileRenderer or the tile class) — such
// sections must stay on the main thread (see MeshWorker.cpp).
bool tileMutatesShape(int tileId);

// Main thread: copy section+halo (tile/data/raw brightness/sky bits,
// heightmap, ramp, skyDarken) into out. Returns false if the section
// contains a shape-mutating tile (caller leaves it to the main path).
bool takeSnapshot(Level* level, int x0, int y0, int z0, bool farPreview, MeshSnapshot& out);
bool snapshotHasMutatingTile(const MeshSnapshot& snap);

// Build from a snapshot into scratch.accum via the shared pack/emit
// (Chunk::rebuildStep with a snapshot source). tess becomes this thread's
// Tesselator::current(). No GL calls are made; accum/layerRendered in
// scratch and out (counts/skyLit/overflow) describe the result.
bool buildFromSnapshot(const MeshSnapshot& snap, Tesselator& tess, ChunkBuildScratch& scratch,
	int layerCapVerts, MeshResult& out, int& outOfRangeProbes);

// Same through the main Level+Region source (hash-test reference).
bool buildFromLevelCapture(Level* level, int x0, int y0, int z0, bool farPreview,
	Tesselator& tess, ChunkBuildScratch& scratch, int layerCapVerts, MeshResult& out);

unsigned hashVerts(const void* verts, int vertCount);

struct HashStats
{
	int compared;
	int mismatches;
	int skippedMutating;
	int overflows;
	int outOfRangeProbes;
	int maxLayerVerts;
	HashStats() : compared(0), mismatches(0), skippedMutating(0), overflows(0), outOfRangeProbes(0), maxLayerVerts(0) {}
};
HashStats& hashStats();
void resetHashStats();

// Full section hash comparison (main + snapshot capture builds on this
// thread). Updates hashStats(). Returns true if identical (or skipped).
bool hashTestSection(Level* level, int x0, int y0, int z0, bool farPreview,
	ChunkBuildScratch& scratchMain, ChunkBuildScratch& scratchSnap,
	MeshResult& outSnapResult);

#if MCPE_SECOND_CORE
// ------------------------------------------------------------ worker
struct WorkerStats
{
	int built;          // sections installed this window
	int catBuilt[4];    // installs by category: 0 near-first, 1 near-update, 2 far-first, 3 far-update
	int staleDrops;     // version/epoch/range mismatches at install
	int overflowDrops;  // capture overflow -> main rebuild
	int skippedShape;   // mutating-tile sections left to main
	float workerMsSum;  // worker build time sum
	float snapMsSum;    // main-thread snapshot time sum
	float snapMsMax;    // main-thread snapshot time max (per section)
	float uploadMsSum;  // main-thread install time sum
	int aptRequested;   // core-1 percentage this build requests (MCPE_CORE1_PERCENT)
	int aptRc;          // APT_SetAppCpuTimeLimit result on first attempt (0 = ok)
	int aptAccepted;    // accepted core-1 percentage read back (0 = none)
	int heapDeltaKB;    // heap free change across worker start (<=0 used)
	int heapMinKB;      // lowest free heap (fordblks) seen this window
	WorkerStats()
		: built(0), catBuilt{0, 0, 0, 0}, staleDrops(0), overflowDrops(0), skippedShape(0),
		  workerMsSum(0), snapMsSum(0), snapMsMax(0), uploadMsSum(0), aptRequested(0), aptRc(0), aptAccepted(0), heapDeltaKB(0), heapMinKB(0) {}
};

bool ensureStarted();              // main thread; lazy start, core1 or off (main path)
int workerState();                 // 0 off, 1 core0, 2 core1, 3 failed/disabled
bool tryEnqueue(Level* level, Chunk* chunk, int cat); // main thread; false = main builds it
bool anySlotFree();                // main thread; ring has a FREE slot
unsigned long long lastBuiltTick(); // svc tick of last install (0 = none yet)
int pollResults(Level* level, int maxInstall, float maxMs, std::vector<Chunk*>* redirtyOut); // main; returns installs
void invalidateAll();              // epoch bump (world unload / allChanged)
bool stopWorker(int timeoutMs);    // bounded join; true iff joined (false = detached, state=3 forever)
int queuedCount();                 // slots not FREE (main thread view)
WorkerStats drainStats();          // main thread; returns + resets window stats
int workerEpoch();

#endif // MCPE_SECOND_CORE

} // namespace MeshWorker

#endif /*NET_MINECRAFT_CLIENT_RENDERER__MeshWorker_H__*/
