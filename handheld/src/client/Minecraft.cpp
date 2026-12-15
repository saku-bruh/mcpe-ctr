#include "Minecraft.h"
#include <stdarg.h>
#ifdef __3DS__
#include <malloc.h>
#include <3ds.h>
#endif
#ifdef __3DS__
#include "../util/CtrFrameTiming.h"
#include "../util/CheckNew3DS.h"
#endif

#if defined(APPLE_DEMO_PROMOTION)
    #define NO_NETWORK
#endif

#if defined(RPI)
	#define CREATORMODE
#endif

#include "../network/RakNetInstance.h"
#include "../network/ClientSideNetworkHandler.h"
#include "../network/ServerSideNetworkHandler.h"
//#include "../network/Packet.h"
#include "../world/entity/player/Inventory.h"
#include "../world/level/chunk/ChunkCache.h"
#include "../world/level/tile/Tile.h"
#include "../world/level/storage/LevelStorageSource.h"
#include "../world/level/storage/LevelStorage.h"
#include "player/input/KeyboardInput.h"
#ifndef STANDALONE_SERVER
#include "player/input/touchscreen/TouchInputHolder.h"
#endif
#include "player/LocalPlayer.h"
#include "gamemode/CreativeMode.h"
#include "gamemode/SurvivalMode.h"
#include "player/LocalPlayer.h"
#ifndef STANDALONE_SERVER
#include "particle/ParticleEngine.h"
#include "gui/Screen.h"
#include "gui/Font.h"
#include "gui/screens/RenameMPLevelScreen.h"
#include "gui/screens/ProgressScreen.h"
#include "sound/SoundEngine.h"
#endif
#include "../platform/CThread.h"
#include "../platform/input/Mouse.h"
#include "../AppPlatform.h"
#include "../Performance.h"
#include "../LicenseCodes.h"
#include "../util/PerfTimer.h"
#include "../util/PerfRenderer.h"
#include "player/input/MouseBuildInput.h"

#include "../world/Facing.h"

#include "../network/packet/PlaceBlockPacket.h"

#include "player/input/IInputHolder.h"

// Tick sub-stage windows for the perf line (read+reset by
// main_ctr.h's writePerfLogFrame): HW trapdoor-area spikes had
// tickmax 84-122 ms with every existing sub-timer idle; these
// two untimed segments (player/gameMode, particles) are the
// remaining suspects, so name them in the next HW log.
float g_gameModeMsWin = 0.0f, g_gameModeMsWinMax = 0.0f;
float g_particleMsWin = 0.0f, g_particleMsWinMax = 0.0f;
#ifndef STANDALONE_SERVER
#include "player/input/touchscreen/TouchscreenInput.h"

#include "player/input/ControllerTurnInput.h"
#include "player/input/XperiaPlayInput.h"
#endif
#if defined(__SWITCH__)
#include "player/input/NxInput.h"
#endif
#if defined(__3DS__)
#include "player/input/ctr_input.h"
#endif
#if defined(__VITA__)
#include "player/input/VitaInput.h"
#include <psp2/power.h>
#endif

#include "player/input/MouseTurnInput.h"
#include "../world/entity/MobFactory.h"
#include "../world/level/MobSpawner.h"
#include "../util/Mth.h"
#include "../network/packet/InteractPacket.h"
#ifndef STANDALONE_SERVER
#include "gui/screens/PrerenderTilesScreen.h"
#include "renderer/Textures.h"
#include "gui/screens/DeathScreen.h"
#endif

#include "../network/packet/RespawnPacket.h"
#include "IConfigListener.h"
#include "../world/entity/MobCategory.h"
#ifndef STANDALONE_SERVER
#include "gui/screens/FurnaceScreen.h"
#endif
#include "../world/Difficulty.h"
#include "../server/ServerLevel.h"
#ifdef CREATORMODE
#include "../server/CreatorLevel.h"
#endif
#include "../network/packet/AdventureSettingsPacket.h"
#include "../network/packet/SetSpawnPositionPacket.h"
#include "../network/command/CommandServer.h"
#include "gamemode/CreatorMode.h"
#ifndef STANDALONE_SERVER
#include "gui/screens/ArmorScreen.h"
#endif
#include "../world/level/levelgen/synth/ImprovedNoise.h"
#ifndef STANDALONE_SERVER
#include "renderer/tileentity/TileEntityRenderDispatcher.h"
#endif

#ifndef STANDALONE_SERVER
#include "renderer/ptexture/DynamicTexture.h"
#include "renderer/GameRenderer.h"
#include "renderer/ItemInHandRenderer.h"
#include "renderer/LevelRenderer.h"
#include "renderer/entity/EntityRenderDispatcher.h"
#include "gui/Screen.h"
#include "gui/Font.h"
#include "gui/screens/RenameMPLevelScreen.h"
#include "gui/screens/ProgressScreen.h"
#include "sound/SoundEngine.h"
#endif

static void checkGlError(const char* tag) {
#ifdef GLDEBUG
	while (1) {
        const int errCode = glGetError();
        if (errCode == GL_NO_ERROR) break;

		LOGE("################\nOpenGL-error @ %s : #%d\n", tag, errCode);
	}
#endif /*GLDEBUG*/
}

static void flushLogOutput()
{
	fflush(stdout);
	fflush(stderr);
}

/*static*/
const char* Minecraft::progressMessages[] = {
	"Locating server",
	"Building terrain",
	"Preparing",
	"Saving chunks"
};

int Minecraft::customDebugId = Minecraft::CDI_NONE;

#if defined(_MSC_VER)
	#pragma warning( disable : 4355 ) // 'this' pointer in initialization list which is perfectly legal
#endif

bool Minecraft::useAmbientOcclusion = false;

Minecraft::Minecraft()
:	user(NULL),
	level(NULL),
	player(NULL),
	cameraTargetPlayer(NULL),
	levelRenderer(NULL),
	gameRenderer(NULL),
#ifndef STANDALONE_SERVER
	particleEngine(NULL),
	_perfRenderer(NULL),
#endif
	_commandServer(NULL),
#ifndef STANDALONE_SERVER
	textures(NULL),
#endif
	lastTickTime(-1),
	lastTime(0),
	ticksSinceLastUpdate(0),
	gameMode(NULL),
	mouseGrabbed(true),
	missTime(0),
	pause(false),
	_running(false),
	timer(20),
#ifndef STANDALONE_SERVER
	gui(this),
#endif
	netCallback(NULL),
#ifndef STANDALONE_SERVER
	screen(NULL),
	font(NULL),
#endif
	screenMutex(false),
#ifndef STANDALONE_SERVER
	scheduledScreen(NULL),
	hasScheduledScreen(false),
#endif
	_leavingGame(false),
	_exitSaveDone(false),
	_exitAfterSave(false),
	_leaveRenameLevel(false),
	_leaveSaveRetries(0),
	_leaveSavePrevLeft(-1),
	_leaveStageT0(0),
	_leaveLongestPollMs(0),
	_leaveLastProgLogMs(0),
#ifndef STANDALONE_SERVER
	soundEngine(NULL),
#endif
	ticks(0),
	isGeneratingLevel(false),
	_worldOpenRefused(false),
	_loaderAbort(false),
	_hasSignaledGeneratingLevelFinished(true),
	generateLevelThread(NULL),
	progressStagePercentage(0),
	progressStageStatusId(0),
	isLookingForMultiplayer(false),
	_licenseId(LicenseCodes::WAIT_PLATFORM_NOT_READY),
	inputHolder(0),
	_supportsNonTouchscreen(false),
#ifndef STANDALONE_SERVER
	screenChooser(this),
#endif
	width(1), height(1),
	//_respawnPlayerTicks(-1),
#ifdef __APPLE__
    _isSuperFast(false),
#endif
	_powerVr(false),
	commandPort(4711),
	reserved_d1(0),reserved_d2(0),
	reserved_f1(0),reserved_f2(0)
{
//#ifdef ANDROID

#if defined(NO_NETWORK)
    raknetInstance = new IRakNetInstance();
#else
	raknetInstance = new RakNetInstance();
#endif
#ifndef STANDALONE_SERVER
	soundEngine = new SoundEngine(20.0f);
	soundEngine->init(this, &options);
#endif
	//setupPieces();
}

#if defined(__3DS__) && defined(MCPE_DEBUG_LOGS)
static void mcDtorLog(const char* msg) {
	FILE* f = fopen("sdmc:/3ds/minecraftpe/exit_log.txt", "a");
	if (f) { fputs(msg, f); fputc('\n', f); fclose(f); }
}

// Formatted exit-log lines for the exit-save path. LOGI goes to guest
// printf, invisible in Azahar; exit_log.txt is what a tester (and a
// hardware bug report) can actually read. Same file/format as
// mcDtorLog above. Stages are logged BEFORE and AFTER each blocking
// step with elapsed ms, so a hang names the exact step that froze.
static void exitSaveLog(const char* fmt, ...) {
	char buf[256];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	mcDtorLog(buf);
}
#else
static inline void mcDtorLog(const char*) {}
static inline void exitSaveLog(const char*, ...) {}
#endif

// Delete a LevelStorage safely: stop its IO thread FIRST. If the
// stop times out (thread detached, still running), do NOT delete:
// the storage object stays alive (leaked, bounded, logged) because
// the detached thread still references its queue/mutexes/RegionFile
// -- deleting it would be a use-after-free. The destructor cannot
// make this decision (members are destroyed regardless), so it
// belongs here at every delete site.
static void deleteLevelStorageChecked(LevelStorage* st)
{
	if (!st)
		return;
	if (!st->stopIoThread()) {
		LOGE("Minecraft: storage delete SKIPPED (IO thread still running after stop timeout); leaking storage object\n");
		exitSaveLog("[EXIT] storage: delete SKIPPED (IO thread still running); storage leaked");
		return;
	}
	delete st;
}

Minecraft::~Minecraft()
{
	mcDtorLog("[~Minecraft] delete netCallback");
	delete netCallback;
	mcDtorLog("[~Minecraft] delete raknetInstance");
	delete raknetInstance;
#ifndef STANDALONE_SERVER
	mcDtorLog("[~Minecraft] delete levelRenderer");
	delete levelRenderer;
	mcDtorLog("[~Minecraft] delete gameRenderer");
	delete gameRenderer;
	mcDtorLog("[~Minecraft] delete particleEngine");
	delete particleEngine;

	mcDtorLog("[~Minecraft] delete soundEngine");
	delete soundEngine;
#endif
	mcDtorLog("[~Minecraft] delete gameMode");
	delete gameMode;
#ifndef STANDALONE_SERVER
	mcDtorLog("[~Minecraft] delete font");
	delete font;
	mcDtorLog("[~Minecraft] delete textures");
	delete textures;

	if (screen != NULL) {
		mcDtorLog("[~Minecraft] delete screen");
		delete screen;
		screen = NULL;
	}
#endif
	if (level != NULL) {
		mcDtorLog("[~Minecraft] level->saveGame");
		level->saveGame();
		if (level->getChunkSource()) {
			mcDtorLog("[~Minecraft] level saveAll");
			level->getChunkSource()->saveAll(true);
		}
		mcDtorLog("[~Minecraft] delete levelStorage");
		deleteLevelStorageChecked(level->getLevelStorage());
		mcDtorLog("[~Minecraft] delete level");
		delete level;
		level = NULL;
	}

	//delete player;
	mcDtorLog("[~Minecraft] delete user");
	delete user;
	mcDtorLog("[~Minecraft] delete inputHolder");
	delete inputHolder;

	mcDtorLog("[~Minecraft] delete storageSource");
	delete storageSource;
	mcDtorLog("[~Minecraft] delete _perfRenderer");
	delete _perfRenderer;
	mcDtorLog("[~Minecraft] delete _commandServer");
	delete _commandServer;

	mcDtorLog("[~Minecraft] clearStaticTestMobs");
	MobFactory::clearStaticTestMobs();
#ifndef STANDALONE_SERVER
	mcDtorLog("[~Minecraft] EntityRenderDispatcher::destroy");
	EntityRenderDispatcher::destroy();
#endif
	mcDtorLog("[~Minecraft] done");
}

// Only called by server
void Minecraft::selectLevel( const std::string& levelId, const std::string& levelName, const LevelSettings& settings )
{
#if defined(CREATORMODE)
	level = new CreatorLevel(
#else
	level = new ServerLevel(
#endif
		storageSource->selectLevel(levelId, false),
		levelName,
		settings,
		SharedConstants::GeneratorVersion);

	// note: settings is useless beyond this point, since it's
	//       either copied to LevelData (or LevelData read from file)
	setLevel(level, "Generating level");
	setIsCreativeMode(level->getLevelData()->getGameType() == GameType::Creative);
	_running = true;
}

void Minecraft::setLevel(Level* level, const std::string& message /* ="" */, LocalPlayer* forceInsertPlayer /* = NULL */) {
	cameraTargetPlayer = NULL;
	LOGI("Seed is %ld\n", level->getSeed());

	if (level != NULL) {
		level->raknetInstance = raknetInstance;
        gameMode->initLevel(level);

		if (!player && forceInsertPlayer)
		{
			player = forceInsertPlayer;
			player->resetPos(false);
			//level->addEntity(forceInsertPlayer);
		}
		else if (player != NULL) {
			player->resetPos(false);
			if (level != NULL) {
				level->addEntity(player);
			}
		}
		this->level = level;
		_worldOpenRefused = false;
		_loaderAbort = false;
		_hasSignaledGeneratingLevelFinished = false;
#ifdef STANDALONE_SERVER
		const bool threadedLevelCreation = false;
#else
		const bool threadedLevelCreation = true;
#endif

		if (threadedLevelCreation) {
			// Threaded
			// "Lock"
			isGeneratingLevel = true;
			generateLevelThread = new CThread(Minecraft::prepareLevel_tspawn, this);
		} else {
			// Non-threaded
			generateLevel("Currently not used", level);
		}
    } else {
        player = NULL;
    }

    this->lastTickTime = 0;
	this->_running = true;
}

#ifdef MCPE_DEBUG_LOGS
// Quit-stage timing to SD (perf_log.txt, same file as loadstage): if quit
// to title ever hangs again on hardware, the last stage printed names the
// blocking step (deadlock rule-out). Append-only, main thread, few lines.
static void leaveStageLog(const char* stage, int t0ms)
{
	const int ms = (int)getTimeMs() - t0ms;
	LOGI("leavestage %s %dms\n", stage, ms);
	FILE* f = fopen("sdmc:/3ds/minecraftpe/perf_log.txt", "a");
	if (f) {
		fprintf(f, "leavestage %s %d\n", stage, ms);
		fclose(f);
	}
}

// One perf_log line (no timing math): leave-save diagnostics so the
// next hardware log names the cause (IO thread alive? memory at
// quit? write counters? longest main-thread poll?). Call sparingly
// (leave start, ~1/s progress, finish) -- never per chunk.
static void leaveInfoLog(const char* line)
{
	LOGI("%s\n", line);
	FILE* f = fopen("sdmc:/3ds/minecraftpe/perf_log.txt", "a");
	if (f) {
		fprintf(f, "%s\n", line);
		fclose(f);
	}
}
#else
static inline void leaveStageLog(const char*, int) {}
static inline void leaveInfoLog(const char*) {}
#endif

void Minecraft::leaveGame(bool renameLevel /*=false*/)
{
	if (_leavingGame)
		return;
	if (isGeneratingLevel || !_hasSignaledGeneratingLevelFinished)
		return;

	isGeneratingLevel = false;
	_leavingGame = true;
	_leaveRenameLevel = renameLevel;
	_leaveSaveRetries = 0;
	// INT_MAX, not -1: the first poll cycle with left>0 must count as
	// progress. With prev=-1 it counted as no-progress and the retry
	// path reset+rebuilt the pending list -- dropping tracked chunks
	// (unsaved==false, already off unsavedChunkList) forever. That
	// mattered most in the no-IO-thread mode where ioIdle() is
	// always true and every cycle looks like a drain.
	_leaveSavePrevLeft = 0x7fffffff;
	_leaveLongestPollMs = 0;
	_leaveLastProgLogMs = 0;
	_leaveStageT0 = (int)getTimeMs();
	leaveStageLog("begin", _leaveStageT0);
	{
		int alive = 0, written = 0, failed = 0, maxW = 0, lastMs = 0, lastOk = 0;
		int ioDepth0 = 0, ioBusy0 = 0, ioSince0 = 0, ioTimeout0 = 0;
		ChunkSource* cs0 = level ? level->getChunkSource() : NULL;
		if (cs0)
			cs0->getIoLeaveStats(alive, written, failed, maxW, lastMs, lastOk, ioDepth0, ioBusy0, ioSince0, ioTimeout0);
		char buf[192];
#ifdef __3DS__
		{
			struct mallinfo mi = mallinfo();
			snprintf(buf, sizeof(buf), "leaveio ioThread=%d heapFreeKB=%.0f heapUsedKB=%.0f linFreeKB=%.0f",
				alive, (double)mi.fordblks / 1024.0, (double)mi.uordblks / 1024.0,
				(double)linearSpaceFree() / 1024.0);
		}
#else
		snprintf(buf, sizeof(buf), "leaveio ioThread=%d (no mallinfo off-3DS)", alive);
#endif
		leaveInfoLog(buf);
	}

	LOGI("RakNet disconnect\n");
	raknetInstance->disconnect();
	leaveStageLog("disconnect", _leaveStageT0);

#ifndef STANDALONE_SERVER
	// Show "Saving world" and drive the save from SavingWorldScreen::tick
	// so frames keep presenting while the IO thread drains (the old
	// synchronous ~21 MB force-write here froze quit-to-title).
	setScreen(new SavingWorldScreen());
#else
	beginLeaveSave();
	while (!pollLeaveSave()) {
	}
	finishLeaveGame(renameLevel);
#endif
}

void Minecraft::beginLeaveSave()
{
	const int t0 = (int)getTimeMs();
	bool saveLevel = level && (!level->isClientSide || _leaveRenameLevel);

	if (saveLevel) {
		LOGI("level->saveGame\n");
		level->saveGame();
		leaveStageLog("saveGame", t0);
		const int t1 = (int)getTimeMs();
		// Build the gradual-save pending list; pollLeaveSave feeds it
		// to the IO thread a few chunks per tick.
		int queued = level->getChunkSource()
			? level->getChunkSource()->beginQuitSave() : 0;
		char stageName[32];
		snprintf(stageName, sizeof(stageName), "queueEdited%d", queued);
		leaveStageLog(stageName, t1);
		LOGI("Quit: %d edited chunks to save\n", queued);
	}
}

int Minecraft::quitSaveRemaining()
{
	ChunkSource* cs = level ? level->getChunkSource() : NULL;
	return cs ? cs->quitSavePendingCount() : 0;
}

bool Minecraft::pollLeaveSave()
{
	ChunkSource* cs = level ? level->getChunkSource() : NULL;
	if (!cs) {
		leaveStageLog("drained", _leaveStageT0);
		return true;
	}
	const int pollT0 = (int)getTimeMs();
	// Feed the IO queue gradually. With the IO thread alive this
	// never waits on SD (queue depth capped inside queueQuitBatch,
	// ensureRegionOpen is lock-free once open, save() never falls
	// back to a synchronous write while the IO thread lives). With
	// no IO thread, writes are synchronous on this thread: one chunk
	// per poll bounds the per-frame stall.
	int alive = 0, ioWritten = 0, ioFailed = 0, ioMaxW = 0, ioLastMs = 0, ioLastOk = 0;
	int ioDepth = 0, ioBusy = 0, ioSinceDone = 0, ioTimeoutWakes = 0;
	cs->getIoLeaveStats(alive, ioWritten, ioFailed, ioMaxW, ioLastMs, ioLastOk, ioDepth, ioBusy, ioSinceDone, ioTimeoutWakes);
	cs->queueQuitBatch(alive ? 4 : 1);
	const int pollMs = (int)getTimeMs() - pollT0;
	if (pollMs > _leaveLongestPollMs)
		_leaveLongestPollMs = pollMs;
	// Progress diagnostics to perf_log, throttled to ~1/s and only
	// from here (screen tick, <=1 poll per presented frame): cheap,
	// off the SD critical path, names the cause on hardware.
	if (pollT0 - _leaveLastProgLogMs >= 1000) {
		_leaveLastProgLogMs = pollT0;
		char buf[256];
		char ioJobDesc[64];
		cs->getIoBusyDesc(ioJobDesc, sizeof(ioJobDesc));
		snprintf(buf, sizeof(buf),
			"leaveprog left=%d alive=%d ioW=%d ioF=%d maxWriteMs=%d lastWriteMs=%d lastOk=%d longestPollMs=%d ioDepth=%d ioBusy=%d ioSinceDoneMs=%d ioTimeoutWakes=%d ioJob=%s",
			cs->quitSavePendingCount() + cs->countEditedUnsaved(), alive,
			ioWritten, ioFailed, ioMaxW, ioLastMs, ioLastOk, _leaveLongestPollMs,
			ioDepth, ioBusy, ioSinceDone, ioTimeoutWakes, ioJobDesc);
		leaveInfoLog(buf);
	}
	if (!cs->ioIdle())
		return false;
	// Queue drained: apply completions (failed writes re-dirty their
	// chunk), then retry anything still pending/unsaved (bounded).
	cs->flush();
	const int left = cs->quitSavePendingCount() + cs->countEditedUnsaved();
	if (left > 0) {
		// S2-2: a normal gradual batch (4/tick) also leaves chunks
		// pending after a drain -- that is progress, not failure.
		// Without the IO thread ioIdle() is always true, so every
		// batch looked like a failed drain and quit gave up after
		// ~16 chunks. Only count a retry when a whole cycle made
		// no progress (writes actually failing).
		const bool progress = (_leaveSavePrevLeft >= 0 && left < _leaveSavePrevLeft);
		_leaveSavePrevLeft = left;
		if (progress) {
			_leaveSaveRetries = 0;
			return false;
		}
		if (_leaveSaveRetries < 3) {
			_leaveSaveRetries++;
			LOGI("Quit: retrying %d edited chunks (attempt %d)\n",
				left, _leaveSaveRetries);
			cs->resetQuitSave();
			cs->beginQuitSave();
			return false;
		}
	}
	if (left > 0)
		LOGE("Quit: %d edited chunks unsaved after retries (giving up)\n", left);
	leaveStageLog("drained", _leaveStageT0);
	{
		char buf[128];
		snprintf(buf, sizeof(buf), "leaveio done longestPollMs=%d retries=%d", _leaveLongestPollMs, _leaveSaveRetries);
		leaveInfoLog(buf);
	}
	return true;
}

// Exit save for paths that never run ~Minecraft (START+SELECT in
// main_ctr.h, HOME close when aptMainLoop() returns false). Both used
// to skip saveEditedOnly entirely: START+SELECT only drained writes
// already queued (flush), HOME close saved nothing, and level data
// was never written on either path -- edits since the last autosave
// were lost. This mirrors the save part of ~Minecraft exactly:
// level->saveGame() (entities + level.dat via saveLevelData), then
// ChunkSource::saveAll(true) -> storage saveEditedOnly, which drains
// quitSavePending first (S2-1), then tracked edited chunks, then
// grid edited chunks, with neighbours seeded from every edited chunk
// (S2-3), and flushes the IO queue before returning. Async write
// failures re-dirty their chunk during that drain, so re-run while
// edited chunks remain unsaved: bounded rounds and a wall-clock
// budget. The budget bounds RETRIES only; the first saveAll always
// runs to completion (edited-only set; duration logged below for
// measurement). How long the system grants on HOME close before
// killing the process is UNKNOWN (no apt documentation in-tree) --
// on hardware the logged ms is what tells us if we are inside it.
void Minecraft::saveGameOnExit()
{
	if (_exitSaveDone)
		return;
	if (!level) {
		_exitSaveDone = true; // no level now or later on this exit path
		return;
	}
	// Loading race guard -- the same state leaveGame() refuses.
	// setLevel() assigns level, then the loader thread fills it
	// (prepareLevel_tspawn -> generateLevel) while this thread renders
	// the ProgressScreen. Serializing chunks here would race the
	// loader on the same chunk objects, and level->saveGame() would
	// write a half-loaded world's level.dat. Nothing can have been
	// edited yet (input is consumed by ProgressScreen, the player
	// spawns at _levelGenerated), so skip the full save. Still flush
	// writes already queued (the pre-existing START+SELECT behaviour):
	// the IO thread owns RegionFile writes, readChunk and
	// writeChunkBytes both run under regionMutex, and level.dat is
	// write-new-then-rename on the IO thread, so draining beside the
	// loader cannot tear either file. On process exit the loader
	// thread is simply terminated with the process; it only reads
	// RegionFile (mutex-guarded) and generates in memory -- all file
	// writes go through the IO thread or the main thread, both
	// drained by the flushes here. Do NOT set _exitSaveDone: we
	// skipped the save, we did not perform it.
	if (isGeneratingLevel || !_hasSignaledGeneratingLevelFinished) {
		exitSaveLog("[EXIT] saveGameOnExit: level still generating; flush only");
		ChunkSource* cs = level->getChunkSource();
		if (cs)
			cs->flush();
		exitSaveLog("[EXIT] saveGameOnExit: loading flush done");
		return;
	}
	// _leavingGame ("Saving world...") needs no special case: both
	// pollLeaveSave() and this run on the main thread, so they cannot
	// interleave. queueQuitBatch pops chunks it has queued, so
	// saveEditedOnly below writes only what is still pending, and
	// saveAll's flush drains the snapshots pollLeaveSave queued.
	_exitSaveDone = true;
	const int t0 = (int)getTimeMs();
	exitSaveLog("[EXIT] saveGameOnExit: begin (leavingGame=%d)", _leavingGame ? 1 : 0);
	exitSaveLog("[EXIT] saveGameOnExit: level->saveGame() begin");
	level->saveGame();
	exitSaveLog("[EXIT] saveGameOnExit: level->saveGame() done +%dms", (int)getTimeMs() - t0);
	ChunkSource* cs = level->getChunkSource();
	if (cs) {
		exitSaveLog("[EXIT] saveGameOnExit: saveAll#1 begin (pendingQuit=%d editedUnsaved=%d)",
			cs->quitSavePendingCount(), cs->countEditedUnsaved());
		cs->saveAll(true);
		exitSaveLog("[EXIT] saveGameOnExit: saveAll#1 done +%dms (pendingQuit=%d editedUnsaved=%d)",
			(int)getTimeMs() - t0, cs->quitSavePendingCount(), cs->countEditedUnsaved());
		for (int round = 1; round < 3; ++round) {
			const int left = cs->quitSavePendingCount() + cs->countEditedUnsaved();
			if (left <= 0)
				break;
			const int elapsed = (int)getTimeMs() - t0;
			// No time-budget break: dropping remaining edits to meet
			// an unknown HOME-close grace would lose data silently.
			// Rounds are bounded (3); each pass waits for IO slots
			// and flushes, so leftovers here mean real write failures.
			if (elapsed > 8000) {
				exitSaveLog("[EXIT] saveGameOnExit: %d edited chunks unsaved after %dms (continuing, no drop)", left, elapsed);
			}
			exitSaveLog("[EXIT] saveGameOnExit: retry %d begin (%d edited chunks left, +%dms)", round, left, elapsed);
			cs->saveAll(true);
			exitSaveLog("[EXIT] saveGameOnExit: retry %d done +%dms", round, (int)getTimeMs() - t0);
		}
		exitSaveLog("[EXIT] saveGameOnExit: final flush begin +%dms", (int)getTimeMs() - t0);
		cs->flush();
		exitSaveLog("[EXIT] saveGameOnExit: final flush done +%dms", (int)getTimeMs() - t0);
	}
	exitSaveLog("[EXIT] saveGameOnExit: done in %dms", (int)getTimeMs() - t0);
}

// START+SELECT in a loaded world must not run the synchronous
// saveGameOnExit() above on the spot: with many edited chunks it
// blocks the main loop for seconds and the last frame freezes (the
// digexit >55s hang was in fact ChunkCache::saveAll's getChunk
// gather generating chunks -- fixed there; but even a correct
// synchronous save of 256 chunks takes seconds). Route through the
// same gradual machinery as pause-menu quit: leaveGame() installs
// SavingWorldScreen, whose tick drives beginLeaveSave/pollLeaveSave
// so frames keep presenting while the IO thread drains. When
// pollLeaveSave completes, finishLeaveGame sets _exitSaveDone (see
// there), exitSaveFinished() goes true, and the main loop breaks.
bool Minecraft::beginExitSave()
{
	if (_exitAfterSave && _leavingGame)
		return true; // already started (combo still held): stay the course
	if (!level)
		return false; // title: caller breaks, saveGameOnExit is a no-op
	if (isGeneratingLevel || !_hasSignaledGeneratingLevelFinished) {
		exitSaveLog("[EXIT] beginExitSave: level still generating; sync flush-only path");
		return false; // caller breaks, saveGameOnExit flushes only
	}
	_exitAfterSave = true;
	if (!_leavingGame)
		leaveGame(false);
	exitSaveLog("[EXIT] beginExitSave: gradual leave-save started (leavingGame=%d)", _leavingGame ? 1 : 0);
	return true;
}

void Minecraft::abortLevelLoading()
{
	_loaderAbort = true;
	exitSaveLog("[EXIT] abortLevelLoading: abort flag set");
}

void Minecraft::finishLeaveGame(bool renameLevel)
{
	if (!_leavingGame)
		return;
	_leavingGame = false;

	LOGI("Clearing levels\n");

	cameraTargetPlayer = NULL;
#ifndef STANDALONE_SERVER
	levelRenderer->setLevel(NULL);
	particleEngine->setLevel(NULL);
#endif
	LOGI("Erasing callback\n");
	delete netCallback;
	netCallback = NULL;

	LOGI("Erasing level\n");
	if (level != NULL) {
		deleteLevelStorageChecked(level->getLevelStorage());
		delete level;
		level = NULL;
	}
	//delete player;
	player = NULL;
	cameraTargetPlayer = NULL;

	_running = false;
#ifndef STANDALONE_SERVER
	if (renameLevel) {
		setScreen(new RenameMPLevelScreen(LevelStorageSource::TempLevelId));
	}
	else
		screenChooser.setScreen(SCREEN_STARTMENU);
#endif
	leaveStageLog("finish", _leaveStageT0);
	if (_exitAfterSave) {
		// Exit-save via START+SELECT completed through the gradual
		// path: pollLeaveSave drained and flushed before this teardown
		// deleted the level. Mark done so exitSaveFinished() lets the
		// main loop break out and the process exit.
		_exitSaveDone = true;
		exitSaveLog("[EXIT] finishLeaveGame: exit save complete");
	}
}

void Minecraft::prepareLevel(const std::string& title) {
	#ifdef __VITA__
	int prevArmClk = scePowerGetArmClockFrequency();
	int prevBusClk = scePowerGetBusClockFrequency();
	int prevGpuClk = scePowerGetGpuClockFrequency();
	int prevXbarClk = scePowerGetGpuXbarClockFrequency();

	scePowerSetArmClockFrequency(444);
	scePowerSetBusClockFrequency(222);
	scePowerSetGpuClockFrequency(222);
	scePowerSetGpuXbarClockFrequency(166);
	#endif

	LOGI("status: 1\n");
	progressStageStatusId = 1;

	Stopwatch A, B, C, D;
	A.start();

	Stopwatch L;

	// Dont update lights if we load the level (ok, actually just with leveldata version=1.+(?))
	const bool isNewLevel = level->isNew();
#if defined(__3DS__) || defined(__NDS__)
	const bool deferInitialLighting = isNewLevel;
#else
	const bool deferInitialLighting = false;
#endif
	if (!isNewLevel || deferInitialLighting)
		level->setUpdateLights(false);

	if (isNewLevel) {
		LOGI("[WORLDGEN] prepare begin: title='%s' seed=%ld deferInitialLighting=%d chunkCache=%d\n",
			title.c_str(), level->getSeed(), deferInitialLighting ? 1 : 0, CHUNK_CACHE_WIDTH);
		flushLogOutput();
	}

	// Open the chunk file ONCE, before any generation. If it was
	// refused (existing save unreadable), abort generation entirely:
	// tick() shows "Could not read this world's save file" and
	// returns to the world list. Entering anyway would regenerate
	// terrain in memory and risk saving it over the real chunks.
	{
		ChunkSource* cs = level->getChunkSource();
		if (cs && !cs->openWorldFile()) {
			_worldOpenRefused = true;
			LOGE("prepareLevel: world chunk file REFUSED; not entering world\n");
			exitSaveLog("[EXIT] prepareLevel: world open REFUSED (chunk file unreadable); generation aborted");
			return;
		}
	}

	int Max = CHUNK_CACHE_WIDTH * CHUNK_CACHE_WIDTH;
	int pp = 0;
	for (int x = 8; x < (CHUNK_CACHE_WIDTH * CHUNK_WIDTH); x += CHUNK_WIDTH) {
        for (int z = 8; z < (CHUNK_CACHE_WIDTH * CHUNK_WIDTH); z += CHUNK_WIDTH) {
			if (_loaderAbort)
				return; // exit teardown asked us to stop (process exiting)
			const int chunkIndex = pp + 1;
            progressStagePercentage = 100 * pp++ / Max;
            //LOGI("level generation progress %d\n", progressStagePercentage);
			if (isNewLevel && ((pp & 31) == 0)) {
				LOGI("[WORLDGEN] warm chunk progress: %d/%d sample=(%d,64,%d) pendingLights=%d\n",
					chunkIndex, Max, x, z, level->getLightsToUpdate());
			}
			B.start();
            level->getTile(x, 64, z);
			B.stop();
			L.start();
			if (isNewLevel && !deferInitialLighting) {
				int lightPasses = 0;
				while (level->updateLights()) {
					++lightPasses;
					if ((lightPasses & 31) == 0) {
						LOGI("[WORLDGEN] warm chunk lighting: %d/%d passes=%d pendingLights=%d\n",
							chunkIndex, Max, lightPasses, level->getLightsToUpdate());
						flushLogOutput();
					}
				}
				LOGI("[WORLDGEN] warm chunk lighting done: %d/%d passes=%d pendingLights=%d\n",
					chunkIndex, Max, lightPasses, level->getLightsToUpdate());
				flushLogOutput();
			}
			L.stop();
        }
    }
	A.stop();
	// Initial load/population is complete: generation edits (incl.
	// cross-border tree writes) must not count as player edits, or the
	// quit save would force-write every generated chunk again.
	level->getChunkSource()->clearEditedFlags();
	if (isNewLevel) {
		LOGI("[WORLDGEN] warm chunks complete: pendingLights=%d\n", level->getLightsToUpdate());
		flushLogOutput();
	}
	level->setUpdateLights(true);

	if (_loaderAbort)
		return;
	C.start();
	for (int x = 0; x < CHUNK_CACHE_WIDTH; x++)
	{
		for (int z = 0; z < CHUNK_CACHE_WIDTH; z++)
		{
			if (_loaderAbort)
				return;
			LevelChunk* chunk = level->getChunk(x, z);
			if (chunk && !chunk->createdFromSave)
			{
				// Generated (not edited) chunks: keep them dirty so the
				// background saver writes them out. Regenerating a chunk
				// from seed costs far more than reading it back on the
				// next load (see loadstage line in perf_log.txt), and the
				// saved bytes are byte-identical to the generated chunk.
				// NOTE: clearUpdateMap() also clears unsaved, so set it after.
				chunk->clearUpdateMap();
				chunk->unsaved = true;
			}
		}
	}
	C.stop();
	LOGI("status: 3\n");
	progressStageStatusId = 3;
	if (_loaderAbort)
		return; // never save/mark-complete a half-generated world
	if (isNewLevel) {
		LOGI("[WORLDGEN] setInitialSpawn start\n");
		flushLogOutput();
		level->setInitialSpawn(); // @note: should obviously be called from Level itself
		LOGI("[WORLDGEN] setInitialSpawn done\n");
		flushLogOutput();
		LOGI("[WORLDGEN] saveLevelData start\n");
		flushLogOutput();
		level->saveLevelData();
		LOGI("[WORLDGEN] saveLevelData done\n");
		flushLogOutput();
		LOGI("[WORLDGEN] saveGame start\n");
		flushLogOutput();
		level->saveGame();
		LOGI("[WORLDGEN] saveGame done\n");
		flushLogOutput();
	} else {
		level->saveLevelData();
		level->loadEntities();
	}

	progressStagePercentage = -1;
	progressStageStatusId = 2;
	LOGI("status: 2\n");

	if (isNewLevel) {
		LOGI("[WORLDGEN] level prepare start\n");
		flushLogOutput();
	}
	D.start();
	level->prepare();
	D.stop();
	if (isNewLevel) {
		LOGI("[WORLDGEN] level prepare done\n");
		flushLogOutput();
	}

	A.print("Generate level: ");
	L.print(" - light: ");
	B.print(" - getTl: ");
	C.print(" - clear: ");
	D.print(" - prepr: ");
#if defined(__3DS__) && defined(MCPE_DEBUG_LOGS)
	{
		// Stage breakdown in perf_log.txt (read vs generate decides whether
		// generated chunks are worth writing to disk in the background).
		char stageBuf[320];
		snprintf(stageBuf, sizeof(stageBuf),
			"loadstage new=%d readMs=%.1f readN=%d genMs=%.1f genN=%d warmMs=%.1f getTileMs=%.1f lightMs=%.1f clearMs=%.1f prepareMs=%.1f\n",
			isNewLevel ? 1 : 0,
			ChunkCache::statReadMs(), ChunkCache::statReadCount(),
			ChunkCache::statGenMs(), ChunkCache::statGenCount(),
			(double)A.getTotal() * 1000.0, (double)B.getTotal() * 1000.0,
			(double)L.getTotal() * 1000.0, (double)C.getTotal() * 1000.0,
			(double)D.getTotal() * 1000.0);
		LOGI("%s", stageBuf);
		FILE* stageFile = fopen("sdmc:/3ds/minecraftpe/perf_log.txt", "a");
		if (stageFile) { fputs(stageBuf, stageFile); fclose(stageFile); }
		ChunkCache::resetLoadStats();
	}
#endif
	progressStageStatusId = 0;
	if (isNewLevel) {
		LOGI("[WORLDGEN] prepare complete\n");
		flushLogOutput();
	}
#ifdef __VITA__
	scePowerSetArmClockFrequency(prevArmClk);
	scePowerSetBusClockFrequency(prevBusClk);
	scePowerSetGpuClockFrequency(prevGpuClk);
	scePowerSetGpuXbarClockFrequency(prevXbarClk);
#endif
}

void Minecraft::update() {
	//LOGI("Enter Update\n");

	if (Options::debugGl)
		LOGI(">>>>>>>>>>\n");

	TIMER_PUSH("root");

	//if (level) {
	//	LOGI("numplayers: %d\n", level->players.size());
	//	for (int i = 0; i < level->players.size(); ++i) {
	//		Player* p = level->players[i];
	//		bool inEnt = std::find(level->entities.begin(), level->entities.end(), p) != level->entities.end();
	//		LOGI("  %p, %d, %d - in? %d\n", p, p->entityId, p->owner.ToUint32(p->owner), inEnt);
	//	}
	//}

	if (pause && level != NULL) {
		float lastA = timer.a;
		timer.advanceTime();
		timer.a = lastA;
	} else {
		timer.advanceTime();
	}

	CtrFrameTiming::markStart(CtrFrameTiming::NET);
	if (raknetInstance) {
		raknetInstance->runEvents(netCallback);
	}
	CtrFrameTiming::markEnd(CtrFrameTiming::NET);

	CtrFrameTiming::markStart(CtrFrameTiming::TICK);
	TIMER_PUSH("tick");
	{
		int toTick = timer.ticks;
		for (int i = 0; i < toTick; ++i, ++ticks)
			tick(i, toTick-1);
	}

	TIMER_POP_PUSH("updatelights");
	CtrFrameTiming::markEnd(CtrFrameTiming::TICK);
	CtrFrameTiming::markStart(CtrFrameTiming::LIGHTS);
	if (level && !isGeneratingLevel) {
		level->updateLights();
	}
	CtrFrameTiming::markEnd(CtrFrameTiming::LIGHTS);
	TIMER_POP();

	#ifndef STANDALONE_SERVER
		if (gameMode != NULL) gameMode->render(timer.a);
		CtrFrameTiming::markStart(CtrFrameTiming::SOUND);
		TIMER_PUSH("sound");
		{
			soundEngine->update(player, timer.a);
		}
		CtrFrameTiming::markEnd(CtrFrameTiming::SOUND);
		TIMER_POP_PUSH("render");
		{
			gameRenderer->render(timer.a);
		}
		TIMER_POP();
	#else
	CThread::sleep(1);
	#endif
#ifndef STANDALONE_SERVER
	Multitouch::resetThisUpdate();
#endif
	TIMER_POP();
#ifndef STANDALONE_SERVER
	checkGlError("Update finished");

	PerfTimer::enabled = false;
#endif
	//LOGI("Exit Update\n");
}

void Minecraft::tick(int nTick, int maxTick) {
	if (missTime > 0) missTime--;
#ifndef STANDALONE_SERVER
	if (!screen && player) {
		if (player->health <= 0) {
			setScreen(new DeathScreen());
		}
	}
#endif
	TIMER_PUSH("gameMode");
	// While leaving (Saving world...), the world is frozen: no game
	// mode, level, entity or command ticks -- blocks and mobs must not
	// change under the save snapshot. The saving screen still ticks
	// (below, via screen->tick) and frames keep presenting.
	if (level && !pause && !_leavingGame) {
		const float gmT0 = getTimeS();
		gameMode->tick();
		const float gmMs = (getTimeS() - gmT0) * 1000.0f;
		g_gameModeMsWin += gmMs;
		if (gmMs > g_gameModeMsWinMax) g_gameModeMsWinMax = gmMs;
	}

	TIMER_POP_PUSH("commandServer");
	if (level && _commandServer && !_leavingGame) {
		_commandServer->tick();
	}

	TIMER_POP_PUSH("input");
	tickInput();
#ifndef STANDALONE_SERVER
	TIMER_POP_PUSH("gui");
	gui.tick();
#endif
	//
	// Ongoing level generation in a (perhaps) different thread. When it's
	// ready, _levelGenerated() is called once and any threads are deleted.
	//
	if (isGeneratingLevel) {
		return;
	}
	if (!_hasSignaledGeneratingLevelFinished) {
		if (generateLevelThread) {
			delete generateLevelThread;
			generateLevelThread = NULL;
		}
		if (_loaderAbort) {
			// Loader aborted for process exit: never mark a
			// half-generated world complete or spawn into it.
			_hasSignaledGeneratingLevelFinished = true;
			return;
		}
		if (_worldOpenRefused) {
			// Chunk file was refused before generation: tear the
			// level down untouched (all writes were blocked) and
			// show the warning screen; it returns to the world list.
			exitSaveLog("[EXIT] tick: world open refused; tearing down level, warning screen");
#ifndef STANDALONE_SERVER
			levelRenderer->setLevel(NULL);
			particleEngine->setLevel(NULL);
#endif
			player = NULL;
			cameraTargetPlayer = NULL;
			if (level != NULL) {
				deleteLevelStorageChecked(level->getLevelStorage());
				delete level;
				level = NULL;
			}
			_hasSignaledGeneratingLevelFinished = true;
			setScreen(new WorldOpenFailedScreen());
			return;
		}
		_levelGenerated();
		_hasSignaledGeneratingLevelFinished = true;
	}

	//
	// Normal game loop, run before or efter level generation
	//
	if (level != NULL)
	{
		if (!pause && !_leavingGame) {
#ifndef STANDALONE_SERVER
			TIMER_POP_PUSH("gameRenderer");
			gameRenderer->tick(nTick, maxTick);

			TIMER_POP_PUSH("levelRenderer");
			levelRenderer->tick();
#endif
			level->difficulty = options.difficulty;
			if (level->isClientSide) level->difficulty = Difficulty::EASY;

			TIMER_POP_PUSH("level");
			level->tickEntities();
			level->tick();
#ifndef STANDALONE_SERVER
			TIMER_POP_PUSH("animateTick");
			if (player) {
				level->animateTick(Mth::floor(player->x), Mth::floor(player->y), Mth::floor(player->z));
			}
#endif
		}
	}
#ifndef STANDALONE_SERVER
	textures->loadAndBindTexture("terrain.png");
	if (!pause && !(screen && !screen->renderGameBehind())) {
		#if !defined(RPI)
			#ifdef __APPLE__
			if (isSuperFast())
			#endif
			{
			if (nTick == maxTick) {
				TIMER_POP_PUSH("textures");
#ifdef __3DS__
				static int s_texUploadTick = 0;
				const int texUploadStride = IsNew3DS() ? 2 : 3;
				const bool uploadTextures = (++s_texUploadTick % texUploadStride) == 0;
				textures->tick(uploadTextures);
#else
				textures->tick(true);
#endif
			}
			}
		#endif
	}
	TIMER_POP_PUSH("particles");
	{
		const float pmT0 = getTimeS();
		particleEngine->tick();
		const float pmMs = (getTimeS() - pmT0) * 1000.0f;
		g_particleMsWin += pmMs;
		if (pmMs > g_particleMsWinMax) g_particleMsWinMax = pmMs;
	}
	if (screen) {
		screenMutex = true;
		screen->tick();
		screenMutex = false;
	}

	// @note: fix to keep "isPressed" and "isReleased" as long as necessary.
	//      Most likely keyboard and mouse could/should be reset here as well.
	Multitouch::reset();
#endif
	TIMER_POP();
}

class InputRAII {
public:
	~InputRAII() {
#ifndef STANDALONE_SERVER
		Mouse::reset();
#ifdef __NDS__
		Keyboard2::reset();
#else
		Keyboard::reset();
#endif
#endif
	}
};

void Minecraft::tickInput() {
#ifndef STANDALONE_SERVER
	InputRAII raiiInput;

	if (screen && !screen->passEvents) {
		screenMutex = true;
		screen->updateEvents();
		//screen->updateSetScreen();
		screenMutex = false;
		if (hasScheduledScreen) {
			setScreen(scheduledScreen);
			scheduledScreen = NULL;
			hasScheduledScreen = false;
		}
		return;
	}

	if (!player) {
		return;
	}

#ifdef RPI
	bool mouseDiggable = true;
	bool allowGuiClicks = !mouseGrabbed;
#else
	bool mouseDiggable = !gui.isInside(Mouse::getX(), Mouse::getY());
	bool allowGuiClicks = true;
#endif

	TIMER_PUSH("mouse");
	while (Mouse::next()) {
		//if (Mouse::getButtonState(MouseAction::ACTION_LEFT))
		//	LOGI("mouse-down-at: %d, %d\n", Mouse::getX(), Mouse::getY());
        	int passedTime = getTimeMs() - lastTickTime;
        	if (passedTime > 200) continue; // @note: As long Mouse::clear CLEARS the whole buffer, it's safe to break here
		// But since it might be rewritten anyway (and hopefully there aren't a lot of messages, we just continue.

		const MouseAction& e = Mouse::getEvent();

#ifdef RPI // If clicked when not having focus, get focus @keyboard
		if (!mouseGrabbed) {
			if (!screen && e.data == MouseAction::DATA_DOWN) {
				grabMouse();
			}
		}
#endif

		if (allowGuiClicks && e.action == MouseAction::ACTION_LEFT && e.data == MouseAction::DATA_DOWN) {
			gui.handleClick(MouseAction::ACTION_LEFT, Mouse::getX(), Mouse::getY());
		}

		if (e.action == MouseAction::ACTION_WHEEL) {
			Inventory* v = player->inventory;
			int numSlots = gui.getNumSlots() - 1;
			int slot = (v->selected - e.dy + numSlots) % numSlots;
			v->selectSlot(slot);
		}
		/*
		if (mouseDiggable && options.useMouseForDigging) {
			if (Mouse::getEventButton() == MouseAction::ACTION_LEFT && Mouse::getEventButtonState()) {
				handleMouseClick(MouseAction::ACTION_LEFT);
				lastClickTick = ticks;
			}
			if (Mouse::getEventButton() == MouseAction::ACTION_RIGHT && Mouse::getEventButtonState()) {
				handleMouseClick(MouseAction::ACTION_RIGHT);
				lastClickTick = ticks;
			}
		}
		*/
	}

	TIMER_POP_PUSH("keyboard");
#ifdef __NDS__
	while (Keyboard2::next()) {
		int key = Keyboard2::getEventKey();
		bool isPressed = (Keyboard2::getEventKeyState() == KeyboardAction::KEYDOWN);
#else
	while (Keyboard::next()) {
		int key = Keyboard::getEventKey();
		bool isPressed = (Keyboard::getEventKeyState() == KeyboardAction::KEYDOWN);
#endif
		player->setKey(key, isPressed);

		if (isPressed) {
			gui.handleKeyPressed(key);

			#if defined(WIN32) || defined(RPI)//|| defined(_DEBUG) || defined(DEBUG)
				if (key >= '0' && key <= '9') {
					int digit = key - '0';
					int slot = digit - 1;

					if (slot >= 0 && slot < gui.getNumSlots()-1)
						player->inventory->selectSlot(slot);

					#if defined(WIN32)
						if (digit >= 1 && GetAsyncKeyState(VK_CONTROL) < 0) {
							// Set adventure settings here!
							AdventureSettingsPacket p(level->adventureSettings);
							p.toggle((AdventureSettingsPacket::Flags)(1 << slot));
							p.fillIn(level->adventureSettings);
							raknetInstance->send(p);
						}
						if (digit == 0) {
							Pos pos((int)player->x, (int)player->y-1, (int)player->z);
							SetSpawnPositionPacket p(pos);
							raknetInstance->send(p);
						}
					#endif
				}
			#endif

			// PATCH:
			// make controls nicer - Li

			#if defined(__VITA__) || defined(_WIN32) || defined(__SWITCH__) || defined(__3DS__)
				if(true) { //TODO: only do this if the world is loaded ..

					if (key == Keyboard::KEY_E) {
						// open inventory
						screenChooser.setScreen(SCREEN_BLOCKSELECTION);
					}
					if (key == Keyboard::KEY_P) {
						// pause the game
						pauseGame(false);
					}

					// drop currently selected inventory slot.
					if(key == Keyboard::KEY_ESCAPE) {
						if (!isCreativeMode() && player->inventory->getItem(player->inventory->selected) != nullptr) {
							player->inventory->dropSlot(player->inventory->selected, false);
						}
					}

					if(key == Keyboard::KEY_RIGHT || key == Keyboard::KEY_LEFT) {
						int totalSlots = gui.getNumSlots()-2;
						int selectedSlot = (key == Keyboard::KEY_RIGHT) ? (player->inventory->selected + 1) : (player->inventory->selected - 1);

						if(selectedSlot > totalSlots) {
							selectedSlot = 0;
						} else if(selectedSlot < 0){
							selectedSlot = totalSlots;
						}

						player->inventory->selectSlot(selectedSlot);
					}

					if (key == Keyboard::KEY_F5) {
						options.thirdPersonView = !options.thirdPersonView;
					}
				}

			#endif

			#if defined(RPI)
				if (key == Keyboard::KEY_E) {
					screenChooser.setScreen(SCREEN_BLOCKSELECTION);
				}
				if (!screen && key == Keyboard::KEY_O || key == 250) {
					releaseMouse();
				}
			#endif
			#if defined(WIN32)
				if (key == Keyboard::KEY_F) {
					options.isFlying = !options.isFlying;
					player->noPhysics = options.isFlying;
				}

				if (key == Keyboard::KEY_T) {
					options.thirdPersonView = !options.thirdPersonView;
					/*
					ImprovedNoise noise;
					for (int i = 0; i < 16; ++i)
						printf("%d\t%f\n", i, noise.grad2(i, 3, 8));
					*/
				}

				if (key == Keyboard::KEY_O) {
					useAmbientOcclusion = !useAmbientOcclusion;
					options.ambientOcclusion = useAmbientOcclusion;
					levelRenderer->allChanged();
				}

				if (key == Keyboard::KEY_L)
					options.viewDistance = (options.viewDistance + 1) % 4;

				if (key == Keyboard::KEY_U) {
					onGraphicsReset();
					player->heal(100);
				}

				if (key == Keyboard::KEY_B || key == 108) // Toggle the game mode
					setIsCreativeMode(!isCreativeMode());

				if (key == Keyboard::KEY_P) // Step forward in time
					level->setTime( level->getTime() + 1000);

				if (key == Keyboard::KEY_G) {
					setScreen(new ArmorScreen());
					/*
					std::vector<AABB>& boxs = level->getCubes(NULL, AABB(128.1f, 73, 128.1f, 128.9f, 74.9f, 128.9f));
					LOGI("boxes: %d\n", (int)boxs.size());
					*/
				}

				if (key == Keyboard::KEY_Y) {
					textures->reloadAll();
					player->hurtTo(2);
				}
				if (key == Keyboard::KEY_Z || key == 108) {
					for (int i = 0; i < 1; ++i) {
						Mob* mob = NULL;
						int forceId = 0;//MobTypes::Sheep;

						int types[] = {
							MobTypes::Sheep,
							MobTypes::Pig,
							MobTypes::Chicken,
							MobTypes::Cow,
						};

						int mobType = (forceId > 0)? forceId : types[Mth::random(sizeof(types) / sizeof(int))];
						mob = MobFactory::CreateMob(mobType, level);

						//((Animal*)mob)->setAge(-1000);
						float dx = 4 - 8 * Mth::random() + 4 * Mth::sin(Mth::DEGRAD * player->yRot);
						float dz = 4 - 8 * Mth::random() + 4 * Mth::cos(Mth::DEGRAD * player->yRot);
						if (mob && !MobSpawner::addMob(level, mob, player->x + dx, player->y, player->z + dz, Mth::random()*360, 0, true))
							delete mob;
					}
				}

				if (key == Keyboard::KEY_X) {
					const EntityList& entities = level->getAllEntities();
					for (int i = entities.size()-1; i >= 0; --i) {
						Entity* e = entities[i];
						if (!e->isPlayer())
							level->removeEntity(e);
					}
				}

				if (key == Keyboard::KEY_C /*|| key == 4*/) {
					player->inventory->clearInventoryWithDefault();
					// @todo: Add saving here for benchmarking
				}
				if (key == Keyboard::KEY_H) {
					setScreen( new PrerenderTilesScreen() );
				}

				if (key == Keyboard::KEY_O) {
					for (int i = Inventory::MAX_SELECTION_SIZE; i < player->inventory->getContainerSize(); ++i)
						if (player->inventory->getItem(i))
							player->inventory->dropSlot(i, false);
				}
			#ifndef __3DS__
				if (key == Keyboard::KEY_F3) {
					options.renderDebug = !options.renderDebug;
				}
			#endif
				if (key == Keyboard::KEY_M) {
					options.difficulty = (options.difficulty == Difficulty::PEACEFUL)?
						Difficulty::NORMAL : Difficulty::PEACEFUL;
					//setIsCreativeMode( !isCreativeMode() );
				}

			#ifndef __3DS__
				if (options.renderDebug) {
					if (key >= '0' && key <= '9') {
						_perfRenderer->debugFpsMeterKeyPress(key - '0');
					}
				}
			#endif
			#endif

			#if !defined(__VITA__) && !defined(__SWITCH__) && !defined(__3DS__) // this is handled earlier ..
			#ifndef RPI
#ifdef __NDS__
#else
			if (key == Keyboard::KEY_R) // R ???
				pauseGame(false);
#endif
			#else
				if (key == Keyboard::KEY_ESCAPE)
					pauseGame(false);
			#endif
			#endif

			#ifndef OPENGL_ES
				if (key == Keyboard::KEY_P) {
					static bool isWireFrame = false;
					isWireFrame = !isWireFrame;
					glPolygonMode(GL_FRONT, isWireFrame? GL_LINE : GL_FILL);
					//glPolygonMode(GL_BACK, isWireFrame? GL_LINE : GL_FILL);
				}
			#endif
		}
		#ifdef WIN32
			if (key == Keyboard::KEY_M) {
				for (int i = 0; i < 5 * SharedConstants::TicksPerSecond; ++i)
					level->tick();
			}
		#endif


		//if (!isPressed) LOGI("Key released: %d\n", key);

		if (!options.useMouseForDigging) {
			int passedTime = getTimeMs() - lastTickTime;
			if (passedTime > 200) continue;

			// Destroy and attack is on same button
			if (key == options.keyDestroy.key && isPressed) {
				BuildActionIntention bai(BuildActionIntention::BAI_REMOVE | BuildActionIntention::BAI_ATTACK);
				handleBuildAction(&bai);
			}
			else if (key == options.keyUse.key && isPressed) { // Build and use/interact is on same button
				BuildActionIntention bai(BuildActionIntention::BAI_BUILD | BuildActionIntention::BAI_INTERACT);
				handleBuildAction(&bai);
			}
		}
	}

	TIMER_POP_PUSH("tickbuild");
	BuildActionIntention bai;
	// @note: This might be a problem. This method is polling based here, but
	//        event based when using mouse (or keys..), and in java. Not quite
	//        sure just yet what way to go.
	bool buildHandled = inputHolder->getBuildInput()->tickBuild(player, &bai);
	if (buildHandled) {
		if (!bai.isRemoveContinue())
			handleBuildAction(&bai);
	}

	bool isTryingToDestroyBlock = (options.useMouseForDigging
			?	(Mouse::isButtonDown(MouseAction::ACTION_LEFT) && mouseDiggable)
#ifdef __NDS__
			:	Keyboard2::isKeyDown(options.keyDestroy.key))
#else
			:	Keyboard::isKeyDown(options.keyDestroy.key))
#endif
		||	(buildHandled && bai.isRemove());

	TIMER_POP_PUSH("handlemouse");

#ifdef RPI
	handleMouseDown(MouseAction::ACTION_LEFT, isTryingToDestroyBlock);
	handleMouseClick(buildHandled && bai.isInteract()
		|| options.useMouseForDigging && Mouse::isButtonDown(MouseAction::ACTION_RIGHT));
#elif __VITA__ || defined(__SWITCH__) || defined(__3DS__)
	// can someone explain why ??!!! is interact is dig??
	handleMouseDown(MouseAction::ACTION_LEFT, isTryingToDestroyBlock && buildHandled);
#else
	handleMouseDown(MouseAction::ACTION_LEFT, isTryingToDestroyBlock || (buildHandled && bai.isInteract()));
#endif

	lastTickTime = getTimeMs();

	// we have (hopefully) handled the keyboard & mouse queue and it
	// can now be emptied. If wanted, the reset could be changed to:
	// index -= numRead; // then this code doesn't have to be placed here
	// + it prepares for tick not handling all or any events.
	// update: RAII'ing instead, see above
	//Keyboard::reset();
	//Mouse::reset();

	TIMER_POP();
#endif
}

//void Minecraft::handleMouseDown(int button, bool down) {
void Minecraft::handleMouseDown(int button, bool down) {
#ifndef STANDALONE_SERVER
#ifndef RPI
	if(player->isUsingItem()) {
#if defined(__VITA__) || defined(_WIN32) || defined(__SWITCH__) || defined(__3DS__) // honestly this seems like just a genuine bug in the game tbh
		if(!down && !Keyboard::isKeyDown(options.keyUse.key) && !Mouse::isButtonDown(MouseAction::ACTION_RIGHT)) {
#else
#ifdef __NDS__
		if(!down && !Keyboard2::isKeyDown(options.keyUse.key)) {
#else
		if(!down && !Keyboard::isKeyDown(options.keyUse.key)) {
#endif
#endif
			gameMode->releaseUsingItem(player);
		}
		return;
	}
#endif
	if(player->isSleeping()) {
		return;
	}
    if (button == MouseAction::ACTION_LEFT && missTime > 0) return;
	if (down && hitResult.type == TILE && button == MouseAction::ACTION_LEFT && !hitResult.indirectHit) {
        int x = hitResult.x;
        int y = hitResult.y;
        int z = hitResult.z;
        gameMode->continueDestroyBlock(x, y, z, hitResult.f);
        particleEngine->crack(x, y, z, hitResult.f);
		player->swing();
    } else {
        gameMode->stopDestroyBlock();
    }
#endif
}

void Minecraft::handleMouseClick(int button) {
//	BuildActionIntention bai(
//		(button == MouseAction::ACTION_LEFT)?
//			BuildActionIntention::BAI_REMOVE
//		:	BuildActionIntention::BAI_BUILD);
//
//	handleBuildAction(&bai);
}

void Minecraft::handleBuildAction(BuildActionIntention* action) {
#ifndef STANDALONE_SERVER
	if (action->isRemove()) {
		if (missTime > 0) return;
		player->swing();
	}
	if(player->isUsingItem())
		return;
    bool mayUse = true;

	if (!hitResult.isHit()) {
		if (action->isRemove() && !gameMode->isCreativeType()) {
			missTime = 10;
		}
    } else if (hitResult.type == ENTITY) {
        if (action->isAttack()) {
			player->swing();
			//LOGI("attacking!\n");
			InteractPacket packet(InteractPacket::Attack, player->entityId, hitResult.entity->entityId);
			raknetInstance->send(packet);
            gameMode->attack(player, hitResult.entity);
		} else if (action->isInteract()) {
			if (hitResult.entity->interactPreventDefault())
				mayUse = false;
			//LOGI("interacting!\n");
			InteractPacket packet(InteractPacket::Interact, player->entityId, hitResult.entity->entityId);
			raknetInstance->send(packet);
            gameMode->interact(player, hitResult.entity);
        }
    } else if (hitResult.type == TILE) {
		int x = hitResult.x;
        int y = hitResult.y;
        int z = hitResult.z;
        int face = hitResult.f;

		int oldTileId = level->getTile(x, y, z);
        Tile* oldTile = Tile::tiles[oldTileId];

		//bool tryDestroyBlock = false;

		if (action->isRemove()) {
			if (!oldTile)
				return;

			//LOGI("tile: %s - %d, %d, %d. b: %f - %f\n", oldTile->getDescriptionId().c_str(), x, y, z, oldTile->getBrightness(level, x, y, z), oldTile->getBrightness(level, x, y+1, z));
            level->extinguishFire(x, y, z, hitResult.f);
			gameMode->startDestroyBlock(x, y, z, hitResult.f);
        }
		else {
			ItemInstance* item = player->inventory->getSelected();
 			if (gameMode->useItemOn(player, level, item, x, y, z, face, hitResult.pos)) {
			    mayUse = false;
			    player->swing();
			#ifdef RPI
				} else if (item && item->id == ((Item*)Item::sword_iron)->id) {
					player->swing();
			#endif
			}
			if (item && item->count <= 0) {
				player->inventory->clearSlot(player->inventory->selected);
			}
			//} else if (item && item->count != oldCount) {
			//	  gameRenderer->itemInHandRenderer->itemPlaced();
			//}
		}
	}
	if (mayUse && action->isInteract()) {
		ItemInstance* item = player->inventory->getSelected();
		if (item && !player->isUsingItem()) {
			if (gameMode->useItem(player, level, item)) {
				gameRenderer->itemInHandRenderer->itemUsed();
			}
			if (item && item->count <= 0) {
				player->inventory->clearSlot(player->inventory->selected);
			}
		}
	}
#endif
}

bool Minecraft::isOnlineClient()
{
    return (level != NULL && level->isClientSide);
}

bool Minecraft::isOnline()
{
	return netCallback != NULL;
}

void Minecraft::pauseGame(bool isBackPaused) {
#ifndef STANDALONE_SERVER
	if (screen != NULL) return;
	screenChooser.setScreen(isBackPaused? SCREEN_PAUSEPREV : SCREEN_PAUSE);
#endif
}
void Minecraft::gameLostFocus() {
#ifndef STANDALONE_SERVER
	if(screen != NULL) {
		screen->lostFocus();
	}
#endif
}


void Minecraft::lockScreenChanges()
{
	screenMutex = true;
}

void Minecraft::unlockScreenChangesApply()
{
	screenMutex = false;
	if (hasScheduledScreen) {
		setScreen(scheduledScreen);
		scheduledScreen = NULL;
		hasScheduledScreen = false;
	}
}

void Minecraft::setScreen( Screen* screen )
{
#ifndef	STANDALONE_SERVER
	Mouse::reset();
	Multitouch::reset();
	Multitouch::resetThisUpdate();

	if (screenMutex) {
		hasScheduledScreen = true;
		scheduledScreen = screen;
		return;
	}

	if (screen != NULL && screen->isErrorScreen())
		return;
	if (screen == NULL && level == NULL)
		screen = screenChooser.createScreen(SCREEN_STARTMENU);

	if (this->screen != NULL) {
		this->screen->removed();
		delete this->screen;
	}

	this->screen = screen;
	if (screen != NULL) {
		releaseMouse();
		//ScreenSizeCalculator ssc = new ScreenSizeCalculator(options, width, height);
		int screenWidth = (int)(width * Gui::InvGuiScale); //ssc.getWidth();
		int screenHeight = (int)(height * Gui::InvGuiScale); //ssc.getHeight();
		screen->init(this, screenWidth, screenHeight);

		// Saving here ran a full level.dat + entity save to the SD card on
		// every menu/crafting close, causing a hard stutter. Periodic saves
		// (30s level data, 60s entities) and the save-on-exit cover this.

		//noRender = false;
	} else {
		grabMouse();
	}
#endif
}

void Minecraft::grabMouse()
{
#ifndef STANDALONE_SERVER
	if (mouseGrabbed) return;
	mouseGrabbed = true;
	mouseHandler.grab();
	//setScreen(NULL);
#endif
}

void Minecraft::releaseMouse()
{
#ifndef STANDALONE_SERVER
	if (!mouseGrabbed) {
		return;
	}
	if (player) {
		player->releaseAllKeys();
	}
	mouseGrabbed = false;
	mouseHandler.release();
#endif
}

bool Minecraft::useTouchscreen() {
#ifdef RPI
	return false;
#endif
	return options.useTouchScreen || !_supportsNonTouchscreen;
}
bool Minecraft::supportNonTouchScreen() {
	return _supportsNonTouchscreen;
}
void Minecraft::init()
{
	options.minecraft = this;
	options.initDefaultValues();
#ifndef STANDALONE_SERVER
	checkGlError("Init enter");

	_supportsNonTouchscreen = !platform()->supportsTouchscreen();

	LOGI("IS TOUCHSCREEN? %d\n", options.useTouchScreen);

	textures = new Textures(&options, platform());
	textures->addDynamicTexture(new WaterTexture());
	textures->addDynamicTexture(new WaterSideTexture());
	gui.texturesLoaded(textures);

	levelRenderer = new LevelRenderer(this);
	gameRenderer = new GameRenderer(this);
	particleEngine = new ParticleEngine(level, textures);

	// Platform specific initialization here
	font = new Font(&options, "font/default8.png", textures);

	_perfRenderer = new PerfRenderer(this, font);

	checkGlError("Init complete");
#endif

	user = new User("TestUser", "");
	setIsCreativeMode(false); // false means it's Survival Mode
	reloadOptions();

}

void Minecraft::setSize(int w, int h) {
#ifndef STANDALONE_SERVER
    transformResolution(&w, &h);

	width  = w;
	height = h;

	if (width >= 1000) {
        #ifdef __APPLE__
            Gui::GuiScale = (width > 2000)? 8.0f : 4.0f;
        #else
            Gui::GuiScale = 4.0f;
        #endif
    }
	else if (width >= 800) {
#ifdef __APPLE__
        Gui::GuiScale = 4.0f;
#else
		Gui::GuiScale = 3.0f;
#endif
    }
	else if (width >= 400) {
#ifdef __3DS__
		Gui::GuiScale = 1.5f;
#else
		Gui::GuiScale = 2.0f;
#endif
	}
	else
		Gui::GuiScale = 1.0f;

	Gui::InvGuiScale = 1.0f / Gui::GuiScale;
	Gui::ScissorScaleX = Gui::GuiScale;
	Gui::ScissorScaleY = Gui::GuiScale;
	int screenWidth  = (int)(width  * Gui::InvGuiScale);
	int screenHeight = (int)(height * Gui::InvGuiScale);

	if (platform()) {
		float pixelsPerMillimeter = options.getProgressValue(&Options::Option::PIXELS_PER_MILLIMETER);
		pixelCalc.setPixelsPerMillimeter(pixelsPerMillimeter);
		pixelCalcUi.setPixelsPerMillimeter(pixelsPerMillimeter * Gui::InvGuiScale);
	}

	Config config = createConfig(this);
	gui.onConfigChanged(config);
    
	if (screen)
		screen->setSize(screenWidth, screenHeight);

	if (inputHolder)
		inputHolder->onConfigChanged(config);
	//LOGI("Setting size: %d, %d: %f\n", width, height, Gui::InvGuiScale);

#ifdef WIN32
	char resbuf[128];
	sprintf(resbuf, "            %d x %d @ scale %.2f", width, height, Gui::GuiScale);
	//gui.addMessage(resbuf);
#endif
#endif /* STANDALONE_SERVER */
}

void Minecraft::reloadOptions() {
	bool oldAmbientOcclusion = useAmbientOcclusion;
#ifndef STANDALONE_SERVER
	bool oldMipMapping = Textures::MIPMAP;
#endif
	options.update();
	useAmbientOcclusion = options.ambientOcclusion;
#ifndef STANDALONE_SERVER
	Textures::MIPMAP = options.mipMapping;
	if (textures && oldMipMapping != Textures::MIPMAP) {
		textures->clear();
		if (font) font->onGraphicsReset();
		if (levelRenderer) levelRenderer->allChanged();
	}
#endif
	if (levelRenderer && oldAmbientOcclusion != useAmbientOcclusion) levelRenderer->allChanged();
	options.save();
	bool wasTouchscreen = options.useTouchScreen;
	options.useTouchScreen = useTouchscreen();
	options.save();

	if ((wasTouchscreen != options.useTouchScreen) || (inputHolder == 0))
		_reloadInput();

	if (player)
		player->autoJumpEnabled = options.autoJump;

	user->name = options.username;

	LOGI("Reloading-options\n");

    // @todo @fix Android and iOS behaves a bit differently when leaving
    //            an options screen (Android recreates OpenGL surface)
    setSize(width, height);
}

void Minecraft::_reloadInput() {
#ifndef STANDALONE_SERVER
	delete inputHolder;

	#if defined(__VITA__)
		inputHolder = new VitaInputHolder(this, &options);
	#elif __SWITCH__
		inputHolder = new NxInputHolder(this, &options);
	#elif __3DS__
		inputHolder = new N3dsInputHolder(this, &options);
	#else
	if (useTouchscreen()) {
		inputHolder = new TouchInputHolder(this, &options);
	} else {
		#if defined(ANDROID) || defined(__APPLE__) 
			inputHolder = new CustomInputHolder(
				new XperiaPlayInput(&options),
				new ControllerTurnInput(2, ControllerTurnInput::MODE_DELTA),
				new IBuildInput());
		#else
			inputHolder = new CustomInputHolder(
				new KeyboardInput(&options),
				new MouseTurnInput(MouseTurnInput::MODE_DELTA, width/2, height/2),
				new MouseBuildInput());
		#endif
	}
	#endif

	mouseHandler.setTurnInput(inputHolder->getTurnInput());
	if (level && player) {
		player->input = inputHolder->getMoveInput();
	}
#endif
}


//
// Multiplayer
//
void Minecraft::locateMultiplayer() {
	isLookingForMultiplayer = true;

	raknetInstance->pingForHosts(19132);
	netCallback = new ClientSideNetworkHandler(this, raknetInstance);
}

void Minecraft::cancelLocateMultiplayer() {
	isLookingForMultiplayer = false;

	raknetInstance->stopPingForHosts();

	delete netCallback;
	netCallback = NULL;
}

bool Minecraft::joinMultiplayer( const PingedCompatibleServer& server )
{
	if (isLookingForMultiplayer && netCallback) {
		isLookingForMultiplayer = false;
		return raknetInstance->connect(server.address.ToString(false), server.address.GetPort());
	}
	return false;
}

void Minecraft::hostMultiplayer(int port) {
    // Tear down last instance
    raknetInstance->disconnect();
    delete netCallback;
    netCallback = NULL;

#if defined(__3DS__)
    // Мультиплеер на 3DS отключён: при активном Wi-Fi вызов RakNet host()
    // подвисает и мир не грузится. Игра прекрасно работает локально-офлайн
    // (netCallback == NULL), поэтому хостинг просто не запускаем.
    (void)port;
    LOGI("[3DS] Multiplayer disabled — running local world offline.\n");
#elif !defined(NO_NETWORK)
	bool hosted = false;
    #ifdef STANDALONE_SERVER
        hosted = raknetInstance->host(user->name, port, 16);
    #else
        for (int portOffset = 0; portOffset < 4 && !hosted; ++portOffset) {
            hosted = raknetInstance->host(user->name, port + portOffset);
        }
    #endif

	if (hosted) {
		netCallback = new ServerSideNetworkHandler(this, raknetInstance);
	} else {
		LOGW("[RakNet] Multiplayer host unavailable; continuing local world offline.\n");
	}
#endif
}

//
// Level generation
//
/*static*/

	void* Minecraft::prepareLevel_tspawn(void *p_param)
{
	Minecraft* mc = (Minecraft*) p_param;
	mc->generateLevel("Currently not used", mc->level);
	return 0;
}

void Minecraft::generateLevel( const std::string& message, Level* level )
{
	Stopwatch s;
	s.start();
	prepareLevel(message);
	s.stop();
	s.print("Level generated: ");

	// "Unlock"
	isGeneratingLevel = false;
}

void Minecraft::_levelGenerated()
{
#ifndef STANDALONE_SERVER
	if (player == NULL) {
		player = (LocalPlayer*) gameMode->createPlayer(level);
		gameMode->initPlayer(player);
	}

	if (player) {
		player->input = inputHolder->getMoveInput();
	}

	if (levelRenderer != NULL) levelRenderer->setLevel(level);
	if (particleEngine != NULL) particleEngine->setLevel(level);

	gameMode->adjustPlayer(player);
	gui.onLevelGenerated();
#if defined(MCPE_TEST_EDIT_AT_LOAD)
	// TEST ONLY: mark cached chunks edited at spawn so walking evicts
	// edited chunks through ChunkCache::save() under a full IO queue.
	if (level) {
		ChunkCache* cc = (ChunkCache*)level->getChunkSource();
		if (cc) {
			cc->testEditFirstN(MCPE_TEST_EDIT_AT_LOAD);
#ifdef MCPE_TEST_EVICT_NOW
			cc->testSaturateAndEvict();
#endif
		}
	}
#endif
#endif

	level->validateSpawn();
	level->loadPlayer(player, true);
	// if we are client side, we trust the server to have given us a correct position
	if (player && !level->isClientSide) {
		player->resetPos(false);
	}

	this->cameraTargetPlayer = player;

	if (raknetInstance->isServer())
		raknetInstance->announceServer(user->name);

	if (netCallback) {
		netCallback->levelGenerated(level);
	}

#if defined(WIN32) || defined(RPI) || defined(__VITA__) || defined(__SWITCH__)
	if (_commandServer) {
		delete _commandServer;
	}
	_commandServer = new CommandServer(this);
	_commandServer->init(commandPort);
#endif

	// Hack to (hopefully) get the players to show (note: in LevelListener
	// instead, since adding yourself always generates a entityAdded)
	//EntityRenderDispatcher::getInstance()->onGraphicsReset();
}

Player* Minecraft::respawnPlayer(int playerId) {
	for (unsigned int i = 0; i < level->players.size(); ++i) {
		if (level->players[i]->entityId == playerId) {
			resetPlayer(level->players[i]);
			return level->players[i];
		}
	}
	return NULL;
}

void Minecraft::resetPlayer(Player* player) {
	level->validateSpawn();
	player->reset();

	Pos p;
	if(player->hasRespawnPosition()) {
		p = player->getRespawnPosition();
	}
	else {
		p = level->getSharedSpawnPos();
	}
	player->setPos((float)p.x + 0.5f, (float)p.y + 1.0f, (float)p.z + 0.5f);
	player->resetPos(true);

	if (isCreativeMode())
		player->inventory->clearInventoryWithDefault();
}

void Minecraft::respawnPlayer() {
	// RESET THE FRACKING PLAYER HERE
	//bool slowCheck = false;
	//for (int i = 0; i < level->entities.size(); ++i)
	//	if (level->entities[i] == player) slowCheck = true;
	//
	//LOGI("Has entity? %d, %d\n", level->getEntity(player->entityId), slowCheck);

	resetPlayer(player);

	// tell server (or other client) that we re-spawned
	RespawnPacket packet(player);
	raknetInstance->send(packet);
}

void Minecraft::onGraphicsReset()
{
#ifndef STANDALONE_SERVER
	textures->clear();
	
	font->onGraphicsReset();
	gui.onGraphicsReset();

	if (levelRenderer) levelRenderer->onGraphicsReset();
	if (gameRenderer) gameRenderer->onGraphicsReset();

	EntityRenderDispatcher::getInstance()->onGraphicsReset();
	TileEntityRenderDispatcher::getInstance()->onGraphicsReset();
#endif
}

int Minecraft::getProgressStatusId() {
	return progressStageStatusId;
}

const char* Minecraft::getProgressMessage()
{
	return progressMessages[progressStageStatusId];
}

bool Minecraft::isLevelGenerated()
{
	return level != NULL && !isGeneratingLevel;
}

LevelStorageSource* Minecraft::getLevelSource()
{
	return storageSource;
}

int Minecraft::getLicenseId() {
	if (!LicenseCodes::isReady(_licenseId))
		_licenseId = platform()->checkLicense();
	return _licenseId;
}

void Minecraft::audioEngineOn() {
#ifndef STANDALONE_SERVER
    soundEngine->enable(true);
#endif
}
void Minecraft::audioEngineOff() {
#ifndef STANDALONE_SERVER
    soundEngine->enable(false);
#endif
}

void Minecraft::setIsCreativeMode(bool isCreative)
{
#ifdef CREATORMODE
	delete gameMode;
	gameMode = new CreatorMode(this);
	_isCreativeMode = true;
#else
	if (!gameMode || isCreative != _isCreativeMode)
	{
		delete gameMode;
		if (isCreative) gameMode = new CreativeMode(this);
		else			gameMode = new SurvivalMode(this);
		_isCreativeMode = isCreative;
	}
#endif
	if (player)
		gameMode->initAbilities(player->abilities);
}

bool Minecraft::isCreativeMode() {
	return _isCreativeMode;
}

bool Minecraft::isKindleFire(int kindleVersion) {
	if (kindleVersion != 1)
		return false;

	std::string model = platform()->getPlatformStringVar(PlatformStringVars::DEVICE_BUILD_MODEL);
	std::string modelLower(model);
	std::transform(modelLower.begin(), modelLower.end(), modelLower.begin(), tolower);

	return (modelLower.find("kindle") != std::string::npos) && (modelLower.find("fire") != std::string::npos);
}

bool Minecraft::transformResolution(int* w, int* h)
{
	bool changed = false;

	// Kindle Fire 1: reporting wrong height in
	// certain cases (e.g. after screen lock)
	if (isKindleFire(1) && *h >= 560 && *h <= 620) {
		*h = 580;
		changed = true;
	}

	return changed;
}

ICreator* Minecraft::getCreator()
{
#ifdef CREATORMODE
	return ((CreatorMode*)gameMode)->getCreator();
#else
	return NULL;
#endif
}

void Minecraft::optionUpdated( const Options::Option* option, bool value ) {
	if(netCallback != NULL && raknetInstance->isServer() && option == &Options::Option::SERVER_VISIBLE) {
		ServerSideNetworkHandler* ss = (ServerSideNetworkHandler*) netCallback;
		ss->allowIncomingConnections(value);
	}
	if (player && option == &Options::Option::AUTO_JUMP) {
		player->autoJumpEnabled = value;
	}
	if (option == &Options::Option::AMBIENT_OCCLUSION) {
		useAmbientOcclusion = value;
		if (levelRenderer) levelRenderer->allChanged();
	}
#ifndef STANDALONE_SERVER
	if (option == &Options::Option::MIP_MAPPING) {
		Textures::MIPMAP = value;
		if (textures) textures->clear();
		if (font) font->onGraphicsReset();
		if (levelRenderer) levelRenderer->allChanged();
	}
#endif
#ifdef __3DS__
	if (option == &Options::Option::FAR_TERRAIN_PREVIEW) {
		if (levelRenderer) levelRenderer->allChanged();
	}
#endif
	if (option == &Options::Option::LEFT_HANDED && inputHolder) {
		inputHolder->onConfigChanged(createConfig(this));
	}
}

void Minecraft::optionUpdated( const Options::Option* option, float value ) {
#ifndef STANDALONE_SERVER
	if(option == &Options::Option::PIXELS_PER_MILLIMETER) {
		pixelCalcUi.setPixelsPerMillimeter(value * Gui::InvGuiScale);
		pixelCalc.setPixelsPerMillimeter(value);
	}
#endif
}

void Minecraft::optionUpdated( const Options::Option* option, int value ) {
	if (option == &Options::Option::CONTROL_SCHEME && inputHolder) {
		// Touch areas/exclusions depend on the scheme; rebuild them now
		// (reloadOptions on screen close does the same via setSize).
		inputHolder->onConfigChanged(createConfig(this));
	}
}
