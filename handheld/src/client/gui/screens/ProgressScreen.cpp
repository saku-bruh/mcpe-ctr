#include "ProgressScreen.h"
#include "../../../platform/time.h"
#include "DisconnectionScreen.h"
#include "../Gui.h"
#include "../Font.h"
#include "../../Minecraft.h"
#include "../../renderer/Tesselator.h"
#include "../../../SharedConstants.h"
#include "../../renderer/Textures.h"

ProgressScreen::ProgressScreen()
:	ticks(0)
{
}

void ProgressScreen::render( int xm, int ym, float a )
{
	if (minecraft->isLevelGenerated()) {
		minecraft->setScreen(NULL);
		return;
	}

	// No per-screen throttle here: a static timer shared between the top
	// and bottom draws made the bottom screen present half-painted
	// (black clear, then early return) -- the loading-screen flash.
	// The ~10 Hz presentation cap lives in the main loop instead, which
	// skips the WHOLE frame (update + swap) while this screen is up.

#ifdef __3DS__
	// Only render loading UI on the top screen; bottom screen gets dirt background only
	if (!Screen::s_isRenderingTopScreen3ds) {
		renderDirtBackground(0);
		return;
	}
#endif

	Tesselator& t = Tesselator::instance;
	renderBackground();

	minecraft->textures->loadAndBindTexture("gui/background.png");

	const float s = 32;
	t.begin();
	t.color(0x404040);
	t.vertexUV(0, (float)height, 0, 0, height / s);
	t.vertexUV((float)width, (float)height, 0, width / s, height / s);
	t.vertexUV((float)width, 0, 0, width / s, 0);
	t.vertexUV(0, 0, 0, 0, 0);
	t.draw();

	int i = minecraft->progressStagePercentage;

	if (i >= 0) {
		int w = 100;
		int h = 2;
		int x = width / 2 - w / 2;
		int y = height / 2 + 16;

		//printf("%d, %d - %d, %d\n", x, y, x + w, y + h);

		glDisable2(GL_TEXTURE_2D);
		t.begin();
		t.color(0x808080);
		t.vertex((float)x, (float)y, 0);
		t.vertex((float)x, (float)(y + h), 0);
		t.vertex((float)(x + w), (float)(y + h), 0);
		t.vertex((float)(x + w), (float)y, 0);

		t.color(0x80ff80);
		t.vertex((float)x, (float)y, 0);
		t.vertex((float)x, (float)(y + h), 0);
		t.vertex((float)(x + i), (float)(y + h), 0);
		t.vertex((float)(x + i), (float)y, 0);
		t.draw();
		glEnable2(GL_TEXTURE_2D);
	}

    glEnable2(GL_BLEND);

	const char* title = "Generating world";
	minecraft->font->drawShadow(title, (float)((width - minecraft->font->width(title)) / 2), (float)(height / 2 - 4 - 16), 0xffffff);

	const char* status = minecraft->getProgressMessage();
	const int progressWidth = minecraft->font->width(status);
	const int progressLeft  = (width - progressWidth) / 2;
	const int progressY = height / 2 - 4 + 8;
	minecraft->font->drawShadow(status, (float)progressLeft, (float)progressY, 0xffffff);

#if APPLE_DEMO_PROMOTION
	drawCenteredString(minecraft->font, "This demonstration version", width/2, progressY + 36, 0xffffff);
    drawCenteredString(minecraft->font, "does not allow saving games", width/2, progressY + 46, 0xffffff);
#endif
    
	// If we're locating the server, show our famous spinner!
	bool isLocating = (minecraft->getProgressStatusId() == 0);
	if (isLocating) {
		const int spinnerX = progressLeft + progressWidth + 6;
		static const char* spinnerTexts[] = {"-", "\\", "|", "/"};
		int n = ((int)(5.5f * getTimeS()) % 4);
		drawCenteredString(minecraft->font, spinnerTexts[n], spinnerX, progressY, 0xffffffff);
	}

    glDisable2(GL_BLEND);
	//sleepMs(50);
}

bool ProgressScreen::isInGameScreen() { return false; }

#ifdef __3DS__
bool ProgressScreen::renderOnTopScreen3ds() { return true; }
#endif

#if defined(__VITA__) || defined(_WIN32) || defined(RPI) || defined(__SWITCH__) || defined(__3DS__)
// honestly this is probably just a genuine bug in MCPE, and maybe shouldnt be ifdef vita,
void ProgressScreen::keyPressed(int eventKey) {
	// disallow closing the progress screen
	if(eventKey == Keyboard::KEY_ESCAPE) {
		return;
	}

	return Screen::keyPressed(eventKey);
}
#endif

void ProgressScreen::tick() {
	// After 10 seconds of not connecting -> write an error message and go back
	if (++ticks == 10 * SharedConstants::TicksPerSecond && minecraft->getProgressStatusId() == 0) {
		minecraft->setScreen( new DisconnectionScreen("Could not connect to server. Try again.") );
	}
}

SavingWorldScreen::SavingWorldScreen()
:	started(false),
	_renderedTop(false),
	_lastPollMs(0),
	ticks(0)
{
}

void SavingWorldScreen::render( int xm, int ym, float a )
{
#ifndef __3DS__
	// No bottom/top split off-3DS: this render IS the presented frame.
	_renderedTop = true;
#endif
#ifdef __3DS__
	// Bottom screen: plain dirt, no menu (HUD is covered by this and
	// suppressed on top by GameRenderer while this screen is up).
	if (!Screen::s_isRenderingTopScreen3ds) {
		renderDirtBackground(0);
		return;
	}
	_renderedTop = true;
#endif

	// Top screen: the frozen world is already drawn by GameRenderer
	// (HUD/hand suppressed there). Dim it 50% and say what is happening.
	{
		const bool blendWas = glIsEnabled(GL_BLEND) != 0;
		const bool alphaWas = glIsEnabled(GL_ALPHA_TEST) != 0;
		const bool texWas = glIsEnabled(GL_TEXTURE_2D) != 0;
		glDisable2(GL_TEXTURE_2D);
		glDisable2(GL_ALPHA_TEST);
		glDisable2(GL_DEPTH_TEST);
		glEnable2(GL_BLEND);
		glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		Tesselator& t = Tesselator::instance;
		t.begin();
		t.color(0.0f, 0.0f, 0.0f, 0.5f);
		t.vertex(0.0f, (float)height, 0.0f);
		t.vertex((float)width, (float)height, 0.0f);
		t.vertex((float)width, 0.0f, 0.0f);
		t.vertex(0.0f, 0.0f, 0.0f);
		t.draw();
		if (texWas) glEnable2(GL_TEXTURE_2D);
		if (blendWas) glEnable2(GL_BLEND); else glDisable2(GL_BLEND);
		if (alphaWas) glEnable2(GL_ALPHA_TEST);
		glEnable2(GL_DEPTH_TEST);
		glColor4f2(1, 1, 1, 1);
	}

	// One string (text + dots together) so the ellipsis stays attached
	// to the word and the whole line stays centred as dots cycle.
	{
		static const char* dots[] = {"", ".", "..", "..."};
		char buf[64];
		snprintf(buf, sizeof(buf), "Saving world%s", dots[(ticks / 4) % 4]);
		drawCenteredString(font, buf, width / 2, height / 2 - 4, 0xffffff);
	}
	const int remaining = minecraft->quitSaveRemaining();
	if (remaining > 0) {
		char buf[32];
		snprintf(buf, sizeof(buf), "%d chunks left", remaining);
		drawCenteredString(font, buf, width / 2, height / 2 + 12, 0xffffff);
	}
}

bool SavingWorldScreen::isInGameScreen() { return false; }

#ifdef __3DS__
bool SavingWorldScreen::renderOnTopScreen3ds() { return true; }
#endif

void SavingWorldScreen::tick() {
	ticks++;
	if (!started) {
		started = true;
		minecraft->beginLeaveSave();
		return;
	}
	// At most one poll per presented frame, and none before the first
	// "Saving world" frame has presented: catch-up ticks can run
	// several tick()s before one render, and each poll used to queue
	// (and, with no IO thread, synchronously write) chunks -- on
	// hardware that froze the picture before the Saving screen ever
	// drew. The 33ms gate bounds polls to <=30/s regardless of
	// catch-up bursts; rendering is capped separately in main_ctr.
	if (!_renderedTop)
		return;
	const int now = getTimeMs();
	if (now - _lastPollMs < 33)
		return;
	_lastPollMs = now;
	if (minecraft->pollLeaveSave())
		minecraft->finishLeaveGame(minecraft->leaveRenameLevel());
}

WorldOpenFailedScreen::WorldOpenFailedScreen()
:	ticks(0),
	_dismiss(false)
{
}

void WorldOpenFailedScreen::render( int xm, int ym, float a )
{
#ifdef __3DS__
	if (!Screen::s_isRenderingTopScreen3ds) {
		renderDirtBackground(0);
		return;
	}
#endif
	renderBackground();
	drawCenteredString(font, "Could not read this world's save file.", width / 2, height / 2 - 12, 0xffffff);
	drawCenteredString(font, "Nothing was changed.", width / 2, height / 2 + 4, 0xffffff);
}

bool WorldOpenFailedScreen::isInGameScreen() { return false; }

#ifdef __3DS__
bool WorldOpenFailedScreen::renderOnTopScreen3ds() { return true; }
#endif

void WorldOpenFailedScreen::tick() {
	ticks++;
	// Show the message long enough to read (~2.5s at 20 Hz), or until
	// any menu button dismisses it, then back to the world list.
	if (_dismiss || ticks >= 50)
		minecraft->screenChooser.setScreen(SCREEN_SELECTWORLD);
}
