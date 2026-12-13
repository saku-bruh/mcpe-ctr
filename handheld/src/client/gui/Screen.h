#ifndef NET_MINECRAFT_CLIENT_GUI__Screen_H__
#define NET_MINECRAFT_CLIENT_GUI__Screen_H__

//package net.minecraft.client.gui;

#include <vector>
#include "GuiComponent.h"

class Font;
class Minecraft;
class Button;
class TextBox;
struct IntRectangle;

// Controller/menu navigation actions (physical pad -> menu intent). The
// platform layer converts D-pad/circle/buttons into these and delivers them
// via Screen::handleMenuAction; game keys are never fed while a screen that
// takes input is open.
enum MenuAction {
	MA_UP, MA_DOWN, MA_LEFT, MA_RIGHT,
	MA_ACCEPT, MA_BACK, MA_ALT, MA_PREV_TAB, MA_NEXT_TAB
};

class Screen: public GuiComponent
{
public:
	Screen();

    virtual void render(int xm, int ym, float a);

    void init(Minecraft* minecraft, int width, int height);
	virtual void init();

    void setSize(int width, int height);
	virtual void setupPositions() {};

	virtual void updateEvents();
    virtual void mouseEvent();
    virtual void keyboardEvent();
	virtual void keyboardTextEvent();
	virtual bool handleBackEvent(bool isDown);

    virtual void tick() {}

    virtual void removed() {}

    virtual void renderBackground();
    virtual void renderBackground(int vo);
    virtual void renderDirtBackground(int vo);
	// query
	virtual bool renderGameBehind();
	virtual bool hasClippingArea(IntRectangle& out);

	virtual bool isPauseScreen();
	virtual bool isProgressScreen();
	virtual bool isSavingScreen();
	virtual bool isErrorScreen();
	virtual bool isInGameScreen();
#ifdef __3DS__
	virtual bool renderOnTopScreen3ds();
#endif
    virtual bool closeOnPlayerHurt();

    virtual void confirmResult(bool result, int id) {}
	virtual void lostFocus();

	// --- Controller menu navigation (focus model) ---
	// Entry point for pad input. The first non-BACK press only reveals the
	// focus outline (at the remembered/initial position); BACK acts at once.
	bool handleMenuAction(MenuAction action);
	void hideMenuFocus();
	bool isMenuFocusVisible() const { return menuFocusVisible; }
	// Trim `s` with an ellipsis until it fits maxW GUI units (for
	// centred titles on the narrower 3DS screens).
	std::string elideToWidth(const std::string& s, float maxW);
	// Focused element rect in GUI coords (for the outline). Default: the
	// focused button. Override for grids/lists.
	virtual bool getMenuFocusRect(int& x, int& y, int& w, int& h);
protected:
	virtual bool onMenuAction(MenuAction action);
	virtual int initialMenuFocus() { return -1; } // -1 = first focusable button
	bool activateMenuButton(Button* button);
	bool moveMenuFocus(int dirX, int dirY);
	int menuFocusIndex;
	bool menuFocusVisible;
	bool menuFocusShownOnce; // focus was shown before (touch hid it since)
public:
	virtual void toGUICoordinate(int& x, int& y);
protected:
	void updateTabButtonSelection();

	virtual void buttonClicked(Button* button) {}
	virtual void mouseClicked(int x, int y, int buttonNum);
	virtual void mouseReleased(int x, int y, int buttonNum);

	virtual void keyPressed(int eventKey);
	virtual void keyboardNewChar(char inputChar) {}
public:
	int width;
	int height;
	bool passEvents;
#ifdef __3DS__
	static bool s_isRenderingTopScreen3ds;
#endif
	//GuiParticles* particles;
protected:
	Minecraft* minecraft;
	std::vector<Button*> buttons;
	std::vector<TextBox*> textBoxes;

	std::vector<Button*> tabButtons;
	int tabButtonIndex;

	Font* font;
private:
	Button* clickedButton;
};

#endif /*NET_MINECRAFT_CLIENT_GUI__Screen_H__*/
