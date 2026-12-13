#ifndef NET_MINECRAFT_CLIENT_GUI_SCREENS__ProgressScreen_H__
#define NET_MINECRAFT_CLIENT_GUI_SCREENS__ProgressScreen_H__

#include "../Screen.h"

class ProgressScreen: public Screen
{
public:
	ProgressScreen();

	void render(int xm, int ym, float a);
	bool isInGameScreen();
#ifdef __3DS__
	bool renderOnTopScreen3ds();
#endif
#if defined(__VITA__) || defined(__SWITCH__) || defined(__3DS__)
	void keyPressed(int eventKey);
#endif

	void tick();
	bool isProgressScreen() override { return true; }
private:
	int ticks;
};

// Shown while quit-to-title saves edited chunks: drives
// Minecraft::beginLeaveSave/pollLeaveSave/finishLeaveGame from tick() so
// frames keep presenting while the IO thread drains (no frozen quit).
class SavingWorldScreen: public Screen
{
public:
	SavingWorldScreen();

	void render(int xm, int ym, float a);
	bool isInGameScreen();
#ifdef __3DS__
	bool renderOnTopScreen3ds();
#endif
	void tick();
	bool onMenuAction(MenuAction action) override { return true; }
	bool isSavingScreen() override { return true; }
private:
	bool started;
	bool _renderedTop;
	int _lastPollMs;
	int ticks;
};

// Shown when a world's chunk file could not be opened/read and the
// load was refused before generation (nothing was written). Shows
// the warning briefly (or until a button), then returns to the
// world list so the user can pick another world.
class WorldOpenFailedScreen: public Screen
{
public:
	WorldOpenFailedScreen();

	void render(int xm, int ym, float a);
	bool isInGameScreen();
#ifdef __3DS__
	bool renderOnTopScreen3ds();
#endif
	void tick();
	// Only ACCEPT/BACK dismiss: a direction (or stray pad input) must
	// not flash the warning away before it can be read.
	bool onMenuAction(MenuAction action) override {
		if (action == MA_ACCEPT || action == MA_BACK) _dismiss = true;
		return true;
	}
private:
	int ticks;
	bool _dismiss;
};

#endif /*NET_MINECRAFT_CLIENT_GUI_SCREENS__ProgressScreen_H__*/
