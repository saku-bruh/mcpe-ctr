#include "GameRenderer.h"
#include "gles.h"

#include "../../util/PerfTimer.h"

#include "LevelRenderer.h"
#include "ItemInHandRenderer.h"
#include "culling/AllowAllCuller.h"
#include "culling/FrustumCuller.h"
#include "entity/EntityRenderDispatcher.h"
#include "../Minecraft.h"
#include "../gamemode/GameMode.h"
#include "../particle/ParticleEngine.h"
#include "../player/LocalPlayer.h"
#include "../gui/Screen.h"
#include "../../world/level/Level.h"
#include "../../world/entity/Mob.h"
#include "../../world/level/chunk/ChunkCache.h"
#include "../../world/level/material/Material.h"
#include "../../world/Facing.h"
#include "../../platform/input/Controller.h"
#include "../../platform/input/Mouse.h"
#include "../../platform/input/Multitouch.h"
#include "../../NinecraftApp.h"
#include "../../world/level/tile/Tile.h"
#include "../player/input/IInputHolder.h"
#include "Textures.h"
#include "../gui/components/ImageButton.h"
#include "Tesselator.h"

#ifdef __3DS__
#include <NovaGL.h>
#include "../../util/CtrFrameTiming.h"
#include "../../util/CheckNew3DS.h"
#endif

int g_stereoEyeCount = 1;
float g_stereoSlider = 0.0f;
bool g_stereoNativeActive = false;

static const float kNativeStereoIntensity = -0.4225f;

static int _shTicks = -1;

#ifdef __3DS__
static const int kTopRenderTarget = 0;
static const int kBottomRenderTarget = 2;
// NovaGL names the bottom framebuffer dimensions in its rotated layout.
static const int kBottomScreenWidth = NOVA_SCREEN_BOTTOM_H;
static const int kBottomScreenHeight = NOVA_SCREEN_BOTTOM_W;

// Optional low-res world target.  The HUD/menus still draw at native size; only
// the expensive 3D world pass is rendered at 200x120 and then upscaled.
static const int kHalfTopWidth = NOVA_SCREEN_W / 2;
static const int kHalfTopHeight = NOVA_SCREEN_H / 2;
static GLuint s_lowResTopTex = 0;
static GLuint s_lowResTopFbo = 0;
static int s_lowResTopW = 0;
static int s_lowResTopH = 0;
static int s_worldViewportW3ds = 0;
static int s_worldViewportH3ds = 0;
static bool s_renderingLowResFbo3ds = false;

static bool s_lowResTopReady = false;
static bool s_lowResTopFailed = false;

// Raw texture binds must invalidate the Textures bind cache afterwards:
// loadAndBindTexture() skips the GL bind when its cache says the texture
// is already bound, so a raw glBindTexture2(0)/other-id here would leave
// the world drawing with texture 0 (proven: no-textures world with
// half-res on). Every raw bind in this file goes through here.
static void bindTextureRaw3ds(Textures* textures, GLuint tex) {
	glBindTexture2(GL_TEXTURE_2D, tex);
	if (textures)
		textures->resetBoundTexture();
}

// Create the low-res target exactly once, from platform init (outside any
// open frame). The previous lazy mid-frame creation (C3D_RenderTargetClear +
// VRAM memset inside an open frame, retried every frame on failure, ids
// leaked on recreate) is the prime suspect for the console crash with
// half-res on -- never create GPU targets mid-frame again.
void prepareLowResTop3ds(Textures* textures) {
	if (s_lowResTopReady || s_lowResTopFailed)
		return;
	s_lowResTopTex = 0;
	s_lowResTopFbo = 0;
	novaCreateRenderTextureFBO(kHalfTopWidth, kHalfTopHeight, 1, &s_lowResTopTex, &s_lowResTopFbo);
	if (s_lowResTopTex == 0 || s_lowResTopFbo == 0) {
		s_lowResTopTex = 0;
		s_lowResTopFbo = 0;
		s_lowResTopFailed = true;
		printf("[LOWRES] offscreen target creation failed; half-res disabled\n");
		return;
	}
	s_lowResTopW = kHalfTopWidth;
	s_lowResTopH = kHalfTopHeight;
	s_lowResTopReady = true;
	// Default filter here; the per-frame choice (soft AA) is applied right
	// before the upscale quad. Unbind immediately: never leave the FBO
	// texture bound (it poisons NovaGL's RAW-hazard split accounting).
	bindTextureRaw3ds(textures, s_lowResTopTex);
	glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	bindTextureRaw3ds(textures, 0);
}

static bool ensureLowResTopTarget3ds() {
	// No mid-frame creation/retry: ready only if init prepared it.
	return s_lowResTopReady && s_lowResTopTex != 0 && s_lowResTopFbo != 0;
}

static void setLowResTopFilter3ds(Textures* textures, bool soft) {
	if (s_lowResTopTex == 0) return;
	bindTextureRaw3ds(textures, s_lowResTopTex);
	glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, soft ? GL_LINEAR : GL_NEAREST);
	glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, soft ? GL_LINEAR : GL_NEAREST);
}
#endif

GameRenderer::GameRenderer( Minecraft* mc )
:	mc(mc),
	renderDistance(0),
	_tick(0),
	_lastTickT(0),
	fovOffset(0),
	fovOffsetO(0),
	fov(1), oFov(1),
	_setupCameraFov(0),
	zoom(1), zoom_x(0), zoom_y(0),
	cameraRoll(0), cameraRollO(0),
	pickDirection(1, 0, 0),

	thirdDistance(4), thirdDistanceO(4),
	thirdRotation(0), thirdRotationO(0),
	thirdTilt(0), thirdTiltO(0),

	fogBr(0), fogBrO(0),

	fr(0), fg(0), fb(0),
	_rotX(0), _rotY(0),
	_rotXlast(0), _rotYlast(0),
	useScreenScissor(false)
{
	saveMatrices();

	itemInHandRenderer = new ItemInHandRenderer(mc);

	EntityRenderDispatcher* e = EntityRenderDispatcher::getInstance();
	e->itemInHandRenderer = itemInHandRenderer;
	e->textures = mc->textures;
}

GameRenderer::~GameRenderer() {
	delete itemInHandRenderer;
}

void renderCursor(float x, float y, Minecraft* minecraft) {
	Tesselator& t = Tesselator::instance;

	minecraft->textures->loadAndBindTexture("gui/cursor.png");
	glEnable(GL_BLEND);

	const float s = 32;
	const float width = 16;
	const float height = 16;
	t.begin();
	t.color(0xffffffff);
	t.vertexUV(x, y + (float)height, 0, 0, 1);
	t.vertexUV(x + (float)width, y + (float)height, 0, 1, 1);
	t.vertexUV(x + (float)width, y, 0, 1, 0);
	t.vertexUV(x, y, 0, 0, 0);
	t.draw();

	glDisable(GL_BLEND);
}

float getMcpeFogEnd(int viewDistance)
{
	static const float kFogEndSteps[4] = {64.0f, 48.0f, 32.0f, 24.0f};
	if (viewDistance < 0) viewDistance = 0;
	if (viewDistance > 3) viewDistance = 3;
	return kFogEndSteps[viewDistance];
}

/*private*/
void GameRenderer::setupCamera(float a, int eye) {
#ifdef __3DS__
	// Far plane follows the fog step: fogEnd + one grid margin.
	renderDistance = getMcpeFogEnd(mc->options.viewDistance) + 32.0f;
#else
    renderDistance = (float) (16 * 16 >> (mc->options.viewDistance));
#endif
#if defined(ANDROID)
    if (mc->isPowerVR() && mc->options.viewDistance <= 2)
		renderDistance *= 0.8f;
#endif

	glMatrixMode(GL_PROJECTION);
    glLoadIdentity2();

    float stereoScale = 0.07f;
    float effectiveStereoScale = g_stereoNativeActive
        ? stereoScale * g_stereoSlider * kNativeStereoIntensity
        : (mc->options.anaglyph3d ? stereoScale : 0.0f);
    if (effectiveStereoScale != 0.0f) glTranslatef2(-(eye * 2 - 1) * effectiveStereoScale, 0, 0);
    if (zoom != 1) {
        glTranslatef2((float) zoom_x, (float) -zoom_y, 0);
		glScalef2(zoom, zoom, 1);
        gluPerspective(_setupCameraFov = getFov(a, true), mc->width / (float) mc->height, 0.05f, renderDistance);
    } else {
        gluPerspective(_setupCameraFov = getFov(a, true), mc->width / (float) mc->height, 0.05f, renderDistance);
    }

    glMatrixMode(GL_MODELVIEW);
    glLoadIdentity2();
    float modelviewStereo = g_stereoNativeActive
        ? 0.10f * g_stereoSlider * kNativeStereoIntensity
        : (mc->options.anaglyph3d ? 0.10f : 0.0f);
    if (modelviewStereo != 0.0f) glTranslatef2((eye * 2 - 1) * modelviewStereo, 0, 0);

    bobHurt(a);
    if (mc->options.bobView) bobView(a);
	 
	moveCameraToPlayer(a);
}

extern int _t_keepPic;

/*public*/
void GameRenderer::render(float a) {
#ifdef __3DS__
	renderDualScreen3ds(a);
	return;
#endif
	TIMER_PUSH("mouse");
	if (mc->player && mc->mouseGrabbed) {
        mc->mouseHandler.poll();
        //printf("Controller.x,y : %f,%f\n", Controller::getX(0), Controller::getY(0));

        float ss = mc->options.sensitivity * 0.6f + 0.2f;
        float sens = (ss * ss * ss) * 8;
        float xo = mc->mouseHandler.xd * sens * 4.f;
        float yo = mc->mouseHandler.yd * sens * 4.f;

		const float now = _tick + a;
		float deltaT = now - _lastTickT;
		if (deltaT > 3.0f) deltaT = 3.0f;
		_lastTickT = now;

		_rotX += xo;
		_rotY += yo;

        int yAxis = -1;
        if (mc->options.invertYMouse) yAxis = 1;

		bool screenCovering = mc->screen && !mc->screen->passEvents;
		if (!screenCovering)
		{
			mc->player->turn(deltaT * _rotXlast, deltaT * _rotYlast * yAxis);
		}
    }

	int xMouse = (int)(Mouse::getX() * Gui::InvGuiScale);
	int yMouse = (int)(Mouse::getY() * Gui::InvGuiScale);
	if (mc->useTouchscreen()) {
		const int pid = Multitouch::getFirstActivePointerIdExThisUpdate();
		if (pid >= 0) {
			xMouse = (int)(Multitouch::getX(pid) * Gui::InvGuiScale);
			yMouse = (int)(Multitouch::getY(pid) * Gui::InvGuiScale);
		} else {
			xMouse = -9999;
			yMouse = -9999;
		}
	}
	TIMER_POP();

	bool hasClearedColorBuffer = false;
	bool hasSetupGuiScreen = false;
	useScreenScissor = false;
	if (mc->isLevelGenerated()) {

		TIMER_PUSH("level");
		if (_t_keepPic < 0) {
		if (!(mc->screen && !mc->screen->renderGameBehind())) {

			if (mc->screen && mc->screen->hasClippingArea(screenScissorArea))
				useScreenScissor = true;

			renderLevel(a);
			hasClearedColorBuffer = true;

			if (!mc->options.hideGui) {
				TIMER_POP_PUSH("gui");
				setupGuiScreen(false);
				hasSetupGuiScreen = true;
				mc->gui.render(a, mc->screen != NULL, xMouse, yMouse);
			}
		}}
		TIMER_POP();

	} else {
        glViewport(0, 0, mc->width, mc->height);
        glMatrixMode(GL_PROJECTION);
        glLoadIdentity2();
        glMatrixMode(GL_MODELVIEW);
        glLoadIdentity2();
        setupGuiScreen(true);
		hasSetupGuiScreen = true;
		hasClearedColorBuffer = true;
    }
	//@todo
	if (!hasSetupGuiScreen)
		setupGuiScreen(!hasClearedColorBuffer);

	if (mc->player && mc->screen == NULL) {
		if (mc->inputHolder) mc->inputHolder->render(a);
		if (mc->player->input) mc->player->input->render(a);
	}

    if (mc->screen != NULL) {
		if (useScreenScissor)
			glDisable2(GL_SCISSOR_TEST);

		mc->screen->render(xMouse, yMouse, a);
#ifdef RPI
		renderCursor(xMouse, yMouse, mc);
#endif
    }

}

#ifdef __3DS__
void GameRenderer::renderDualScreen3ds(float a) {
	TIMER_PUSH("mouse");
	if (mc->player && mc->mouseGrabbed) {
        mc->mouseHandler.poll();

        float ss = mc->options.sensitivity * 0.6f + 0.2f;
        float sens = (ss * ss * ss) * 8;
        float xo = mc->mouseHandler.xd * sens * 4.f;
        float yo = mc->mouseHandler.yd * sens * 4.f;

		const float now = _tick + a;
		float deltaT = now - _lastTickT;
		if (deltaT > 3.0f) deltaT = 3.0f;
		_lastTickT = now;

		_rotX += xo;
		_rotY += yo;

        int yAxis = -1;
        if (mc->options.invertYMouse) yAxis = 1;

		bool screenCovering = mc->screen && !mc->screen->passEvents;
		if (!screenCovering)
		{
			mc->player->turn(deltaT * _rotXlast, deltaT * _rotYlast * yAxis);
		}
    }

	int xMouse = (int)(Mouse::getX() * Gui::InvGuiScale);
	int yMouse = (int)(Mouse::getY() * Gui::InvGuiScale);
	if (mc->useTouchscreen()) {
		const int pid = Multitouch::getFirstActivePointerIdExThisUpdate();
		if (pid >= 0) {
			xMouse = (int)(Multitouch::getX(pid) * Gui::InvGuiScale);
			yMouse = (int)(Multitouch::getY(pid) * Gui::InvGuiScale);
		} else {
			xMouse = -9999;
			yMouse = -9999;
		}
	}
	TIMER_POP();

	useScreenScissor = false;

	// Решаем заранее: занимает ли текущий экран хотбар на нижнем экране.
	// Если да — хотбар уезжает наверх, чтобы игрок видел свои слоты пока
	// копается в инвентаре/крафте/креатив-меню.
	const bool screenHidesHotbar = (mc->screen != NULL && mc->screen->isInGameScreen());
	// Pause is the one in-game screen that keeps the normal bottom UI
	// (dimmed behind it): hotbar stays off the top screen, but dirt/hotbar/
	// panels/minimap still draw on the bottom screen underneath.
	const bool isPauseScreen = (mc->screen != NULL && mc->screen->isPauseScreen());
	// SavingWorldScreen: frozen world on top with HUD suppressed and
	// the screen's own dim+text drawn on top (below); bottom stays dirt.
	const bool isSavingScreen = (mc->screen != NULL && mc->screen->isSavingScreen());

	nova_set_render_target(kTopRenderTarget);
	Gui::ScissorScaleX = Gui::GuiScale;
	Gui::ScissorScaleY = Gui::GuiScale;
	mc->gui.setBottomScreenLayout(false);
	glViewport(0, 0, mc->width, mc->height);
	if (mc->isLevelGenerated()) {
		TIMER_PUSH("level");
		if (_t_keepPic < 0) {
			renderLevelTop3ds(a);
		}
		TIMER_POP();

		if (!mc->options.hideGui && !isSavingScreen) {
			const int hudEyes = (g_stereoNativeActive && g_stereoEyeCount > 1) ? g_stereoEyeCount : 1;
			for (int hudEye = 0; hudEye < hudEyes; hudEye++) {
				if (hudEyes > 1) nova_set_render_target(hudEye);
				#ifdef __3DS__
				CtrFrameTiming::markStart(CtrFrameTiming::GUI);
				#endif
				TIMER_PUSH("hud");
				setupGuiScreen(false, mc->width, mc->height);
				mc->gui.renderTopHud(a);
				TIMER_POP();
				#ifdef __3DS__
				CtrFrameTiming::markEnd(CtrFrameTiming::GUI);
				#endif

				// Хотбар на верхнем экране — только когда нижний скрыт под экраном.
				// Pause is exempt: its bottom UI stays visible (dimmed), so the
				// hotbar must not also appear on the top screen.
				if (screenHidesHotbar && !isPauseScreen) {
					mc->gui.renderHotbarOnTop(a);
				}
			}
		}

		// SavingWorldScreen draws its dim + "Saving world..." text on
		// the TOP screen over the frozen world (per eye). Its bottom
		// render (dirt only) still happens in the bottom pass below.
		if (isSavingScreen && mc->screen != NULL) {
			const int saveEyes = (g_stereoNativeActive && g_stereoEyeCount > 1) ? g_stereoEyeCount : 1;
			for (int saveEye = 0; saveEye < saveEyes; saveEye++) {
				if (saveEyes > 1) nova_set_render_target(saveEye);
				setupGuiScreen(false, mc->width, mc->height);
				mc->screen->setSize((int)(mc->width * Gui::InvGuiScale),
									(int)(mc->height * Gui::InvGuiScale));
				Screen::s_isRenderingTopScreen3ds = true;
				mc->screen->render(xMouse, yMouse, a);
				Screen::s_isRenderingTopScreen3ds = false;
			}
		}
	} else {
		const int menuEyes = (g_stereoNativeActive && g_stereoEyeCount > 1) ? g_stereoEyeCount : 1;
		for (int menuEye = 0; menuEye < menuEyes; menuEye++) {
			if (menuEyes > 1) nova_set_render_target(menuEye);
			glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
			setupGuiScreen(true, mc->width, mc->height);
			if (mc->screen != NULL && mc->screen->renderOnTopScreen3ds()) {
				mc->screen->setSize((int)(mc->width * Gui::InvGuiScale),
									(int)(mc->height * Gui::InvGuiScale));
				Screen::s_isRenderingTopScreen3ds = true;
				mc->screen->render(xMouse, yMouse, a);
				Screen::s_isRenderingTopScreen3ds = false;
			}
		}
	}

	nova_set_render_target(kBottomRenderTarget);
	glViewport(0, 0, kBottomScreenWidth, kBottomScreenHeight);
	Gui::ScissorScaleX = Gui::GuiScale;
	Gui::ScissorScaleY = Gui::GuiScale;
	mc->gui.setBottomScreenLayout(true);
	glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
	setupGuiScreen(true, kBottomScreenWidth, kBottomScreenHeight);

	// NovaGL's mid-frame clear quad feeds the clear colour to the wrong
	// shader input (reads v2 scaled 1/255), so glClear on the bottom target
	// clears to undefined/white on hardware. Paint black explicitly;
	// everything drawn afterwards covers it. (Top screen gets the same
	// treatment implicitly via dirt backgrounds / sky quad.)
	{
		const bool blendWas = glIsEnabled(GL_BLEND) != 0;
		// Alpha test must be restored too: screens drawn afterwards on the
		// bottom screen (crafting etc.) rely on it; leaving it off drew
		// transparent texels as black/white boxes (a9b9166 regression).
		const bool alphaTestWas = glIsEnabled(GL_ALPHA_TEST) != 0;
		glDisable2(GL_BLEND);
		glDisable2(GL_TEXTURE_2D);
		glDisable2(GL_ALPHA_TEST);
		glDisable2(GL_DEPTH_TEST);
		glDepthMask(GL_FALSE);
		const float bw = (float)(kBottomScreenWidth * Gui::InvGuiScale);
		const float bh = (float)(kBottomScreenHeight * Gui::InvGuiScale);
		Tesselator& bt = Tesselator::instance;
		bt.begin();
		bt.color(0.0f, 0.0f, 0.0f);
		bt.vertex(0.0f, bh, -500.0f);
		bt.vertex(bw, bh, -500.0f);
		bt.vertex(bw, 0.0f, -500.0f);
		bt.vertex(0.0f, 0.0f, -500.0f);
		bt.draw();
		glDepthMask(GL_TRUE);
		glEnable2(GL_DEPTH_TEST);
		glEnable2(GL_TEXTURE_2D);
		if (blendWas) glEnable2(GL_BLEND);
		if (alphaTestWas) glEnable2(GL_ALPHA_TEST);
		glColor4f2(1, 1, 1, 1);
	}

	// Hotbar (and bottom-screen status) — draw BEFORE an in-game screen so the
	// screen (chest/crafting/inventory) covers it visually. screenHidesHotbar
	// уже посчитан выше — переиспользуем для решения о bottom-hud.
	// Pause exempted: bottom UI draws (dimmed by the pause screen's own
	// renderBackground gradient) but stays off the top screen, and no touch
	// input reaches it (inputHolder/player input render+tick are gated on
	// screen==NULL, controlButtonAt returns 0 while a screen is open).
	const bool drawBottomHud = mc->isLevelGenerated() && !mc->options.hideGui && (!screenHidesHotbar || isPauseScreen);

	// Земляной фон под всё, что рендерится на нижнем экране в игре:
	// до тач-управления, чтобы кнопки/индикаторы остались видны поверх.
	if (drawBottomHud) {
		mc->gui.renderBottomDirt(a);
	}

	if (mc->isLevelGenerated()) {
		if (mc->player && mc->screen == NULL) {
			if (mc->inputHolder) mc->inputHolder->render(a);
			if (mc->player->input) mc->player->input->render(a);
		}
	}

	if (drawBottomHud) {
		mc->gui.renderBottomHotbar(a);
	}

	// 3DS bottom HUD extras: cam-zone hint and chunk minimap.
	if (drawBottomHud) {
		mc->gui.renderCamZoneHint(a);
		mc->gui.renderWorldMinimap(a);
	}

	if (mc->screen != NULL) {
		Screen* scr = mc->screen;
		scr->setSize((int)(kBottomScreenWidth * Gui::InvGuiScale),
							(int)(kBottomScreenHeight * Gui::InvGuiScale));
		Screen::s_isRenderingTopScreen3ds = false;
		scr->render(xMouse, yMouse, a);
		// render() may have closed the screen (ProgressScreen does this
		// when generation finishes): re-read mc->screen, never the stale
		// pointer (proven NULL-deref crash at world load).
		scr = mc->screen;

		// Controller focus outline, drawn last on the bottom screen:
		// 2-physical-px white outline + slight brighten over the rect.
		if (scr && scr->isMenuFocusVisible()) {
			int fx = 0, fy = 0, fw = 0, fh = 0;
			if (scr->getMenuFocusRect(fx, fy, fw, fh) && fw > 0 && fh > 0) {
				const bool blendWas = glIsEnabled(GL_BLEND) != 0;
				const bool alphaWas = glIsEnabled(GL_ALPHA_TEST) != 0;
				const bool texWas = glIsEnabled(GL_TEXTURE_2D) != 0;
				const float th = 2.0f / Gui::GuiScale; // 2 physical px
				glDisable2(GL_TEXTURE_2D);
				glDisable2(GL_ALPHA_TEST);
				glEnable2(GL_BLEND);
				glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
				Tesselator& ft = Tesselator::instance;
				// brighten
				ft.begin();
				ft.color(1.0f, 1.0f, 1.0f, 0.14f);
				ft.vertex((float)fx, (float)fy + fh, 0);
				ft.vertex((float)fx + fw, (float)fy + fh, 0);
				ft.vertex((float)fx + fw, (float)fy, 0);
				ft.vertex((float)fx, (float)fy, 0);
				ft.draw();
				// outline (4 bars)
				ft.begin();
				ft.color(1.0f, 1.0f, 1.0f, 1.0f);
				ft.vertex((float)fx, (float)fy + th, 0);
				ft.vertex((float)fx + fw, (float)fy + th, 0);
				ft.vertex((float)fx + fw, (float)fy, 0);
				ft.vertex((float)fx, (float)fy, 0);
				ft.vertex((float)fx, (float)fy + fh, 0);
				ft.vertex((float)fx + fw, (float)fy + fh, 0);
				ft.vertex((float)fx + fw, (float)fy + fh - th, 0);
				ft.vertex((float)fx, (float)fy + fh - th, 0);
				ft.vertex((float)fx, (float)fy + fh, 0);
				ft.vertex((float)fx + th, (float)fy + fh, 0);
				ft.vertex((float)fx + th, (float)fy, 0);
				ft.vertex((float)fx, (float)fy, 0);
				ft.vertex((float)fx + fw, (float)fy + fh, 0);
				ft.vertex((float)fx + fw, (float)fy, 0);
				ft.vertex((float)fx + fw - th, (float)fy, 0);
				ft.vertex((float)fx + fw - th, (float)fy + fh, 0);
				ft.draw();
				if (texWas) glEnable2(GL_TEXTURE_2D);
				if (blendWas) glEnable2(GL_BLEND); else glDisable2(GL_BLEND);
				if (alphaWas) glEnable2(GL_ALPHA_TEST);
			}
		}
	}

	Gui::ScissorScaleX = Gui::GuiScale;
	Gui::ScissorScaleY = Gui::GuiScale;
	mc->gui.setBottomScreenLayout(false);
	nova_set_render_target(kTopRenderTarget);
}
#endif

#ifdef __3DS__
void GameRenderer::renderLevelTop3ds(float a) {
	const bool nativeStereo = (g_stereoNativeActive && g_stereoEyeCount > 1);
	const bool lowResWorld = mc->options.halfResolution && !mc->options.anaglyph3d && !nativeStereo;

	if (!lowResWorld) {
		renderLevel(a);
		return;
	}

	if (!ensureLowResTopTarget3ds()) {
		// Target unavailable (creation failed at init): turn the option off
		// for good instead of retrying every frame, and render natively.
		// A setting must never be able to crash the console.
		mc->options.halfResolution = false;
		renderLevel(a);
		return;
	}

	// Render the world into the smaller offscreen target.  renderLevel() reads
	// s_worldViewport* so its viewport matches the FBO instead of the full screen.
	// The FBO texture must NOT be bound while rendering into it: NovaGL's
	// hazard check would split on (nearly) every textured draw, flooding
	// citro3d's 32-entry GX command queue (hardware panic at FrameEnd).
	bindTextureRaw3ds(mc->textures, 0);
	nova_set_render_target(kTopRenderTarget);
	glBindFramebuffer(GL_FRAMEBUFFER, s_lowResTopFbo);
	s_renderingLowResFbo3ds = true;
	s_worldViewportW3ds = kHalfTopWidth;
	s_worldViewportH3ds = kHalfTopHeight;
	renderLevel(a);
	s_worldViewportW3ds = 0;
	s_worldViewportH3ds = 0;
	s_renderingLowResFbo3ds = false;

	// Upscale into the native top-screen target with an ordinary textured
	// fullscreen quad through the normal screen path (same per-draw tilt
	// as every other screen draw). novaBlitTargetToFBO's calibrated tilt
	// was made for other engines and presented this image upside down.
	// Soft AA is just bilinear filtering of this quad.
	glBindFramebuffer(GL_FRAMEBUFFER, 0);
	nova_set_render_target(kTopRenderTarget);
	glViewport(0, 0, mc->width, mc->height);
	nova_invalidate_state_cache();
	{
		glMatrixMode(GL_PROJECTION);
		glPushMatrix2();
		glLoadIdentity2();
		glMatrixMode(GL_MODELVIEW);
		glPushMatrix2();
		glLoadIdentity2();

		glDisable2(GL_DEPTH_TEST);
		glDepthMask(GL_FALSE);
		glDisable2(GL_BLEND);
		glDisable2(GL_ALPHA_TEST);
		glDisable2(GL_CULL_FACE);
		glEnable2(GL_TEXTURE_2D);
		setLowResTopFilter3ds(mc->textures, mc->options.softAntialias);
		glColor4f2(1, 1, 1, 1);

		// Logical extents inside the POT texture (200x120 in 256x128).
		const float su = (float)s_lowResTopW / 256.0f;
		const float sv = (float)s_lowResTopH / 128.0f;
		Tesselator& qt = Tesselator::instance;
		qt.begin();
		qt.color(1.0f, 1.0f, 1.0f, 1.0f);
		qt.vertexUV(-1.0f, -1.0f, 0.0f, 0.0f, 0.0f);
		qt.vertexUV( 1.0f, -1.0f, 0.0f, su,   0.0f);
		qt.vertexUV( 1.0f,  1.0f, 0.0f, su,   sv);
		qt.vertexUV(-1.0f,  1.0f, 0.0f, 0.0f, sv);
		qt.draw();
		// Unbind so the FBO texture is not still bound next frame.
		bindTextureRaw3ds(mc->textures, 0);

		glDepthMask(GL_TRUE);
		glEnable2(GL_DEPTH_TEST);
		glEnable2(GL_CULL_FACE);

		glPopMatrix2();
		glMatrixMode(GL_PROJECTION);
		glPopMatrix2();
		glMatrixMode(GL_MODELVIEW);
	}
	nova_invalidate_state_cache();
}
#endif

/*public*/
void GameRenderer::renderLevel(float a) {

    if (mc->cameraTargetPlayer == NULL) {
		if (mc->player)
		{
			mc->cameraTargetPlayer = mc->player;
		}
		else
		{
			return;
		}
    }

	#ifdef __3DS__
	CtrFrameTiming::markStart(CtrFrameTiming::PICK);
	#endif
	TIMER_PUSH("pick");
    pick(a);

    Mob* cameraEntity = mc->cameraTargetPlayer;
    LevelRenderer* levelRenderer = mc->levelRenderer;
    ParticleEngine* particleEngine = mc->particleEngine;
    float xOff = cameraEntity->xOld + (cameraEntity->x - cameraEntity->xOld) * a;
    float yOff = cameraEntity->yOld + (cameraEntity->y - cameraEntity->yOld) * a;
    float zOff = cameraEntity->zOld + (cameraEntity->z - cameraEntity->zOld) * a;

    for (int i = 0; i < 2; i++) {
        if (mc->options.anaglyph3d) {
            if (i == 0) glColorMask(false, true, true, false);
            else glColorMask(true, false, false, false);
        }

#ifdef __3DS__
        if (g_stereoNativeActive && !s_renderingLowResFbo3ds) {
            novaBeginEye(i);
            nova_set_render_target(i);
        }
#endif

		TIMER_POP_PUSH("clear");
#ifdef __3DS__
		const int worldViewportW = (s_worldViewportW3ds > 0) ? s_worldViewportW3ds : mc->width;
		const int worldViewportH = (s_worldViewportH3ds > 0) ? s_worldViewportH3ds : mc->height;
		glViewport(0, 0, worldViewportW, worldViewportH);
#else
		glViewport(0, 0, mc->width, mc->height);
#endif
		setupClearColor(a);

        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
#ifdef __3DS__
        // NovaGL's glClear does not reliably clear the eye render targets
        // (sky rendered pure black even though the clear colour is correct),
        // so paint the sky colour with an explicit fullscreen quad (same
        // clip-space quad trick as the hand's depth clear below). The quad
        // is colour-only (depth test off, no depth writes): depth clearing
        // is left to glClear above, whose hardware depth fill is observed
        // working on hardware, and terrain depth-tests against it normally.
        // (An earlier ALWAYS+depth-write variant depended on PICA depth
        // sign conventions differing between Azahar and hardware.)
        {
            glMatrixMode(GL_PROJECTION);
            glPushMatrix2();
            glLoadIdentity2();
            glMatrixMode(GL_MODELVIEW);
            glPushMatrix2();
            glLoadIdentity2();

            glDisable2(GL_TEXTURE_2D);
            glDisable2(GL_BLEND);
            glDisable2(GL_ALPHA_TEST);
            glDisable2(GL_CULL_FACE);
            // Colour-only paint: depth test off + no depth writes. The
            // previous ALWAYS+write version relied on PICA depth sign
            // conventions matching Azahar's Vulkan renderer; on hardware
            // the quad's depth could reject/overwrite terrain (cyan blocks
            // covering the view). Depth itself is cleared by glClear above;
            // terrain then depth-tests against the cleared buffer normally.
            glDisable2(GL_DEPTH_TEST);
            glDepthMask(GL_FALSE);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

            Tesselator& skyT = Tesselator::instance;
            skyT.begin();
            skyT.color(fr, fg, fb, 1.0f);
            skyT.vertex(-1, -1, 1);
            skyT.vertex( 1, -1, 1);
            skyT.vertex( 1,  1, 1);
            skyT.vertex(-1,  1, 1);
            skyT.draw();

            glEnable2(GL_DEPTH_TEST);
            glDepthMask(GL_TRUE);
            glEnable2(GL_CULL_FACE);
            glEnable2(GL_TEXTURE_2D);

            glPopMatrix2();
            glMatrixMode(GL_PROJECTION);
            glPopMatrix2();
            glMatrixMode(GL_MODELVIEW);
        }
#endif
        glEnable2(GL_CULL_FACE);

		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::PICK);
		#endif
	#ifdef __3DS__
	CtrFrameTiming::markStart(CtrFrameTiming::SETUP);
	#endif
	TIMER_POP_PUSH("camera");
        setupCamera(a, i);
#ifdef __3DS__
		if (mc->useTouchscreen() && !mc->options.isJoyTouchArea)
			saveMatrices();
#else
		saveMatrices();
#endif

		if (useScreenScissor) {
			glEnable2(GL_SCISSOR_TEST);
			glScissor(	screenScissorArea.x, screenScissorArea.y,
						screenScissorArea.w, screenScissorArea.h);
		}
		
//         if(mc->options.fancyGraphics) {
// 			setupFog(-1);
// 			TIMER_POP_PUSH("sky");
// 			glFogf(GL_FOG_START, renderDistance  * 0.2f);
// 			glFogf(GL_FOG_END, renderDistance *0.75);
//             levelRenderer->renderSky(a);
// 			glFogf(GL_FOG_START, renderDistance  * 0.6f);
// 			glFogf(GL_FOG_END, renderDistance);
//         }
#ifdef __3DS__
        // Keep fixed-function world fog enabled on 3DS too. The old code disabled
        // it outside liquids, which exposed the hard far-plane/chunk-ring edge and
        // made chunks visibly pop in/out. Linear fog is cheap compared to another
        // chunk rebuild and hides those transitions.
        glEnable2(GL_FOG);
        setupFog(1);
#else
        glEnable2(GL_FOG);
        setupFog(1);
#endif

        glShadeModel2(mc->options.ambientOcclusion ? GL_SMOOTH : GL_FLAT);
        
		TIMER_POP_PUSH("frustrum");
		FrustumCuller frustum;
        frustum.prepare(xOff, yOff, zOff);

		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::SETUP);
		#endif
	#ifdef __3DS__
	CtrFrameTiming::markStart(CtrFrameTiming::UDC);
	#endif
	TIMER_POP_PUSH("culling");
		{
			mc->levelRenderer->cull(&frustum, a);
		}
		{
			mc->levelRenderer->updateDirtyChunks(cameraEntity, false);
		}
		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::UDC);
		#endif

		if(mc->options.fancyGraphics) {
			prepareAndRenderClouds(levelRenderer, a);
		}

#ifdef __3DS__
        setupFog(0);
        glEnable2(GL_FOG);
#else
        setupFog(0);
        glEnable2(GL_FOG);
#endif

		mc->textures->loadAndBindTexture("terrain.png");
        glDisable2(GL_ALPHA_TEST);
        glDisable2(GL_BLEND);
        glEnable2(GL_CULL_FACE);
#ifdef __3DS__
		// Textured fog for terrain layers 0/1 (and water below): fog is
		// blended to the exact sky colour AFTER texturing instead of
		// tinting the vertex colour. Off again before entities/particles
		// (they use vertex alpha); NovaGL only applies it for GL_LINEAR
		// fog, so underwater/lava keeps the old HW fog path.
		novaSetTexturedFog(1);
#endif
		#ifdef __3DS__
		CtrFrameTiming::markStart(CtrFrameTiming::TERRAIN0);
		#endif
		TIMER_POP_PUSH("terrain-0");
		{
			levelRenderer->render(cameraEntity, 0, a);
		}
		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::TERRAIN0);
		#endif

		#ifdef __3DS__
		CtrFrameTiming::markStart(CtrFrameTiming::TERRAIN1);
		#endif
		TIMER_POP_PUSH("terrain-1");
        glEnable2(GL_ALPHA_TEST);
		{
			levelRenderer->render(cameraEntity, 1, a);
		}
		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::TERRAIN1);
		#endif

        glShadeModel2(GL_FLAT);
#ifdef __3DS__
		novaSetTexturedFog(0);
#endif
		#ifdef __3DS__
		CtrFrameTiming::markStart(CtrFrameTiming::ENTITIES);
		#endif
		TIMER_POP_PUSH("entities");
		{
			mc->levelRenderer->renderEntities(cameraEntity->getPos(a), &frustum, a);
		}
		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::ENTITIES);
		#endif
//        setupFog(0);
		#ifdef __3DS__
		CtrFrameTiming::markStart(CtrFrameTiming::PARTICLES);
		#endif
		TIMER_POP_PUSH("particles");
		{
			particleEngine->render(cameraEntity, a);
		}
		#ifdef __3DS__
		CtrFrameTiming::markEnd(CtrFrameTiming::PARTICLES);
		#endif

		glDisable2(GL_BLEND);
        glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
#ifdef __3DS__
        setupFog(0);
#else
        setupFog(0);
#endif
        glEnable2(GL_BLEND);
        glDisable2(GL_CULL_FACE);
		glDepthMask(GL_FALSE);
        glDisable2(GL_ALPHA_TEST);
		mc->textures->loadAndBindTexture("terrain.png");
#ifdef __3DS__
		// Water is a terrain layer: textured fog on (alpha = texture alpha,
		// which is where water opacity lives; vertex alpha was 1).
		novaSetTexturedFog(1);
#endif
        //if (mc->options.fancyGraphics) {
        //    glColorMask(false, false, false, false);
        //    int visibleWaterChunks = levelRenderer->render(cameraEntity, 1, a);
        //    glColorMask(true, true, true, true);
        //    if (mc->options.anaglyph3d) {
        //        if (i == 0) glColorMask(false, true, true, false);
        //        else glColorMask(true, false, false, false);
        //    }
        //    if (visibleWaterChunks > 0) {
        //        levelRenderer->renderSameAsLast(1, a);
        //    }
        //} else
		{
			//glDepthRangef(0.1f, 1.0f);
			//glDepthMask(GL_FALSE);
			#ifdef __3DS__
			CtrFrameTiming::markStart(CtrFrameTiming::WATER);
			#endif
			TIMER_POP_PUSH("terrain-water");
			glEnable2(GL_DEPTH_TEST);
            levelRenderer->render(cameraEntity, 2, a);
			#ifdef __3DS__
			CtrFrameTiming::markEnd(CtrFrameTiming::WATER);
			#endif
			//glDepthRangef(0, 1);
 
        }
#ifdef __3DS__
		novaSetTexturedFog(0);
#endif
        
		glDepthMask(GL_TRUE);
        glEnable2(GL_CULL_FACE);
        glDisable2(GL_BLEND);
        glEnable2(GL_ALPHA_TEST);

		if (/*!Minecraft::FLYBY_MODE &&*/ zoom == 1 && cameraEntity->isPlayer()) {
			if (mc->hitResult.isHit() && !cameraEntity->isUnderLiquid(Material::water)) {
				TIMER_POP_PUSH("select");
				Player* player = (Player*) cameraEntity;
				if (mc->useTouchscreen()) {
					levelRenderer->renderHitSelect(player, mc->hitResult, 0, NULL, a); //player.inventory->getSelected(), a);
				}
				levelRenderer->renderHit(player, mc->hitResult, 0, NULL, a);//player->inventory.getSelected(), a);
			}
		}

		glDisable2(GL_FOG);
//
//        setupFog(0);
//        glEnable2(GL_FOG);
////        levelRenderer->renderClouds(a);
//        glDisable2(GL_FOG);
#ifdef __3DS__
        setupFog(1);
#else
        setupFog(1);
#endif

        if (zoom == 1) {
			#ifdef __3DS__
			CtrFrameTiming::markStart(CtrFrameTiming::HAND);
			#endif
			TIMER_POP_PUSH("hand");
            // 3DS mid-frame glClear doesn't work, so we manually clear the depth buffer to 1.0
            glDepthMask(GL_TRUE);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glDisable2(GL_CULL_FACE);
            glDisable2(GL_BLEND);
            glDisable2(GL_ALPHA_TEST);
            glDisable2(GL_TEXTURE_2D);
            glDepthFunc(GL_ALWAYS);

            glMatrixMode(GL_PROJECTION);
            glPushMatrix2();
            glLoadIdentity2();
            glMatrixMode(GL_MODELVIEW);
            glPushMatrix2();
            glLoadIdentity2();

            Tesselator& t = Tesselator::instance;
            t.begin();
            t.vertex(-1, -1, 1);
            t.vertex( 1, -1, 1);
            t.vertex( 1,  1, 1);
            t.vertex(-1,  1, 1);
            t.draw();

            glPopMatrix2();
            glMatrixMode(GL_PROJECTION);
            glPopMatrix2();
            glMatrixMode(GL_MODELVIEW);

            glDepthFunc(GL_LEQUAL);
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glEnable2(GL_CULL_FACE);
            glEnable2(GL_ALPHA_TEST);
            glEnable2(GL_TEXTURE_2D);
            
#ifndef __3DS__
            glClear(GL_DEPTH_BUFFER_BIT); // Keep just in case for other platforms
#endif
            // Hidden while saving (frozen world + dim + text only).
            if (!(mc->screen != NULL && mc->screen->isSavingScreen()))
                renderItemInHand(a, i);
			#ifdef __3DS__
			CtrFrameTiming::markEnd(CtrFrameTiming::HAND);
			#endif
        }

        bool moreEyes = mc->options.anaglyph3d || (g_stereoNativeActive && (i + 1) < g_stereoEyeCount);
        if (!moreEyes) {
			TIMER_POP();
            return;
        }
    }
    if (mc->options.anaglyph3d) glColorMask(true, true, true, false);
	TIMER_POP();
}

void GameRenderer::tickFov() {
	if (mc->cameraTargetPlayer != mc->player)
		return;

	oFov = fov;
	fov += (mc->player->getFieldOfViewModifier() - fov) * 0.5f;
}

/*private*/
float GameRenderer::getFov(float a, bool applyEffects) {
    Mob* player = mc->cameraTargetPlayer;
    float fov = mc->options.fieldOfView;

	if (applyEffects)
		fov *= this->oFov + (this->fov - this->oFov) * a;

    // Vanilla used 70 normally and 60 underwater. Keep the same relative
    // reduction so custom FOV does not snap back to a fixed value in liquids.
    if (player->isUnderLiquid(Material::water)) fov -= 10.0f;
    if (player->health <= 0) {
        float duration = player->deathTime + a;

        fov /= ((1 - 500 / (duration + 500)) * 2.0f + 1);
    }
    return fov + fovOffsetO + (fovOffset - fovOffsetO) * a;
}

/*private*/
void GameRenderer::moveCameraToPlayer(float a) {
    Entity* player = mc->cameraTargetPlayer;

    float heightOffset = player->heightOffset - 1.62f;

    float x = player->xo + (player->x - player->xo) * a;
    float y = player->yo + (player->y - player->yo) * a - heightOffset;
	//printf("camera y: %f\n", y);
    float z = player->zo + (player->z - player->zo) * a;

	//printf("rot: %f %f\n", cameraRollO, cameraRoll);
    glRotatef2(cameraRollO + (cameraRoll - cameraRollO) * a, 0, 0, 1);

	//LOGI("player. alive, removed: %d, %d\n", player->isAlive(), player->removed);
	if(player->isPlayer() && ((Player*)player)->isSleeping()) {
		heightOffset += 1.0;
		glTranslatef(0.0f, 0.3f, 0);
		if (!mc->options.fixedCamera) {
			int t = mc->level->getTile(Mth::floor(player->x), Mth::floor(player->y), Mth::floor(player->z));
			if (t == Tile::bed->id) {
				int data = mc->level->getData(Mth::floor(player->x), Mth::floor(player->y), Mth::floor(player->z));

				int direction = data & 3;
				glRotatef(float(direction * 90), 0, 1, 0);
			}
			glRotatef(player->yRotO + (player->yRot - player->yRotO) * a + 180, 0, -1, 0);
			glRotatef(player->xRotO + (player->xRot - player->xRotO) * a, -1, 0, 0);
		}
	} else if (mc->options.thirdPersonView/* || (player->isPlayer() && !player->isAlive())*/) {
        float cameraDist = thirdDistanceO + (thirdDistance - thirdDistanceO) * a;

        if (mc->options.fixedCamera) {

            float rotationY = thirdRotationO + (thirdRotation - thirdRotationO) * a;
            float xRot = thirdTiltO + (thirdTilt - thirdTiltO) * a;

            glTranslatef2(0, 0, (float) -cameraDist);
            glRotatef2(xRot, 1, 0, 0);
            glRotatef2(rotationY, 0, 1, 0);
        } else {
            float yRot = player->yRot;
            float xRot = player->xRot/* + 180.0f*/;
            float xd = -Mth::sin(yRot / 180 * Mth::PI) * Mth::cos(xRot / 180 * Mth::PI) * cameraDist;
            float zd = Mth::cos(yRot / 180 * Mth::PI) * Mth::cos(xRot / 180 * Mth::PI) * cameraDist;
            float yd = -Mth::sin(xRot / 180 * Mth::PI) * cameraDist;

            for (int i = 0; i < 8; i++) {
                float xo = (float)((i & 1) * 2 - 1);
                float yo = (float)(((i >> 1) & 1) * 2 - 1);
                float zo = (float)(((i >> 2) & 1) * 2 - 1);

                xo *= 0.1f;
                yo *= 0.1f;
                zo *= 0.1f;

                HitResult hr = mc->level->clip(Vec3(x + xo, y + yo, z + zo), Vec3(x - xd + xo + zo, y - yd + yo, z - zd + zo)); // newTemp
				if (hr.type != NO_HIT) {
                    float dist = hr.pos.distanceTo(Vec3(x, y, z)); // newTemp
                    if (dist < cameraDist) cameraDist = dist;
                }
            }

			//glRotatef2(180, 0, 1, 0);

			glRotatef2(player->xRot - xRot, 1, 0, 0);
            glRotatef2(player->yRot - yRot, 0, 1, 0);
            glTranslatef2(0, 0, (float) -cameraDist);
            glRotatef2(yRot - player->yRot, 0, 1, 0);
            glRotatef2(xRot - player->xRot, 1, 0, 0);
        }
    } else {
        glTranslatef2(0, 0, -0.1f);
    }

    if (!mc->options.fixedCamera) {
        glRotatef2(player->xRotO + (player->xRot - player->xRotO) * a, 1.0f, 0.0f, 0.0f);
        glRotatef2(player->yRotO + (player->yRot - player->yRotO) * a + 180, 0, 1, 0);
		//if (_t_keepPic > 0)
	}
    glTranslatef2(0, heightOffset, 0);
}

/*private*/
void GameRenderer::bobHurt(float a) {
    Mob* player = mc->cameraTargetPlayer;

    float hurt = player->hurtTime - a;

    if (player->health <= 0) {
        float duration = player->deathTime + a;
        glRotatef2(40 - (40 * 200) / (duration + 200), 0, 0, 1);
    }

    if (player->hurtTime <= 0) return;

	hurt /= player->hurtDuration;
    hurt = (float) Mth::sin(hurt * hurt * hurt * hurt * Mth::PI);

    float rr = player->hurtDir;

    glRotatef2(-rr, 0, 1, 0);
    glRotatef2(-hurt * 14, 0, 0, 1);
    glRotatef2(+rr, 0, 1, 0);
}

/*private*/
void GameRenderer::bobView(float a) {
    //if (mc->options.thirdPersonView) return;
	if (!(mc->cameraTargetPlayer->isPlayer())) {
        return;
    }
    Player* player = (Player*) mc->cameraTargetPlayer;

    float wda = player->walkDist - player->walkDistO;
    float b = -(player->walkDist + wda * a);
    float bob = player->oBob + (player->bob - player->oBob) * a;
    float tilt = player->oTilt + (player->tilt - player->oTilt) * a;
    glTranslatef2((float) Mth::sin(b * Mth::PI) * bob * 0.5f, -(float) std::abs(Mth::cos(b * Mth::PI) * bob), 0);
    glRotatef2((float) Mth::sin(b * Mth::PI) * bob * 3, 0, 0, 1);
    glRotatef2((float) std::abs(Mth::cos(b * Mth::PI - 0.2f) * bob) * 5, 1, 0, 0);
    glRotatef2((float) tilt, 1, 0, 0);
}

/*private*/
void GameRenderer::setupFog(int i) {
    Mob* player = mc->cameraTargetPlayer;
	float fogBuffer[4] = {fr, fg, fb, 1};

    glFogfv(GL_FOG_COLOR, (GLfloat*)fogBuffer);
    glColor4f2(1, 1, 1, 1);

    if (player->isUnderLiquid(Material::water)) {
    	glFogf(GL_FOG_MODE, GL_EXP);

    	glFogf(GL_FOG_DENSITY, 0.1f); // was 0.06

//        float rr = 0.4f;
//        float gg = 0.4f;
//        float bb = 0.9f;
//
//        if (mc->options.anaglyph3d) {
//            float rrr = (rr * 30 + gg * 59 + bb * 11) / 100;
//            float ggg = (rr * 30 + gg * 70) / (100);
//            float bbb = (rr * 30 + bb * 70) / (100);
//
//            rr = rrr;
//            gg = ggg;
//            bb = bbb;
//        }
    } else if (player->isUnderLiquid(Material::lava)) {
    	glFogf(GL_FOG_MODE, GL_EXP);

        glFogf(GL_FOG_DENSITY, 2.f); // was 0.06
//        float rr = 0.4f;
//        float gg = 0.3f;
//        float bb = 0.3f;
//
//        if (mc->options.anaglyph3d) {
//            float rrr = (rr * 30 + gg * 59 + bb * 11) / 100;
//            float ggg = (rr * 30 + gg * 70) / (100);
//            float bbb = (rr * 30 + bb * 70) / (100);
//
//            rr = rrr;
//            gg = ggg;
//            bb = bbb;
//        }
    } else {
    	glFogf(GL_FOG_MODE, GL_LINEAR);

#ifdef __3DS__
        // Hide the rolling chunk ring, not just the projection far plane. The
        // chunk grid can wrap/rebuild before the old 0.86/0.92 fog end, so the
        // player could still see chunks pop or disappear through light fog.
        // Explicit fog-end steps per viewDistance (getMcpeFogEnd); grid,
        // eviction and far plane derive from the same step, so evicted
        // chunks are always fully fogged first. Fog starts at 62% of the
        // end so the added distance reads as clear terrain, not haze.
        float fogEnd   = getMcpeFogEnd(mc->options.viewDistance);
        float fogStart = fogEnd * 0.62f;
        if (i < 0) {
            fogStart = 0.0f;
            fogEnd *= 0.85f;
        }
        if (mc->level->dimension->foggy) {
            fogStart = 0.0f;
            fogEnd *= 0.80f;
        }
        if (fogEnd < fogStart + 8.0f) fogEnd = fogStart + 8.0f;
        glFogf(GL_FOG_START, fogStart);
        glFogf(GL_FOG_END, fogEnd);
#else
        glFogf(GL_FOG_START, renderDistance * 0.25f);
        glFogf(GL_FOG_END, renderDistance * 0.75f);
        if (i < 0) {
            glFogf(GL_FOG_START, 0);
            glFogf(GL_FOG_END, renderDistance * 0.75f);
        }

        if (mc->level->dimension->foggy) {
            glFogf(GL_FOG_START, 0);
        }
#endif
    }

    glEnable2(GL_COLOR_MATERIAL);
    //glColorMaterial(GL_FRONT, GL_AMBIENT);
}

void GameRenderer::updateAllChunks() {
    mc->levelRenderer->updateDirtyChunks(mc->cameraTargetPlayer, true);
}

bool GameRenderer::updateFreeformPickDirection(float a, Vec3& outDir) {

    if (!mc->inputHolder->allowPicking()) {
        _shTicks = 1;
        return false;
    }

    Vec3 c = mc->cameraTargetPlayer->getPos(a);

    bool firstPerson = !mc->options.thirdPersonView;
    const float PickingDistance = firstPerson? 6.0f : 12.0f;

    _shTicks = -1;

    int vp[4] = {0, 0, mc->width, mc->height};
    float pt[3];
    float x = mc->inputHolder->mousex;
    float y = mc->height - mc->inputHolder->mousey;

    //sw.start();

    if (!glhUnProjectf(x, y, 1, lastModelMatrix, lastProjMatrix, vp, pt)) {
        return false;
    }
    Vec3 p1(pt[0] + c.x, pt[1] + c.y, pt[2] + c.z);

    glhUnProjectf(x, y, 0, lastModelMatrix, lastProjMatrix, vp, pt);
    Vec3 p0(pt[0] + c.x, pt[1] + c.y, pt[2] + c.z);

    outDir = (p1 - p0).normalized();
    p1 = p0 + outDir * PickingDistance;

    //sw.stop();
    //sw.printEvery(30, "unproject ");

    const HitResult& hit = mc->hitResult = mc->level->clip(p0, p1, false);

    // If in 3rd person view - verify that the hit target is within range
    if (!firstPerson && hit.isHit()) {
        const float MaxSqrDist = PickingDistance*PickingDistance;
        if (mc->cameraTargetPlayer->distanceToSqr((float)hit.x, (float)hit.y, (float)hit.z) > MaxSqrDist)
            mc->hitResult.type = NO_HIT;
    }
    return true;
}

/*public*/
void GameRenderer::pick(float a) {
	if (mc->level == NULL) return;
    if (mc->cameraTargetPlayer == NULL) return;
	if (!mc->cameraTargetPlayer->isAlive()) return;

    float range = mc->gameMode->getPickRange();
    bool isPicking = true;

    bool freeform = mc->useTouchscreen()  && !mc->options.isJoyTouchArea;
    if (freeform) {
        isPicking = updateFreeformPickDirection(a, pickDirection);
    } else {
        mc->hitResult = mc->cameraTargetPlayer->pick(range, a);
        pickDirection = mc->cameraTargetPlayer->getViewVector(a);
    }

    Vec3  from = mc->cameraTargetPlayer->getPos(a);
    float dist = range;
	if (mc->hitResult.isHit()) {
        dist = mc->hitResult.pos.distanceTo(from);
    }

	if (mc->gameMode->isCreativeType()) {
        /*dist =*/ range = 12;
    } else {
        if (dist > 3) dist = 3;
        range = dist;
    }

    Vec3 pv = (pickDirection * range);
    Vec3 to  = from + pv;
    mc->cameraTargetPlayer->aimDirection = pickDirection;

    Entity* hovered = NULL;
    const float g = 1;
    AABB aabb = mc->cameraTargetPlayer->bb.expand(pv.x, pv.y, pv.z).grow(g, g, g);
	EntityList& objects = mc->level->getEntities(mc->cameraTargetPlayer, aabb);
    float nearest = 0;
    for (unsigned int i = 0; i < objects.size(); i++) {
        Entity* e = objects[i];
        if (!e->isPickable()) continue;

        float rr = e->getPickRadius();
        AABB bb = e->bb.grow(rr, rr, rr);
        HitResult p = bb.clip(from, to);
		//printf("Clip Hitresult %d (%d)\n", p.type, p.isHit());

        if (bb.contains(from)) {
            //@todo: hovered = e; break; ?
            if (nearest >= 0) {
                hovered = e;
                nearest = 0;
            }
		} else if (p.isHit()) {
            float dd = from.distanceTo(p.pos);
            if (dd < nearest || nearest == 0) {
                hovered = e;
                nearest = dd;
            }
        }
    }

    if (hovered != NULL) {
		if(nearest < dist) {
			mc->hitResult = HitResult(hovered);
		}
    }
	else if (isPicking && !mc->hitResult.isHit()) {
		// if we don't have a hit result, attempt to hit the edge of the block we are standing on
		// (this is an pocket edition simplification to help building floors)
        //LOGI("hovered : %d (%f)\n", mc->hitResult.type, viewVec.y);
		if (pickDirection.y < -.7f) {
			// looking down by more than roughly 45 degrees, fetch a hit to the block standing on
			Vec3 to = from.add(0, -2.0f, 0);

			HitResult downHitResult = mc->level->clip(from, to);
			if (downHitResult.isHit()) {
				mc->hitResult = downHitResult;
				mc->hitResult.indirectHit = true;
				// change face (not up)
				if (std::abs(pickDirection.x) > std::abs(pickDirection.z)) {
                    mc->hitResult.f = (pickDirection.x < 0)? 4 : 5;
				} else {
                    mc->hitResult.f = (pickDirection.z < 0)? 2 : 3;
				}
			}
		}
	}
}
/*public*/
void GameRenderer::tick(int nTick, int maxTick) {
	--_t_keepPic;

	if (!mc->player)
	{
		return;
	}

	if (--_shTicks == 0)
		mc->hitResult.type = NO_HIT;

	//_rotXlast = _rotX;
	//_rotYlast = _rotY;

	//LOGI("x: %f\n", _rotX);

    if (nTick == maxTick) {
        const float tickMult = 1.0f / (float)(1 + maxTick);
        _rotXlast = 0.4f * std::pow(std::abs(_rotX), 1.2f) * tickMult;
        if (_rotX < 0) _rotXlast = -_rotXlast;

        _rotYlast = 0.4f * std::pow(std::abs(_rotY), 1.2f) * tickMult;
        if (_rotY < 0) _rotYlast = -_rotYlast;

        _rotX = 0;
        _rotY = 0;
    }

    fogBrO = fogBr;
    thirdDistanceO = thirdDistance;
    thirdRotationO = thirdRotation;
    thirdTiltO = thirdTilt;
    fovOffsetO = fovOffset;
    cameraRollO = cameraRoll;

    if (mc->cameraTargetPlayer == NULL) {
        mc->cameraTargetPlayer = mc->player;
    }

	tickFov();

    float brr = mc->level->getBrightness(	Mth::floor(mc->cameraTargetPlayer->x),
											Mth::floor(mc->cameraTargetPlayer->y),
											Mth::floor(mc->cameraTargetPlayer->z));

	float whiteness = (3 - mc->options.viewDistance) / 3.0f;
    float fogBrT = brr * (1 - whiteness) + whiteness;
    fogBr += (fogBrT - fogBr) * 0.1f;

    _tick++;

    itemInHandRenderer->tick();
//    if (mc->isRaining) tickRain();
}

/*private*/
void GameRenderer::setupClearColor(float a) {
    Level* level = mc->level;
    Mob* player = mc->cameraTargetPlayer;

    float whiteness = 1.0f / (4 - mc->options.viewDistance);
    whiteness = 1 - (float) pow(whiteness, 0.25f);

    Vec3 skyColor = level->getSkyColor(mc->cameraTargetPlayer, a);
    float sr = (float) skyColor.x;
    float sg = (float) skyColor.y;
    float sb = (float) skyColor.z;

    Vec3 fogColor = level->getFogColor(a);
    fr = (float) fogColor.x;
    fg = (float) fogColor.y;
    fb = (float) fogColor.z;

    fr += (sr - fr) * whiteness;
    fg += (sg - fg) * whiteness;
    fb += (sb - fb) * whiteness;

    if (player->isUnderLiquid(Material::water)) {
        fr = 0.02f;
        fg = 0.02f;
        fb = 0.2f;
    } else if (player->isUnderLiquid(Material::lava)) {
        fr = 0.6f;
        fg = 0.1f;
        fb = 0.00f;
    }

    float brr = fogBrO + (fogBr - fogBrO) * a;
    fr *= brr;
    fg *= brr;
    fb *= brr;

    if (mc->options.anaglyph3d) {
        float frr = (fr * 30 + fg * 59 + fb * 11) / 100;
        float fgg = (fr * 30 + fg * 70) / (100);
        float fbb = (fr * 30 + fb * 70) / (100);

        fr = frr;
        fg = fgg;
        fb = fbb;
    }

    glClearColor(fr, fg, fb, 1.0f);
}

void GameRenderer::zoomRegion( float zoom, float xa, float ya )
{
	this->zoom = zoom;
	this->zoom_x = xa;
	this->zoom_y = ya;
}

void GameRenderer::unZoomRegion()
{
	zoom = 1;
}

void GameRenderer::setupGuiScreen( bool clearColorBuffer )
{
	setupGuiScreen(clearColorBuffer, mc->width, mc->height);
}

void GameRenderer::setupGuiScreen( bool clearColorBuffer, int targetWidth, int targetHeight )
{
	// Always emit this target's viewport: citro3d's C3D_FrameDrawOn
	// resets the PICA viewport on target switches (NovaGL reapplies its
	// stored viewport, but any path that changed GL viewport without
	// NovaGL seeing it — FBO upscale, bottom pass — must not leak into
	// GUI draws). A stale half-size/bottom viewport here shifts every
	// GUI quad toward the top-left (crosshair jump reports). This is
	// the single choke point for all GUI draws on both screens.
	glViewport(0, 0, targetWidth, targetHeight);

	int screenWidth = (int)(targetWidth * Gui::InvGuiScale);
	int screenHeight = (int)(targetHeight * Gui::InvGuiScale);

	// Setup GUI render mode
	GLbitfield clearBits = clearColorBuffer?
			GL_DEPTH_BUFFER_BIT|GL_COLOR_BUFFER_BIT
		:	GL_DEPTH_BUFFER_BIT;
	glClear(clearBits);
	glMatrixMode(GL_PROJECTION);
	glLoadIdentity2();
//#ifndef __3DS__
	glOrthof(0, (GLfloat)screenWidth, (GLfloat)screenHeight, 0, 2000, 3000);
//#else
//	glOrtho(0, (GLfloat)screenWidth, (GLfloat)screenHeight, 0, 2000, 3000);
//#endif
	glMatrixMode(GL_MODELVIEW);
	glLoadIdentity2();
	glTranslatef2(0, 0, -2000);
}

/*private*/
void GameRenderer::renderItemInHand(float a, int eye) {
    glLoadIdentity2();
    float handStereo = g_stereoNativeActive
        ? 0.10f * g_stereoSlider * kNativeStereoIntensity
        : (mc->options.anaglyph3d ? 0.10f : 0.0f);
    if (handStereo != 0.0f) glTranslatef2((eye * 2 - 1) * handStereo, 0, 0);

    glPushMatrix2();
    bobHurt(a);
    if (mc->options.bobView) bobView(a);

    if (!mc->options.thirdPersonView && (mc->cameraTargetPlayer->isPlayer() && !((Player*)mc->cameraTargetPlayer)->isSleeping())) {
        if (!mc->options.hideGui) {
			float fov = getFov(a, false);
			if (fov != _setupCameraFov) {
				glMatrixMode(GL_PROJECTION);
				glLoadIdentity();
				gluPerspective(fov, mc->width / (float) mc->height, 0.05f, renderDistance);
				glMatrixMode(GL_MODELVIEW);
			}
            itemInHandRenderer->render(a);
        }
    }

    glPopMatrix2();
    if (!mc->options.thirdPersonView && (mc->cameraTargetPlayer->isPlayer() && !((Player*)mc->cameraTargetPlayer)->isSleeping())) {
        itemInHandRenderer->renderScreenEffect(a);
        bobHurt(a);
    }
    if (mc->options.bobView) bobView(a);
}

void GameRenderer::onGraphicsReset()
{
	if (itemInHandRenderer) itemInHandRenderer->onGraphicsReset();
#ifdef __3DS__
	// IDs may no longer point to valid GPU objects after a graphics reset.
	// Recreation happens only in prepareLowResTop3ds() (outside any open
	// frame, from platform init) -- never lazily mid-frame. Clear the
	// ready/failed flags too, or prepareLowResTop3ds() would return early
	// forever and Half Resolution would silently die after a reset.
	s_lowResTopTex = 0;
	s_lowResTopFbo = 0;
	s_lowResTopReady = false;
	s_lowResTopFailed = false;
	s_lowResTopW = 0;
	s_lowResTopH = 0;
	s_worldViewportW3ds = 0;
	s_worldViewportH3ds = 0;
	s_renderingLowResFbo3ds = false;
#endif
}

void GameRenderer::saveMatrices()
{
	#if defined(RPI)
		return;
	#endif

	static bool saved = false;
	//if (saved) return;

	saved = true;

	glGetFloatv(GL_PROJECTION_MATRIX, lastProjMatrix);
	glGetFloatv(GL_MODELVIEW_MATRIX, lastModelMatrix);
}

void GameRenderer::prepareAndRenderClouds( LevelRenderer* levelRenderer, float a ) {
	//if(mc->options.isCloudsOn()) {
	TIMER_PUSH("clouds");
	glMatrixMode(GL_PROJECTION);
	glPushMatrix2();
	glLoadIdentity2();
	gluPerspective(_setupCameraFov = getFov(a, true), mc->width / (float) mc->height, 2, renderDistance * 512);
	glMatrixMode(GL_MODELVIEW);
	glPushMatrix2();
	setupFog(0);
	glDepthMask(false);
	glEnable2(GL_FOG);
	glFogf(GL_FOG_START, renderDistance  * 0.2f);
	glFogf(GL_FOG_END, renderDistance * 0.75f);
	levelRenderer->renderSky(a);
	glFogf(GL_FOG_START, renderDistance * 4.2f * 0.6f);
	glFogf(GL_FOG_END, renderDistance * 4.2f);
	levelRenderer->renderClouds(a);
	glFogf(GL_FOG_START, renderDistance  * 0.6f);
	glFogf(GL_FOG_END, renderDistance);
	glDisable2(GL_FOG);
	glDepthMask(true);
	setupFog(1);
	glPopMatrix2();
	glMatrixMode(GL_PROJECTION);
	glPopMatrix2();
	glMatrixMode(GL_MODELVIEW);
	TIMER_POP();
	//}
}
