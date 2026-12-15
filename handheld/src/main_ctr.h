//
// Created by efimandreev0 on 10.03.2026.
//

#ifndef MINECRAFTCPP_MAIN_CTR_H
#define MINECRAFTCPP_MAIN_CTR_H

#include <atomic>
#include <cassert>
#include <pthread.h>
#include <vector>
#include <cmath>
#include <malloc.h>
#include <algorithm>
#include <unistd.h>
#include <sys/stat.h>

#if defined(__3DS__)
#include <3ds.h>
#include <citro3d.h>
#include <NovaGL.h>
#endif

#include "App.h"
#include "AppPlatform_ctr.h"
#include "client/renderer/GameRenderer.h"
#include "world/level/Level.h"
#include "world/level/chunk/ChunkSource.h"
#include "world/level/chunk/ChunkCache.h"
#include "world/level/storage/ExternalFileLevelStorage.h"
#include "client/renderer/LevelRenderer.h"
#include "client/gui/Screen.h"
#include "client/player/LocalPlayer.h"
#include "platform/time.h"
#include <string>
#include "client/renderer/Chunk.h"
#if MCPE_SECOND_CORE
#include "client/renderer/MeshWorker.h"
#endif
#include "platform/log.h"
#include "util/CtrFrameTiming.h"
#include "platform/input/Mouse.h"
#include "platform/input/Multitouch.h"
#include "platform/input/Keyboard.h"
#include "platform/input/Controller.h"
#include "util/CheckNew3DS.h"
#include "platform/input/CppInput.h"

static bool _app_inited = false;

// Let libctru's __system_allocateHeaps() split MEMREGION_APPLICATION automatically
// based on the active console/launch memory mode (64MB .3dsx, 80MB O3DS, 124MB N3DS)
// instead of reserving a fixed 40MB linear heap that starves the C++ heap on Old 3DS.
// 512KB main-thread stack: worst-case call chains (worldgen + lighting +
// chunk rebuild) plus the Region brightness cache (~10KB on stack) have
// outgrown the old 256KB on hardware; the extra 256KB is negligible
// against the 80MB budget.
u32 __stacksize__ = 512 * 1024;

#ifdef MCPE_DEBUG_LOGS
// Диагностика выхода: каждая строка сразу пишется в файл на SD и закрывается,
// чтобы при зависании последняя успешная строка точно осталась на карте.
#define EXIT_LOG_PATH "sdmc:/3ds/minecraftpe/exit_log.txt"
#define PERF_LOG_PATH "sdmc:/3ds/minecraftpe/perf_log.txt"
static void exitLog(const char* msg) {
    FILE* f = fopen(EXIT_LOG_PATH, "a");
    if (f) {
        fputs(msg, f);
        fputc('\n', f);
        fclose(f);
    }
    printf("%s\n", msg);
}
#else
static inline void exitLog(const char*) {}
#endif

static void initGraphics(App* app, AppContext* state) {
    osSetSpeedupEnable(true);
    printf("[CAPS] Console: %s\n", !IsNew3DS() ? "Old 3DS (aggressive cuts ON)" : "New 3DS");

    gfxInitDefault();
    novaSetFrameBuffers(2);
    nova_init();
    // Keep NovaGL early-Z OFF permanently: with it on, most solid
    // (layer-0, alpha-test-off) blocks vanished on real hardware with
    // screen-aligned cut edges (NovaGL documents this exact early-depth
    // symptom as hardware-only). Hardware-confirmed fixed on O3DS with
    // early-Z disabled (build a9b9166). Do not remove without retesting
    // on hardware -- Azahar/Citra lacks early-depth and cannot show it.
    novaSetEarlyZEnabled(0);
    novaSetSwapInterval(0);
    gfxSet3D(true);
    // Disable NovaGL's built-in per-eye projection shift (it defaults to 0.05f
    // and leaks to non-eye-targeted draws like the bottom screen and menus).
    // All parallax is handled manually by setupCamera / renderItemInHand.
    novaSet3DDepth(0.0f);
    g_stereoNativeActive = true;

    if (!_app_inited) {
        _app_inited = true;
        app->init(*state);
    } else {
        app->onGraphicsReset(*state);
    }

    app->setSize(NOVA_SCREEN_W, NOVA_SCREEN_H);

    // Create the half-res offscreen target now: outside any open frame,
    // once per session. Never create GPU render targets mid-frame.
    prepareLowResTop3ds(app ? ((Minecraft*)app)->textures : NULL);
}

// Exit watchdog: bounds teardown steps that have no internal
// timeout of their own (RakNet delete, sound delete/ndspExit,
// deinitGraphics). Armed per step with a deadline; on expiry it
// logs the step name and terminates via svcExitProcess instead of
// hanging forever (the "dark screen" failure mode). The watchdog
// thread itself is stopped and joined before main returns.
static std::atomic<bool> s_wdArmed{false};
static std::atomic<bool> s_wdStop{false};
static std::atomic<unsigned int> s_wdDeadlineMs{0};
static const char* s_wdStep = "";
static pthread_t s_wdThread;
static void exitWatchdogArm(const char* step, int timeoutMs) {
    s_wdStep = step;
    s_wdDeadlineMs = (unsigned int)getTimeMs() + (unsigned int)timeoutMs;
    s_wdArmed = true;
}
static void exitWatchdogDisarm() { s_wdArmed = false; }
static void* exitWatchdogMain(void*) {
    while (!s_wdStop.load()) {
        svcSleepThread(50000000ULL); // 50ms
        if (s_wdArmed.load() && (int)getTimeMs() >= (int)s_wdDeadlineMs.load()) {
            char buf[192];
            snprintf(buf, sizeof(buf), "[EXIT] WATCHDOG: step '%s' exceeded deadline -> svcExitProcess", s_wdStep);
            exitLog(buf);
            svcExitProcess();
        }
    }
    return NULL;
}

[[maybe_unused]] static void deinitGraphics() {
    exitLog("[EXIT] nova_fini: begin");
    nova_fini(); // Очистка транслятора
    exitLog("[EXIT] nova_fini: done");
    exitLog("[EXIT] gfxExit: begin");
    gfxExit();
    exitLog("[EXIT] gfxExit: done");
}

// Указатель на приложение — нужен обработчикам ввода, чтобы читать опции
// (схему управления) и спрашивать у Gui попадание тача по кнопкам.
static MAIN_CLASS* s_app = nullptr;

static bool ctrXybaInGame() {
    return s_app && s_app->options.isXybaCamera()
        && s_app->level != nullptr && s_app->screen == nullptr;
}

static bool ctrCstickInGame() {
    return s_app && s_app->options.isCstickCamera()
        && s_app->level != nullptr && s_app->screen == nullptr;
}

static bool ctrCppInGame() {
    return s_app && s_app->options.isCppCamera()
        && s_app->level != nullptr && s_app->screen == nullptr;
}

// Stick/XYBA camera schemes: touch never drives the camera (Multitouch
// is not fed); the bottom screen is buttons only.
static bool ctrNoTouchCamInGame() {
    return ctrXybaInGame() || ctrCstickInGame() || ctrCppInGame();
}

// IRRST (New 3DS C-Stick / Circle Pad Pro). Init may fail on an Old 3DS
// without the accessory; then reads are skipped entirely (zero stick)
// and irrstExit is not called — no delay, no error.
static bool s_irrstOk = false;

void handleTouch() {
    static bool wasTouching = false;
    static int16_t lastX = 0;
    static int16_t lastY = 0;
    static bool jumpHeld = false;
    static bool invHeld  = false;

    touchPosition touch;
    hidTouchRead(&touch);

    bool isTouching = (hidKeysHeld() & KEY_TOUCH) != 0;
    bool noTouchCam = ctrNoTouchCamInGame();

    if (isTouching) {
        int16_t x = touch.px;
        int16_t y = touch.py;

        if (!wasTouching) {
            Mouse::feed(MouseAction::ACTION_LEFT, MouseAction::DATA_DOWN, x, y);
            // В схемах XYBA/C-Stick стилус не крутит камеру — Multitouch не кормим.
            if (!noTouchCam) Multitouch::feed(1, MouseAction::DATA_DOWN, x, y, 0);
            wasTouching = true;
        } else if (x != lastX || y != lastY) {
            Mouse::feed(MouseAction::ACTION_MOVE, MouseAction::DATA_DOWN, x, y);
            if (!noTouchCam) Multitouch::feed(1, MouseAction::DATA_DOWN, x, y, 0);
        }

        lastX = x;
        lastY = y;
    }
    else if (wasTouching) {
        Mouse::feed(MouseAction::ACTION_LEFT, MouseAction::DATA_UP, lastX, lastY);
        if (!noTouchCam) Multitouch::feed(1, MouseAction::DATA_UP, lastX, lastY, 0);
        wasTouching = false;
    }

    // controlButtonAt itself gates on scheme/level/screen; Jump (1) only
    // exists in the XYBA touch scheme, Inventory (2) is full-width in
    // XYBA SELECT / C-Stick.
    int btn = (noTouchCam && isTouching && s_app)
        ? s_app->gui.controlButtonAt(lastX, lastY)
        : 0;

    bool wantJump = (btn == 1);
    if (wantJump != jumpHeld) {
        Keyboard::feed(Keyboard::KEY_SPACE, wantJump ? 1 : 0);
        jumpHeld = wantJump;
    }
    bool wantInv = (btn == 2);
    if (wantInv != invHeld) {
        Keyboard::feed(Keyboard::KEY_E, wantInv ? 1 : 0);
        invHeld = wantInv;
    }
}
#ifdef MCPE_DEBUG_LOGS
// Perf log (hardware diagnostics): one line per 120 frames while the debug
// overlay is on (gfx_debug:1 in options.txt). Lines are buffered in RAM and
// flushed to SD in 16 KB chunks so logging itself does not pollute frame
// times (the old open/append/close per line did). On a retail 3DS printf
// goes nowhere, so this file is the way to read frame times back: play
// seed `nyan`, then copy perf_log.txt from the SD card.
static std::string s_perfBuffer;
static void flushPerfLog() {
    if (s_perfBuffer.empty()) return;
    FILE* f = fopen(PERF_LOG_PATH, "a");
    if (f) {
        fwrite(s_perfBuffer.data(), 1, s_perfBuffer.size(), f);
        fclose(f);
        s_perfBuffer.clear();
    }
}
static void writePerfLogFrame(Minecraft* mc, int frameCounter) {
    static long s_prevDraws = -1;
    static long s_prevTris = -1;
    static int s_prevFrame = 0;
    static float s_prevSaveSer = 0.0f;
    static float s_prevSaveWrite = 0.0f;
    static int s_prevSaveChunks = 0;
    char tmp[2048];
    int n = 0;
    const struct mallinfo mi = mallinfo();
    ExternalFileSaveStats save = getExternalFileSaveStats();
    const long drawsTotal = novaGetDrawCallsTotal();
    const long trisTotal = novaGetTrianglesTotal();
    const int windowFrames = (s_prevDraws >= 0 && frameCounter > s_prevFrame)
        ? (frameCounter - s_prevFrame) : 120;
    n += snprintf(tmp + n, sizeof(tmp) - n,
        "fps=%d total=%.2fms heapFree=%.0fKB heapUsed=%.0fKB linFree=%.0fKB splitsMax=%d splitsLast=%d",
        CtrFrameTiming::fps, (double)CtrFrameTiming::totalMs,
        (double)mi.fordblks / 1024.0, (double)mi.uordblks / 1024.0, (double)linearSpaceFree() / 1024.0,
        novaGetMaxFrameSplits(), novaGetFrameSplitsLast());
    n += snprintf(tmp + n, sizeof(tmp) - n,
        " gpuDraw=%.2f gpuDrawMax=%.2f gpuProc=%.2f drawsAvg=%.0f drawsMax=%d trisAvg=%.0f trisMax=%d",
        (double)novaGetGpuDrawingMs(), (double)novaGetGpuDrawingMaxMs(), (double)novaGetGpuProcessingMs(),
        s_prevDraws >= 0 ? (double)(drawsTotal - s_prevDraws) / (double)windowFrames : 0.0,
        novaGetMaxFrameDraws(),
        s_prevTris >= 0 ? (double)(trisTotal - s_prevTris) / (double)windowFrames : 0.0,
        novaGetMaxFrameTris());
    {
        float fAvg = 0, fP95 = 0, fP99 = 0, fMax = 0;
        CtrFrameTiming::frameStats(fAvg, fP95, fP99, fMax);
        const char* worstStage = "-";
        const int miss33 = CtrFrameTiming::consumeMiss33(worstStage);
        n += snprintf(tmp + n, sizeof(tmp) - n,
            " fAvg=%.2f fP95=%.2f fP99=%.2f fMax=%.2f miss33=%d worstStage=%s presentGpu=%.2f presentVsync=%.2f",
            (double)fAvg, (double)fP95, (double)fP99, (double)fMax, miss33, worstStage,
            (double)novaGetSwapEndMs(), (double)novaGetSwapVsyncMs());
    }
    if (mc && mc->levelRenderer)
        n += snprintf(tmp + n, sizeof(tmp) - n, " visChunks=%d", mc->levelRenderer->getRenderedChunkCount());
    if (mc && mc->level) {
        n += snprintf(tmp + n, sizeof(tmp) - n, " entities=%d", (int)mc->level->entities.size());
        Level* lv = mc->level;
        if (mc->options.renderDebug) {
            int mobs = 0, items = 0, nearMobs = 0;
            for (size_t ei = 0; ei < lv->entities.size(); ei++) {
                Entity* e = lv->entities[ei];
                if (e->isEntityType(64)) items++; // EntityTypes::IdItemEntity
                else if (e->isMob() || e->isPlayer()) {
                    mobs++;
                    if (!e->isPlayer()) {
                        for (size_t pi = 0; pi < lv->players.size(); pi++) {
                            Entity* p = lv->players[pi];
                            if (e->distanceToSqr(p->x, p->y, p->z) < 28.0f * 28.0f) { nearMobs++; break; }
                        }
                    }
                }
            }
            float wf = (float)(windowFrames > 0 ? windowFrames : 120);
            n += snprintf(tmp + n, sizeof(tmp) - n,
                " mobs=%d items=%d tileEnts=%d nearMobs=%d ticksF=%.2f entTickedF=%.1f entSkippedF=%.1f entTickMsF=%.2f entTickMax=%.2f aiMsF=%.2f moveMsF=%.2f pushMsF=%.2f getEntMsF=%.2f chunkSrcMsF=%.2f spawnMsF=%.2f tileEntTickMsF=%.2f tileEntTickMax=%.2f tileTickMsF=%.2f tileTickMax=%.2f",
                mobs, items, (int)lv->tileEntities.size(), nearMobs,
                (double)lv->ticksWin / wf, (double)lv->entTickedWin / wf, (double)lv->entSkippedWin / wf,
                (double)(lv->entTickMsWin / wf), (double)lv->entTickMsWinMax,
                (double)(lv->aiMsWin / wf), (double)(lv->moveMsWin / wf),
                (double)(lv->pushMsWin / wf), (double)(lv->getEntMsWin / wf),
                (double)(lv->chunkSrcMsWin / wf), (double)(lv->spawnMsWin / wf),
                (double)(lv->tileEntTickMsWin / wf), (double)lv->tileEntTickMsWinMax,
                (double)(lv->tileTickMsWin / wf), (double)lv->tileTickMsWinMax);
        }
        lv->entTickMsWin = 0.0f; lv->entTickMsWinMax = 0.0f;
        lv->tileEntTickMsWin = 0.0f; lv->tileEntTickMsWinMax = 0.0f;
        lv->tileTickMsWin = 0.0f; lv->tileTickMsWinMax = 0.0f;
        lv->aiMsWin = 0.0f; lv->moveMsWin = 0.0f; lv->pushMsWin = 0.0f;
        lv->getEntMsWin = 0.0f; lv->chunkSrcMsWin = 0.0f; lv->spawnMsWin = 0.0f;
        lv->ticksWin = 0; lv->entTickedWin = 0; lv->entSkippedWin = 0;
    }
    if (CtrFrameTiming::winMaxMs[CtrFrameTiming::UDC] > 0.05f)
        n += snprintf(tmp + n, sizeof(tmp) - n, " uDCmax=%.2f", (double)CtrFrameTiming::winMaxMs[CtrFrameTiming::UDC]);
    if (CtrFrameTiming::winMaxMs[CtrFrameTiming::TICK] > 0.05f)
        n += snprintf(tmp + n, sizeof(tmp) - n, " tickmax=%.2f", (double)CtrFrameTiming::winMaxMs[CtrFrameTiming::TICK]);
    if (CtrFrameTiming::winMaxMs[CtrFrameTiming::LIGHTS] > 0.05f)
        n += snprintf(tmp + n, sizeof(tmp) - n, " lightMax=%.2f", (double)CtrFrameTiming::winMaxMs[CtrFrameTiming::LIGHTS]);
    if (Chunk::s_rebuildCountWindow > 0)
        n += snprintf(tmp + n, sizeof(tmp) - n, " rebuilds=%d rebuildMs=%.2f avg=%.2f rebuildScanMs=%.2f rebuildEmitMs=%.2f rebuildUploadMs=%.2f rebuildPackMaxMs=%.2f sectPerSec=%.1f rebuildStepAvgMs=%.2f dirtyVisAvgMs=%.2f dirtyVisMaxMs=%.2f accumPeakKB=%.0f bfsAllVisFrames=%d",
                Chunk::s_rebuildCountWindow, (double)Chunk::s_rebuildMsWindow,
                (double)(Chunk::s_rebuildMsWindow / (float)Chunk::s_rebuildCountWindow),
                (double)Chunk::s_rebuildScanMsWindow, (double)Chunk::s_rebuildEmitMsWindow,
                (double)Chunk::s_rebuildUploadMsWindow, (double)Chunk::s_packMaxMsWindow,
                (double)Chunk::s_rebuildCountWindow * 60.0 / (double)(windowFrames > 0 ? windowFrames : 120),
                LevelRenderer::s_stepCountWindow > 0 ? (double)(LevelRenderer::s_stepMsWindow / (float)LevelRenderer::s_stepCountWindow) : 0.0,
                Chunk::s_dirtyVisCount > 0 ? (double)(Chunk::s_dirtyVisSumMs / (float)Chunk::s_dirtyVisCount) : 0.0,
                (double)Chunk::s_dirtyVisMaxMs,
                (double)Chunk::s_accumPeakBytesWindow / 1024.0, LevelRenderer::s_bfsAllVisFramesWindow);
#if MCPE_SECOND_CORE
    {
        const MeshWorker::WorkerStats ws = MeshWorker::drainStats();
        const MeshWorker::HashStats& hs = MeshWorker::hashStats();
        const double builtPerSec = windowFrames > 0
            ? (double)ws.built * (double)CtrFrameTiming::fps / (double)windowFrames : 0.0;
        n += snprintf(tmp + n, sizeof(tmp) - n,
            " mwState=%d mwBuilt=%d mwPerSec=%.1f mwMs=%.2f mwSnapMs=%.2f mwSnapMax=%.2f mwUpMs=%.2f mwQueue=%d mwStale=%d mwOver=%d mwSkip=%d mwReq=%d mwApt=%d mwAptPct=%d mwHeapD=%d mwHeapMin=%d mwLost=%d mwShare=%.3f mwCatW=%d/%d/%d/%d mwCatM=%d/%d/%d/%d/%d mwHashCmp=%d mwHashMis=%d mwHashSkip=%d mwHashOver=%d mwHashOor=%d mwHashMaxV=%d",
            MeshWorker::workerState(), ws.built, builtPerSec,
            ws.built > 0 ? (double)(ws.workerMsSum / (float)ws.built) : 0.0,
            (double)ws.snapMsSum, (double)ws.snapMsMax, (double)ws.uploadMsSum,
            MeshWorker::queuedCount(), ws.staleDrops, ws.overflowDrops,
            ws.skippedShape, ws.aptRequested, ws.aptRc, ws.aptAccepted, ws.heapDeltaKB, ws.heapMinKB,
            mc->levelRenderer ? mc->levelRenderer->countLostSections() : 0,
            (ws.built + LevelRenderer::s_catMainNearFirst + LevelRenderer::s_catMainNearUpdate
                + LevelRenderer::s_catMainFarFirst + LevelRenderer::s_catMainFarUpdate) > 0
                ? (double)ws.built / (double)(ws.built + LevelRenderer::s_catMainNearFirst
                    + LevelRenderer::s_catMainNearUpdate + LevelRenderer::s_catMainFarFirst
                    + LevelRenderer::s_catMainFarUpdate) : 0.0,
            ws.catBuilt[0], ws.catBuilt[1], ws.catBuilt[2], ws.catBuilt[3],
            LevelRenderer::s_catMainNearFirst, LevelRenderer::s_catMainNearUpdate,
            LevelRenderer::s_catMainFarFirst, LevelRenderer::s_catMainFarUpdate,
            LevelRenderer::s_catMainPriority,
            hs.compared, hs.mismatches, hs.skippedMutating, hs.overflows,
            hs.outOfRangeProbes, hs.maxLayerVerts);
    }
#endif
    // snprintf returns the would-be length on truncation: clamp n so the
    // next snprintf's (sizeof(tmp)-n) can never underflow (UB). Current
    // lines measure ~750 chars of 2048, so this is inert today.
    if (n > (int)sizeof(tmp) - 2)
        n = (int)sizeof(tmp) - 2;
    {
        const int saveChunksDelta = save.chunksWritten - s_prevSaveChunks;
        n += snprintf(tmp + n, sizeof(tmp) - n,
            " saveChunks=%d saveSerMs=%.2f saveWriteMs=%.2f saveMaxWriteMs=%.2f saveFail=%d",
            saveChunksDelta,
            (double)(save.serializeMsTotal - s_prevSaveSer),
            (double)(save.writeMsTotal - s_prevSaveWrite),
            (double)save.maxWriteMs, save.chunksFailed);
    }
    {
        // Synchronous chunk loads (disk read / generation) inside
        // getChunk, wherever called from: HW trapdoor-area tick
        // spikes (tickmax 84-122 ms) had all sub-timers idle; this
        // delta names whether chunk loads did it. Light-enqueue
        // columns are deferred to ChunkCache::tick (chunkSrcMsF).
        static double s_prevReadMs = 0.0, s_prevGenMs = 0.0;
        static int s_prevReadN = 0, s_prevGenN = 0;
        const double rdMs = ChunkCache::statReadMs();
        const double gnMs = ChunkCache::statGenMs();
        const int rdN = ChunkCache::statReadCount();
        const int gnN = ChunkCache::statGenCount();
        if (rdN != s_prevReadN || gnN != s_prevGenN)
            n += snprintf(tmp + n, sizeof(tmp) - n,
                " chunkLoadMs=%.1f/%.1f chunkLoadN=%d/%d",
                rdMs >= s_prevReadMs ? rdMs - s_prevReadMs : rdMs,
                gnMs >= s_prevGenMs ? gnMs - s_prevGenMs : gnMs,
                rdN >= s_prevReadN ? rdN - s_prevReadN : rdN,
                gnN >= s_prevGenN ? gnN - s_prevGenN : gnN);
        s_prevReadMs = rdMs; s_prevGenMs = gnMs; s_prevReadN = rdN; s_prevGenN = gnN;
        static double s_prevEnqMs = 0.0;
        static int s_prevEnqN = 0;
        const double enqMs = ChunkCache::statEnqueueMs();
        const int enqN = ChunkCache::statEnqueueCount();
        if (enqN != s_prevEnqN) {
            int pendLight = 0;
            if (mc && mc->level && mc->level->getChunkSource())
                pendLight = mc->level->getChunkSource()->pendingLightCount();
            n += snprintf(tmp + n, sizeof(tmp) - n,
                " enqueueMs=%.1f enqueueN=%d pendLight=%d",
                enqMs >= s_prevEnqMs ? enqMs - s_prevEnqMs : enqMs,
                enqN >= s_prevEnqN ? enqN - s_prevEnqN : enqN,
                pendLight);
        }
        s_prevEnqMs = enqMs; s_prevEnqN = enqN;
    }
    {
        extern float g_gameModeMsWin, g_gameModeMsWinMax;
        extern float g_particleMsWin, g_particleMsWinMax;
        if (g_gameModeMsWin > 0.01f || g_particleMsWin > 0.01f) {
            const float wf = (float)(windowFrames > 0 ? windowFrames : 120);
            n += snprintf(tmp + n, sizeof(tmp) - n,
                " gameModeMsF=%.2f gameModeMax=%.2f partMsF=%.2f partMax=%.2f",
                (double)(g_gameModeMsWin / wf), (double)g_gameModeMsWinMax,
                (double)(g_particleMsWin / wf), (double)g_particleMsWinMax);
        }
        g_gameModeMsWin = 0.0f; g_gameModeMsWinMax = 0.0f;
        g_particleMsWin = 0.0f; g_particleMsWinMax = 0.0f;
        if (mc && mc->level)
            n += snprintf(tmp + n, sizeof(tmp) - n, " ctrlScheme=%d", mc->options.controlScheme);
    }
    for (int i = 0; i < CtrFrameTiming::STAGE_COUNT; i++) {
        CtrFrameTiming::winMaxMs[i] = 0.0f;
        if (CtrFrameTiming::lastMs[i] > 0.01f && n < (int)sizeof(tmp) - 32)
            n += snprintf(tmp + n, sizeof(tmp) - n, " %s=%.2f", CtrFrameTiming::names[i], (double)CtrFrameTiming::lastMs[i]);
    }
    if (n > (int)sizeof(tmp) - 2)
        n = (int)sizeof(tmp) - 2;
    n += snprintf(tmp + n, sizeof(tmp) - n, " sectBfs=%d sectBfsMs=%.2f bfsStepMaxMs=%.2f",
            LevelRenderer::bfsRunsWindow(), (double)LevelRenderer::bfsMsWindow(), (double)LevelRenderer::bfsStepMaxMsWindow());
    if (n > (int)sizeof(tmp) - 1)
        n = (int)sizeof(tmp) - 1;
    LevelRenderer::bfsRunsWindow() = 0;
    LevelRenderer::bfsMsWindow() = 0.0f;
    LevelRenderer::bfsStepMaxMsWindow() = 0.0f;
    Chunk::s_rebuildMsWindow = 0.0f;
    Chunk::s_rebuildCountWindow = 0;
    Chunk::s_rebuildScanMsWindow = 0.0f;
    Chunk::s_rebuildEmitMsWindow = 0.0f;
    Chunk::s_rebuildUploadMsWindow = 0.0f;
    Chunk::s_packMaxMsWindow = 0.0f;
    Chunk::s_dirtyVisSumMs = 0.0f;
    Chunk::s_dirtyVisMaxMs = 0.0f;
    Chunk::s_dirtyVisCount = 0;
    LevelRenderer::s_stepMsWindow = 0.0f;
    LevelRenderer::s_stepCountWindow = 0;
    LevelRenderer::s_catMainNearFirst = 0;
    LevelRenderer::s_catMainNearUpdate = 0;
    LevelRenderer::s_catMainFarFirst = 0;
    LevelRenderer::s_catMainFarUpdate = 0;
    LevelRenderer::s_catMainPriority = 0;
    Chunk::s_accumPeakBytesWindow = 0;
    LevelRenderer::s_bfsAllVisFramesWindow = 0;
    if (n > 0 && n < (int)sizeof(tmp))
        tmp[n++] = '\n';
    s_perfBuffer.append(tmp, n);
    // No SD writes from the main thread during the leave save: a
    // card stall here froze the Saving screen for ~8 s while the
    // IO thread sat idle (HW main-a484 log). The buffer flushes
    // once at quit-to-title / pause-open flush points instead.
    if (s_perfBuffer.size() > 16384 && !(mc && mc->isLeavingGame()))
        flushPerfLog();
    s_prevDraws = drawsTotal;
    s_prevTris = trisTotal;
    s_prevFrame = frameCounter;
    s_prevSaveSer = save.serializeMsTotal;
    s_prevSaveWrite = save.writeMsTotal;
    s_prevSaveChunks = save.chunksWritten;
}

void printMemoryStats() {
    struct mallinfo mi = mallinfo();

    u32 linearFree = linearSpaceFree();

    float heapUsedMB = (float)mi.uordblks / 1024.0f / 1024.0f;
    float heapFreeMB = (float)mi.fordblks / 1024.0f / 1024.0f;
    float linearFreeMB = (float)linearFree / 1024.0f / 1024.0f;

    printf("[MEMORY] Heap Used: %.2f MB (Free: %.2f MB) | LINEAR RAM FREE: %.2f MB\n",
           heapUsedMB, heapFreeMB, linearFreeMB);
}
#else
static inline void flushPerfLog() {}
#endif
static void trackpadFeed(int stick, float x, float y) {
    float limitX = (std::abs(x) > 0.15f) ? x : 0.0f;
    float limitY = (std::abs(y) > 0.15f) ? y : 0.0f;

    limitX = std::max(-1.0f, std::min(1.0f, limitX));
    limitY = std::max(-1.0f, std::min(1.0f, limitY));

    Controller::feed(stick, Controller::STATE_TOUCH, limitX, limitY);
}

// --- Controller menu navigation -------------------------------------------
// While a screen that takes input is open, physical buttons become menu
// actions (delivered via Screen::handleMenuAction) instead of game keys or
// synthetic mouse clicks. D-pad and circle pad move focus (circle: press at
// 0.5, release at 0.35, dominant axis; repeat after 300 ms then every
// 100 ms). A=ACCEPT, B/Y=BACK, X=ALT, L/ZL=PREV_TAB, R/ZR=NEXT_TAB; START
// closes the pause menu. The XYBA camera scheme applies in-game only.
static Screen* s_lastScreen = nullptr;
static bool s_ignoreUntilRelease = false;
static float s_dpadRepeatAt[4] = {0.0f, 0.0f, 0.0f, 0.0f}; // UP DOWN LEFT RIGHT
static int s_circleDir = 0;   // latched MenuAction (MA_UP..MA_RIGHT) or 0
static float s_circleRepeatAt = 0.0f;

static u32 menuButtonsMask(u32 kHeld) {
    return kHeld & (KEY_A | KEY_B | KEY_X | KEY_Y | KEY_L | KEY_R | KEY_ZL | KEY_ZR
                  | KEY_START | KEY_DUP | KEY_DDOWN | KEY_DLEFT | KEY_DRIGHT);
}

static bool circleCentred() {
    const float sx = Controller::getTransformedX(1, 0.0f, 1.0f, true);
    const float sy = Controller::getTransformedY(1, 0.0f, 1.0f, true);
    return std::abs(sx) < 0.35f && std::abs(sy) < 0.35f;
}

static void releaseAllGameInputs() {
    if (s_app && s_app->player)
        s_app->player->releaseAllKeys();
    Mouse::feed(MouseAction::ACTION_LEFT, 0, 0, 0);
    Mouse::feed(MouseAction::ACTION_RIGHT, 0, 0, 0);
}

static void handleMenuButtonsInner(Screen* scr, u32 kDown, u32 kHeld) {
    const float now = getTimeS();
    // Screen changes are deferred while dispatching (see wrapper
    // below): scr stays alive for the whole dispatch, so buttonClicked
    // can finish its branches safely. Stop delivering further actions
    // this frame once a change is scheduled.
    #define MENU_ALIVE() (s_app && !((Minecraft*)s_app)->hasPendingScreenChange())
    if ((kDown & KEY_A) && MENU_ALIVE()) scr->handleMenuAction(MA_ACCEPT);
    if (!MENU_ALIVE()) return;
    if ((kDown & KEY_B) && MENU_ALIVE()) scr->handleMenuAction(MA_BACK);
    if (!MENU_ALIVE()) return;
    if ((kDown & KEY_Y) && MENU_ALIVE()) scr->handleMenuAction(MA_BACK);
    if (!MENU_ALIVE()) return;
    if ((kDown & KEY_X) && MENU_ALIVE()) scr->handleMenuAction(MA_ALT);
    if (!MENU_ALIVE()) return;
    if ((kDown & (KEY_L | KEY_ZL)) && MENU_ALIVE()) scr->handleMenuAction(MA_PREV_TAB);
    if (!MENU_ALIVE()) return;
    if ((kDown & (KEY_R | KEY_ZR)) && MENU_ALIVE()) scr->handleMenuAction(MA_NEXT_TAB);
    if (!MENU_ALIVE()) return;
    if ((kDown & KEY_START) && scr->isPauseScreen())
        scr->handleMenuAction(MA_BACK);
    if (!MENU_ALIVE()) return;
    #undef MENU_ALIVE

    static const u32 dpadBits[4] = {KEY_DUP, KEY_DDOWN, KEY_DLEFT, KEY_DRIGHT};
    static const MenuAction dpadActs[4] = {MA_UP, MA_DOWN, MA_LEFT, MA_RIGHT};
    for (int i = 0; i < 4; i++) {
        if (!(kHeld & dpadBits[i])) continue;
        const bool edge = (kDown & dpadBits[i]) != 0;
        if (edge || now >= s_dpadRepeatAt[i]) {
            scr->handleMenuAction(dpadActs[i]);
            if (!s_app || ((Minecraft*)s_app)->hasPendingScreenChange()) return;
            s_dpadRepeatAt[i] = now + (edge ? 0.30f : 0.10f);
        }
    }

    // Circle pad: same axis mapping as N3dsMoveInput (xa += -stickX with
    // left positive, ya += -stickY with forward positive).
    const float right = -Controller::getTransformedX(1, 0.0f, 1.0f, true);
    const float up = -Controller::getTransformedY(1, 0.0f, 1.0f, true);
    int dir = 0;
    float mag = 0.0f;
    if (std::abs(right) > std::abs(up)) {
        mag = std::abs(right);
        dir = (right > 0.0f) ? (int)MA_RIGHT : (int)MA_LEFT;
    } else {
        mag = std::abs(up);
        dir = (up > 0.0f) ? (int)MA_UP : (int)MA_DOWN;
    }
    if (s_circleDir != 0) {
        const float latchMag = (s_circleDir == (int)MA_LEFT || s_circleDir == (int)MA_RIGHT)
            ? std::abs(right) : std::abs(up);
        if (latchMag < 0.35f)
            s_circleDir = 0;
    }
    if (s_circleDir == 0 && mag > 0.5f) {
        s_circleDir = dir;
        scr->handleMenuAction((MenuAction)dir);
        if (!s_app || ((Minecraft*)s_app)->hasPendingScreenChange()) return;
        s_circleRepeatAt = now + 0.30f;
    } else if (s_circleDir != 0 && now >= s_circleRepeatAt) {
        scr->handleMenuAction((MenuAction)s_circleDir);
        if (!s_app || ((Minecraft*)s_app)->hasPendingScreenChange()) return;
        s_circleRepeatAt = now + 0.10f;
    }
}

static void handleMenuButtons(Screen* scr, u32 kDown, u32 kHeld) {
    // Hold screenMutex across the whole controller dispatch (as
    // tickInput does for touch/keyboard): setScreen() during
    // buttonClicked() only schedules, so the screen and its buttons
    // stay alive until every branch of buttonClicked() has run. The
    // scheduled change is applied immediately after dispatch.
    Minecraft* mc = (Minecraft*)s_app;
    if (mc) mc->lockScreenChanges();
    handleMenuButtonsInner(scr, kDown, kHeld);
    if (mc) mc->unlockScreenChangesApply();
}

void handleController() {
    u32 kDown = hidKeysDown();
    u32 kUp = hidKeysUp();
    u32 kHeld = hidKeysHeld();
    u32 changed = kDown | kUp;

    circlePosition cp;
    hidCircleRead(&cp);
    trackpadFeed(1, (float)cp.dx / 156.0f, -(float)cp.dy / 156.0f);
#if defined(MCPE_DEBUG_LOGS) && defined(MCPE_TEST_SINK_LOG)
    {
        static int s_calls = 0;
        static int s_frameNo = 0;
        static FILE* s_ff = NULL;
        static bool s_started = false;
        s_calls++;
        if (!s_started && s_app && s_app->player) {
            s_started = true;
            s_ff = fopen("sdmc:/3ds/minecraftpe/sink_frames.txt", "w");
            if (s_ff) { fprintf(s_ff, "WORLD_START calls=%d\n", s_calls); fflush(s_ff); }
        }
        if (s_started && s_frameNo < 10800) {
            s_frameNo++;
            if (s_ff) { fprintf(s_ff, "frame=%d dx=%d dy=%d calls=%d\n", s_frameNo, (int)cp.dx, (int)cp.dy, s_calls); fflush(s_ff); }
        }
    }
    {
        // Raw HID shared-memory shadow log (libctru 2.7.0 hidScanInput
        // reads the PAD entry only when index!=0 or tick0!=tick1).
        static int s_hidNo = 0;
        static FILE* s_hf = NULL;
        static bool s_hStarted = false;
        static u64 s_lastTick = 0;
        u64 now = svcGetSystemTick();
        u32 dtUs = s_lastTick ? (u32)((now - s_lastTick) / 268ULL) : 0;
        s_lastTick = now;
        if (!s_hStarted && s_app && s_app->player) {
            s_hStarted = true;
            s_hf = fopen("sdmc:/3ds/minecraftpe/sink_hid.txt", "w");
        }
        if (s_hStarted && s_hidNo < 10800 && hidSharedMem) {
            s_hidNo++;
            u32 idx = hidSharedMem[4];
            u32 idxC = idx > 7 ? 7 : idx;
            u64 t0 = *(u64*)&hidSharedMem[0];
            u64 t1 = *(u64*)&hidSharedMem[2];
            u32 eBtn = hidSharedMem[10 + idxC * 4];
            circlePosition eCp;
            memcpy(&eCp, &hidSharedMem[10 + idxC * 4 + 3], sizeof(eCp));
            u32 e0Btn = hidSharedMem[10];
            circlePosition e0Cp;
            memcpy(&e0Cp, &hidSharedMem[13], sizeof(e0Cp));
            circlePosition rCp;
            hidCircleRead(&rCp);
            if (s_hf) {
                fprintf(s_hf, "f=%d dtUs=%u idx=%u t0=%llu t1=%llu eBtn=%08x eDx=%d eDy=%d e0Btn=%08x e0Dx=%d e0Dy=%d held=%08x rDx=%d rDy=%d\n",
                    s_hidNo, dtUs, idx, (unsigned long long)t0, (unsigned long long)t1,
                    eBtn, (int)eCp.dx, (int)eCp.dy, e0Btn, (int)e0Cp.dx, (int)e0Cp.dy,
                    hidKeysHeld(), (int)rCp.dx, (int)rCp.dy);
                fflush(s_hf);
            }
        }
    }
#endif

    // Right-stick camera source: New 3DS C-Stick via irrst (scheme
    // CSTICK and additively elsewhere, as before). Circle Pad Pro
    // (ir:USER) ONLY under its own opt-in scheme on Old 3DS: the
    // worker and its allocations exist solely while that scheme is
    // selected; deselecting stops+frees them here (bounded join),
    // and the CPP scheme on New 3DS falls through to irrst.
    if (s_app && s_app->options.isCppCamera() && !IsNew3DS()) {
        cppInputStart();
        int cdx = 0, cdy = 0;
        cppInputRead(cdx, cdy);
        trackpadFeed(2, (float)cdx / 156.0f, -(float)cdy / 156.0f);
    } else {
        if (cppInputStarted())
            cppInputStop();
        circlePosition cs = {0, 0};
        if (s_irrstOk) irrstCstickRead(&cs);
        trackpadFeed(2, (float)cs.dx / 156.0f, -(float)cs.dy / 156.0f);
    }

    // Screen transition: release held game inputs and ignore every mapped
    // button until it has been released once, so e.g. A on "Back to game"
    // cannot jump and X/Y opening the inventory cannot act inside it.
    {
        Screen* scr = s_app ? s_app->screen : NULL;
        if (scr != s_lastScreen) {
            s_lastScreen = scr;
            s_ignoreUntilRelease = true;
            if (scr) scr->hideMenuFocus();
            releaseAllGameInputs();
            s_circleDir = 0;
            for (int i = 0; i < 4; i++) s_dpadRepeatAt[i] = 0.0f;
        }
        if (s_ignoreUntilRelease) {
            if (menuButtonsMask(kHeld) == 0 && circleCentred())
                s_ignoreUntilRelease = false;
            else
                return;
        }
        if (scr && !scr->passEvents) {
            handleMenuButtons(scr, kDown, kHeld);
            return;
        }
    }

    if(changed & KEY_DUP) Keyboard::feed(Keyboard::KEY_F5, (kHeld & KEY_DUP) ? 1 : 0);
    if(changed & (KEY_DRIGHT | KEY_ZR)) Keyboard::feed(Keyboard::KEY_RIGHT, (kHeld & (KEY_DRIGHT | KEY_ZR)) ? 1 : 0);
    if(changed & (KEY_DLEFT | KEY_ZL)) Keyboard::feed(Keyboard::KEY_LEFT, (kHeld & (KEY_DLEFT | KEY_ZL)) ? 1 : 0);
    if(changed & KEY_DDOWN) Keyboard::feed(Keyboard::KEY_LSHIFT, (kHeld & KEY_DDOWN) ? 1 : 0);

    if (ctrXybaInGame()) {
        float lx = 0.0f, ly = 0.0f;
        if (kHeld & KEY_A) lx += 1.0f;
        if (kHeld & KEY_Y) lx -= 1.0f;
        if (kHeld & KEY_B) ly += 1.0f;
        if (kHeld & KEY_X) ly -= 1.0f;
        const float kLookSpeed = 0.75f;
        Controller::feed(2, Controller::STATE_TOUCH, lx * kLookSpeed, ly * kLookSpeed);
        // XYBA SELECT scheme: SELECT is jump (held = sustained jump,
        // swimming up included), same edge feed as A in Cam Zone.
        // SELECT has no other 3DS use (START+SELECT combo removed;
        // test macro only). Opening a screen releases it: the menu
        // branch returns above and releaseAllGameInputs() clears keys.
        if (s_app->options.isSelectJump() && (changed & KEY_SELECT))
            Keyboard::feed(Keyboard::KEY_SPACE, (kHeld & KEY_SELECT) ? 1 : 0);
    } else {
        if(changed & KEY_A) Keyboard::feed(Keyboard::KEY_SPACE, (kHeld & KEY_A) ? 1 : 0);
        if(changed & KEY_X) Keyboard::feed(Keyboard::KEY_C, (kHeld & KEY_X) ? 1 : 0);
        if(changed & KEY_B) Keyboard::feed(Keyboard::KEY_ESCAPE, (kHeld & KEY_B) ? 1 : 0);
        if(changed & KEY_Y) Keyboard::feed(Keyboard::KEY_E, (kHeld & KEY_Y) ? 1 : 0);
    }
    if(changed & KEY_START) Keyboard::feed(Keyboard::KEY_P, (kHeld & KEY_START) ? 1 : 0);
    if(changed & KEY_R) Mouse::feed(MouseAction::ACTION_LEFT, (kHeld & KEY_R) ? 1 : 0, 0, 0);
    if(changed & KEY_L) Mouse::feed(MouseAction::ACTION_RIGHT, (kHeld & KEY_L) ? 1 : 0, 0, 0);
}
//extern "C" {
//    u32 __ctru_heap_size = 1024 * 1024 * 45;
//
//    u32 __ctru_linear_heap_size = 1024 * 1024 * 24;
//}
int main(int argc, char** argv) {
    romfsInit();

    mkdir("sdmc:/3ds", 0777);
    mkdir("sdmc:/3ds/minecraftpe", 0777);
    mkdir("sdmc:/3ds/minecraftpe/cache", 0777);

#ifdef MCPE_DEBUG_LOGS
    // Очищаем лог выхода в начале сессии (дальше exitLog только дописывает).
    { FILE* f = fopen(EXIT_LOG_PATH, "w"); if (f) fclose(f); }
    { FILE* f = fopen(PERF_LOG_PATH, "w"); if (f) fclose(f); }
#endif

    //FILE* log_file = fopen("sdmc:/3ds/minecraftpe/debug_log.txt", "w");
    //if (log_file) {
    //    static char logBuffer[16 * 1024];
    //    setvbuf(log_file, logBuffer, _IOFBF, sizeof(logBuffer));
    //    dup2(fileno(log_file), STDOUT_FILENO);
    //    dup2(fileno(log_file), STDERR_FILENO);
    //}

    s_irrstOk = (irrstInit() == 0);
    if (!s_irrstOk)
        exitLog("[EXIT] irrstInit failed (no C-Stick/CPP); stick reads skipped");

    MAIN_CLASS* app = new MAIN_CLASS();
    s_app = app;

    app->externalStoragePath = "sdmc:/3ds/minecraftpe";
    app->externalCacheStoragePath = "sdmc:/3ds/minecraftpe/cache";

    int commandPort = 0;
    if (argc > 1) commandPort = atoi(argv[1]);
    if (commandPort != 0) app->commandPort = commandPort;

    AppContext context;
    AppPlatform_3ds platform;
    context.doRender = true;
    context.platform = &platform;

    initGraphics(app, &context);

#ifdef MCPE_DEBUG_LOGS
    int frameCounter = 0;
#endif

    u64 nextFrameTick = svcGetSystemTick();
    const u64 kSysTicksPerSec = SYSCLOCK_ARM11; // 268,123,480 на 3DS

    CtrFrameTiming::init();

    while (aptMainLoop()) {
#ifdef MCPE_TEST_FRAME_WORK_MS
        if (s_app && ((Minecraft*)s_app)->level && ((Minecraft*)s_app)->player
            && !((Minecraft*)s_app)->isGenerating() && !((Minecraft*)s_app)->screen) {
            // TEST ONLY: burn MCPE_TEST_FRAME_WORK_MS of CPU per loop
            // iteration (in-world playing only, so loading/menus stay
            // normal) to reproduce locked-30 pacing behaviour at
            // fixed work levels (20/30/36/45ms) in Azahar.
            const u64 workT0 = svcGetSystemTick();
            const u64 workTicks = (u64)(MCPE_TEST_FRAME_WORK_MS * (SYSCLOCK_ARM11 / 1000));
            while (svcGetSystemTick() - workT0 < workTicks) { }
        }
#endif
        CtrFrameTiming::markStart(CtrFrameTiming::INPUT);
        {
            hidScanInput();

            // Exit is HOME -> Close ONLY (user decision): START+SELECT
            // combo removed; START and SELECT keep their normal in-game
            // meanings. aptMainLoop() going false below runs the full
            // saveGameOnExit() + bounded thread stops after the loop.
#ifdef MCPE_TEST_HOME_CLOSE
            // TEST ONLY: SELECT alone forces the same loop exit a HOME
            // close produces (Azahar cannot trigger a real HOME close).
            // Falls through to the post-loop saveGameOnExit path.
            if (hidKeysHeld() & KEY_SELECT) {
                static bool s_testHomeLogged = false;
                if (!s_testHomeLogged) {
                    s_testHomeLogged = true;
                    exitLog("[EXIT] test HOME close (MCPE_TEST_HOME_CLOSE)");
                }
                flushPerfLog();
                break;
            }
#endif

            handleTouch();
            handleController();
        }
        CtrFrameTiming::markEnd(CtrFrameTiming::INPUT);

        {
            float slider = osGet3DSliderState();
            g_stereoSlider = slider;
            g_stereoEyeCount = (slider > 0.001f) ? novaGetEyeCount() : 1;
        }

        {
            // Loading-screen presentation cap (~10 Hz): skip the WHOLE
            // frame (no update, no swap) while the progress screen is
            // up, so every presented frame is complete on both screens
            // (the old per-screen render throttle presented the bottom
            // screen half-painted -- loading flash) and the loader
            // thread keeps the core. Input above still runs (HOME close
            // is handled by aptMainLoop() returning false).
            static u64 s_lastPresentTick = 0;
            Minecraft* mcNow = (Minecraft*)app;
            // SavingWorldScreen capped too: re-rendering the frozen
            // world at full rate competes with the IO thread for the
            // single core; ~10 Hz presentation is plenty for a dim +
            // chunks-left counter (polls are gated separately).
            if (mcNow && mcNow->screen && (mcNow->screen->isProgressScreen() || mcNow->screen->isSavingScreen())) {
                const u64 nowT = svcGetSystemTick();
                if (s_lastPresentTick != 0 && nowT - s_lastPresentTick < kSysTicksPerSec / 10) {
                    svcSleepThread(1000000);
                    continue;
                }
                s_lastPresentTick = nowT;
            } else {
                s_lastPresentTick = 0;
            }
        }

        {
            app->update();
        }

        // 1. Fetch options if available
        bool limitFramerate = false;
        Minecraft* mc = (Minecraft*)app;
        if (mc) {
            limitFramerate = mc->options.limitFramerate;
        }

        // 2. Determine target FPS
        u64 targetFps = limitFramerate ? 30ULL : 60ULL;
        u64 targetFrameNs = 1000000000ULL / targetFps;

        // 3. VSync / Buffer Swap. Locked-30 mode paces on vblank
        // (present every 2nd vblank inside the swap) instead of the
        // sleep-timer schedule below: even 33.3ms pacing even when
        // CPU work varies, and missed deadlines are counted in
        // CtrFrameTiming (miss33 + worst stage per perf window).
        novaSetSwapInterval(limitFramerate ? 2 : 0);
        CtrFrameTiming::markStart(CtrFrameTiming::PRESENT);
        novaSwapBuffers();
        CtrFrameTiming::markEnd(CtrFrameTiming::PRESENT);
        CtrFrameTiming::addIdleTicks((s64)(novaGetSwapVsyncMs() * (float)(SYSCLOCK_ARM11 / 1000)));

        CtrFrameTiming::endFrame();

#ifdef MCPE_DEBUG_LOGS
        // Console/log I/O every second is surprisingly visible on old 3DS.
        // Keep the memory dump available, but only while the debug overlay is enabled.
        if (mc && mc->options.renderDebug && (frameCounter % 120 == 0)) {
            printMemoryStats();
            writePerfLogFrame(mc, frameCounter);
        }
        frameCounter++;
        if (mc && mc->options.renderDebug) {
            // Flush buffered perf windows when a screen opens
            // (pause) and on quit-to-title (level teardown), so
            // testers keep the windows even when the harness
            // kills the process afterwards. gfx_debug only.
            static Screen* s_prevPerfScreen = nullptr;
            static bool s_perfHadLevel = false;
            if (mc->screen && mc->screen != s_prevPerfScreen)
                flushPerfLog();
            s_prevPerfScreen = mc->screen;
            const bool hasLevelNow = mc->level != nullptr;
            if (s_perfHadLevel && !hasLevelNow)
                flushPerfLog();
            s_perfHadLevel = hasLevelNow;
        }
#endif

        // 4. Tick math
        const u64 kTargetFrameTicks = (targetFrameNs * kSysTicksPerSec) / 1000000000ULL;
        nextFrameTick += kTargetFrameTicks;
        u64 now = svcGetSystemTick();
        
        // If we missed the tick window by a lot (e.g. lag spike), reset it.
        // Otherwise keep the accumulated schedule: the old else-branch reset
        // nextFrameTick=now after any single slow frame, which threw away the
        // phase and made pacing visibly judder (also in menus while swiping).
        if (limitFramerate) {
            // Vblank-paced above; keep the schedule anchored so
            // toggling the option back off doesn't jump.
            nextFrameTick = now;
        } else if (now > nextFrameTick + kTargetFrameTicks * 2) {
            nextFrameTick = now;
        } else if (now < nextFrameTick) {
            u64 remainingTicks = nextFrameTick - now;
            s64 remainingNs = (s64)((remainingTicks * 1000000000ULL) / kSysTicksPerSec);
            if (remainingNs > 0) {
                const u64 sleepT0 = svcGetSystemTick();
                svcSleepThread(remainingNs);
                CtrFrameTiming::addIdleTicks((s64)(svcGetSystemTick() - sleepT0));
            }
        }
    }

    exitLog("[EXIT] main loop ended (aptMainLoop returned false or break)");

    // HOME close (aptMainLoop() false) reaches here: the ONLY exit
    // path. Run the full one-shot exit save (all edits queued+saved,
    // IO drained) without drawing anything or waiting on the GPU —
    // apt is closing us; the saves below wait only on the IO thread
    // with timed waits, and every thread stop is bounded (watchdog
    // escalates to svcExitProcess). Sleep/lid handling stays inside
    // aptMainLoop() above, unaffected.
    exitLog("[EXIT] save on exit: begin");
    {
        Minecraft* mcx = (Minecraft*)s_app;
        if (mcx) {
            mcx->saveGameOnExit();
            // Persist options (incl. the one-time limiter
            // migration marker) so first-session choices stick.
            mcx->options.save();
        }
    }
    exitLog("[EXIT] save on exit: done");

    // Flush perf lines deferred during the leave save (see
    // writePerfLogFrame) -- once here, after the save, never on
    // the Saving screen's main thread.
    flushPerfLog();

    // Stop every thread we own BEFORE returning from main. Returning
    // with threads alive crashes on hardware: libctru teardown unmaps
    // stacks while e.g. the ndsp sound thread still runs on its own
    // (2DS dump: write fault in ndspReadChnState <- ndspThreadMain on
    // an unmapped stack). `delete app` stays disabled: ~Minecraft was
    // bypassed long before this (git history) and its full teardown
    // is untested on 3DS; the targeted stops below cover the threads
    // without running it. Each step logged + bounded; a timeout
    // escalates to svcExitProcess (kernel terminates atomically).
    exitLog("[EXIT] stop threads: begin");
    bool wdCreated = false;
    {
        Minecraft* mcx = (Minecraft*)s_app;
        // 1) Loader thread (detached, cannot be joined): abort flag,
        //    then poll isGenerating() -- generateLevel clears it as
        //    its last action before the thread returns.
        if (mcx && mcx->isGenerating()) {
            exitLog("[EXIT] loader: abort begin");
            mcx->abortLevelLoading();
            int waitedMs = 0;
            while (mcx->isGenerating() && waitedMs < 3000) {
                svcSleepThread(100000000ULL); // 100ms
                waitedMs += 100;
            }
            if (mcx->isGenerating()) {
                int unsaved = mcx->quitSaveRemaining();
                char buf[192];
                snprintf(buf, sizeof(buf), "[EXIT] loader: TIMEOUT after 3000ms, %d edited chunks unsaved (may be lost) -> svcExitProcess", unsaved);
                exitLog(buf);
                flushPerfLog();
                svcExitProcess();
            }
            svcSleepThread(50000000ULL); // 50ms settle for the thread tail
            exitLog("[EXIT] loader: stopped");
        } else {
            exitLog("[EXIT] loader: not generating");
        }
        // 2) IO thread, after saveGameOnExit's final flush.
        if (mcx && mcx->level && mcx->level->getChunkSource()) {
            ChunkSource* csx = mcx->level->getChunkSource();
            exitLog("[EXIT] io: stop begin");
            bool ok = csx->stopIoThread();
            if (ok) {
                exitLog("[EXIT] io: stopped");
            } else {
                int unsaved = mcx->quitSaveRemaining() + csx->countEditedUnsaved();
                char buf[192];
                snprintf(buf, sizeof(buf), "[EXIT] io: TIMEOUT, %d edited chunks unsaved (may be lost) -> svcExitProcess", unsaved);
                exitLog(buf);
                flushPerfLog();
                svcExitProcess();
            }
        } else {
            exitLog("[EXIT] io: no chunk source");
        }
#if MCPE_SECOND_CORE
        // 2b) Mesh worker (core 1): bounded stop like loader/IO above.
        // ~LevelRenderer is NOT run on this path (delete app disabled),
        // so without this the worker could still be writing slots when
        // main returns (the ndsp unmapped-stack crash class). On timeout
        // escalate immediately; stopWorker leaves state=3 (never restart)
        // and leaks its memory on purpose in that case.
        {
            exitLog("[EXIT] core2 worker: stop begin");
            if (!MeshWorker::stopWorker(1000)) {
                exitLog("[EXIT] core2 worker: TIMEOUT -> svcExitProcess");
                flushPerfLog();
                svcExitProcess();
            }
            exitLog("[EXIT] core2 worker: stopped");
        }
#endif
        // Steps 3-4 + graphics have no internal timeout: the exit
        // watchdog bounds each of them (10s) and terminates the
        // process with the step name logged if one ever hangs.
        wdCreated = pthread_create(&s_wdThread, NULL, &exitWatchdogMain, NULL) == 0;
        if (!wdCreated)
            exitLog("[EXIT] watchdog: create FAILED (steps unguarded)");
        // 3) RakNet threads (~RakNetInstance: Shutdown(0) first).
        if (mcx && mcx->raknetInstance) {
            exitLog("[EXIT] raknet: delete begin");
            exitWatchdogArm("raknet delete", 10000);
            delete mcx->raknetInstance;
            exitWatchdogDisarm();
            mcx->raknetInstance = NULL;
            exitLog("[EXIT] raknet: deleted");
        }
        // 4) Sound: delete soundEngine -> ~SoundSystemCtr -> ndspExit
        //    (joins libctru's ndsp thread) / csndExit fallback.
        if (mcx && mcx->soundEngine) {
            exitLog("[EXIT] sound: delete begin");
            exitWatchdogArm("sound delete (ndspExit)", 10000);
            delete mcx->soundEngine;
            exitWatchdogDisarm();
            mcx->soundEngine = NULL;
            exitLog("[EXIT] sound: deleted (ndspExit done)");
        }
    }
    exitLog("[EXIT] stop threads: done");

    exitLog("[EXIT] delete app: skipped (targeted stops above)");

    exitWatchdogArm("deinitGraphics", 10000);
    deinitGraphics();
    exitWatchdogDisarm();

    exitLog("[EXIT] cppStop: begin");
    exitWatchdogArm("cppStop", 3000);
    cppInputStop();
    exitWatchdogDisarm();
    exitLog("[EXIT] cppStop: done");

    exitLog("[EXIT] irrstExit: begin");
    exitWatchdogArm("irrstExit", 10000);
    if (s_irrstOk) irrstExit();
    exitWatchdogDisarm();
    exitLog("[EXIT] irrstExit: done");

    exitLog("[EXIT] romfsExit: begin");
    exitWatchdogArm("romfsExit", 10000);
    romfsExit();
    exitWatchdogDisarm();
    exitLog("[EXIT] romfsExit: done");

    // Watchdog done: stop and join it before returning (its loop
    // polls the stop flag every 50ms, so the join is prompt).
    // Join ONLY if creation succeeded -- joining an uninitialised
    // handle is undefined.
    s_wdStop = true;
    if (wdCreated) {
        pthread_join(s_wdThread, NULL);
        exitLog("[EXIT] watchdog: stopped");
    } else {
        exitLog("[EXIT] watchdog: not created, nothing to join");
    }

    exitLog("[EXIT] returning from main");

    return 0;
}

#endif //MINECRAFTCPP_MAIN_CTR_H
