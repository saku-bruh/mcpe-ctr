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
private:
	bool started;
	int ticks;
};

#endif /*NET_MINECRAFT_CLIENT_GUI_SCREENS__ProgressScreen_H__*/
