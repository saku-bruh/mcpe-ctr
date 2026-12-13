#include "Screen.h"
#include "components/Button.h"
#include "components/TextBox.h"
#include "../Minecraft.h"
#include "../renderer/Tesselator.h"
#include "../sound/SoundEngine.h"
#include "../../platform/input/Keyboard.h"
#include "../../platform/input/Mouse.h"
#include "Gui.h"
#include "../renderer/Textures.h"

#ifdef __3DS__
bool Screen::s_isRenderingTopScreen3ds = false;
#endif

Screen::Screen()
:   passEvents(false),
	clickedButton(NULL),
	tabButtonIndex(0),
	width(1),
	height(1),
	minecraft(NULL),
	font(NULL),
	menuFocusIndex(-1),
	menuFocusVisible(false),
	menuFocusShownOnce(false)
{
}

// --- Controller menu navigation -------------------------------------------

static bool menuButtonFocusable(Button* b) {
	return b != NULL && b->visible && b->active && b->width > 0 && b->height > 0;
}

bool Screen::handleMenuAction(MenuAction action)
{
	if (!menuFocusVisible) {
		// Validate/seed the focus index (remembered position, else initial).
		if (menuFocusIndex < 0 || menuFocusIndex >= (int)buttons.size()
			|| !menuButtonFocusable(buttons[menuFocusIndex])) {
			int init = initialMenuFocus();
			if (init < 0 || init >= (int)buttons.size() || !menuButtonFocusable(buttons[init])) {
				init = -1;
				for (unsigned int i = 0; i < buttons.size(); ++i) {
					if (menuButtonFocusable(buttons[i])) { init = (int)i; break; }
				}
			}
			menuFocusIndex = init;
		}
		menuFocusVisible = true;
		// First-ever show for this screen: the press acts normally (and
		// shows the outline). Re-show after touch hid it: reveal only,
		// except BACK which always acts.
		if (menuFocusShownOnce && action != MA_BACK)
			return true;
		menuFocusShownOnce = true;
	}
	return onMenuAction(action);
}

void Screen::hideMenuFocus()
{
	menuFocusVisible = false;
}

bool Screen::activateMenuButton(Button* button)
{
	if (!button || !button->active || !minecraft)
		return false;
	// Capture everything needed BEFORE buttonClicked: it may change the
	// screen, deleting this screen and the button (use-after-free on the
	// released()/sound calls that used to follow it -- proven crash).
	Minecraft* mc = minecraft;
	const int cx = button->x + button->width / 2;
	const int cy = button->y + button->height / 2;
	if (mc->soundEngine)
		mc->soundEngine->playUI("random.click", 1, 1);
	button->setPressed(mc);
	buttonClicked(button);
	// Only touch the button again if this screen is still current (pointer
	// comparison only -- no dereference of the possibly-freed screen).
	if (mc->screen == this)
		button->released(cx, cy);
	return true;
}

bool Screen::moveMenuFocus(int dirX, int dirY)
{
	if (!menuFocusVisible)
		menuFocusVisible = true;
	if (menuFocusIndex < 0 || menuFocusIndex >= (int)buttons.size()
		|| !menuButtonFocusable(buttons[menuFocusIndex])) {
		// No current focus: land on the initial/first focusable (no move).
		int init = initialMenuFocus();
		if (init < 0 || init >= (int)buttons.size() || !menuButtonFocusable(buttons[init])) {
			init = -1;
			for (unsigned int i = 0; i < buttons.size(); ++i) {
				if (menuButtonFocusable(buttons[i])) { init = (int)i; break; }
			}
		}
		menuFocusIndex = init;
		return init >= 0;
	}
	Button* cur = buttons[menuFocusIndex];
	const float ccx = (float)(cur->x + cur->width / 2);
	const float ccy = (float)(cur->y + cur->height / 2);
	int best = -1;
	float bestScore = 1e30f;
	for (unsigned int i = 0; i < buttons.size(); ++i) {
		if ((int)i == menuFocusIndex) continue;
		Button* b = buttons[i];
		if (!menuButtonFocusable(b)) continue;
		const float bcx = (float)(b->x + b->width / 2);
		const float bcy = (float)(b->y + b->height / 2);
		const float dx = bcx - ccx;
		const float dy = bcy - ccy;
		const float proj = dx * (float)dirX + dy * (float)dirY;
		if (proj <= 0.0f) continue;
		const float perp = Mth::abs(dx * (float)dirY + dy * (float)dirX);
		const float score = proj + perp * 2.0f;
		if (score < bestScore) { bestScore = score; best = (int)i; }
	}
	if (best < 0)
		return false;
	menuFocusIndex = best;
	return true;
}

bool Screen::onMenuAction(MenuAction action)
{
	switch (action) {
	case MA_UP: return moveMenuFocus(0, -1);
	case MA_DOWN: return moveMenuFocus(0, 1);
	case MA_LEFT: return moveMenuFocus(-1, 0);
	case MA_RIGHT: return moveMenuFocus(1, 0);
	case MA_ACCEPT:
		if (menuFocusIndex >= 0 && menuFocusIndex < (int)buttons.size())
			return activateMenuButton(buttons[menuFocusIndex]);
		return false;
	case MA_BACK:
		if (handleBackEvent(true))
			return true;
		if (isInGameScreen() && minecraft && minecraft->screen == this) {
			minecraft->setScreen(NULL);
			return true;
		}
		return false;
	case MA_PREV_TAB:
	case MA_NEXT_TAB: {
		// Default: cycle focus through focusable buttons in order.
		const int step = (action == MA_NEXT_TAB) ? 1 : -1;
		const int n = (int)buttons.size();
		for (int k = 1; k <= n && n > 0; ++k) {
			int idx = ((menuFocusIndex + step * k) % n + n) % n;
			if (menuButtonFocusable(buttons[idx])) {
				menuFocusIndex = idx;
				menuFocusVisible = true;
				return true;
			}
		}
		return false;
	}
	default:
		return false; // MA_ALT unhandled by default
	}
}

bool Screen::getMenuFocusRect(int& x, int& y, int& w, int& h)
{
	if (!menuFocusVisible || menuFocusIndex < 0
		|| menuFocusIndex >= (int)buttons.size())
		return false;
	Button* b = buttons[menuFocusIndex];
	if (!menuButtonFocusable(b))
		return false;
	x = b->x;
	y = b->y;
	w = b->width;
	h = b->height;
	return true;
}

void Screen::render( int xm, int ym, float a )
{
	for (unsigned int i = 0; i < buttons.size(); i++) {
		Button* button = buttons[i];
		button->render(minecraft, xm, ym);
	}
}

void Screen::init( Minecraft* minecraft, int width, int height )
{
	//particles = /*new*/ GuiParticles(minecraft);
	this->minecraft = minecraft;
	this->font = minecraft->font;
	this->width = width;
	this->height = height;
	init();
	setupPositions();
	updateTabButtonSelection();
}

void Screen::init()
{
}

void Screen::setSize( int width, int height )
{
	if (this->width == width && this->height == height)
		return;
	this->width = width;
	this->height = height;
	setupPositions();
}

bool Screen::handleBackEvent( bool isDown )
{
	return false;
}

void Screen::updateEvents()
{
	if (passEvents)
		return;

	while (Mouse::next())
		mouseEvent();

	while (Keyboard::next())
		keyboardEvent();
	while (Keyboard::nextTextChar())
		keyboardTextEvent();
}

void Screen::mouseEvent()
{
	const MouseAction& e = Mouse::getEvent();
	if (!e.isButton())
		return;

	// Touch input hides the controller focus outline (spec: focus shows
	// only after controller input; any touch hides it).
	hideMenuFocus();

	if (Mouse::getEventButtonState()) {
#ifdef __3DS__
		int xm = (int)(e.x * width / 320.0f);
		int ym = (int)(e.y * height / 240.0f);
#else
		int xm = e.x * width / minecraft->width;
		int ym = e.y * height / minecraft->height - 1;
#endif
		mouseClicked(xm, ym, Mouse::getEventButton());
	} else {
#ifdef __3DS__
		int xm = (int)(e.x * width / 320.0f);
		int ym = (int)(e.y * height / 240.0f);
#else
		int xm = e.x * width / minecraft->width;
		int ym = e.y * height / minecraft->height - 1;
#endif
		mouseReleased(xm, ym, Mouse::getEventButton());
	}
}

void Screen::keyboardEvent()
{
	if (Keyboard::getEventKeyState()) {
		//if (Keyboard.getEventKey() == Keyboard.KEY_F11) {
		//    minecraft->toggleFullScreen();
		//    return;
		//}
		keyPressed(Keyboard::getEventKey());
	}
}
void Screen::keyboardTextEvent()
{
	keyboardNewChar(Keyboard::getChar());
}
void Screen::renderBackground()
{
	renderBackground(0);
}

void Screen::renderBackground( int vo )
{
	if (minecraft->isLevelGenerated()) {
		fillGradient(0, 0, width, height, 0xc0101010, 0xd0101010);
	} else {
		renderDirtBackground(vo);
	}
}

void Screen::renderDirtBackground( int vo )
{
	//glDisable2(GL_LIGHTING);
	glDisable2(GL_FOG);
	Tesselator& t = Tesselator::instance;
	minecraft->textures->loadAndBindTexture("gui/background.png");
	glColor4f2(1, 1, 1, 1);
	float s = 32;
	float fvo = (float) vo;
	t.begin();
	t.color(0x404040);
	t.vertexUV(0, (float)height, 0, 0, height / s + fvo);
	t.vertexUV((float)width, (float)height, 0, width / s, (float)height / s + fvo);
	t.vertexUV((float)width, 0, 0, (float)width / s, 0 + fvo);
	t.vertexUV(0, 0, 0, 0, 0 + fvo);
	t.draw();
}

bool Screen::isPauseScreen()
{
	// Only PauseScreen overrides this to true. (The base used to return
	// true for every screen, which made it useless as a discriminator;
	// it had no callers.)
	return false;
}

bool Screen::isSavingScreen()
{
	// Only SavingWorldScreen overrides this to true.
	return false;
}

std::string Screen::elideToWidth(const std::string& s, float maxW)
{
	if (!font || font->width(s) <= (int)maxW)
		return s;
	std::string out = s;
	while (out.size() > 4 && font->width(out + "...") > (int)maxW) {
		// Erase one whole UTF-8 codepoint (skip continuation bytes).
		size_t pos = out.size() - 1;
		while (pos > 0 && (out[pos] & 0xC0) == 0x80)
			--pos;
		out.erase(pos);
	}
	return out + "...";
}

bool Screen::isProgressScreen()
{
	// Only ProgressScreen overrides this to true.
	return false;
}

bool Screen::isErrorScreen()
{
	return false;
}

bool Screen::isInGameScreen()
{
	return true;
}

#ifdef __3DS__
bool Screen::renderOnTopScreen3ds()
{
	return false;
}
#endif

bool Screen::closeOnPlayerHurt() {
    return false;
}

void Screen::keyPressed( int eventKey )
{
	if (eventKey == Keyboard::KEY_ESCAPE) {
		minecraft->setScreen(NULL);
		//minecraft->grabMouse();
	}
	if (minecraft->useTouchscreen())
		return;

	// "Tabbing" the buttons (walking with keys)
	const int tabButtonCount = tabButtons.size();
	if (!tabButtonCount)
		return;

	Options& o = minecraft->options;
	if (eventKey == o.keyMenuNext.key)
		if (++tabButtonIndex == tabButtonCount) tabButtonIndex = 0;
	if (eventKey == o.keyMenuPrevious.key)
		if (--tabButtonIndex == -1) tabButtonIndex = tabButtonCount-1;
	if (eventKey == o.keyMenuOk.key) {
		Button* button = tabButtons[tabButtonIndex];
		if (button->active) {
			minecraft->soundEngine->playUI("random.click", 1, 1);
			buttonClicked(button);
		}
	}

	updateTabButtonSelection();
}

void Screen::updateTabButtonSelection()
{
	if (minecraft->useTouchscreen())
		return;

	for (unsigned int i = 0; i < tabButtons.size(); ++i)
		tabButtons[i]->selected = ((int)i == tabButtonIndex);
}

void Screen::mouseClicked( int x, int y, int buttonNum )
{
	if (buttonNum == MouseAction::ACTION_LEFT) {
		for (unsigned int i = 0; i < buttons.size(); ++i) {
			Button* button = buttons[i];
            //LOGI("Hit-testing button: %p\n", button);
			if (button->clicked(minecraft, x, y)) {
                button->setPressed(minecraft);

                //LOGI("Hit-test successful: %p\n", button);
				clickedButton = button;
/*
#if !defined(ANDROID) && !defined(__APPLE__) //if (!minecraft->isTouchscreen()) {
					minecraft->soundEngine->playUI("random.click", 1, 1);
					buttonClicked(button);
#endif }
*/
			}
		}
	}
}

void Screen::mouseReleased( int x, int y, int buttonNum )
{
	//LOGI("b_id: %d, (%p), text: %s\n", buttonNum, clickedButton, clickedButton?clickedButton->msg.c_str():"<null>");
	if (!clickedButton || buttonNum != MouseAction::ACTION_LEFT) return;

#if 1
//#if defined(ANDROID) || defined(__APPLE__) //if (minecraft->isTouchscreen()) {
		for (unsigned int i = 0; i < buttons.size(); ++i) {
			Button* button = buttons[i];
			if (clickedButton == button && button->clicked(minecraft, x, y)) {
				buttonClicked(button);
				minecraft->soundEngine->playUI("random.click", 1, 1);
				clickedButton->released(x, y);
			}
		}
# else //	} else {
		clickedButton->released(x, y);
#endif // }
	clickedButton = NULL;
}

bool Screen::renderGameBehind() {
	return true;
}

bool Screen::hasClippingArea( IntRectangle& out )
{
	return false;
}

void Screen::lostFocus() {
	for(std::vector<TextBox*>::iterator it = textBoxes.begin(); it != textBoxes.end(); ++it) {
		TextBox* tb = *it;
		tb->loseFocus(minecraft);
	}
}

void Screen::toGUICoordinate( int& x, int& y ) {
#ifdef __3DS__
	x = (int)(x * width / 320.0f);
	y = (int)(y * height / 240.0f);
#else
	x = x * width / minecraft->width;
	y = y * height / minecraft->height - 1;
#endif
}
