#include "ConfirmScreen.h"
#include "../components/Button.h"
#include "../../Minecraft.h"
#include "../../../util/Mth.h"

ConfirmScreen::ConfirmScreen(Screen* parent_, const std::string& title1_, const std::string& title2_, int id_)
:   parent(parent_),
	title1(title1_),
	title2(title2_),
	id(id_),
	yesButtonText("Ok"),
	noButtonText("Cancel"),
	yesButton(0),
	noButton(0)
{
}

ConfirmScreen::ConfirmScreen(Screen* parent_, const std::string& title1_, const std::string& title2_, const std::string& yesButton_, const std::string& noButton_, int id_ )
:   parent(parent_),
	title1(title1_),
	title2(title2_),
	id(id_),
	yesButtonText(yesButton_),
	noButtonText(noButton_)
{
}

ConfirmScreen::~ConfirmScreen() {
	delete yesButton;
	delete noButton;
}

void ConfirmScreen::init()
{
	if (minecraft->useTouchscreen()) {
		yesButton = new Touch::TButton(0, 0, 0, yesButtonText),
		noButton  = new Touch::TButton(1, 0, 0, noButtonText);
	} else {
		yesButton = new Button(0, 0, 0, yesButtonText),
		noButton  = new Button(1, 0, 0, noButtonText);
	}

	buttons.push_back(yesButton);
	buttons.push_back(noButton);

	tabButtons.push_back(yesButton);
	tabButtons.push_back(noButton);
}

void ConfirmScreen::setupPositions() {
#ifdef __3DS__
	// Bottom screen is only ~213 GUI units wide: fixed 120-wide
	// buttons went off-screen/oversized. Size from the real width
	// like the other touch menus, vertically centred.
	const int ButtonWidth = Mth::Min(120, (width - 16) / 2);
	const int ButtonHeight = 28;
	yesButton->x = width / 2 - ButtonWidth - 4;
	noButton->x = width / 2 + 4;
	yesButton->y = noButton->y = height / 2 - ButtonHeight / 2;
#else
	const int ButtonWidth = 120;
	const int ButtonHeight = 24;
	yesButton->x = width / 2 - ButtonWidth - 4;
	yesButton->y = height / 6 + 72;
	noButton->x = width / 2 + 4;
	noButton->y = height / 6 + 72;
#endif
	yesButton->width = noButton->width = ButtonWidth;
	yesButton->height = noButton->height = ButtonHeight;
}

bool ConfirmScreen::handleBackEvent(bool isDown) {
	if (!isDown)
		postResult(false);
	return true;
}

void ConfirmScreen::render( int xm, int ym, float a )
{
	renderBackground();

#ifdef __3DS__
	if (Screen::s_isRenderingTopScreen3ds) {
		// Titles on top (266 GUI units wide); buttons stay on the
		// bottom pass. Elide so long world names stay on screen.
		drawCenteredString(font, elideToWidth(title1, (float)width - 8), width / 2, height / 2 - 14, 0xffffff);
		drawCenteredString(font, elideToWidth(title2, (float)width - 8), width / 2, height / 2 + 6, 0xffffff);
		return;
	}
	// Bottom: buttons only (titles are on top).
	super::render(xm, ym, a);
	return;
#else
	drawCenteredString(font, title1, width / 2, 50, 0xffffff);
	drawCenteredString(font, title2, width / 2, 70, 0xffffff);

	super::render(xm, ym, a);
#endif
}

void ConfirmScreen::buttonClicked( Button* button )
{
	postResult(button->id == 0);
}

void ConfirmScreen::postResult(bool isOk)
{
	parent->confirmResult(isOk, id);
}
