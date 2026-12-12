#ifndef NET_MINECRAFT_CLIENT_GUI_SCREENS__DeathScreen_H__
#define NET_MINECRAFT_CLIENT_GUI_SCREENS__DeathScreen_H__

#include "../Screen.h"
class Button;

class DeathScreen: public Screen
{
public:
	DeathScreen();

	virtual ~DeathScreen();

	void init();

	void setupPositions();

	void tick();
	void render(int xm, int ym, float a);

	void buttonClicked(Button* button);

	bool onMenuAction(MenuAction action) override {
		if (action == MA_BACK)
			return true; // consume: no back-out of the death screen
		return Screen::onMenuAction(action);
	}

private:
	Button* bRespawn;
	Button* bTitle;
	bool _hasChosen;
	int _tick;
};

#endif /*NET_MINECRAFT_CLIENT_GUI_SCREENS__DeathScreen_H__*/
