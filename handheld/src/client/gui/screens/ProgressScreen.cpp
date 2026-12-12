#include "ProgressScreen.h"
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
	ticks(0)
{
}

void SavingWorldScreen::render( int xm, int ym, float a )
{
#ifdef __3DS__
	// Dirt background only on the bottom screen (like ProgressScreen).
	if (!Screen::s_isRenderingTopScreen3ds) {
		renderDirtBackground(0);
		return;
	}
#endif

	renderBackground();

	static const char* dots[] = {"", ".", "..", "..."};
	const char* text = "Saving world";
	drawCenteredString(font, text, width / 2, height / 2 - 4, 0xffffff);
	const char* d = dots[(ticks / 4) % 4];
	if (d[0])
		drawCenteredString(font, d, width / 2 + 52, height / 2 - 4, 0xffffff);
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
	// One poll per tick (20 Hz): between polls the frame loop keeps
	// presenting this screen while the IO thread writes.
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
