#include "LevelRenderer.h"

#include "DirtyChunkSorter.h"
#include "DistanceChunkSorter.h"
#include "Chunk.h"
#include "TileRenderer.h"
#if MCPE_SECOND_CORE
#include "MeshWorker.h"
#endif
#include "../Minecraft.h"
#include "../../util/Mth.h"
#include "../../world/entity/player/Player.h"
#include "../../world/level/tile/LevelEvent.h"
#include "../../world/level/tile/LeafTile.h"
#include "../../client/particle/ParticleEngine.h"
#include "../../client/particle/ParticleInclude.h"
#include "../sound/SoundEngine.h"
#include "culling/Culler.h"
#include "entity/EntityRenderDispatcher.h"
#include "../model/HumanoidModel.h"

#include "GameRenderer.h"
#include "../../util/CtrFrameTiming.h"
#include "../../platform/time.h"
#include "../../AppPlatform.h"
#include "../../util/CheckNew3DS.h"
#include "../../util/PerfTimer.h"
#include "Textures.h"
#include "tileentity/TileEntityRenderDispatcher.h"
#include "../../world/level/tile/entity/TileEntity.h"
#include "../particle/BreakingItemParticle.h"

#include "../../client/player/LocalPlayer.h"

#ifdef GFX_SMALLER_CHUNKS
/* static */ const int LevelRenderer::CHUNK_SIZE = 8;
#else
/* static */ const int LevelRenderer::CHUNK_SIZE = 16;
#endif

#ifdef __3DS__
// Mesh-eviction thresholds derived from the fog end (GameRenderer::setupFog:
// fogEnd = renderDistance * 0.56 O3DS / 0.66 N3DS, renderDistance far plane =
// 256 >> viewDistance). Chunks beyond fogEnd + chunk margin are fully fogged
// (invisible), so their VBOs can be released to bound linear RAM. The evict
// threshold adds hysteresis (+8) over the requeue threshold so chunks near
// the boundary do not thrash rebuild/evict cycles.
static float meshEvictThresholdSqr(Minecraft* mc, bool forEvict)
{
	// Fog end from the same explicit step table as GameRenderer::setupFog.
	// Eviction must never release a chunk that is not already fully fogged
	// (near face at fogEnd): margins requeue at fogEnd+12 (near face ~2
	// blocks inside fog end), evict at fogEnd+20. No absolute cap -- the
	// grid itself is sized from fogEnd (initChunks), which bounds the
	// resident VBO set.
	const float fogEnd = getMcpeFogEnd(mc->options.viewDistance);
	const float dist = fogEnd + (forEvict ? 20.0f : 12.0f);
	return dist * dist;
}
#endif

static bool isBetterChunkRebuildCandidate(Chunk* candidate, Chunk* current, Entity* player)
{
	if (candidate == NULL) return false;
	if (current == NULL) return true;

	const bool candidateFirstBuild = !candidate->isCompiled();
	const bool currentFirstBuild = !current->isCompiled();
	const float candidateDist = candidate->distanceToSqr(player);
	const float currentDist = current->distanceToSqr(player);

	// During render-distance increases, the dirty queue contains many chunks that
	// have no mesh yet. Prioritize those holes by distance first, even if the
	// frustum state is one cull update behind; otherwise outer-ring chunks can
	// appear before closer chunks are built.
	if (candidateFirstBuild || currentFirstBuild) {
		if (candidateFirstBuild != currentFirstBuild)
			return candidateFirstBuild;
		if (candidateDist < currentDist) return true;
		if (candidateDist > currentDist) return false;
		if (candidate->visible != current->visible)
			return candidate->visible;
		return candidate->id < current->id;
	}

	// For ordinary mesh updates, visible chunks still matter more than hidden
	// chunks, then closer chunks win.
	if (candidate->visible != current->visible)
		return candidate->visible;
	if (candidateDist < currentDist) return true;
	if (candidateDist > currentDist) return false;
	return candidate->id < current->id;
}

static void insertChunkRebuildCandidate(Chunk** slots, int count, Chunk* chunk, Entity* player)
{
	for (int i = 0; i < count; i++) {
		if (!isBetterChunkRebuildCandidate(chunk, slots[i], player))
			continue;

		for (int j = count - 1; j > i; j--)
			slots[j] = slots[j - 1];
		slots[i] = chunk;
		break;
	}
}

LevelRenderer::LevelRenderer( Minecraft* mc)
:	mc(mc),
	textures(mc->textures),
	level(NULL),
	cullStep(0),
	_sectionVisCam(NULL),
	_sectionVisX(INT_MAX),
	_sectionVisZ(INT_MAX),
	_sectionVisStale(true),
	_sectionVisShowAll(false),
	_bfsHead(0),
	_bfsCam(NULL),
	_bfsActive(false),
	_bfsSolidDeferred(false),
	_bfsForcedVisible(false),
	_bfsSolidOnlyRestart(false),
	_buildChunk(NULL),
	_buildIsSecondary(false),
	_buildIsPriority(false),
	_buildFromNear(false),
	_buildIsFirstBuild(false),

	chunkLists(0),
	xChunks(0), yChunks(0), zChunks(0),

	chunks(NULL),
	sortedChunks(NULL),

	xMinChunk(0), yMinChunk(0), zMinChunk(0),
	xMaxChunk(0), yMaxChunk(0), zMaxChunk(0),

	lastViewDistance(-1),

	noEntityRenderFrames(2),
	totalEntities(0),
	renderedEntities(0),
	culledEntities(0),

	occlusionCheck(false),
	totalChunks(0), offscreenChunks(0), renderedChunks(0), occludedChunks(0), emptyChunks(0),

	chunkFixOffs(0),
	xOld(-9999), yOld(-9999), zOld(-9999),

	ticks(0),
	skyList(0), starList(0), darkList(0),
	tileRenderer(NULL),
	destroyProgress(0),
	_lightDirtyPending(false),
	_lightDirtyX0(0), _lightDirtyY0(0), _lightDirtyZ0(0),
	_lightDirtyX1(0), _lightDirtyY1(0), _lightDirtyZ1(0),
	chunksLength(0),
	numListsOrBuffers(0),
	chunkBuffers(NULL)
{
#ifdef OPENGL_ES
	glGenBuffers2(1, &skyBuffer);
	generateSky();
#else
	int maxChunksWidth = 1024 / CHUNK_SIZE;
	numListsOrBuffers = maxChunksWidth * maxChunksWidth * maxChunksWidth * 3;
	chunkLists = glGenLists(numListsOrBuffers);
#endif
}

LevelRenderer::~LevelRenderer()
{
#if MCPE_SECOND_CORE
	// Bounded stop before chunks/level are freed below.
	MeshWorker::stopWorker(500);
#endif
	delete tileRenderer;
	tileRenderer = NULL;

	deleteChunks();

#if defined(OPENGL_ES)
	glDeleteBuffers(1, &skyBuffer);
#else
	glDeleteLists(numListsOrBuffers, chunkLists);
#endif
}

void LevelRenderer::generateSky() {
	Tesselator& t = Tesselator::instance;
	float yy;
	int s = 128;
	int d = (256 / s) + 2;
	yy = (float) (16);
	t.begin();

	skyVertexCount = 0;
	for (int xx = -s * d; xx <= s * d; xx += s) {
		for (int zz = -s * d; zz <= s * d; zz += s) {
			t.vertex((float) xx + 0,  yy, (float) zz + 0);
			t.vertex((float)(xx + s), yy, (float) zz + 0);
			t.vertex((float)(xx + s), yy, (float)(zz + s));
			t.vertex((float) xx + 0,  yy, (float)(zz + s));
			//LOGI("x, z: %d, %d\n", xx, zz);
			skyVertexCount += 4;
		}
	}

	t.end(true, skyBuffer);
	//LOGI("skyvertexcount: %d\n", skyVertexCount);
	//glEndList();
}

void LevelRenderer::setLevel( Level* level )
{
	if (this->level != NULL) {
		this->level->removeListener(this);
	}

	xOld = -9999;
	yOld = -9999;
	zOld = -9999;

	EntityRenderDispatcher::getInstance()->setLevel(level);
	EntityRenderDispatcher::getInstance()->setMinecraft(mc);
	this->level = level;

	delete tileRenderer;
	tileRenderer = new TileRenderer(level);

	if (level != NULL) {
		level->addListener(this);
		allChanged();
	} else {
		deleteChunks();
	}
}

void LevelRenderer::allChanged()
{
#ifdef __3DS__
	// Сброс кеша GPU-стейта в NovaGL: между мирами текстуры могут быть
	// удалены и пересозданы с тем же ID — кэш «уже привязано» соврёт и
	// пропустит нужный TexBind → стейл-привязка → возможный crash на draw.
	nova_invalidate_state_cache();
#endif

	deleteChunks();

	Tile::leaves->setFancy(mc->options.fancyGraphics);
	Tile::leaves_carried->setFancy(mc->options.fancyGraphics);
	lastViewDistance = mc->options.viewDistance;

#ifdef __3DS__
	// Grid sized from the fog step: dist covers fogEnd on both axes plus a
	// section margin, so the grid edge is always fogged out (no sky holes)
	// and residency stays bounded by the eviction thresholds.
	const int neededDist = (int)(2.0f * getMcpeFogEnd(lastViewDistance) + 16.0f);
	int dist = neededDist;
#else
	int dist = (512 >> 3) << (3 - lastViewDistance);
#endif
	if (lastViewDistance <= 2 && mc->isPowerVR())
		dist = (int)((float)dist * 0.8f);
#ifdef __3DS__
	// Never let the PowerVR shrink drop coverage below the fog end.
	if (dist < neededDist) dist = neededDist;
#endif
	LOGI("last: %d, power: %d\n", lastViewDistance, mc->isPowerVR());

	#if defined(RPI)
		dist *= 0.6f;
	#endif

#ifdef __3DS__
	// World width is 256x256 (LEVEL_WIDTH); dist > 256 only wastes chunks and VBOs
	// outside the world bounds. Cap Old 3DS tighter to keep linear RAM & CPU safe.
	const int maxDist = IsNew3DS() ? 256 : 192;
	if (dist > maxDist) dist = maxDist;
#else
	if (dist > 400) dist = 400;
#endif
	/*
	* if (Minecraft.FLYBY_MODE) { dist = 512 - CHUNK_SIZE * 2; }
	*/
	xChunks = (dist / LevelRenderer::CHUNK_SIZE) + 1;
	yChunks = (128 /  LevelRenderer::CHUNK_SIZE);
	zChunks = (dist / LevelRenderer::CHUNK_SIZE) + 1;
	chunksLength = xChunks * yChunks * zChunks;
	LOGI("chunksLength: %d. Distance: %d\n", chunksLength, dist);

#ifdef OPENGL_ES
	numListsOrBuffers = chunksLength * 3;
#ifdef __3DS__
	// Lazily allocate VBO IDs only for non-empty chunk layers so we stay well
	// below NovaGL's NOVA_MAX_VBOS (8192) cap.
	chunkBuffers = new GLuint[numListsOrBuffers]();
#else
	chunkBuffers = new GLuint[numListsOrBuffers];
	glGenBuffers2(numListsOrBuffers, chunkBuffers);
#endif
#endif

	chunks = new Chunk*[chunksLength];
	sortedChunks = new Chunk*[chunksLength];

	int id = 0;
	int count = 0;

	xMinChunk = 0;
	yMinChunk = 0;
	zMinChunk = 0;
	xMaxChunk = xChunks;
	yMaxChunk = yChunks;
	zMaxChunk = zChunks;
	dirtyChunks.clear();
	_priorityDirtyChunks.clear();
	_lightDirtyPending = false;
#ifdef __3DS__
	dirtyChunks.reserve(chunksLength);
	_nearChunks.reserve(64);
	_priorityDirtyChunks.reserve(16);
#endif
	//renderableTileEntities.clear();

	for (int x = 0; x < xChunks; x++) {
		for (int y = 0; y < yChunks; y++) {
			for (int z = 0; z < zChunks; z++) {
				const int c = getLinearCoord(x, y, z);
				Chunk* chunk = new Chunk(level, x * CHUNK_SIZE, y * CHUNK_SIZE, z * CHUNK_SIZE, CHUNK_SIZE, chunkLists + id, chunkBuffers ? &chunkBuffers[id] : NULL);

				if (occlusionCheck) {
					chunk->occlusion_id = 0;//occlusionCheckIds.get(count);
				}
				chunk->occlusion_querying = false;
				chunk->occlusion_visible = true;
				chunk->visible = true;
				chunk->id = count++;
				chunk->setDirty();
				chunk->inDirtyQueue = true;

				chunks[c] = chunk;
				sortedChunks[c] = chunk;
				dirtyChunks.push_back(chunk);

				id += 3;
			}
		}
	}

	if (level != NULL) {
		Entity* player = mc->cameraTargetPlayer;
		if (player != NULL) {
			this->resortChunks(Mth::floor(player->x), Mth::floor(player->y), Mth::floor(player->z));
			DistanceChunkSorter distanceSorter(player);
			std::sort(sortedChunks, sortedChunks + chunksLength, distanceSorter);
		}
	}
	noEntityRenderFrames = 2;
}

void LevelRenderer::deleteChunks()
{
#if MCPE_SECOND_CORE
	// Worker results for the old world must never install (epoch bump
	// before any Chunk is freed; the worker never dereferences Chunk*).
	MeshWorker::invalidateAll();
#endif
	// Cached visibility state points at freed chunks after this --
	// clear it so a reused address cannot skip the first BFS.
	_sectionVisCam = NULL;
	_sectionVisX = INT_MAX;
	_sectionVisZ = INT_MAX;
	_sectionVisStale = true;
	_sectionVisShowAll = false;
	_bfsActive = false;
	_bfsCam = NULL;
	_bfsQueue.clear();
	_bfsHead = 0;
	_bfsForcedVisible = false;
	_bfsSolidOnlyRestart = false;
	_buildChunk = NULL;
	_buildIsSecondary = false;
	_buildFromNear = false;
	_buildIsFirstBuild = false;
	_buildScratch.owner = NULL;
	for (int l = 0; l < 3; l++)
		std::vector<VERTEX>().swap(_buildScratch.accum[l]); // free scratch on world leave
	dirtyChunks.clear();
	_priorityDirtyChunks.clear();
	_nearChunks.clear();
	_lightDirtyPending = false;

	if (chunks != NULL) {
		for (int z = 0; z < zChunks; ++z)
		for (int y = 0; y < yChunks; ++y)
		for (int x = 0; x < xChunks; ++x) {
			int c = getLinearCoord(x, y, z);
			delete chunks[c];
		}

		delete[] chunks;
		chunks = NULL;
	}

	delete[] sortedChunks;
	sortedChunks = NULL;
	xChunks = 0;
	yChunks = 0;
	zChunks = 0;
	chunksLength = 0;

#ifdef OPENGL_ES
	if (chunkBuffers != NULL) {
		glDeleteBuffers(numListsOrBuffers, chunkBuffers);
		delete[] chunkBuffers;
		chunkBuffers = NULL;
		numListsOrBuffers = 0;
	}
#endif
}

void LevelRenderer::resortChunks( int xc, int yc, int zc )
{
	xc -= CHUNK_SIZE / 2;
	//yc -= CHUNK_SIZE / 2;
	zc -= CHUNK_SIZE / 2;
	xMinChunk = INT_MAX;
	yMinChunk = INT_MAX;
	zMinChunk = INT_MAX;
	xMaxChunk = INT_MIN;
	yMaxChunk = INT_MIN;
	zMaxChunk = INT_MIN;

	int dirty = 0;

	int s2 = xChunks * CHUNK_SIZE;
	int s1 = s2 / 2;

	for (int x = 0; x < xChunks; x++) {
		int xx = x * CHUNK_SIZE;

		int xOff = (xx + s1 - xc);
		if (xOff < 0) xOff -= (s2 - 1);
		xOff /= s2;
		xx -= xOff * s2;

		if (xx < xMinChunk) xMinChunk = xx;
		if (xx > xMaxChunk) xMaxChunk = xx;

		for (int z = 0; z < zChunks; z++) {
			int zz = z * CHUNK_SIZE;
			int zOff = (zz + s1 - zc);
			if (zOff < 0) zOff -= (s2 - 1);
			zOff /= s2;
			zz -= zOff * s2;

			if (zz < zMinChunk) zMinChunk = zz;
			if (zz > zMaxChunk) zMaxChunk = zz;

			for (int y = 0; y < yChunks; y++) {
				int yy = y * CHUNK_SIZE;
				if (yy < yMinChunk) yMinChunk = yy;
				if (yy > yMaxChunk) yMaxChunk = yy;

				Chunk* chunk = chunks[(z * yChunks + y) * xChunks + x];
				bool wasDirty = chunk->isDirty();
				if (chunk->x != xx || chunk->z != zz)
					_sectionVisStale = true; // grid shift: visibility may be stale
				chunk->setPos(xx, yy, zz);
				if (!wasDirty && chunk->isDirty()) {
					if (!chunk->inDirtyQueue) {
						dirtyChunks.push_back(chunk);
						chunk->inDirtyQueue = true;
					}
					++dirty;
				}
			}
		}
	}
}

int LevelRenderer::render( Mob* player, int layer, float alpha )
{
	if (mc->options.viewDistance != lastViewDistance) {
		allChanged();
	}
	if (chunksLength <= 0 || chunks == NULL) {
		return 0;
	}

	TIMER_PUSH("sortchunks");
	if (layer == 0) {
#ifdef __3DS__
		// На 3DS пробег `std::find` по dirtyChunks (потенциально сотни
		// элементов) × 10 итераций в каждом кадре заметен в профайлере.
		// Уменьшаем шаг до 2: всё равно это "страховочный" скан, dirty-чанки
		// в основном попадают через tileChanged()/setDirty().
		const int kFixSteps = 2;
#else
		const int kFixSteps = 10;
#endif
		for (int i = 0; i < kFixSteps; i++) {
			chunkFixOffs = (chunkFixOffs + 1) % chunksLength;
			Chunk* c = chunks[chunkFixOffs];
			if (c->isDirty() && !c->inDirtyQueue && !c->meshEvicted
#if MCPE_SECOND_CORE
				&& !c->inMeshQueue
#endif
			) {
				dirtyChunks.push_back(c);
				c->inDirtyQueue = true;
			}
		}

#ifdef __3DS__
		// Linear-RAM bound: chunk VBOs are the biggest linear-memory consumer
		// and every chunk in the grid keeps its mesh resident forever.
		// Round-robin sweep (scaled with grid size, at most 1 eviction/frame):
		// release meshes beyond the fog-derived evict threshold (fully fogged,
		// invisible) and re-queue them inside the nearer requeue threshold.
		// Without this, worst-case VBO residency can exhaust linear RAM,
		// after which NovaGL hard-OOMs new chunk buffers (visible holes).
		{
			static int s_evictOffs = 0;
			const float evictSq = meshEvictThresholdSqr(mc, true);
			const float requeueSq = meshEvictThresholdSqr(mc, false);
			const int sweepSteps = Mth::Min(32, Mth::Max(4, chunksLength / 50));
			int evictedThisFrame = 0;
			for (int i = 0; i < sweepSteps; i++) {
				s_evictOffs = (s_evictOffs + 1) % chunksLength;
				Chunk* c = chunks[s_evictOffs];
				const float d2 = c->distanceToSqr(player);
				if (c->meshEvicted) {
					if (d2 <= requeueSq) {
						// Clear the flag even if already queued (e.g. resort
						// re-queued it after a wrap) so the scan loop rebuilds it.
						c->meshEvicted = false;
						if (!c->inDirtyQueue) {
							dirtyChunks.push_back(c);
							c->inDirtyQueue = true;
						}
					}
				} else if (evictedThisFrame == 0 && c->isCompiled() && d2 > evictSq
					&& !(c->empty[0] && c->empty[1] && c->empty[2])) {
					// Dirty chunks evict too: a far chunk dirtied by a sky/light
					// change would otherwise keep its VBO indefinitely (rebuild
					// paths skip it). Queue flags are left as-is; the scan and
					// priority loops skip meshEvicted chunks until re-entry.
					c->reset();
					c->setDirty();
					c->meshEvicted = true;
					evictedThisFrame++;
				}
			}
		}
#endif

		totalChunks = 0;
		offscreenChunks = 0;
		occludedChunks = 0;
		renderedChunks = 0;
		emptyChunks = 0;
	}

	float xOff = player->xOld + (player->x - player->xOld) * alpha;
	float yOff = player->yOld + (player->y - player->yOld) * alpha;
	float zOff = player->zOld + (player->z - player->zOld) * alpha;

	float xd = player->x - xOld;
	float yd = player->y - yOld;
	float zd = player->z - zOld;
	if (xd * xd + yd * yd + zd * zd > 4 * 4) {
		xOld = player->x;
		yOld = player->y;
		zOld = player->z;

		resortChunks(Mth::floor(player->x), Mth::floor(player->y), Mth::floor(player->z));
		DistanceChunkSorter distanceSorter(player);
		std::sort(sortedChunks, sortedChunks + chunksLength, distanceSorter);
	}

	int count = 0;
	if (occlusionCheck && !mc->options.anaglyph3d && layer == 0) {
		int from = 0;
		int to = 16;
		//checkQueryResults(from, to);
		for (int i = from; i < to; i++) {
			sortedChunks[i]->occlusion_visible = true;
		}

		count += renderChunks(from, to, layer, alpha);

		do {
			from = to;
			to = to * 2;
			if (to > chunksLength) to = chunksLength;

			glDisable2(GL_TEXTURE_2D);
			glDisable2(GL_LIGHTING);
			glDisable2(GL_ALPHA_TEST);
			glDisable2(GL_FOG);

			glColorMask(false, false, false, false);
			glDepthMask(false);
			//checkQueryResults(from, to);
			glPushMatrix2();
			float xo = 0;
			float yo = 0;
			float zo = 0;
			for (int i = from; i < to; i++) {
				if (sortedChunks[i]->isEmpty()) {
					sortedChunks[i]->visible = false;
					continue;
				}
				if (!sortedChunks[i]->visible) {
					sortedChunks[i]->occlusion_visible = true;
				}

				if (sortedChunks[i]->visible && !sortedChunks[i]->occlusion_querying) {
					float dist = Mth::sqrt(sortedChunks[i]->distanceToSqr(player));

					int frequency = (int) (1 + dist / 128);

					if (ticks % frequency == i % frequency) {
						Chunk* chunk = sortedChunks[i];
						float xt = (float) (chunk->x - xOff);
						float yt = (float) (chunk->y - yOff);
						float zt = (float) (chunk->z - zOff);
						float xdd = xt - xo;
						float ydd = yt - yo;
						float zdd = zt - zo;

						if (xdd != 0 || ydd != 0 || zdd != 0) {
							glTranslatef2(xdd, ydd, zdd);
							xo += xdd;
							yo += ydd;
							zo += zdd;
						}

						sortedChunks[i]->renderBB();
						sortedChunks[i]->occlusion_querying = true;
					}
				}
			}
			glPopMatrix2();
			glColorMask(true, true, true, true);
			glDepthMask(true);
			glEnable2(GL_TEXTURE_2D);
			glEnable2(GL_ALPHA_TEST);
			glEnable2(GL_FOG);

			count += renderChunks(from, to, layer, alpha);

		} while (to < chunksLength);

	} else {
		TIMER_POP_PUSH("render");
		count += renderChunks(0, chunksLength, layer, alpha);
	}

	TIMER_POP();
	return count;
}

void LevelRenderer::renderDebug(const AABB& b, float a) const {
	float x0 = b.x0;
	float x1 = b.x1;
	float y0 = b.y0;
	float y1 = b.y1;
	float z0 = b.z0;
	float z1 = b.z1;
	float u0 = 0, v0 = 0;
	float u1 = 1, v1 = 1;

	glEnable2(GL_BLEND);
	glBlendFunc2(GL_DST_COLOR, GL_SRC_COLOR);
	glDisable2(GL_TEXTURE_2D);
	glColor4f2(1, 1, 1, 1);

	textures->loadAndBindTexture("terrain.png");

	Tesselator& t = Tesselator::instance;
	t.begin();
	t.color(255, 255, 255, 255);

	t.offset(((Mob*)mc->player)->getPos(a).negated());

	// up
	t.vertexUV(x0, y0, z1, u0, v1);
	t.vertexUV(x0, y0, z0, u0, v0);
	t.vertexUV(x1, y0, z0, u1, v0);
	t.vertexUV(x1, y0, z1, u1, v1);

	// down
	t.vertexUV(x1, y1, z1, u1, v1);
	t.vertexUV(x1, y1, z0, u1, v0);
	t.vertexUV(x0, y1, z0, u0, v0);
	t.vertexUV(x0, y1, z1, u0, v1);

	// north
	t.vertexUV(x0, y1, z0, u1, v0);
	t.vertexUV(x1, y1, z0, u0, v0);
	t.vertexUV(x1, y0, z0, u0, v1);
	t.vertexUV(x0, y0, z0, u1, v1);

	// south
	t.vertexUV(x0, y1, z1, u0, v0);
	t.vertexUV(x0, y0, z1, u0, v1);
	t.vertexUV(x1, y0, z1, u1, v1);
	t.vertexUV(x1, y1, z1, u1, v0);

	// west
	t.vertexUV(x0, y1, z1, u1, v0);
	t.vertexUV(x0, y1, z0, u0, v0);
	t.vertexUV(x0, y0, z0, u0, v1);
	t.vertexUV(x0, y0, z1, u1, v1);

	// east
	t.vertexUV(x1, y0, z1, u0, v1);
	t.vertexUV(x1, y0, z0, u1, v1);
	t.vertexUV(x1, y1, z0, u1, v0);
	t.vertexUV(x1, y1, z1, u0, v0);

	t.offset(0, 0, 0);
	t.draw();

	glEnable2(GL_TEXTURE_2D);
	glDisable2(GL_BLEND);
}

void LevelRenderer::render(const AABB& b) const
{
	Tesselator& t = Tesselator::instance;

	glColor4f2(1, 1, 1, 1);

	textures->loadAndBindTexture("terrain.png");

	//t.begin();
	t.color(255, 255, 255, 255);

	t.offset(((Mob*)mc->player)->getPos(0).negated());

	t.begin(GL_LINE_STRIP);
	t.vertex(b.x0, b.y0, b.z0);
	t.vertex(b.x1, b.y0, b.z0);
	t.vertex(b.x1, b.y0, b.z1);
	t.vertex(b.x0, b.y0, b.z1);
	t.vertex(b.x0, b.y0, b.z0);
	t.draw();

	t.begin(GL_LINE_STRIP);
	t.vertex(b.x0, b.y1, b.z0);
	t.vertex(b.x1, b.y1, b.z0);
	t.vertex(b.x1, b.y1, b.z1);
	t.vertex(b.x0, b.y1, b.z1);
	t.vertex(b.x0, b.y1, b.z0);
	t.draw();

	t.begin(GL_LINES);
	t.vertex(b.x0, b.y0, b.z0);
	t.vertex(b.x0, b.y1, b.z0);
	t.vertex(b.x1, b.y0, b.z0);
	t.vertex(b.x1, b.y1, b.z0);
	t.vertex(b.x1, b.y0, b.z1);
	t.vertex(b.x1, b.y1, b.z1);
	t.vertex(b.x0, b.y0, b.z1);
	t.vertex(b.x0, b.y1, b.z1);

	t.offset(0, 0, 0);
	t.draw();
}

//void LevelRenderer::checkQueryResults( int from, int to )
//{
//	for (int i = from; i < to; i++) {
//		if (sortedChunks[i]->occlusion_querying) {
//			// I wanna do a fast occusion culler here.
//		}
//	}
//}

int LevelRenderer::renderChunks( int from, int to, int layer, float alpha )
{
	Mob* player = mc->cameraTargetPlayer;
	float xOff = player->xOld + (player->x - player->xOld) * alpha;
	float yOff = player->yOld + (player->y - player->yOld) * alpha;
	float zOff = player->zOld + (player->z - player->zOld) * alpha;

	renderList.clear();
	renderList.init(xOff, yOff, zOff);

	int count = 0;
	if (layer == 0) {
		for (int i = from; i < to; i++) {
			Chunk* c = sortedChunks[i];
#ifdef __3DS__
			if (c->needsFullRebuildFor(player) && !c->isDirty()) {
				c->setDirty();
				if (!c->inDirtyQueue) {
					dirtyChunks.push_back(c);
					c->inDirtyQueue = true;
				}
			}
#endif
			totalChunks++;
			if (c->empty[0]) { emptyChunks++; continue; }
			if (!c->sectionVisible) { occludedChunks++; continue; }
			if (!c->visible) { offscreenChunks++; continue; }
			if (occlusionCheck && !c->occlusion_visible) { occludedChunks++; continue; }
			renderedChunks++;
#ifdef USE_VBO
			renderList.addR(c->getRenderChunk(0));
#else
			renderList.add(c->getList(0));
#endif
			renderList.next();
			count++;
		}
	} else {
		for (int i = from; i < to; i++) {
			Chunk* c = sortedChunks[i];
			if (c->empty[layer] || !c->visible || !c->sectionVisible) continue;
			if (occlusionCheck && !c->occlusion_visible) continue;
#ifdef USE_VBO
			renderList.addR(c->getRenderChunk(layer));
#else
			renderList.add(c->getList(layer));
#endif
			renderList.next();
			count++;
		}
	}

	renderSameAsLast(layer, alpha);

	return count;
}

void LevelRenderer::renderSameAsLast( int layer, float alpha )
{
	renderList.render();
}

void LevelRenderer::tick()
{
	ticks++;
}

#if MCPE_SECOND_CORE_HASH
void LevelRenderer::rebuildWithHashTest(Chunk* chunk)
{
	// Test-only synchronous double build (part-C rebuildStep via main
	// source vs snapshot source into BuildScratch accumulators). Compare
	// accumulators byte-for-byte; install the snapshot result on match.
	static ChunkBuildScratch s_scratchMain;
	static ChunkBuildScratch s_scratchSnap;
	MeshResult snapResult;
	const bool same = MeshWorker::hashTestSection(level, chunk->x, chunk->y, chunk->z,
		chunk->farTerrainPreviewContext(), s_scratchMain, s_scratchSnap, snapResult);
	Tesselator::setCurrentForThread(NULL);
	if (same && !snapResult.overflow) {
		chunk->finishWorkerInstall(s_scratchSnap, snapResult.skyLit,
			chunk->farTerrainPreviewContext(), snapResult.solidCached, snapResult.solidValue);
	} else {
		chunk->rebuild();
	}
	Tesselator::setCurrentForThread(NULL);
}
#endif

float LevelRenderer::s_stepMsWindow = 0.0f;
int LevelRenderer::s_catMainNearFirst = 0;
int LevelRenderer::s_catMainNearUpdate = 0;
int LevelRenderer::s_catMainFarFirst = 0;
int LevelRenderer::s_catMainFarUpdate = 0;
int LevelRenderer::s_catMainPriority = 0;
int LevelRenderer::s_stepCountWindow = 0;
int LevelRenderer::s_bfsAllVisFramesWindow = 0;

#if MCPE_SECOND_CORE
int LevelRenderer::countLostSections()
{
	if (chunks == NULL)
		return 0;
	int n = 0;
	for (int i = 0; i < chunksLength; i++) {
		Chunk* c = chunks[i];
		if (c == NULL)
			continue;
		if (c->isDirty() && !c->meshEvicted && c->sectionVisible
			&& !c->inDirtyQueue && !c->inMeshQueue && c != _buildChunk)
			n++;
	}
	return n;
}
#endif

bool LevelRenderer::updateDirtyChunks( Mob* player, bool force )
{
	bool slow = false;

	// Light propagation can change hundreds of brightness cells in one frame.
	// Rebuilding/dirtying around each cell individually is both expensive on O3DS
	// and can leave smooth-light meshes visually stale until another block edit
	// happens nearby. Coalesce those light edits into one chunk-dirty region just
	// before the normal rebuild scheduler runs.
	flushLightDirty();

#ifdef __3DS__
	s64 workerPollTicks = 0; // upload ticks, charged to rebuild budget below
#endif
#if MCPE_SECOND_CORE
	// Install finished worker meshes within a small time budget; never
	// wait for the worker (non-blocking semaphore poll). Sections whose
	// light changed mid-build install but stay dirty (requeue below).
	const s64 workerPollTick0 = (s64)svcGetSystemTick();
	MeshWorker::pollResults(level, 2, 2.0f, &_workerRedirty);
#ifdef __3DS__
	workerPollTicks = (s64)svcGetSystemTick() - workerPollTick0; // upload = rebuild time (below)
#endif
	for (size_t wi = 0; wi < _workerRedirty.size(); wi++) {
		Chunk* wc = _workerRedirty[wi];
		if (wc != NULL && wc->isDirty() && !wc->inDirtyQueue && !wc->meshEvicted) {
			dirtyChunks.push_back(wc);
			wc->inDirtyQueue = true;
		}
	}
	_workerRedirty.clear();
#endif

#ifdef __3DS__
	// Priority chunks are sorted here and selected by the scheduler
	// after the gather pass below (time-budgeted rebuildStep).
	if (!_priorityDirtyChunks.empty() && _priorityDirtyChunks.size() > 1) {
		DirtyChunkSorter prioritySorter(player);
		std::sort(_priorityDirtyChunks.begin(), _priorityDirtyChunks.end(), prioritySorter);
	}
#endif

	if (slow) {
		DirtyChunkSorter dirtySorter(player);
		std::sort(dirtyChunks.begin(), dirtyChunks.end(), dirtySorter);
		int s = dirtyChunks.size() - 1;
		int amount = dirtyChunks.size();
		for (int i = 0; i < amount; i++) {
			Chunk* chunk = dirtyChunks[s-i];
			if (!force) {
				if (chunk->distanceToSqr(player) > 16 * 16) {
					if (chunk->visible) {
						if (i >= MAX_VISIBLE_REBUILDS_PER_FRAME) return false;
					} else {
						if (i >= MAX_INVISIBLE_REBUILDS_PER_FRAME) return false;
					}
				}
			} else {
				if (!chunk->visible) continue;
			}
#ifdef __3DS__
			if (!force && !chunk->sectionVisible) continue;
#endif
			chunk->setRenderContext(player, mc->options.farTerrainPreview);
			chunk->rebuild();

			dirtyChunks.erase( std::find(dirtyChunks.begin(), dirtyChunks.end(), chunk) ); // @q: s-i?
			chunk->setClean();
			chunk->inDirtyQueue = false;
		}

		return dirtyChunks.size() == 0;
	} else {
		const int count = 3;

		DirtyChunkSorter dirtyChunkSorter(player);
		Chunk* toAdd[count] = {NULL};
		// Reused across frames to avoid per-frame heap churn.
		std::vector<Chunk*>& nearChunks = _nearChunks;
		nearChunks.clear();

		int pendingChunkSize = dirtyChunks.size();
		int pendingChunkRemoved = 0;

		for (int i = 0; i < pendingChunkSize; i++) {
			Chunk* chunk = dirtyChunks[i];
			if (chunk == NULL)
				continue;
			if (!chunk->isDirty()) {
				chunk->inDirtyQueue = false;
				dirtyChunks[i] = NULL;
				pendingChunkRemoved++;
				continue;
			}

#ifdef __3DS__
			// Evicted chunks remain in the queue (e.g. queued before eviction
			// or by resort) but must not rebuild until the sweep clears the
			// flag on range re-entry. Leave the entry in place.
			if (chunk->meshEvicted)
				continue;
			// Section-culled (fully surrounded by opaque neighbours): defer
			// the rebuild until the visibility BFS reaches it again.
			if (!chunk->sectionVisible)
				continue;
#endif

			if (!force) {
				const float chunkDistSqr = chunk->distanceToSqr(player);
				if (chunkDistSqr > 1024.0f) {
#ifdef __3DS__
					// Do not spend secondary rebuild budget on chunks beyond the
					// eviction threshold (or already evicted): they would only
					// be built to be evicted again by the sweep. They rebuild
					// for free via the re-entry sweep when the player nears.
					if (chunk->meshEvicted || chunkDistSqr > meshEvictThresholdSqr(mc, true))
						continue;
#endif
					// Outside the immediate radius, keep the best rebuild candidates
					// explicitly sorted closest-first. The old insertion path depended
					// on dirty queue order and could let outer chunks build before
					// closer uncompiled chunks after changing render distance.
					insertChunkRebuildCandidate(toAdd, count, chunk, player);
					continue;
				}
			} else if (!chunk->visible) {
				continue;
			}

			// chunk is very close -- always render
			pendingChunkRemoved++;
			nearChunks.push_back(chunk);
			dirtyChunks[i] = NULL;
		}

		// if there are nearby chunks that need to be prepared for
		// rendering, sort them and then process them
		// ---- Time-budgeted resumable rebuild scheduler ----
		// Budget = frame target - time already spent this frame - GPU
		// reserve (last frame's draw time). One chunk builds across
		// frames via Chunk::rebuildStep; priority edits preempt an
		// in-progress build (discarded, never half-uploaded).
		Stopwatch chunkWatch;
		chunkWatch.start();

#ifdef __3DS__
		static float s_lastTickX = 0.0f, s_lastTickZ = 0.0f;
		static bool  s_lastFreezeState = false;
		static bool  s_lastFreezeInited = false;
		const bool ctrFreeze = !force && [&]() -> bool {
			Entity* pp = mc->cameraTargetPlayer;
			if (!pp) return false;
			if (!s_lastFreezeInited) {
				s_lastTickX = pp->x;
				s_lastTickZ = pp->z;
				s_lastFreezeInited = true;
				return false;
			}
			if (pp->x != s_lastTickX || pp->z != s_lastTickZ) {
				float dx = pp->x - s_lastTickX;
				float dz = pp->z - s_lastTickZ;
				s_lastTickX = pp->x;
				s_lastTickZ = pp->z;
				s_lastFreezeState = (dx * dx + dz * dz) > 0.0025f;
			}
			return s_lastFreezeState;
		}();
		const bool o3dsFreeze = ctrFreeze;
#else
		const bool o3dsFreeze = false;
#endif

		const float frameTargetMs = mc->options.limitFramerate ? 33.3f : 16.7f;
		// Rebuild-budget estimator state (integer ticks; float
		// seconds lose precision over a long session).
		static s64 s_emaNoRebuildTicks = 0;
		static s64 s_lastUdcEntryTick = 0;
		static s64 s_lastRebuildTicks = 0;
		static s64 s_rebuildTicksCur = 0;
		float budgetLeft = force ? 1e9f : frameTargetMs;
#if defined(__3DS__) && !defined(MCPE_TEST_BUDGET_MS)
		{
			// Budget from BUSY (non-rebuild, non-idle) frame time
			// only: EMA (alpha 1/8) of (UDC-entry interval minus
			// last frame's rebuild ticks minus idle ticks taken
			// from CtrFrameTiming: vblank wait in swap + pacing
			// sleep). Including rebuild time feeds back (slow
			// frame -> bigger budget -> pinned slow); including
			// idle time pins the EMA just over the fixed target
			// (33.43ms locked-30 frame > 33.3ms target) and takes
			// the share branch even when plenty of CPU time is
			// really left. Policy: busy EMA fits the fixed
			// target -> budget is the plain leftover (never
			// above target); over target -> rebuilds get ~25% of
			// the measured busy frame (min ~7ms) on top.
			const s64 nowTick = (s64)svcGetSystemTick();
			const s64 idleTicks = CtrFrameTiming::takeIdleTicks();
			const s64 ticksPerMs = (s64)SYSCLOCK_ARM11 / 1000;
			const s64 fixedTicks = (s64)((double)frameTargetMs * (double)ticksPerMs);
			s64 sampleNow = -1;
			if (!force && s_lastUdcEntryTick > 0) {
				const s64 interval = nowTick - s_lastUdcEntryTick;
				if (interval > 0 && interval < (s64)SYSCLOCK_ARM11) {
					s64 sample = interval - s_lastRebuildTicks - idleTicks;
					if (sample < 0)
						sample = 0;
					sampleNow = sample;
					if (s_emaNoRebuildTicks <= 0)
						s_emaNoRebuildTicks = sample;
					else
						s_emaNoRebuildTicks += (sample - s_emaNoRebuildTicks) / 8;
				}
			}
			s_lastRebuildTicks = s_rebuildTicksCur;
			s_rebuildTicksCur = workerPollTicks; // worker upload this frame counts as rebuild time
			s_lastUdcEntryTick = nowTick;
			if (!force) {
				s64 budgetTicks;
				int branch = 0;
				if (s_emaNoRebuildTicks <= fixedTicks) {
					// Reserve only the measured swap wait
					// (FrameEnd segment of last frame), not
					// the full GPU draw time: CPU work already
					// overlaps most of the GPU's previous
					// frame. Elapsed excludes the pacing
					// sleep (endFrame runs before it).
					const s64 elapsedTicks = nowTick - (s64)CtrFrameTiming::frameStartTick();
					const s64 reserveTicks = (s64)((novaGetSwapEndMs() + 1.0f) * (float)ticksPerMs);
					budgetTicks = fixedTicks - elapsedTicks - reserveTicks;
				} else {
					branch = 1;
					budgetTicks = s_emaNoRebuildTicks / 4;
					const s64 minShare = 7 * ticksPerMs;
					if (budgetTicks < minShare)
						budgetTicks = minShare;
				}
				if (budgetTicks < 0)
					budgetTicks = 0;
				budgetLeft = (float)budgetTicks / (float)ticksPerMs;
#if defined(MCPE_DEBUG_LOGS) && defined(MCPE_TEST_BUDGET_LOG)
				if (player) {
					static FILE* s_blogF = NULL;
					static int s_blogN = 0;
					if (s_blogN < 1200) {
						if (!s_blogF)
							s_blogF = fopen("sdmc:/3ds/minecraftpe/budget_log.txt", "w");
						if (s_blogF) {
							fprintf(s_blogF, "n=%d sampleMs=%.2f emaMs=%.2f branch=%d budgetMs=%.2f idleMs=%.2f\n",
								s_blogN, (double)sampleNow / (double)ticksPerMs,
								(double)s_emaNoRebuildTicks / (double)ticksPerMs, branch,
								(double)budgetLeft, (double)idleTicks / (double)ticksPerMs);
							fflush(s_blogF);
						}
						s_blogN++;
					}
				}
#endif
			}
		}
#endif
#ifdef MCPE_TEST_BUDGET_MS
		budgetLeft = (float)MCPE_TEST_BUDGET_MS;
#endif

		auto schedStep = [&](Chunk* c) -> int {
			c->setRenderContext(player, mc->options.farTerrainPreview);
			// Missing (uncompiled) visible sections get a higher
			// minimum slice than updates: a ~5ms section must not
			// crawl for 3+ frames just because the frame is busy.
			float stepBudget = budgetLeft;
			if (_buildIsFirstBuild && stepBudget < 6.0f)
				stepBudget = 6.0f;
#ifdef __3DS__
			const s64 stepTick0 = (s64)svcGetSystemTick();
#else
			const float stepT0 = getTimeS() * 1000.0f;
#endif
			int code = c->rebuildStep(_buildScratch, stepBudget);
#ifdef __3DS__
			const s64 stepTicksUsed = (s64)svcGetSystemTick() - stepTick0;
			s_rebuildTicksCur += stepTicksUsed;
			const float used = (float)stepTicksUsed * 1000.0f / (float)SYSCLOCK_ARM11;
#else
			const float used = getTimeS() * 1000.0f - stepT0;
#endif
			budgetLeft -= used;
			if (budgetLeft < 0.0f) budgetLeft = 0.0f;
			s_stepMsWindow += used;
			s_stepCountWindow++;
			return code;
		};
		auto finishBuild = [&](Chunk* c, int code) {
			// Category counters (completed main-thread builds).
			if (_buildIsPriority)
				s_catMainPriority++;
			else if (_buildIsSecondary)
				++(_buildIsFirstBuild ? s_catMainFarFirst : s_catMainFarUpdate);
			else if (_buildIsFirstBuild)
				s_catMainNearFirst++;
			else
				s_catMainNearUpdate++;
			c->accountDirtyVisible();
			if (code == 1) {
				c->setClean();
				c->inDirtyQueue = false;
			} else {
				// Light changed mid-build: mesh is up; leave dirty
				// and queued for one more pass (never restart-loop:
				// next pass captures the new light generation).
#ifdef MCPE_TEST_LIGHT_MIDBUILD
				{
#ifdef MCPE_DEBUG_LOGS
					FILE* f = fopen("sdmc:/3ds/minecraftpe/test_edits.txt", "a");
					if (f) { fprintf(f, "CODE2_PASS chunk=%d,%d\n", c->x, c->z); fclose(f); }
#endif
				}
#endif
				c->inDirtyQueue = true;
				if (_buildFromNear || !_buildIsSecondary) {
					dirtyChunks.push_back(c);
					if (_buildFromNear)
						pendingChunkRemoved--;
				}
				// secondary-origin: still in dirtyChunks already
			}
			if (_buildChunk == c) {
				_buildChunk = NULL;
				_buildScratch.owner = NULL;
				_buildIsSecondary = false;
				_buildIsPriority = false;
				_buildFromNear = false;
				_buildIsFirstBuild = false;
			}
		};

		if (!nearChunks.empty() && nearChunks.size() > 1)
			std::sort(nearChunks.begin(), nearChunks.end(), dirtyChunkSorter);

		// Discard an in-progress build when it no longer makes sense:
		// evicted mid-build, or a priority (player-edited) chunk waits.
		auto discardBuild = [&](bool requeueNear) {
			_buildScratch.owner = NULL;
			if (requeueNear) {
				_buildChunk->inDirtyQueue = true;
				dirtyChunks.push_back(_buildChunk);
				pendingChunkRemoved--;
			}
			_buildChunk = NULL;
			_buildIsSecondary = false;
			_buildIsPriority = false;
			_buildFromNear = false;
			_buildIsFirstBuild = false;
		};
		if (_buildChunk && _buildChunk->meshEvicted)
			discardBuild(!_buildIsSecondary);
		if (_buildChunk) {
			for (int i = (int)_priorityDirtyChunks.size() - 1; i >= 0; i--) {
				Chunk* pc = _priorityDirtyChunks[i];
				if (pc && pc != _buildChunk && pc->isDirty() && !pc->meshEvicted && pc->sectionVisible) {
					discardBuild(!_buildIsSecondary);
					break;
				}
			}
		}

#if MCPE_SECOND_CORE
		// Worker offer helper (all non-priority categories): 0 = enqueued,
		// 1 = declined (main builds it now), 2 = ring full (defer queued).
		// Snapshot time is charged to rebuild ticks + budget; waiting on
		// the worker is never charged (poll is a non-blocking try).
		// Starvation guard: a section deferred >2s, or a worker that has
		// installed nothing for >750ms, falls back to a main build. The
		// stall threshold is sized for a 30%-share worker (user builds
		// request only 30% since the 80% variant hung on real 2DS
		// hardware): a main-thread build takes ~2-11ms on hardware, so
		// at 30% of core 1 a section takes ~7-33ms busy plus system
		// contention on core 1 — 750ms without a single install means
		// wedged, not merely slow. The main thread never waits on the
		// worker either way (poll is a non-blocking try, old meshes
		// stay visible while a section is deferred).
		// Player edits (priority pick) never reach here.
		auto tryWorkerOffer = [&](Chunk* c, int cat) -> int {
			if (c->meshMainOnly) {
				if (c->editGen() != c->meshMainOnlyGenEdit)
					c->meshMainOnly = false; // edited/moved since overflow
				else
					return 1;
			}
			const int wst = MeshWorker::workerState();
			if (wst != 1 && wst != 2) {
				if (!MeshWorker::ensureStarted())
					return 1; // worker unavailable: exactly build A behaviour
			}
			if (!MeshWorker::anySlotFree()) {
				const u64 now = svcGetSystemTick();
				const bool stalled = MeshWorker::lastBuiltTick() != 0
					&& (now - MeshWorker::lastBuiltTick()) > (u64)(0.750 * (double)SYSCLOCK_ARM11);
				const bool waitedLong = c->workerWaitTick != 0
					&& (now - c->workerWaitTick) > (u64)(2.0 * (double)SYSCLOCK_ARM11);
				if (!stalled && !waitedLong) {
					if (c->workerWaitTick == 0)
						c->workerWaitTick = now;
					return 2;
				}
				return 1; // starvation guard fires: main builds it now
			}
			c->setRenderContext(player, mc->options.farTerrainPreview);
			const s64 snapTick0 = (s64)svcGetSystemTick();
			const bool enqueued = MeshWorker::tryEnqueue(level, c, cat);
			const s64 snapTicks = (s64)svcGetSystemTick() - snapTick0;
			s_rebuildTicksCur += snapTicks;
			budgetLeft -= (float)snapTicks * 1000.0f / (float)SYSCLOCK_ARM11;
			if (budgetLeft < 0.0f) budgetLeft = 0.0f;
			if (enqueued) {
				c->workerWaitTick = 0;
				return 0;
			}
			return 1;
		};
#endif

		int nearCursor = (int)nearChunks.size() - 1;
		int secondaryRemoved = 0;
		bool steppedAny = false;
		while (true) {
			if (!_buildChunk) {
				Chunk* pick = NULL;
				bool pickFromNear = false;
				// 1) priority (player-edited) chunks, from the back
				while (!_priorityDirtyChunks.empty()) {
					int i = (int)_priorityDirtyChunks.size() - 1;
					Chunk* pc = _priorityDirtyChunks[i];
					_priorityDirtyChunks.erase(_priorityDirtyChunks.begin() + i);
					if (!pc)
						continue;
					pc->inPriorityQueue = false;
					if (!pc->isDirty() || pc->meshEvicted || !pc->sectionVisible)
						continue;
#if MCPE_SECOND_CORE
					pc->inMeshQueue = false; // main rebuild wins; worker result goes stale
#endif
					pick = pc;
					_buildIsPriority = true;
					break;
				}
				// 2) near chunks, closest first (sorter order from back);
				//    updates (already compiled) freeze while moving.
				while (!pick && nearCursor >= 0) {
					Chunk* c = nearChunks[nearCursor--];
					if (!c)
						continue;
#if MCPE_SECOND_CORE
					if (c->inMeshQueue) {
						// Worker build in flight: defer (never build twice).
						dirtyChunks.push_back(c);
						c->inDirtyQueue = true;
						pendingChunkRemoved--;
						continue;
					}
#endif
					if (!force && o3dsFreeze && c->isCompiled()) {
						dirtyChunks.push_back(c);
						pendingChunkRemoved--;
						continue;
					}
#if MCPE_SECOND_CORE
					// Worker offer for every eligible near section (first
					// builds AND compiled updates; freeze rule above still
					// gates compiled updates while moving). Enqueued chunks
					// stay dirty until pollResults installs/drops them;
					// inDirtyQueue is cleared (gather already removed the
					// entry) so pollResults' requeue is the only way back
					// — leaving it set would strand drops (review A).
					if (!force && level != NULL && !c->inMeshQueue) {
						const int offer = tryWorkerOffer(c, c->isCompiled() ? 1 : 0);
						if (offer == 0) {
							c->inDirtyQueue = false;
							continue;
						}
						if (offer == 2) {
							// Ring full: leave queued instead of building.
							c->inDirtyQueue = true;
							dirtyChunks.push_back(c);
							pendingChunkRemoved--;
							continue;
						}
					}
#endif
					pick = c;
					_buildIsPriority = false;
#if MCPE_SECOND_CORE
					c->workerWaitTick = 0;
#endif
					pickFromNear = true;
				}
				// 3) secondary far candidates: only as the first work
				//    of the frame (or visible-band exception), as before.
				if (!pick && (force || !steppedAny)) {
					for (int i = 0; i < count; i++) {
						Chunk* c = toAdd[i];
						if (!c)
							continue;
#ifdef __3DS__
						const bool visibleBand = c->distanceToSqr(player) <= meshEvictThresholdSqr(mc, false);
#else
						const bool visibleBand = false;
#endif
						if (!force && o3dsFreeze && !visibleBand)
							continue;
#if MCPE_SECOND_CORE
						if (c->inMeshQueue)
							continue; // in flight on worker; never build twice
						if (!force && level != NULL) {
							const int offer = tryWorkerOffer(c, c->isCompiled() ? 3 : 2);
							if (offer == 0) {
								c->inDirtyQueue = false; // compaction drops it; poll requeues drops
								toAdd[i] = NULL;
								continue;
							}
							if (offer == 2)
								continue; // ring full: stays queued in dirtyChunks
						}
#endif
						pick = c;
						_buildIsPriority = false;
#if MCPE_SECOND_CORE
						c->workerWaitTick = 0;
#endif
						_buildIsSecondary = true;
						toAdd[i] = NULL;
						break;
					}
				}
				if (!pick)
					break;
				_buildChunk = pick;
				_buildFromNear = pickFromNear;
				_buildIsFirstBuild = !pick->isCompiled();
				_buildScratch.owner = NULL; // fresh build state on step
			}
			if (budgetLeft <= 0.0f && steppedAny && !force)
				break;
			if (budgetLeft <= 0.0f && !steppedAny && !force)
				budgetLeft = 2.0f; // starvation guard: always progress
#if MCPE_SECOND_CORE_HASH
			_buildChunk->setRenderContext(player, mc->options.farTerrainPreview);
			rebuildWithHashTest(_buildChunk);
			const int code = 1;
#else
			const int code = schedStep(_buildChunk);
#endif
			steppedAny = true;
			if (code != 0) {
				const bool isSecondary = _buildIsSecondary;
				finishBuild(_buildChunk, code);
				if (isSecondary && code == 1)
					secondaryRemoved++;
			} else {
				break; // budget exhausted mid-build; resume next frame
			}
			if (budgetLeft <= 0.0f && !force)
				break;
		}
		// Deferred near chunks (cursor not consumed) go back to the queue.
		for (int i = 0; i <= nearCursor; i++) {
			Chunk* c = nearChunks[i];
			if (c) {
				dirtyChunks.push_back(c);
				pendingChunkRemoved--;
			}
		}
		(void)chunkWatch;

		// compact by removing nulls and chunks already rebuilt in secondary pass
		int cursor = 0;
		int target = 0;
		int arraySize = dirtyChunks.size();
		while (cursor != arraySize) {
			Chunk* chunk = dirtyChunks[cursor];
			if (chunk != NULL && chunk->inDirtyQueue) {
				if (target != cursor) {
					dirtyChunks[target] = chunk;
				}
				target++;
			}
			cursor++;
		}

		// trim
		if (cursor > target)
			dirtyChunks.erase(dirtyChunks.begin() + target, dirtyChunks.end());

		return pendingChunkSize == (pendingChunkRemoved + secondaryRemoved) && !_buildChunk;
	}
}

void LevelRenderer::renderHit( Player* player, const HitResult& h, int mode, /*ItemInstance*/void* inventoryItem, float a )
{
	if (mode == 0) {
		if (destroyProgress > 0) {
			Tesselator& t = Tesselator::instance;
			glEnable2(GL_BLEND);
			glBlendFunc2(GL_DST_COLOR, GL_SRC_COLOR);

			textures->loadAndBindTexture("terrain.png");
			glPushMatrix2();

			int tileId = level->getTile(h.x, h.y, h.z);
			Tile* tile = tileId > 0 ? Tile::tiles[tileId] : NULL;
			//glDisable2(GL_ALPHA_TEST);

			glPolygonOffset(-3.0f, -3.0f);
			glEnable2(GL_POLYGON_OFFSET_FILL);
			t.begin();
			t.color(1.0f, 1.0f, 1.0f, 0.5f);
			t.noColor();
			float xo = player->xOld + (player->x - player->xOld) * a;
			float yo = player->yOld + (player->y - player->yOld) * a;
			float zo = player->zOld + (player->z - player->zOld) * a;

			t.offset(-xo, -yo, -zo);
			//t.noColor();

			if (tile == NULL) tile = Tile::rock;
			const int progress = (int) (destroyProgress * 10);
			tileRenderer->tesselateInWorld(tile, h.x, h.y, h.z, 15 * 16 + progress);

			t.draw();
			t.offset(0, 0, 0);
			glPolygonOffset(0.0f, 0.0f);
			glDisable2(GL_POLYGON_OFFSET_FILL);
			//glDisable2(GL_ALPHA_TEST);
			glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glDisable2(GL_BLEND);

			glDepthMask(true);
			glPopMatrix2();
		}
	}
	//else if (inventoryItem != NULL) {
	//          glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	//          float br = ((float) (util.Mth::sin(System.currentTimeMillis() / 100.0f)) * 0.2f + 0.8f);
	//          glColor4f2(br, br, br, ((float) (util.Mth::sin(System.currentTimeMillis() / 200.0f)) * 0.2f + 0.5f));

	//          int id = textures.loadTexture("terrain.png");
	//          glBindTexture2(GL_TEXTURE_2D, id);
	//          int x = h.x;
	//          int y = h.y;
	//          int z = h.z;
	//          if (h.f == 0) y--;
	//          if (h.f == 1) y++;
	//          if (h.f == 2) z--;
	//          if (h.f == 3) z++;
	//          if (h.f == 4) x--;
	//          if (h.f == 5) x++;
	//          /*
	//           * t.begin(); t.noColor(); Tile.tiles[tileType].tesselate(level, x,
	//           * y, z, t); t.end();
	//           */
	//      }
}

void LevelRenderer::renderHitOutline( Player* player, const HitResult& h, int mode, /*ItemInstance*/void* inventoryItem, float a )
{
	if (mode == 0 && h.type == TILE) {
		glEnable2(GL_BLEND);
		glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		glColor4f2(0, 0, 0, 0.4f);
		glLineWidth(1.0f);

		glDisable2(GL_TEXTURE_2D);
		glDepthMask(false);
		float ss = 0.002f;
		int tileId = level->getTile(h.x, h.y, h.z);

		if (tileId > 0) {
			Tile::tiles[tileId]->updateShape(level, h.x, h.y, h.z);
			float xo = player->xOld + (player->x - player->xOld) * a;
			float yo = player->yOld + (player->y - player->yOld) * a;
			float zo = player->zOld + (player->z - player->zOld) * a;
			render(Tile::tiles[tileId]->getTileAABB(level, h.x, h.y, h.z).grow(ss, ss, ss).cloneMove(-xo, -yo, -zo));
		}
		glDepthMask(true);
		glEnable2(GL_TEXTURE_2D);
		glDisable2(GL_BLEND);
	}
}

void LevelRenderer::setDirty( int x0, int y0, int z0, int x1, int y1, int z1, bool priority, bool blockEdit )
{
	int _x0 = Mth::intFloorDiv(x0, CHUNK_SIZE);
	int _y0 = Mth::intFloorDiv(y0, CHUNK_SIZE);
	int _z0 = Mth::intFloorDiv(z0, CHUNK_SIZE);
	int _x1 = Mth::intFloorDiv(x1, CHUNK_SIZE);
	int _y1 = Mth::intFloorDiv(y1, CHUNK_SIZE);
	int _z1 = Mth::intFloorDiv(z1, CHUNK_SIZE);

	if (_y0 < 0) _y0 = 0;
	if (_y1 >= yChunks) _y1 = yChunks - 1;
	if (_y0 > _y1) return;

	for (int x = _x0; x <= _x1; x++) {
		int xx = x % xChunks;
		if (xx < 0) xx += xChunks;
		for (int y = _y0; y <= _y1; y++) {
			int yy = y;
			for (int z = _z0; z <= _z1; z++) {
				int zz = z % zChunks;
				if (zz < 0) zz += zChunks;

				int p = ((zz) * yChunks + (yy)) * xChunks + (xx);
				Chunk* chunk = chunks[p];
				if (blockEdit)
					chunk->noteEdit();
				// Always call setDirty: it bumps the dirty generation
				// even when already dirty (light-only changes during a
				// resumable/worker build must be noticed -> code 2 finish,
				// never lost). _dirtySinceTick only stamps the clean->dirty edge.
				chunk->setDirty();
#ifdef __3DS__
				// Evicted chunks stay dirty-but-unqueued until the sweep
				// re-queues them in range; queuing here (incl. priority)
				// would rebuild a far chunk only for the sweep to evict it.
				if (chunk->meshEvicted)
					continue;
#endif
				if (!chunk->inDirtyQueue) {
					dirtyChunks.push_back(chunk);
					chunk->inDirtyQueue = true;
				}
#ifdef __3DS__
				if (priority && !chunk->inPriorityQueue) {
					_priorityDirtyChunks.push_back(chunk);
					chunk->inPriorityQueue = true;
				}
#endif
			}
		}
	}
}

void LevelRenderer::tileChanged( int x, int y, int z)
{
	setDirty(x - 1, y - 1, z - 1, x + 1, y + 1, z + 1, true, true);
	// S2-4/S2-5: a real block change can alter the owning section's
	// solidity. setDirty() skips already-dirty chunks, so a section
	// cached solid while waiting for its rebuild then dug into kept
	// its stale "solid" cache and hid what is behind it (S2-4).
	// Refill ONLY when solidity definitely flips: cached-solid plus
	// a non-solid tile here means the section is now non-solid
	// (definite, no scan needed) and the fill must rerun. Cached
	// non-solid may have become solid -- that needs a full scan, but
	// treating it as non-solid until the next fill is the safe
	// direction (over-propagates visibility, never hides), so just
	// drop the cache for the lazy recompute in the fill. Cached
	// solid plus a solid tile stays solid. This avoids a full BFS
	// refill (and 4096-tile scans) on every grass/water/leaf tick.
	if (chunks != NULL && chunksLength > 0 && level) {
		const int cx = Mth::intFloorDiv(x, CHUNK_SIZE);
		const int cy = Mth::intFloorDiv(y, CHUNK_SIZE);
		const int cz = Mth::intFloorDiv(z, CHUNK_SIZE);
		if (cy >= 0 && cy < yChunks) {
			int xx = cx % xChunks;
			if (xx < 0) xx += xChunks;
			int zz = cz % zChunks;
			if (zz < 0) zz += zChunks;
			int p = ((zz) * yChunks + (cy)) * xChunks + (xx);
			Chunk* own = (p >= 0 && p < chunksLength) ? chunks[p] : NULL;
			if (own && own->solidCached
				&& x >= own->x && x < own->x + own->xs
				&& y >= own->y && y < own->y + own->ys
				&& z >= own->z && z < own->z + own->zs) {
				if (own->solidValue) {
					const int id = level->getTile(x, y, z);
					if (id == 0 || !Tile::solid[id]
						|| Tile::tiles[id] == (Tile*)Tile::leaves
						|| Tile::tiles[id] == (Tile*)Tile::leaves_carried) {
						own->solidValue = false;
						_sectionVisStale = true;
					}
				} else {
					own->solidCached = false;
				}
			}
		}
	}
}

void LevelRenderer::queueLightDirty( int x0, int y0, int z0, int x1, int y1, int z1 )
{
	if (!_lightDirtyPending) {
		_lightDirtyPending = true;
		_lightDirtyX0 = x0;
		_lightDirtyY0 = y0;
		_lightDirtyZ0 = z0;
		_lightDirtyX1 = x1;
		_lightDirtyY1 = y1;
		_lightDirtyZ1 = z1;
		return;
	}

	int nx0 = x0 < _lightDirtyX0 ? x0 : _lightDirtyX0;
	int ny0 = y0 < _lightDirtyY0 ? y0 : _lightDirtyY0;
	int nz0 = z0 < _lightDirtyZ0 ? z0 : _lightDirtyZ0;
	int nx1 = x1 > _lightDirtyX1 ? x1 : _lightDirtyX1;
	int ny1 = y1 > _lightDirtyY1 ? y1 : _lightDirtyY1;
	int nz1 = z1 > _lightDirtyZ1 ? z1 : _lightDirtyZ1;

	// If two unrelated light updates arrive in the same frame, a single huge
	// bounding box would dirty all chunks between them. Flush the current batch
	// first once it would cover too many chunk sections.
	int cx0 = Mth::intFloorDiv(nx0, CHUNK_SIZE);
	int cy0 = Mth::intFloorDiv(ny0, CHUNK_SIZE);
	int cz0 = Mth::intFloorDiv(nz0, CHUNK_SIZE);
	int cx1 = Mth::intFloorDiv(nx1, CHUNK_SIZE);
	int cy1 = Mth::intFloorDiv(ny1, CHUNK_SIZE);
	int cz1 = Mth::intFloorDiv(nz1, CHUNK_SIZE);
	int chunkVolume = (cx1 - cx0 + 1) * (cy1 - cy0 + 1) * (cz1 - cz0 + 1);
	if (chunkVolume > 64) {
		flushLightDirty();
		_lightDirtyPending = true;
		_lightDirtyX0 = x0;
		_lightDirtyY0 = y0;
		_lightDirtyZ0 = z0;
		_lightDirtyX1 = x1;
		_lightDirtyY1 = y1;
		_lightDirtyZ1 = z1;
		return;
	}

	_lightDirtyX0 = nx0;
	_lightDirtyY0 = ny0;
	_lightDirtyZ0 = nz0;
	_lightDirtyX1 = nx1;
	_lightDirtyY1 = ny1;
	_lightDirtyZ1 = nz1;
}

void LevelRenderer::flushLightDirty()
{
	if (!_lightDirtyPending) return;
	int x0 = _lightDirtyX0;
	int y0 = _lightDirtyY0;
	int z0 = _lightDirtyZ0;
	int x1 = _lightDirtyX1;
	int y1 = _lightDirtyY1;
	int z1 = _lightDirtyZ1;
	_lightDirtyPending = false;

	if (chunks == NULL || chunksLength <= 0) return;
	// Keep the coalesced light region prioritized so visible smooth-light changes
	// catch up without needing a nearby block placement to force a rebuild.
	setDirty(x0, y0, z0, x1, y1, z1, true);
}

void LevelRenderer::tileBrightnessChanged( int x, int y, int z )
{
	// Smooth lighting samples neighboring brightness values, including edges and
	// corners, so the mesh affected by one light-cell change is wider than the
	// cell itself. Batch it; do not push it through tileChanged(), because that
	// treats every brightness nibble like a high-priority block edit.
	const int r = Minecraft::useAmbientOcclusion ? 2 : 1;
	queueLightDirty(x - r, y - r, z - r, x + r, y + r, z + r);
}


void LevelRenderer::setTilesDirty( int x0, int y0, int z0, int x1, int y1, int z1 )
{
	setDirty(x0 - 1, y0 - 1, z0 - 1, x1 + 1, y1 + 1, z1 + 1, false, true);
}


// Cave/section culling: flood-fill visible sections from the camera
// section through non-solid sections (fully-opaque sections are marked
// visible -- their border faces may show -- but do not propagate).
// Sections never reached are completely surrounded by opaque neighbours:
// skipping their draw and rebuild is safe ONLY if the fill is correct,
// so: neighbours are located in O(1) with the same wrapped-index math
// setDirty() uses, then verified against the section's stored world
// position (the grid is a torus repositioned by resortChunks, so plain
// array neighbours are unreliable across the wrap seam); the fill
// recomputes ONLY on camera-section change, grid shift, or a real
// block change (_sectionVisStale, set by tileChanged -- light-only
// dirtying never triggers it, and hidden sections staying dirty does
// not either); if the camera is outside the grid everything is shown
// and hidden dirty sections are re-queued once. When in doubt: visible.
static Chunk* findSectionAt(Chunk** chunks, int xChunks, int yChunks, int zChunks,
	int wx, int wy, int wz)
{
	const int gx = Mth::intFloorDiv(wx, LevelRenderer::CHUNK_SIZE);
	const int gy = Mth::intFloorDiv(wy, LevelRenderer::CHUNK_SIZE);
	const int gz = Mth::intFloorDiv(wz, LevelRenderer::CHUNK_SIZE);
	if (gy < 0 || gy >= yChunks)
		return NULL;
	int xx = gx % xChunks;
	if (xx < 0) xx += xChunks;
	int zz = gz % zChunks;
	if (zz < 0) zz += zChunks;
	Chunk* c = chunks[(zz * yChunks + gy) * xChunks + xx];
	// Verify the torus invariant (stored position matches the wrapped
	// index); if it does not hold (e.g. mid-resort), treat as no
	// neighbour rather than propagating through a wrong section.
	if (wx >= c->x && wx < c->x + c->xs
		&& wy >= c->y && wy < c->y + c->ys
		&& wz >= c->z && wz < c->z + c->zs)
		return c;
	return NULL;
}

void LevelRenderer::updateSectionVisibility()
{
	if (!mc || !mc->cameraTargetPlayer || !chunks)
		return;
	Entity* player = mc->cameraTargetPlayer;

	// Fast path: camera still inside the section we filled from.
	Chunk* cam = _sectionVisCam;
	if (cam && !(player->x >= cam->x && player->x < cam->x + cam->xs
		&& player->y >= cam->y && player->y < cam->y + cam->ys
		&& player->z >= cam->z && player->z < cam->z + cam->zs))
		cam = NULL;
	if (!cam) {
		for (int i = 0; i < chunksLength; i++) {
			Chunk* c = chunks[i];
			if (player->x >= c->x && player->x < c->x + c->xs
				&& player->y >= c->y && player->y < c->y + c->ys
				&& player->z >= c->z && player->z < c->z + c->zs) {
				cam = c;
				break;
			}
		}
	}
	if (!cam) {
		// Camera outside the grid (e.g. above y=128): show everything.
		// On entering this state, re-queue sections that were hidden
		// and dirty so they finally build (once per transition).
		if (!_sectionVisShowAll) {
			_sectionVisShowAll = true;
			for (int i = 0; i < chunksLength; i++) {
				Chunk* c = chunks[i];
				if (!c->sectionVisible && c->isDirty()
					&& !c->inDirtyQueue && !c->meshEvicted) {
					dirtyChunks.push_back(c);
					c->inDirtyQueue = true;
				}
				c->sectionVisible = true;
			}
		} else {
			for (int i = 0; i < chunksLength; i++)
				chunks[i]->sectionVisible = true;
		}
		_sectionVisCam = NULL;
		_sectionVisX = INT_MAX;
		_sectionVisZ = INT_MAX;
		_bfsActive = false;
		_bfsForcedVisible = false;
		_bfsSolidOnlyRestart = false;
		_bfsQueue.clear();
		_bfsHead = 0;
		return;
	}
	_sectionVisShowAll = false;

	const bool camChanged = (cam != _sectionVisCam)
		|| cam->x != _sectionVisX || cam->z != _sectionVisZ;

	// Incremental fill: start (or restart on camera-section change),
	// then step with a ~1ms/frame budget. While filling, every
	// section stays sectionVisible=true (safe direction: brief
	// overdraw, never holes/pop-in); _bfsSeen accumulates the flood
	// result and is applied atomically on completion. A block-change
	// stale flag raised mid-fill restarts the fill once at
	// completion (same semantics as the old synchronous refill).
	if ((camChanged || _sectionVisStale) && (!_bfsActive || camChanged)) {
		_sectionVisStale = false;
		_sectionVisCam = cam;
		_sectionVisX = cam->x;
		_sectionVisZ = cam->z;
		// All-visible only for camera/block-change starts. A rerun
		// caused solely by deferred solidity keeps the previous
		// (already applied, over-visible) result -- forcing all
		// visible again would disable culling for many frames.
		_bfsForcedVisible = !_bfsSolidOnlyRestart;
		_bfsSolidOnlyRestart = false;
		for (int i = 0; i < chunksLength; i++) {
			chunks[i]->_bfsSeen = false;
			if (_bfsForcedVisible)
				chunks[i]->sectionVisible = true;
		}
		_bfsQueue.clear();
		_bfsHead = 0;
		_bfsCam = cam;
		cam->_bfsSeen = true;
		if (cam->isDirty() && !cam->inDirtyQueue && !cam->meshEvicted) {
			dirtyChunks.push_back(cam);
			cam->inDirtyQueue = true;
		}
		_bfsQueue.push_back(cam);
		_bfsActive = true;
		_bfsSolidDeferred = false;
		bfsRunsWindow()++;
	}
	if (!_bfsActive)
		return;
	if (_bfsForcedVisible)
		s_bfsAllVisFramesWindow++;

#ifdef __3DS__
	const s64 stepTick0 = (s64)svcGetSystemTick();
	const s64 bfsBudgetTicks = (s64)SYSCLOCK_ARM11 / 1000; // 1ms
	auto bfsOverBudget = [&]() { return (s64)svcGetSystemTick() - stepTick0 > bfsBudgetTicks; };
	auto bfsStepMs = [&]() { return (float)((s64)svcGetSystemTick() - stepTick0) * 1000.0f / (float)SYSCLOCK_ARM11; };
#else
	const float stepT0 = getTimeS();
	auto bfsOverBudget = [&]() { return (getTimeS() - stepT0) * 1000.0f > 1.0f; };
	auto bfsStepMs = [&]() { return (getTimeS() - stepT0) * 1000.0f; };
#endif
	// S2-5 computeSolid spread (4096 tile reads each): sections past
	// this frame's budget are treated as non-solid (propagate: safe
	// direction) and the fill restarts at completion until cached.
	// Tick-based timing (float seconds lose resolution over hours).
	int solidBudget = 12;
	int nodes = 0;
	while (_bfsHead < _bfsQueue.size()) {
		Chunk* c = _bfsQueue[_bfsHead++];
		// Solid sections are visible (border faces may show) but
		// visibility does not propagate through them. The camera
		// section always propagates.
		if (c != _bfsCam) {
			if (c->solidCached) {
				if (c->solidValue)
					continue;
			} else if (solidBudget > 0) {
				solidBudget--;
				if (c->computeSolid()) {
					// Solid node needs no expansion: safe to stop
					// the step right here (resumes at next node).
					if (bfsOverBudget())
						break;
					continue;
				}
				// Non-solid: expand below first (neighbours must
				// be enqueued before stopping).
			} else {
				_bfsSolidDeferred = true;
			}
		}
		const int cx = c->x + c->xs / 2;
		const int cy = c->y + c->ys / 2;
		const int cz = c->z + c->zs / 2;
		const int pts[6][3] = {
			{c->x - 1, cy, cz}, {c->x + c->xs, cy, cz},
			{cx, c->y - 1, cz}, {cx, c->y + c->ys, cz},
			{cx, cy, c->z - 1}, {cx, cy, c->z + c->zs},
		};
		for (int d = 0; d < 6; d++) {
			Chunk* nc = findSectionAt(chunks, xChunks, yChunks, zChunks,
				pts[d][0], pts[d][1], pts[d][2]);
			if (!nc || nc->_bfsSeen)
				continue;
			nc->_bfsSeen = true;
			if (nc->isDirty() && !nc->inDirtyQueue && !nc->meshEvicted) {
				dirtyChunks.push_back(nc);
				nc->inDirtyQueue = true;
			}
			_bfsQueue.push_back(nc);
		}
		// Check the clock after every node: computeSolid used to
		// run up to 12x before the old every-16-nodes check,
		// blowing the ~1ms budget by 4-17ms on section crossings.
		(void)nodes;
		if (bfsOverBudget())
			break;
	}
	{
		const float stepMs = bfsStepMs();
		bfsMsWindow() += stepMs;
		if (stepMs > bfsStepMaxMsWindow())
			bfsStepMaxMsWindow() = stepMs;
	}

	if (_bfsHead >= _bfsQueue.size()) {
		for (int i = 0; i < chunksLength; i++)
			chunks[i]->sectionVisible = chunks[i]->_bfsSeen;
		_bfsActive = false;
		_bfsQueue.clear();
		_bfsHead = 0;
		if (_bfsSolidDeferred || _sectionVisStale) {
			// Restart next frame with more solids cached / fresher
			// block data (same termination argument as before).
			// Solid-only reruns keep the applied visibility (see
			// the start block); block-change stale forces all-visible.
			_bfsSolidOnlyRestart = _bfsSolidDeferred && !_sectionVisStale;
			_sectionVisStale = true;
			_bfsSolidDeferred = false;
		}
	}
}

void LevelRenderer::cull( Culler* culler, float a )
{
#ifdef __3DS__
	updateSectionVisibility();
#endif
#ifdef __3DS__
	// Frustum-culling every chunk is a noticeable CPU slice. N3DS keeps the
	// previous every-other-frame cadence; O3DS does it every third frame. The
	// world fog now hides the tiny visibility delay at the far edge.
	const int cullDivisor = IsNew3DS() ? 2 : 3;
	if ((cullStep % cullDivisor) != 0) {
		cullStep++;
		return;
	}
#endif
	for (int i = 0; i < chunksLength; i++) {
		if (!chunks[i]->isEmpty()) {
			if (!chunks[i]->visible || ((i + cullStep) & 15) == 0) {
				chunks[i]->cull(culler);
			}
		}
	}
	cullStep++;
}

void LevelRenderer::skyColorChanged()
{
	for (int i = 0; i < chunksLength; i++) {
#ifdef __3DS__
		// Evicted chunks rebuild from current light data when they re-enter
		// range; dirtying/queuing them now would only waste a rebuild.
		if (chunks[i]->meshEvicted)
			continue;
#endif
		if (chunks[i]->skyLit) {
			chunks[i]->setDirty();
			// Hidden sections stay dirty but unqueued; the visibility BFS
			// re-queues them when they become visible again.
			if (!chunks[i]->inDirtyQueue && chunks[i]->sectionVisible) {
				dirtyChunks.push_back(chunks[i]);
				chunks[i]->inDirtyQueue = true;
			}
		}
	}
}

bool entityRenderPredicate(const Entity* a, const Entity* b) {
	return a->entityRendererId < b->entityRendererId;
}

void LevelRenderer::renderEntities(Vec3 cam, Culler* culler, float a) {
    if (noEntityRenderFrames > 0) {
        noEntityRenderFrames--;
        return;
    }

#ifdef __3DS__
	// Если в level нет ни одной entity и ни одного tile entity — нечего готовить
	// (prepare настраивает шрифт/матрицы/текстуры для последующего рендера).
	// На O3DS экономит несколько мс в кадре когда мобов нет рядом.
	if (!IsNew3DS() && level->getAllEntities().empty() && level->tileEntities.empty()) {
		return;
	}
#endif

	TIMER_PUSH("prepare");
    TileEntityRenderDispatcher::getInstance()->prepare(level, textures, mc->font, mc->cameraTargetPlayer, a);
    EntityRenderDispatcher::getInstance()->prepare(level, mc->font, mc->cameraTargetPlayer, &mc->options, a);

    totalEntities = 0;
    renderedEntities = 0;
    culledEntities = 0;

	Entity* player = mc->cameraTargetPlayer;
    EntityRenderDispatcher::xOff = TileEntityRenderDispatcher::xOff = (player->xOld + (player->x - player->xOld) * a);
    EntityRenderDispatcher::yOff = TileEntityRenderDispatcher::yOff = (player->yOld + (player->y - player->yOld) * a);
    EntityRenderDispatcher::zOff = TileEntityRenderDispatcher::zOff = (player->zOld + (player->z - player->zOld) * a);

	glEnableClientState2(GL_VERTEX_ARRAY);
	glEnableClientState2(GL_TEXTURE_COORD_ARRAY);

	TIMER_POP_PUSH("entities");
	const EntityList& entities = level->getAllEntities();
	totalEntities = entities.size();
	if (totalEntities > 0) {
#ifdef __3DS__
		// Reuse one heap buffer across frames — `new[]` per кадр горяч в
		// профайлере при ~50 энтити. Растим только при росте.
		static Entity** s_toRender = NULL;
		static int      s_toRenderCap = 0;
		if (totalEntities > s_toRenderCap) {
			delete[] s_toRender;
			s_toRenderCap = totalEntities + 16;
			s_toRender = new Entity*[s_toRenderCap];
		}
		Entity** toRender = s_toRender;

		// Old 3DS: жёсткий cutoff по радиусу. Frustum-culler пропускает энтити
		// на горизонте (фрустум 32m), а каждая мобка стоит на CPU как
		// прорисовка модели + лимбов + теней. Срезаем дальше 24m^2 = 576.
		// New 3DS: hard 4-chunk (64m) entity render limit, mirroring
		// the tick limit in Level::tickEntities (was: no cutoff).
		const float entCutoff = getMcpeFogEnd(mc->options.viewDistance);
		const float entCutoffSqr = entCutoff * entCutoff;
		const float camX = (float)cam.x;
		const float camY = (float)cam.y;
		const float camZ = (float)cam.z;
#else
		Entity** toRender = new Entity*[totalEntities];
#endif
		for (int i = 0; i < totalEntities; i++) {
			Entity* entity = entities[i];
#if defined(MCPE_DEBUG_LOGS) && defined(MCPE_TEST_SETTLE_LOG)
			{
				static int s_settleFrame = 0;
				static FILE* s_settleF = NULL;
				if (i == 0) {
					s_settleFrame++;
					if (!s_settleF)
						s_settleF = fopen("sdmc:/3ds/minecraftpe/sink_settle.txt", "w");
				}
				if (s_settleF && s_settleFrame <= 240 && entity->isMob() && !entity->isPlayer()) {
					float ddx = entity->x - camX, ddz = entity->z - camZ;
					const float d2 = ddx * ddx + ddz * ddz;
					if (d2 > 28.0f * 28.0f && d2 < 56.0f * 56.0f) {
						float rx = entity->xOld + (entity->x - entity->xOld) * a;
						fprintf(s_settleF, "f=%d id=%d rx=%.3f x=%.3f xOld=%.3f a=%.2f\n",
							s_settleFrame, entity->entityId, (double)rx, (double)entity->x, (double)entity->xOld, (double)a);
						fflush(s_settleF);
					}
				}
			}
#endif

#ifdef __3DS__
			{
				float dxE = entity->x - camX;
				float dyE = entity->y - camY;
				float dzE = entity->z - camZ;
				if (dxE * dxE + dyE * dyE + dzE * dzE > entCutoffSqr) continue;
			}
#endif

			if (entity->shouldRender(cam) && culler->isVisible(entity->bb))
			{
				if (entity == mc->cameraTargetPlayer && mc->options.thirdPersonView == 0 && mc->cameraTargetPlayer->isPlayer() && !((Player*)mc->cameraTargetPlayer)->isSleeping()) continue;
				if (entity == mc->cameraTargetPlayer && !mc->options.thirdPersonView)
					continue;
				if (!level->hasChunkAt(Mth::floor(entity->x), Mth::floor(entity->y), Mth::floor(entity->z)))
					continue;

				toRender[renderedEntities++] = entity;
				//EntityRenderDispatcher::getInstance()->render(entity, a);
			}
		}

		if (renderedEntities > 0) {
			std::sort(&toRender[0], &toRender[renderedEntities], entityRenderPredicate);
			for (int i = 0; i < renderedEntities; ++i) {
				EntityRenderDispatcher* disp = EntityRenderDispatcher::getInstance();
				disp->render(toRender[i], a);
			}
		}

#ifndef __3DS__
		delete[] toRender;
#endif
	}

    TIMER_POP_PUSH("tileentities");
#ifdef __3DS__
    // Tile entity cutoff на O3DS: рисуем только в пределах 24m (как и обычные
    // энтити). Печки/сундуки далеко в чанке всё равно почти не видны.
    {
        const float cx = (float)cam.x;
        const float cy = (float)cam.y;
        const float cz = (float)cam.z;
        const float teCutoff = getMcpeFogEnd(mc->options.viewDistance);
        const float teCutoffSqr = teCutoff * teCutoff;
        for (unsigned int i = 0; i < level->tileEntities.size(); i++) {
            TileEntity* te = level->tileEntities[i];
            float dxT = (float)te->x - cx;
            float dyT = (float)te->y - cy;
            float dzT = (float)te->z - cz;
            if (dxT * dxT + dyT * dyT + dzT * dzT > teCutoffSqr) continue;
            TileEntityRenderDispatcher::getInstance()->render(te, a);
        }
    }
#else
    for (unsigned int i = 0; i < level->tileEntities.size(); i++) {
        TileEntityRenderDispatcher::getInstance()->render(level->tileEntities[i], a);
    }
#endif

	glDisableClientState2(GL_VERTEX_ARRAY);
	glDisableClientState2(GL_TEXTURE_COORD_ARRAY);

	TIMER_POP();
}

std::string LevelRenderer::gatherStats1() {
	std::stringstream ss;
	ss << "C: " << renderedChunks << "/" << totalChunks << ". F: " << offscreenChunks << ", O: " << occludedChunks << ", E: " << emptyChunks << "\n";
    return ss.str();
}

//
//    /*public*/ std::string gatherStats2() {
//        return "E: " + renderedEntities + "/" + totalEntities + ". B: " + culledEntities + ", I: " + ((totalEntities - culledEntities) - renderedEntities);
//    }
//
//    int[] toRender = new int[50000];
//    IntBuffer resultBuffer = MemoryTracker.createIntBuffer(64);

void LevelRenderer::renderSky(float alpha) {
    if (mc->level->dimension->foggy) return;

    glDisable2(GL_TEXTURE_2D);
    Vec3 sc = level->getSkyColor(mc->cameraTargetPlayer, alpha);
    float sr = (float) sc.x;
    float sg = (float) sc.y;
    float sb = (float) sc.z;// + 0.5f;

    if (mc->options.anaglyph3d) {
        float srr = (sr * 30.0f + sg * 59.0f + sb * 11.0f) / 100.0f;
        float sgg = (sr * 30.0f + sg * 70.0f) / (100.0f);
        float sbb = (sr * 30.0f + sb * 70.0f) / (100.0f);

        sr = srr;
        sg = sgg;
        sb = sbb;
    }
    glColor4f2(sr, sg, Mth::Min(1.0f, sb), 1);

    //Tesselator& t = Tesselator::instance;

    glEnable2(GL_FOG);
    glColor4f2(sr, sg, sb, 1.0f);

#if defined(OPENGL_ES)
	drawArrayVT(skyBuffer, skyVertexCount);
#endif
    glEnable2(GL_TEXTURE_2D);
}

void LevelRenderer::renderClouds( float alpha ) {
	//if (!mc->level->dimension->isNaturalDimension()) return;
	glEnable2(GL_TEXTURE_2D);
	glDisable(GL_CULL_FACE);
	float yOffs = (float) (mc->player->yOld + (mc->player->y - mc->player->yOld) * alpha);
	int s = 32;
	int d = 256 / s;
	Tesselator& t = Tesselator::instance;

	//glBindTexture(GL_TEXTURE_2D, texturesloadTexture("/environment/clouds.png"));
	textures->loadAndBindTexture("environment/clouds.png");
	
	glEnable(GL_BLEND);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	Vec3 cc = level->getCloudColor(alpha);
	float cr = (float) cc.x;
	float cg = (float) cc.y;
	float cb = (float) cc.z;

	float scale = 1 / 2048.0f;

	float time = (ticks + alpha);
	float xo = mc->player->xo + (mc->player->x - mc->player->xo) * alpha + time * 0.03f;
	float zo = mc->player->zo + (mc->player->z - mc->player->zo) * alpha;
	int xOffs = Mth::floor(xo / 2048);
	int zOffs = Mth::floor(zo / 2048);
	xo -= xOffs * 2048;
	zo -= zOffs * 2048;

	float yy = /*level.dimension.getCloudHeight()*/ 128 - yOffs + 0.33f;//mc->player->y + 1;
	float uo = (float) (xo * scale);
	float vo = (float) (zo * scale);
	t.begin();

	t.color(cr, cg, cb, 0.8f);
	for (int xx = -s * d; xx < +s * d; xx += s) {
		for (int zz = -s * d; zz < +s * d; zz += s) {
			t.vertexUV((float)xx, yy, (float)zz + s, xx * scale + uo, (zz + s) * scale + vo);
			t.vertexUV((float)xx + s, yy, (float)zz + s, (xx + s) * scale + uo, (zz + s) * scale + vo);
			t.vertexUV((float)xx + s, yy, (float)zz, (xx + s) * scale + uo, zz * scale + vo);
			t.vertexUV((float)xx, yy, (float)zz, xx * scale + uo, zz * scale + vo);
		}
	}
	t.endOverrideAndDraw();
	glColor4f(1, 1, 1, 1.0f);
	glDisable(GL_BLEND);
	glEnable(GL_CULL_FACE);
}

void LevelRenderer::playSound(const std::string& name, float x, float y, float z, float volume, float pitch) {
	// @todo: deny sounds here if sound is off (rather than waiting 'til SoundEngine)
	float dd = 16;

    if (volume > 1) dd *= volume;
    if (mc->cameraTargetPlayer->distanceToSqr(x, y, z) < dd * dd) {
        mc->soundEngine->play(name, x, y, z, volume, pitch);
    }
}

void LevelRenderer::addParticle(const std::string& name, float x, float y, float z, float xa, float ya, float za, int data) {

	float xd = mc->cameraTargetPlayer->x - x;
    float yd = mc->cameraTargetPlayer->y - y;
    float zd = mc->cameraTargetPlayer->z - z;
	float distanceSquared = xd * xd + yd * yd + zd * zd;

	//Particle* p = NULL;
	//if (name == "hugeexplosion") p = new HugeExplosionSeedParticle(level, x, y, z, xa, ya, za);
	//else if (name == "largeexplode") p = new HugeExplosionParticle(textures, level, x, y, z, xa, ya, za);

	//if (p) {
	//	if (distanceSquared < 32 * 32) {
	//		mc->particleEngine->add(p);
	//	} else { delete p; }
	//	return;
	//}

    const float particleDistance = 16;
    if (distanceSquared > particleDistance * particleDistance) return;

	//static Stopwatch sw;
	//sw.start();

    if (name == "bubble") mc->particleEngine->add(new BubbleParticle(level, x, y, z, xa, ya, za));
	else if (name == "crit") mc->particleEngine->add(new CritParticle2(level, x, y, z, xa, ya, za));
	else if (name == "smoke") mc->particleEngine->add(new SmokeParticle(level, x, y, z, xa, ya, za));
    //else if (name == "note") mc->particleEngine->add(new NoteParticle(level, x, y, z, xa, ya, za));
    else if (name == "explode") mc->particleEngine->add(new ExplodeParticle(level, x, y, z, xa, ya, za));
    else if (name == "flame") mc->particleEngine->add(new FlameParticle(level, x, y, z, xa, ya, za));
    else if (name == "lava") mc->particleEngine->add(new LavaParticle(level, x, y, z));
    //else if (name == "splash") mc->particleEngine->add(new SplashParticle(level, x, y, z, xa, ya, za));
	else if (name == "largesmoke") mc->particleEngine->add(new SmokeParticle(level, x, y, z, xa, ya, za, 2.5f));
    else if (name == "reddust") mc->particleEngine->add(new RedDustParticle(level, x, y, z, xa, ya, za));
	else if (name == "iconcrack") mc->particleEngine->add(new BreakingItemParticle(level, x, y, z, xa, ya, za, Item::items[data]));
	else if (name == "snowballpoof") mc->particleEngine->add(new BreakingItemParticle(level, x, y, z, Item::snowBall));
    //else if (name == "snowballpoof") mc->particleEngine->add(new BreakingItemParticle(level, x, y, z, Item::snowBall));
    //else if (name == "slime") mc->particleEngine->add(new BreakingItemParticle(level, x, y, z, Item::slimeBall));
    //else if (name == "heart") mc->particleEngine->add(new HeartParticle(level, x, y, z, xa, ya, za));

	//sw.stop();
	//sw.printEvery(50, "add-particle-string");
}

void LevelRenderer::addParticle(ParticleType::Id name, float x, float y, float z, float xa, float ya, float za, int data) {
	float xd = mc->cameraTargetPlayer->x - x;
	float yd = mc->cameraTargetPlayer->y - y;
	float zd = mc->cameraTargetPlayer->z - z;

	const float particleDistance = 16;
	if (xd * xd + yd * yd + zd * zd > particleDistance * particleDistance) return;

	//static Stopwatch sw;
	//sw.start();

	//Particle* p = NULL;

	if (name == ParticleType::bubble)		mc->particleEngine->add( new BubbleParticle(level, x, y, z, xa, ya, za) );
	else if (name == ParticleType::crit)		mc->particleEngine->add(new CritParticle2(level, x, y, z, xa, ya, za) );
	else if (name == ParticleType::smoke)		mc->particleEngine->add(new SmokeParticle(level, x, y, z, xa, ya, za) );
	else if (name == ParticleType::explode)		mc->particleEngine->add( new ExplodeParticle(level, x, y, z, xa, ya, za) );
	else if (name == ParticleType::flame)		mc->particleEngine->add( new FlameParticle(level, x, y, z, xa, ya, za) );
	else if (name == ParticleType::lava)		mc->particleEngine->add( new LavaParticle(level, x, y, z) );
	else if (name == ParticleType::largesmoke)	mc->particleEngine->add( new SmokeParticle(level, x, y, z, xa, ya, za, 2.5f) );
	else if (name == ParticleType::reddust)		mc->particleEngine->add( new RedDustParticle(level, x, y, z, xa, ya, za) );
	else if (name == ParticleType::iconcrack)	mc->particleEngine->add( new BreakingItemParticle(level, x, y, z, xa, ya, za, Item::items[data]) );
	else if (name == ParticleType::snowballpoof) mc->particleEngine->add(new BreakingItemParticle(level, x, y, z, Item::snowBall));
}

void LevelRenderer::renderHitSelect( Player* player, const HitResult& h, int mode, /*ItemInstance*/void* inventoryItem, float a )
{
	//if (h.type == TILE) LOGI("type: %s @ (%d, %d, %d)\n", Tile::tiles[level->getTile(h.x, h.y, h.z)]->getDescriptionId().c_str(), h.x, h.y, h.z);

	if (mode == 0) {

		Tesselator& t = Tesselator::instance;
		glEnable2(GL_BLEND);
		glDisable2(GL_TEXTURE_2D);
		glBlendFunc2(GL_SRC_ALPHA, GL_ONE);
		glBlendFunc2(GL_DST_COLOR, GL_SRC_COLOR);
		glEnable2(GL_DEPTH_TEST);

		textures->loadAndBindTexture("terrain.png");
		
		int tileId = level->getTile(h.x, h.y, h.z);
		Tile* tile = tileId > 0 ? Tile::tiles[tileId] : NULL;
		glDisable2(GL_ALPHA_TEST);

		//LOGI("block: %d - %d (%s)\n", tileId, level->getData(h.x, h.y, h.z), tile==NULL?"null" : tile->getDescriptionId().c_str() );

		const float br = 0.65f;
		glColor4f2(br * 1.0f, br * 1.0f, br * 1.0f, br * 1.0f);
		glPushMatrix2();

		//glPolygonOffset(-.3f, -.3f);
		glPolygonOffset(-1.f, -1.f); //Implementation dependent units
		glEnable2(GL_POLYGON_OFFSET_FILL);
		float xo = player->xOld + (player->x - player->xOld) * a;
		float yo = player->yOld + (player->y - player->yOld) * a;
		float zo = player->zOld + (player->z - player->zOld) * a;

		t.begin();
		t.offset(-xo, -yo, -zo);
		t.noColor();

		if (tile == NULL) tile = Tile::rock;
		tileRenderer->tesselateInWorld(tile, h.x, h.y, h.z);

		t.draw();
		t.offset(0, 0, 0);
		glPolygonOffset(0.0f, 0.0f);

		glDisable2(GL_POLYGON_OFFSET_FILL);
		glEnable2(GL_TEXTURE_2D);

		glDepthMask(true);
		glPopMatrix2();

		glEnable2(GL_ALPHA_TEST);
		glDisable2(GL_BLEND);
	}
}

void LevelRenderer::onGraphicsReset()
{
	generateSky();

	// Get new buffers
#ifdef OPENGL_ES
	glGenBuffers2(numListsOrBuffers, chunkBuffers);
#else
	chunkLists = glGenLists(numListsOrBuffers);
#endif

	// Rebuild
	allChanged();
}

void LevelRenderer::entityAdded( Entity* entity )
{
	if (!entity->isPlayer())
		return;

	// Hack to (hopefully) get the players to show
	EntityRenderDispatcher::getInstance()->onGraphicsReset();
}

int _t_keepPic = -1;

void LevelRenderer::takePicture( TripodCamera* cam, Entity* entity )
{
	// Push old values
	Mob* oldCameraEntity = mc->cameraTargetPlayer;
	bool hideGui = mc->options.hideGui;
	bool thirdPerson = mc->options.thirdPersonView;

	// @huge @attn: This is highly illegal, super temp!
	mc->cameraTargetPlayer = (Mob*)cam;
	mc->options.hideGui = true;
	mc->options.thirdPersonView = false;

	mc->gameRenderer->renderLevel(0);

	// Pop values back
	mc->cameraTargetPlayer = oldCameraEntity;
	mc->options.hideGui = hideGui;
	mc->options.thirdPersonView = thirdPerson;

	_t_keepPic = -1;

	// Save image
	static char filename[256];
	sprintf(filename, "%s/games/com.mojang/img_%.4d.jpg", mc->externalStoragePath.c_str(), getTimeMs());

	mc->platform()->saveScreenshot(filename, mc->width, mc->height);
}

void LevelRenderer::levelEvent(Player* player, int type, int x, int y, int z, int data) {
	switch (type) {    
	case LevelEvent::SOUND_OPEN_DOOR:
        if (Mth::random() < 0.5f) {
            level->playSound(x + 0.5f, y + 0.5f, z + 0.5f, "random.door_open", 1, level->random.nextFloat() * 0.1f + 0.9f);
        } else {
            level->playSound(x + 0.5f, y + 0.5f, z + 0.5f, "random.door_close", 1, level->random.nextFloat() * 0.1f + 0.9f);
        }
        break;
	}
}
