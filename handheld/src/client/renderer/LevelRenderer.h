#ifndef NET_MINECRAFT_CLIENT_RENDERER__LevelRenderer_H__
#define NET_MINECRAFT_CLIENT_RENDERER__LevelRenderer_H__

#ifndef MCPE_SECOND_CORE_HASH
#define MCPE_SECOND_CORE_HASH 0
#endif
#ifndef MCPE_SECOND_CORE
#define MCPE_SECOND_CORE 0
#endif

//package net.minecraft.client.renderer;

#include "../../world/level/LevelListener.h"
#include "../../world/phys/Vec3.h"
#include "RenderList.h"
#include "Chunk.h"
#include "gles.h"
#include <vector>

class Minecraft;
class Textures;
class Culler;
class Chunk;
class TileRenderer;
class Level;
class Mob;
class Player;
class HitResult;
class AABB;
class TripodCamera;

class LevelRenderer: public LevelListener
{
public:
    static const int CHUNK_SIZE;
	// Section-visibility BFS cost accounting for perf_log (drained/reset
	// by the logger each window).
	static int& bfsRunsWindow() { static int v = 0; return v; }
	// Window counters for perf_log. Plain static members (defined in
	// LevelRenderer.cpp): header-inline function statics returned
	// garbage values under this LTO build.
	static float s_stepMsWindow;
	// Build-category counters per perf window (main-thread completions):
	// near/far x first-build/update + priority. Reset by the logger.
	static int s_catMainNearFirst;
	static int s_catMainNearUpdate;
	static int s_catMainFarFirst;
	static int s_catMainFarUpdate;
	static int s_catMainPriority;
	static int s_stepCountWindow;
	static int s_bfsAllVisFramesWindow;
	static float& bfsMsWindow() { static float v = 0.0f; return v; }
	static float& bfsStepMaxMsWindow() { static float v = 0.0f; return v; }
    static const int MAX_VISIBLE_REBUILDS_PER_FRAME = 3;
    static const int MAX_INVISIBLE_REBUILDS_PER_FRAME = 1;
    // Cap on nearby chunk mesh rebuilds per frame. Без этого пачка dirty-чанков
    // (например, при пересечении границы чанка) ребилдится одним кадром и роняет
    // FPS до ~15. На Old 3DS один rebuild стоит до 25ms (профайлер видел пики),
    // плюс terrain-render ~15ms — два ребилда уже не влезают в 33ms бюджет
    // 30 FPS. Поэтому 3DS ограничен 1/кадр.
#ifdef __3DS__
    static const int MAX_NEAR_REBUILDS_PER_FRAME = 1;
#else
    static const int MAX_NEAR_REBUILDS_PER_FRAME = 2;
#endif
    
    float xOld;
    float yOld;
    float zOld;
    float destroyProgress;

	LevelRenderer(Minecraft* mc);
	~LevelRenderer();

	void setLevel(Level* level);
	void allChanged();

    int  render(Mob* player, int layer, float alpha);
	void renderDebug(const AABB& b, float a) const;

	void renderSky(float alpha);
	void renderClouds(float alpha);
	void renderEntities(Vec3 cam, Culler* culler, float a);
    void renderSameAsLast(int layer, float alpha);
	void renderHit(Player* player, const HitResult& h, int mode, /*ItemInstance*/void* inventoryItem, float a);
    void renderHitOutline(Player* player, const HitResult& h, int mode, /*ItemInstance*/void* inventoryItem, float a);
	void renderHitSelect(Player* player, const HitResult& h, int mode, /*ItemInstance*/void* inventoryItem, float a);
	void entityAdded(Entity* entity);

	void tick();
	bool updateDirtyChunks(Mob* player, bool force);
	void setDirty(int x0, int y0, int z0, int x1, int y1, int z1, bool priority = false, bool blockEdit = false);
#if MCPE_SECOND_CORE_HASH
	// Hash-test rebuild: capture-build via main + snapshot paths,
	// compare, install the snapshot result on match, else normal path.
	void rebuildWithHashTest(Chunk* chunk);
#endif
#if MCPE_SECOND_CORE
	std::vector<Chunk*> _workerRedirty; // installed-but-still-dirty (light changed mid-build)
#endif
    void tileChanged(int x, int y, int z);
    void tileBrightnessChanged(int x, int y, int z);
    void setTilesDirty(int x0, int y0, int z0, int x1, int y1, int z1);
	void cull(Culler* culler, float a);
    void skyColorChanged();

	void addParticle(ParticleType::Id name, float x, float y, float z, float xa, float ya, float za, int data);
	void addParticle(const std::string& name, float x, float y, float z, float xa, float ya, float za, int data);
	void playSound(const std::string& name, float x, float y, float z, float volume, float pitch);
	void takePicture(TripodCamera* cam, Entity* entity);

	void levelEvent(Player* source, int type, int x, int y, int z, int data);

	std::string gatherStats1();

	void render(const AABB& b) const;
	void onGraphicsReset();
private:
	void generateSky();
	void queueLightDirty(int x0, int y0, int z0, int x1, int y1, int z1);
	void flushLightDirty();

	int  renderChunks(int from, int to, int layer, float alpha);
	void resortChunks(int xc, int yc, int zc);
	void deleteChunks();
	//void checkQueryResults(int from, int to);
	__inline int getLinearCoord(int x, int y, int z) {
		return (z * yChunks + y) * xChunks + x;
	}
	int noEntityRenderFrames;
    int totalEntities;
    int renderedEntities;
    int culledEntities;

	std::vector<Chunk*> _nearChunks;
	std::vector<Chunk*> _priorityDirtyChunks;

	bool _lightDirtyPending;
	int _lightDirtyX0, _lightDirtyY0, _lightDirtyZ0;
	int _lightDirtyX1, _lightDirtyY1, _lightDirtyZ1;

    int cullStep;
	Chunk* _sectionVisCam;
	int _sectionVisX;
	int _sectionVisZ;
	// Set by real block changes (tileChanged) and grid shifts
	// (resortChunks); consumed by updateSectionVisibility. Light-only
	// dirtying does NOT set it.
	bool _sectionVisStale;
	bool _sectionVisShowAll;
	// Incremental section-visibility BFS (spread over frames):
	// while active, every section stays sectionVisible=true (safe
	// direction: brief overdraw, no holes/pop-in); the flood result
	// (_bfsSeen per chunk) is applied atomically on completion.
	std::vector<Chunk*> _bfsQueue;
	size_t _bfsHead;
	Chunk* _bfsCam;
	bool _bfsActive;
	bool _bfsSolidDeferred;
	bool _bfsForcedVisible;
	bool _bfsSolidOnlyRestart;
	// Resumable rebuild state: at most one chunk builds at a time,
	// stepped under a per-frame time budget (see Chunk::rebuildStep).
	Chunk* _buildChunk;
	bool _buildIsSecondary;
	bool _buildIsPriority;
	bool _buildFromNear;
	bool _buildIsFirstBuild;
	Chunk::BuildScratch _buildScratch;
	void updateSectionVisibility();
	//static const int renderListsLength = 4;
    RenderList renderList;//[renderListsLength];

	int totalChunks, offscreenChunks, occludedChunks, renderedChunks, emptyChunks;
    int chunkFixOffs;

    int xMinChunk, yMinChunk, zMinChunk;
    int xMaxChunk, yMaxChunk, zMaxChunk;

	Level* level;
	std::vector<Chunk*> dirtyChunks;

	Chunk** chunks;
    Chunk** sortedChunks;
	int chunksLength;
public:
	TileRenderer* tileRenderer;
	int getRenderedChunkCount() const { return renderedChunks; }
#if MCPE_SECOND_CORE
	// Sections dirty + visible + not evicted + in no queue + not in
	// flight — must be 0 at standstill (lost-section detector, perf_log mwLost).
	int countLostSections();
#endif
private:
	int xChunks, yChunks, zChunks;
    int chunkLists;
    Minecraft* mc;

	bool occlusionCheck;
	int lastViewDistance;

#ifdef __3DS__
	Chunk* chunkPool;
#endif
	int ticks;
    int starList, skyList, darkList;

	int numListsOrBuffers;
	GLuint* chunkBuffers;
	GLuint skyBuffer;
	int skyVertexCount;

//    /*public*/ std::vector<TileEntity*> renderableTileEntities;
    Textures* textures;
//    /*private*/ TileRenderer tileRenderer;
//    /*private*/ IntBuffer occlusionCheckIds;
};

#endif /*NET_MINECRAFT_CLIENT_RENDERER__LevelRenderer_H__*/
