#include "TouchSelectWorldScreen.h"
#include "../StartMenuScreen.h"
#include "../ProgressScreen.h"
#include "../DialogDefinitions.h"
#include "../../components/ImageButton.h" //weird!
#include "../../Font.h"
#include "../../../renderer/Textures.h"
#include "../../../renderer/Tesselator.h"
#include "../../../../world/level/LevelSettings.h"
#include "../../../../AppPlatform.h"
#include "../../../../util/StringUtils.h"
#include "../../../../util/Mth.h"
#include "../../../../platform/input/Mouse.h"
#include "../../../../Performance.h"

#include <algorithm>
#include <set>
#include "../SimpleChooseLevelScreen.h"
#include "TouchCreateWorldScreen.h"

namespace Touch {

//
// World Selection List
//
TouchWorldSelectionList::TouchWorldSelectionList( Minecraft* minecraft, int width, int height )
:	_height(height),
	hasPickedLevel(false),
	pickedIndex(-1),
	currentTick(0),
	stoppedTick(-1),
	_newWorldSelected(false),
	RolledSelectionListH(minecraft, width, height, 0, width, 24, height-32, 120)
{
	_renderBottomBorder = false;
	//setRenderSelection(false);
}

int TouchWorldSelectionList::getNumberOfItems() {
	return (int)levels.size() + 1;
}


void TouchWorldSelectionList::selectItem( int item, bool doubleClick ) {
	if (selectedItem < 0)
		return;

	const int delta = item - selectedItem;
	
	if (delta == -1)
		stepLeft();
	if (delta == +1)
		stepRight();
	if (delta == 0 ) {
		if (!hasPickedLevel) {
			hasPickedLevel = true;
			pickedIndex = item;
			if (item < (int)levels.size())
				pickedLevel = levels[item];
		}
	}
}

bool TouchWorldSelectionList::isSelectedItem( int item ) {
	return item == selectedItem;
}

void TouchWorldSelectionList::selectStart(int item, int localX, int localY) {
	if (selectedItem != (int) levels.size() || item != selectedItem)
		return;
	_newWorldSelected = true;
}

void TouchWorldSelectionList::selectCancel() {
	_newWorldSelected = false;
}

void TouchWorldSelectionList::renderItem( int i, float x, int y, int h, Tesselator& t ) {
	const float centerx = x + itemWidth/2;
	float a0 = Mth::Max(1.1f - std::abs( width / 2 - centerx ) * 0.0055f, 0.2f);
	if (a0 > 1) a0 = 1;
	int textColor =  (int)(255.0f * a0) * 0x010101;
	int textColor2 = (int)(140.0f * a0) * 0x010101;
	const float TX = centerx - itemWidth / 2 + 5;
	const int TY = y + 44; //@kindle-res:42

	if (i < (int)levels.size()) {
		// Draw the worlds. The 4 text lines used to be 4 separate
		// Font::draw calls (4 Tesselator uploads + matrix pushes per item
		// per frame); batch them into one upload with beginOverride().
		// Also avoid copying the StringVector (4 heap strings) per frame.
		const StringVector& v = _descriptions[i];
		minecraft->textures->loadAndBindTexture(minecraft->font->getFontName());
		t.beginOverride();
		minecraft->font->drawBatched(v[0].c_str(), TX, (float)(TY +  0), textColor);
		minecraft->font->drawBatched(v[1].c_str(), TX, (float)(TY + 10), textColor2);
		minecraft->font->drawBatched(v[2].c_str(), TX, (float)(TY + 20), textColor2);
		minecraft->font->drawBatched(v[3].c_str(), TX, (float)(TY + 30), textColor2);
		t.endOverrideAndDraw();

		minecraft->textures->loadAndBindTexture(_imageNames[i]);
		t.color(0.3f, 1.0f, 0.2f);

		//float x0 = (float)x;
		//float x1 = (float)x + (float)itemWidth;

		const float IY = (float)y - 8; // @kindle-res: -3
		t.begin();
			t.color(textColor);
			t.vertexUV((float)(centerx-32), IY,      blitOffset, 0, 0.125f);
			t.vertexUV((float)(centerx-32), IY + 48, blitOffset, 0, 0.875f); //@kindle-res: +44
			t.vertexUV((float)(centerx+32), IY + 48, blitOffset, 1, 0.875f); //@kindle-res: +44
			t.vertexUV((float)(centerx+32), IY,      blitOffset, 1, 0.125f);
		t.draw();
	} else {
		// Draw the "Create new world" icon (batched text, same as above)
		minecraft->textures->loadAndBindTexture(minecraft->font->getFontName());
		t.beginOverride();
		minecraft->font->drawBatched("Create new",
				centerx - minecraft->font->width("Create new") * 0.5f,
				(float)(TY + 12), textColor);
		t.endOverrideAndDraw();

		minecraft->textures->loadAndBindTexture("gui/touchgui.png");

		const bool selected = _newWorldSelected;

		const float W = 54.0f;
		const float H = 54.0f;
		const float IY = (float)y;
		const float u0 = (168.0f    ) / 256.0f;
		const float u1 = (168.0f + W) / 256.0f;
		float v0 = (32.0f     ) / 256.0f;
		float v1 = (32.0f  + H) / 256.0f;
		if (selected) {
			v0 += H / 256.0f;
			v1 += H / 256.0f;
		}

		t.begin();
		t.color(textColor);
		t.vertexUV((float)centerx - W*0.5f, IY,     blitOffset, u0, v0);
		t.vertexUV((float)centerx - W*0.5f, IY + H, blitOffset, u0, v1);
		t.vertexUV((float)centerx + W*0.5f, IY + H, blitOffset, u1, v1);
		t.vertexUV((float)centerx + W*0.5f, IY,     blitOffset, u1, v0);
		t.draw();
	}
}

void TouchWorldSelectionList::stepLeft() {
	// Queue from the snap TARGET while a snap is in flight, not the current
	// offset, or fast presses during the 200 ms snap are lost.
	const int idx = nearestIndexForOffset(isMotionActive() ? getSnapTargetXo() : xo);
	if (idx > 0)
		startSnapTo(snapTargetXoForIndex(idx - 1), 200);
}

void TouchWorldSelectionList::stepRight() {
	const int idx = nearestIndexForOffset(isMotionActive() ? getSnapTargetXo() : xo);
	if (idx < getNumberOfItems() - 1)
		startSnapTo(snapTargetXoForIndex(idx + 1), 200);
}

// --- Controller navigation (SelectWorldScreen) ---
bool SelectWorldScreen::onMenuAction(MenuAction action)
{
	if (!worldsList)
		return false;
	switch (_ctrlArea) {
	case CTRL_TOPBAR:
		switch (action) {
		case MA_LEFT: _ctrlTopCreate = false; return true;
		case MA_RIGHT: _ctrlTopCreate = true; return true;
		case MA_DOWN: _ctrlArea = CTRL_ROW; return true;
		case MA_ACCEPT:
			return activateMenuButton(_ctrlTopCreate ? (Button*)&bCreate : (Button*)&bBack);
		case MA_BACK:
			return activateMenuButton(&bBack);
		default: return false;
		}
	case CTRL_DELETE:
		switch (action) {
		case MA_UP: _ctrlArea = CTRL_ROW; return true;
		case MA_ACCEPT:
		case MA_ALT:
			return activateMenuButton(&bDelete);
		case MA_BACK:
			return activateMenuButton(&bBack);
		default: return false;
		}
	default: // CTRL_ROW
		switch (action) {
		case MA_LEFT: worldsList->stepLeft(); return true;
		case MA_RIGHT: worldsList->stepRight(); return true;
		case MA_PREV_TAB: worldsList->stepLeft(); return true;
		case MA_NEXT_TAB: worldsList->stepRight(); return true;
		case MA_UP:
			_ctrlArea = CTRL_TOPBAR;
			_ctrlTopCreate = false;
			return true;
		case MA_DOWN:
			_ctrlArea = CTRL_DELETE;
			return true;
		case MA_ACCEPT:
			// Same path as tapping the centred tile (double-start guarded
			// by hasPickedLevel/_hasStartedLevel in the list/tick).
			return activateMenuButton(&bWorldView);
		case MA_ALT:
			return activateMenuButton(&bDelete);
		case MA_BACK:
			return activateMenuButton(&bBack);
		default: return false;
		}
	}
}

bool SelectWorldScreen::getMenuFocusRect(int& x, int& y, int& w, int& h)
{
	if (_ctrlArea == CTRL_TOPBAR) {
		Button* b = _ctrlTopCreate ? (Button*)&bCreate : (Button*)&bBack;
		x = b->x; y = b->y; w = b->width; h = b->height;
		return true;
	}
	if (_ctrlArea == CTRL_DELETE) {
		x = bDelete.x; y = bDelete.y; w = bDelete.width; h = bDelete.height;
		return true;
	}
	// Centred list tile (list geometry: x0=0, y0=24, itemWidth=120).
	x = (width - 120) / 2;
	y = 24;
	w = 120;
	h = (height - 32) - 24;
	return true;
}

void TouchWorldSelectionList::commit() {
	for (unsigned int i = 0; i < levels.size(); ++i) {
		LevelSummary& level = levels[i];

		std::stringstream ss;
		ss << level.name << "/preview.png";
		TextureId id = Textures::InvalidId;//minecraft->textures->loadTexture(ss.str(), false);

		if (id != Textures::InvalidId) {
			_imageNames.push_back( ss.str() );
		} else {
			_imageNames.push_back("gui/default_world.png");
		}

		StringVector lines;
		lines.push_back(levels[i].name);
		lines.push_back(minecraft->platform()->getDateString(levels[i].lastPlayed));
		lines.push_back(levels[i].id);
		lines.push_back(LevelSettings::gameTypeToString(level.gameType));
		_descriptions.push_back(lines);

		selectedItem = 0;
	}
}

void TouchWorldSelectionList::resizeAndCenter(int newWidth, int newHeight) {
#ifdef __3DS__
	// setupPositions() runs twice per frame on 3DS: once with the top-screen
	// size (266) and once with the bottom-screen size (213). This list only
	// renders on the bottom screen, so ignore top-screen sizes -- otherwise
	// `width` flips every frame and capXPosition() (whose bounds derive from
	// width) clamps xo to the top-width snap range, fighting every snap
	// animation (tapping Create flung the list back toward the last world).
	if (newWidth > minecraft->gui.getBottomGuiWidth())
		return;
#endif
	width = newWidth;
	height = newHeight;
	x0 = 0;
	x1 = newWidth;
	y0 = 24;
	y1 = newHeight - 32;
	_height = newHeight;

	// NOTE: on 3DS this is called twice per frame (top-screen size, then
	// bottom-screen size). Never disturb an in-progress drag/glide/snap or
	// reset xo while moving -- that used to kill every drag on the first
	// frame. Only recenter when idle (selectedItem is -1 while moving,
	// except during a drag where it keeps its previous value).
	if (!isMotionActive() && selectedItem >= 0)
		xoo = xo = ((float)(selectedItem * itemWidth) + ((float)(itemWidth - width)) * 0.5f);
	capXPosition();
}

// Drag/glide/snap motion now lives in RolledSelectionListH::render(), driven
// by real elapsed time at render rate. tick() only syncs the selection: no
// selection while the list is moving (except while the finger is down, where
// the previous selection is kept, matching the old behaviour), and the
// centred item once the list has settled exactly on it.
void TouchWorldSelectionList::tick()
{
	RolledSelectionListH::tick();

	++currentTick;

	if (isDragging())
		return;

	if (isMotionActive()) {
		selectedItem = -1;
		return;
	}

	const int idx = getItemAtPosition(width/2, height/2);
	if (idx >= 0 && Mth::abs(getXo() - snapTargetXoForIndex(idx)) < 1.0f)
		selectedItem = idx;
	else
		selectedItem = -1;
}

//
// Select World Screen
//
SelectWorldScreen::SelectWorldScreen()
:	bDelete (1, ""),
	bCreate (2, "Create new"),
	bBack   (3, "Back"),
	bHeader (0, "Select world"),
	bWorldView(4, ""),
	worldsList(NULL),
	_hasStartedLevel(false),
	_state(_STATE_DEFAULT),
	_ctrlArea(CTRL_ROW),
	_ctrlTopCreate(false)
{
	bDelete.active = false;

	// Delete button
	ImageDef def;
	def.name = "gui/touchgui.png";
	def.width = 34;
	def.height = 26;

	def.setSrc(IntRectangle(150, 0, (int)def.width, (int)def.height));
	bDelete.setImageDef(def, true);

	// Create new, and Back button
/*
	def.src.y = 26; // @  0, 26
	def.src.w = def.w = 66; // 66, 26 size
	bBack.setImageDef(def, true);
	bCreate.setImageDef(def, true);
*/
}

SelectWorldScreen::~SelectWorldScreen()
{
	delete worldsList;
}

void SelectWorldScreen::init()
{
	worldsList = new TouchWorldSelectionList(minecraft, width, height);
	loadLevelSource();
	worldsList->commit();

	buttons.push_back(&bDelete);
	buttons.push_back(&bCreate);
	buttons.push_back(&bBack);
	buttons.push_back(&bHeader);

	_mouseHasBeenUp = !Mouse::getButtonState(MouseAction::ACTION_LEFT);

	tabButtons.push_back(&bWorldView);
	tabButtons.push_back(&bDelete);
	tabButtons.push_back(&bCreate);
	tabButtons.push_back(&bBack);
}

void SelectWorldScreen::setupPositions() {
	//#ifdef ANDROID
	const int sideButtonWidth = Mth::Min(54, width / 3);
	bBack.width = sideButtonWidth;
	bCreate.width = sideButtonWidth;

	bCreate.y =	0;
	bBack.y   = 0;
	bHeader.y = 0;
	bDelete.y = height - 30;

	// Center buttons
	bDelete.x   = (width - bDelete.width) / 2;
	bCreate.x   = width - bCreate.width;//width / 2					- bCreate.w / 2;
	bBack.x     = 0;//width / 2 + 4 + bCreate.w - bBack.w / 2;
	bHeader.x   = bBack.width;
	bHeader.width   = width - (bBack.width + bCreate.width);
	bHeader.height   = bCreate.height;

	if (worldsList)
		worldsList->resizeAndCenter(width, height);
}

void SelectWorldScreen::buttonClicked(Button* button)
{
	if (button->id == bCreate.id) {
		if (_state == _STATE_DEFAULT && !_hasStartedLevel) {
#if !defined(__VITA__) && !defined(__SWITCH__) && !defined(__3DS__)
			minecraft->platform()->createUserInput(DialogDefinitions::DIALOG_CREATE_NEW_WORLD);
#endif
			_state = _STATE_CREATEWORLD;
		}
	}
	if (button->id == bDelete.id) {
		if (isIndexValid(worldsList->selectedItem)) {
			LevelSummary level = worldsList->levels[worldsList->selectedItem];
			LOGI("level: %s, %s\n", level.id.c_str(), level.name.c_str());
			minecraft->setScreen( new TouchDeleteWorldScreen(level) );
		}
	}
	if (button->id == bBack.id) {
		minecraft->cancelLocateMultiplayer();
		minecraft->screenChooser.setScreen(SCREEN_STARTMENU);
	}
	if (button->id == bWorldView.id) {
		// Try to "click" the item in the middle
		worldsList->selectItem( worldsList->getItemAtPosition(width/2, height/2), false );
	}
}

bool SelectWorldScreen::handleBackEvent(bool isDown)
{
	if (!isDown)
	{
		minecraft->cancelLocateMultiplayer();
		minecraft->screenChooser.setScreen(SCREEN_STARTMENU);
	}
	return true;
}

bool SelectWorldScreen::isIndexValid( int index )
{
	return worldsList && index >= 0 && index < worldsList->getNumberOfItems() - 1;
}

static char ILLEGAL_FILE_CHARACTERS[] = {
	'/', '\n', '\r', '\t', '\0', '\f', '`', '?', '*', '\\', '<', '>', '|', '\"', ':'
};

void SelectWorldScreen::tick()
{
	if (_state == _STATE_CREATEWORLD) {
		#if defined(RPI)
			std::string levelId = getUniqueLevelName("perf");
			//int seed = Util::hashCode("/r/Minecraft");
			LevelSettings settings(getEpochTimeS(), GameType::Creative);
			minecraft->selectLevel(levelId, levelId, settings);
			minecraft->hostMultiplayer();
			minecraft->setScreen(new ProgressScreen());
			_hasStartedLevel = true;
		#elif defined(_WIN32)
			std::string name = getUniqueLevelName("perf");
			minecraft->setScreen(new SimpleChooseLevelScreen(name));
		#elif defined(__VITA__) || defined(__SWITCH__) || defined(__3DS__)
			minecraft->setScreen(new CreateWorldScreen());
			return;
		#else
			int status = minecraft->platform()->getUserInputStatus();
            //LOGI("Status is: %d\n", status);
			if (status > -1) {
				if (status == 1) {
					StringVector sv = minecraft->platform()->getUserInput();
					
					// Read the level name.
					// 1) Trim name 2) Remove all bad chars 3) Append '-' chars 'til the name is unique
					std::string levelName = Util::stringTrim(sv[0]);
					std::string levelId = levelName;

					for (int i = 0; i < sizeof(ILLEGAL_FILE_CHARACTERS) / sizeof(char); ++i)
						levelId = Util::stringReplace(levelId, std::string(1, ILLEGAL_FILE_CHARACTERS[i]), "");
                    if ((int)levelId.length() == 0) {
                        levelId = "no_name";
                    }
					levelId = getUniqueLevelName(levelId);

					// Read the seed
					int seed = getEpochTimeS();
					if (sv.size() >= 2) {
						std::string seedString = Util::stringTrim(sv[1]);
						if (seedString.length() > 0) {
							int tmpSeed;
							// Try to read it as an integer
							if (sscanf(seedString.c_str(), "%d", &tmpSeed) > 0) {
								seed = tmpSeed;
							} // Hash the "seed"
							else {
								seed = Util::hashCode(seedString);
							}
						}
					}
					// Read the game mode
					bool isCreative = true;
					if (sv.size() >= 3 && sv[2] == "survival")
						isCreative = false;

					// Start a new level with the given name and seed
					LOGI("Creating a level with id '%s', name '%s' and seed '%d'\n", levelId.c_str(), levelName.c_str(), seed);
					LevelSettings settings(seed, isCreative? GameType::Creative : GameType::Survival);
					minecraft->selectLevel(levelId, levelName, settings);
					minecraft->hostMultiplayer();
					minecraft->setScreen(new ProgressScreen());
					_hasStartedLevel = true;
				}
				_state = _STATE_DEFAULT;
				// Reset the world list
				worldsList->hasPickedLevel = false;
				worldsList->pickedIndex = -1;
			}
		#endif

		worldsList->hasPickedLevel = false;
		return;
	}

	worldsList->tick();

	if (worldsList->hasPickedLevel) {
		if (worldsList->pickedIndex == worldsList->levels.size()) {
			worldsList->hasPickedLevel = false;
			minecraft->platform()->createUserInput(DialogDefinitions::DIALOG_CREATE_NEW_WORLD);
			_state = _STATE_CREATEWORLD;
		} else {
			minecraft->selectLevel(worldsList->pickedLevel.id, worldsList->pickedLevel.name, LevelSettings::None());
			minecraft->hostMultiplayer();
			minecraft->setScreen(new ProgressScreen());
			_hasStartedLevel = true;
			return;
		}
	}

	// copy the currently selected item
	LevelSummary selectedWorld;
	//bool hasSelection = false;
	if (isIndexValid(worldsList->selectedItem))
	{
		selectedWorld = worldsList->levels[worldsList->selectedItem];
		//hasSelection = true;
	}

	bDelete.active = isIndexValid(worldsList->selectedItem);
}

void SelectWorldScreen::render( int xm, int ym, float a )
{
#ifdef __3DS__
	if (Screen::s_isRenderingTopScreen3ds) {
		// Верхний экран: земляной фон + название экрана + инфо
		renderDirtBackground(0);

		Font* f = minecraft->font;
		const char* title = "Select World";
		int tw = f->width(title);
		// One drawShadow only (this used to draw it twice, 1px apart = blob).
		f->drawShadow(title, (width - tw) / 2, height / 2 - 18, 0xffffdd55);

		// Под заголовком — кол-во миров.
		char buf[64];
		int cnt = (int)worldsList->levels.size();
		if (cnt > 0) {
			sprintf(buf, "%d world%s saved", cnt, (cnt == 1 ? "" : "s"));
		} else {
			sprintf(buf, "No worlds yet  -  tap + to create one");
		}
		int bw = f->width(buf);
		f->drawShadow(buf, (width - bw) / 2, height / 2 - 2, 0xffcccccc);

		const char* hint = "Pick a world below, or tap + for a new one";
		int hw = f->width(hint);
		f->drawShadow(hint, (width - hw) / 2, height - 14, 0xffaaaaaa);
		return;
	}
#endif

	renderBackground();

	worldsList->setComponentSelected(bWorldView.selected);

	if (_mouseHasBeenUp)
		worldsList->render(xm, ym, a);
	else {
		worldsList->render(0, 0, a);
		_mouseHasBeenUp = !Mouse::getButtonState(MouseAction::ACTION_LEFT);
	}

	Screen::render(xm, ym, a);
}

#ifdef __3DS__
bool SelectWorldScreen::renderOnTopScreen3ds() { return true; }
#endif

void SelectWorldScreen::loadLevelSource()
{
	LevelStorageSource* levelSource = minecraft->getLevelSource();
	levelSource->getLevelList(levels);
	std::sort(levels.begin(), levels.end());

	for (unsigned int i = 0; i < levels.size(); ++i) {
		if (levels[i].id != LevelStorageSource::TempLevelId)
			worldsList->levels.push_back( levels[i] );
	}
}


std::string SelectWorldScreen::getUniqueLevelName( const std::string& level )
{
	std::set<std::string> Set;
	for (unsigned int i = 0; i < levels.size(); ++i)
		Set.insert(levels[i].id);

	std::string s = level;
	while ( Set.find(s) != Set.end() )
		s += "-";
	return s;
}

bool SelectWorldScreen::isInGameScreen() { return true;  }

void SelectWorldScreen::keyPressed( int eventKey )
{
	if (bWorldView.selected) {
		if (eventKey == minecraft->options.keyLeft.key)
			worldsList->stepLeft();
		if (eventKey == minecraft->options.keyRight.key)
			worldsList->stepRight();
	}

	Screen::keyPressed(eventKey);
}

//
// Delete World Screen
//
TouchDeleteWorldScreen::TouchDeleteWorldScreen(const LevelSummary& level)
:	ConfirmScreen(NULL, "Are you sure you want to delete this world?",
						"'" + level.name + "' will be lost forever!",
						"Delete", "Cancel", 0),
	_level(level)
{
	tabButtonIndex = 1;
}

void TouchDeleteWorldScreen::postResult( bool isOk )
{
	if (isOk) {
		LevelStorageSource* storageSource = minecraft->getLevelSource();
		storageSource->deleteLevel(_level.id);
	}
	minecraft->screenChooser.setScreen(SCREEN_SELECTWORLD);
}

};
