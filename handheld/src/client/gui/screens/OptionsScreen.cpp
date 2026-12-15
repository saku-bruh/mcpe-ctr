#include "OptionsScreen.h"

#include "StartMenuScreen.h"
#include "DialogDefinitions.h"
#include "../../Minecraft.h"
#include "../../../AppPlatform.h"
#include "../../../platform/input/Mouse.h"

#include "../components/OptionsPane.h"
#include "../components/Slider.h"
#include "../../../util/Mth.h"
#include "../../sound/SoundEngine.h"
#include "../components/ImageButton.h"
#include "../components/OptionsGroup.h"
#include "../components/TextBox.h"
#include "../Font.h"


OptionsScreen::OptionsScreen()
: btnClose(NULL),
  bHeader(NULL),
  btnNextPage(NULL),
  btnPrevPage(NULL),
  optionPane(NULL)
#ifdef EDIT_USERNAME
  editUsername(NULL)
#endif
{
	currentPage = 0;
	maxPages = 3;
}

OptionsScreen::~OptionsScreen() {
	if(btnClose != NULL) {
		delete btnClose;
		btnClose = NULL;
	}
	if(bHeader != NULL) {
		delete bHeader;
		bHeader = NULL;
	}
	if(btnNextPage != NULL) {
		delete btnNextPage;
		btnNextPage = NULL;
	}
	if(btnPrevPage != NULL) {
		delete btnPrevPage;
		btnPrevPage = NULL;
	}
	if(optionPane != NULL) {
		delete optionPane;
		optionPane = NULL;
	}
#ifdef EDIT_USERNAME
	if(editUsername != NULL) {
		delete editUsername;
		editUsername = NULL;
	}
#endif

}

void OptionsScreen::init() {
	bHeader = new Touch::THeader(0, "Options");
	if(minecraft->useTouchscreen()) {
		btnPrevPage = new Touch::TButton(201, "<");
		btnNextPage = new Touch::TButton(202, ">");
	}
	else {
		btnPrevPage = new Button(201, "<");
		btnNextPage = new Button(202, ">");
	}
	btnClose = new ImageButton(1, "");
	ImageDef def;
	def.name = "gui/touchgui.png";
	def.width = 34;
	def.height = 26;

	def.setSrc(IntRectangle(150, 0, (int)def.width, (int)def.height));
	btnClose->setImageDef(def, true);

	buttons.push_back(bHeader);
	buttons.push_back(btnPrevPage);
	buttons.push_back(btnNextPage);
	buttons.push_back(btnClose);
	
	generateOptionScreens();
}

void OptionsScreen::setupPositions() {
	btnClose->x = width - btnClose->width;
	btnClose->y = 0;

	btnPrevPage->width = 40;
	btnPrevPage->height = btnClose->height;
	btnPrevPage->x = 20;
	btnPrevPage->y = height - btnPrevPage->height - 10;

	btnNextPage->width = 40;
	btnNextPage->height = btnClose->height;
	btnNextPage->x = width - btnNextPage->width - 20;
	btnNextPage->y = height - btnNextPage->height - 10;

	bHeader->x = 0;
	bHeader->y = 0;
	bHeader->width = width - btnClose->width;
	bHeader->height = btnClose->height;

	if (optionPane != NULL) {
		int paneWidth = (width > 400) ? 360 : 260; 
		if (paneWidth > width - 16) paneWidth = width - 16;
		optionPane->width = paneWidth;
		optionPane->x = (width - paneWidth) / 2; 
		optionPane->y = bHeader->height;
		optionPane->height = height - bHeader->height - btnPrevPage->height - 15;
		optionPane->setupPositions();
	}
}

void OptionsScreen::render( int xm, int ym, float a ) {
#ifdef __3DS__
	if (Screen::s_isRenderingTopScreen3ds) {
		renderDirtBackground(0);

		Font* f = minecraft->font;

		// Top screen always shows "Options" — page name is on the bottom screen banner
		const char* title = "Options";
		int tw = f->width(title);
		// One drawShadow only (this used to draw it twice, 1px apart = blob).
		f->drawShadow(title, (width - tw) / 2, height / 2 - 18, 0xffffdd55);

		char buf[64];
		sprintf(buf, "Page %d / %d", currentPage + 1, maxPages);
		int bw = f->width(buf);
		f->drawShadow(buf, (width - bw) / 2, height / 2 + 4, 0xffcccccc);

		const char* hint = "Use < / > on touchscreen to switch pages";
		int hw = f->width(hint);
		f->drawShadow(hint, (width - hw) / 2, height - 14, 0xffaaaaaa);
		return;
	}
#endif

	renderBackground();
	int xmm = xm * width / minecraft->width;
	int ymm = ym * height / minecraft->height - 1;
	if(optionPane != NULL)
		optionPane->render(minecraft, xmm, ymm);
	super::render(xm, ym, a);
}

#ifdef __3DS__
bool OptionsScreen::renderOnTopScreen3ds() { return true; }
#endif

void OptionsScreen::removed()
{
}

void OptionsScreen::buttonClicked( Button* button ) {
	if(button == btnClose) {
		minecraft->options.save();

		minecraft->reloadOptions();
		minecraft->screenChooser.setScreen(SCREEN_STARTMENU);
	} else if (button == btnPrevPage) {
		if (currentPage > 0) {
			currentPage--;
		} else {
			currentPage = maxPages - 1;
		}
		generateOptionScreens();
	} else if (button == btnNextPage) {
		if (currentPage < maxPages - 1) {
			currentPage++;
		} else {
			currentPage = 0;
		}
		generateOptionScreens();
	}
}

void OptionsScreen::generateOptionScreens() {
	_ctrlRow = 0;
	if (optionPane != NULL) {
		delete optionPane;
	}
	optionPane = new OptionsPane();
	const char* pageNames[] = {"Video Settings", "Game Settings", "Control Settings"};
	if (bHeader) {
		if (currentPage >= 0 && currentPage < 3) bHeader->msg = pageNames[currentPage];
		else bHeader->msg = "Options";
	}
	
	if (currentPage == 0) {
		optionPane->createOptionsGroup("options.group.video")
			.addOptionItem(&Options::Option::RENDER_DISTANCE, minecraft)
			.addOptionItem(&Options::Option::FIELD_OF_VIEW, minecraft)
			.addOptionItem(&Options::Option::AMBIENT_OCCLUSION, minecraft)
			.addOptionItem(&Options::Option::MIP_MAPPING, minecraft)
#ifndef __3DS__
			.addOptionItem(&Options::Option::FAR_TERRAIN_PREVIEW, minecraft)
#endif
			.addOptionItem(&Options::Option::SOFT_ANTIALIAS, minecraft)
			.addOptionItem(&Options::Option::VIEW_BOBBING, minecraft)
			.addOptionItem(&Options::Option::ANAGLYPH, minecraft)
			.addOptionItem(&Options::Option::LIMIT_FRAMERATE, minecraft);
	} else if (currentPage == 1) {
		optionPane->createOptionsGroup("options.group.game")
			.addOptionItem(&Options::Option::DIFFICULTY, minecraft)
			.addOptionItem(&Options::Option::THIRD_PERSON, minecraft)
			.addOptionItem(&Options::Option::HIDE_GUI, minecraft)
			.addOptionItem(&Options::Option::SERVER_VISIBLE, minecraft)
			.addOptionItem(&Options::Option::AUTOSAVE, minecraft);
	} else if (currentPage == 2) {
		optionPane->createOptionsGroup("options.group.control")
			.addOptionItem(&Options::Option::SENSITIVITY, minecraft)
			.addOptionItem(&Options::Option::INVERT_MOUSE, minecraft)
			.addOptionItem(&Options::Option::CONTROL_SCHEME, minecraft)
			.addOptionItem(&Options::Option::AUTO_JUMP, minecraft)
			.addOptionItem(&Options::Option::USE_TOUCH_JOYPAD, minecraft);

		optionPane->createOptionsGroup("options.group.audio")
			.addOptionItem(&Options::Option::SOUND, minecraft);
#ifdef EDIT_USERNAME
			.addOptionTextEntry(minecraft->options.username, 100, minecraft, &editUsername);
#endif
	}
	
	if (optionPane != NULL) {
		this->setupPositions();
	}
}

void OptionsScreen::mouseClicked( int x, int y, int buttonNum ) {
	if(optionPane != NULL)
		optionPane->mouseClicked(minecraft, x, y, buttonNum);
	super::mouseClicked(x, y, buttonNum);
	}

void OptionsScreen::mouseReleased( int x, int y, int buttonNum ) {
	if(optionPane != NULL)
		optionPane->mouseReleased(minecraft, x, y, buttonNum);
	super::mouseReleased(x, y, buttonNum);
}

void OptionsScreen::tick() {
#ifdef EDIT_USERNAME
	if(editUsername != nullptr && editUsername->focused) {
		minecraft->options.username = editUsername->text;
	}
#endif
	{
		if(optionPane != NULL)
			optionPane->tick(minecraft);
		super::tick();
	}
}

void OptionsScreen::keyPressed(int key) {
	super::keyPressed(key);
}

void OptionsScreen::keyboardNewChar(char c) {
	super::keyboardNewChar(c);
}

// --- Controller navigation -------------------------------------------------
// UP/DOWN move between option rows (pane scrolls to keep the row visible);
// LEFT/RIGHT adjust sliders / steppers; ACCEPT toggles toggle-buttons and
// opens the keyboard for text entries (same paths as touch); L/R switch
// page; B saves and closes exactly like the close button.
static void collectOptionRows(GuiElementContainer* root, std::vector<GuiElement*>& out)
{
	if (!root)
		return;
	const std::vector<GuiElement*>& groups = root->getChildren();
	for (unsigned int g = 0; g < groups.size(); ++g) {
		if (!groups[g]->isContainerElement())
			continue;
		GuiElementContainer* group = (GuiElementContainer*)groups[g];
		const std::vector<GuiElement*>& items = group->getChildren();
		for (unsigned int i = 0; i < items.size(); ++i) {
			if (!items[i]->isContainerElement())
				continue;
			GuiElementContainer* item = (GuiElementContainer*)items[i];
			if (item->getChildren().empty())
				continue;
			GuiElement* el = item->getChildren()[0];
			// Only interactive controls are focusable rows (skip labels).
			if (el->visible && (el->isSliderElement() || el->isTextBoxElement()
				|| el->isOptionButtonElement() || el->isButtonElement()))
				out.push_back(el);
		}
	}
}

bool OptionsScreen::onMenuAction(MenuAction action)
{
	if (action == MA_PREV_TAB)
		return activateMenuButton(btnPrevPage);
	if (action == MA_NEXT_TAB)
		return activateMenuButton(btnNextPage);
	if (action == MA_BACK)
		return activateMenuButton(btnClose); // saves + closes, like the X button
	if (!optionPane || !minecraft)
		return false;

	std::vector<GuiElement*> rows;
	collectOptionRows(optionPane, rows);
	if (rows.empty())
		return false;
	_ctrlRow = Mth::clamp(_ctrlRow, 0, (int)rows.size() - 1);
	GuiElement* el = rows[_ctrlRow];

	switch (action) {
	case MA_UP:
		if (_ctrlRow > 0) _ctrlRow--;
		break;
	case MA_DOWN:
		if (_ctrlRow < (int)rows.size() - 1) _ctrlRow++;
		break;
	case MA_LEFT:
	case MA_RIGHT: {
		const int dir = (action == MA_RIGHT) ? 1 : -1;
		if (el->isSliderElement()) {
			((Slider*)el)->adjustBy(minecraft, dir);
			return true;
		}
		// Toggles/buttons: LEFT/RIGHT also activate (matches touch tap).
		if (el->isOptionButtonElement()) {
			((OptionButton*)el)->toggle(&minecraft->options);
			if (minecraft->soundEngine)
				minecraft->soundEngine->playUI("random.click", 1, 1);
			return true;
		}
		return false;
	}
	case MA_ACCEPT: {
		const int cx = el->x + el->width / 2;
		const int cy = el->y + el->height / 2;
		if (el->isSliderElement())
			return true; // sliders are adjusted with LEFT/RIGHT
		if (el->isTextBoxElement()) {
			((Button*)el)->setPressed(minecraft); // opens the keyboard
			return true;
		}
		if (el->isOptionButtonElement()) {
			el->mouseClicked(minecraft, cx, cy, MouseAction::ACTION_LEFT);
			return true;
		}
		// Step-option buttons (Control Scheme, Difficulty, ...) cycle
		// in mouseClicked; activateMenuButton only fires buttonClicked
		// (setPressed + screen handler), which they don't implement --
		// pressing A did nothing on those rows (r10 HW).
		el->mouseClicked(minecraft, cx, cy, MouseAction::ACTION_LEFT);
		return true;
	}
	default:
		return false;
	}
	optionPane->ensureElementVisible(rows[_ctrlRow]);
	return true;
}

bool OptionsScreen::getMenuFocusRect(int& x, int& y, int& w, int& h)
{
	if (!optionPane)
		return false;
	std::vector<GuiElement*> rows;
	collectOptionRows(optionPane, rows);
	if (rows.empty())
		return false;
	_ctrlRow = Mth::clamp(_ctrlRow, 0, (int)rows.size() - 1);
	GuiElement* el = rows[_ctrlRow];
	x = el->x; y = el->y; w = el->width; h = el->height;
	return w > 0 && h > 0;
}
