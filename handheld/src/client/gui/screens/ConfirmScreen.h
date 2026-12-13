#ifndef NET_MINECRAFT_CLIENT_GUI_SCREENS__ConfirmScreen_H__
#define NET_MINECRAFT_CLIENT_GUI_SCREENS__ConfirmScreen_H__

//package net.minecraft.client.gui;

#include "../Screen.h"
#include "../components/SmallButton.h"
#include <string>

class ConfirmScreen: public Screen
{
    typedef Screen super;
public:
    ConfirmScreen(Screen* parent_, const std::string& title1_, const std::string& title2_, int id_);
    ConfirmScreen(Screen* parent_, const std::string& title1_, const std::string& title2_, const std::string& yesButton, const std::string& noButton, int id_);
	~ConfirmScreen();

    void init();
	void setupPositions();

	bool handleBackEvent(bool isDown);
	void render(int xm, int ym, float a);
	// 3DS: titles draw on the top screen (wider), buttons on the
	// bottom. Without this the top screen is never drawn (white on
	// hardware) and the titles overflow the bottom screen.
#ifdef __3DS__
	bool renderOnTopScreen3ds() override { return true; }
#endif
	int initialMenuFocus() override {
		for (unsigned int i = 0; i < buttons.size(); ++i)
			if (buttons[i] == noButton) return (int)i;
		return -1;
	}
	bool onMenuAction(MenuAction action) override {
		if (action == MA_BACK)
			return activateMenuButton(noButton); // B cancels (safe default)
		return Screen::onMenuAction(action);
	}
protected:
    void buttonClicked(Button* button);

	virtual void postResult(bool isOk);

    Screen* parent;
	int id;
private:
	std::string title1;
    std::string title2;

	std::string yesButtonText;
	std::string  noButtonText;

	Button* yesButton; // 0
	Button* noButton;  // 1
};

#endif /*NET_MINECRAFT_CLIENT_GUI_SCREENS__ConfirmScreen_H__*/
