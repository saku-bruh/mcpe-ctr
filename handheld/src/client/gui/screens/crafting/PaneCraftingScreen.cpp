#include "PaneCraftingScreen.h"
#include "../touch/TouchStartMenuScreen.h"
#include "../../Screen.h"
#include "../../Font.h"
#include "../../components/NinePatch.h"
#include "../../../Minecraft.h"
#include "../../../player/LocalPlayer.h"
#include "../../../renderer/Tesselator.h"
#include "../../../renderer/Textures.h"
#include "../../../renderer/entity/ItemRenderer.h"
#include "../../../../world/item/Item.h"
#include "../../../../world/item/crafting/Recipes.h"
#include "../../../../world/item/ItemCategory.h"
#include "../../../../world/entity/player/Inventory.h"
#include "../../../../util/StringUtils.h"
#include "../../../../locale/I18n.h"
#include "../../../../world/entity/item/ItemEntity.h"
#include "../../../../world/level/Level.h"
#include "../../../../world/item/DyePowderItem.h"
#include "../../../../world/item/crafting/Recipe.h"

static NinePatchLayer* guiPaneFrame = NULL;

const float BorderPixels = 6.0f;
const int   descFrameWidth = 100;
#ifdef __3DS__
// Slim title-bar height: replaces the old 31px reserved-hotbar band (the
// hotbar now lives on the top screen while crafting is open).
static const int kCraftingHeaderH3ds = 22;
#endif

const int rgbActive = 0xfff0f0f0;
const int rgbInactive = 0xc0635558;
const int rgbInactiveShadow = 0xc0aaaaaa;

namespace {
int getCategoryButtonSize(int height, int numCategories) {
	int buttonHeight = (height - 16) / Mth::Max(numCategories, 4);
#ifdef __3DS__
	buttonHeight = Mth::Min(buttonHeight, 24);
#endif
	return Mth::Max(buttonHeight, 18);
}

int getDescriptionPaneWidth(int width) {
#ifdef __3DS__
	return Mth::Max(80, Mth::Min(88, width / 3));
#else
	(void)width;
	return descFrameWidth;
#endif
}

void drawScaledFont(Font* font, const char* text, float x, float y, float scale, int color, bool shadow) {
	glPushMatrix2();
#ifdef __3DS__
	// Keep buildChar's quarter-pixel bias at 0.25 device px even at 2x.
	const float bias = (scale - 1.0f) * 0.25f * Gui::InvGuiScale;
	glTranslatef2(x + bias, y + bias, 0.0f);
#else
	glTranslatef2(x, y, 0.0f);
#endif
	glScalef2(scale, scale, 1.0f);
#ifdef __3DS__
	if (shadow) {
		// Full dark outline (was: single drop shadow) so light
		// digits stay readable over busy item icons. Offsets are
		// 1 device px in local units (1/scale), whatever the call
		// site's magnification (counts 1x, title 2x). All 9 passes
		// go into ONE batched draw (r10 HW: 9 separate font->draw
		// batches per text cost ~10 FPS on this screen).
		const float o = scale != 0.0f ? 1.0f / scale : 1.0f;
		static const float kOut[8][2] = {
			{-1.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 1.0f},
			{-1.0f, -1.0f}, {-1.0f, 1.0f}, {1.0f, -1.0f}, {1.0f, 1.0f},
		};
		glEnable2(GL_BLEND);
		glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		font->bindFontTexture();
		Tesselator& t = Tesselator::instance;
		const bool ownBatch = !t.isOverridden();
		if (ownBatch)
			t.beginOverride();
		// At 2x all eight offsets truncate to zero in drawBatched.
		// One identical black underlay suffices.
		const int passes = Gui::floorAlignToScreenPixel(o) == 0.0f ? 1 : 8;
		for (int i = 0; i < passes; i++)
			font->drawBatched(text, kOut[i][0] * o, kOut[i][1] * o, 0xff000000);
		font->drawBatched(text, 0.0f, 0.0f, color);
		if (ownBatch)
			t.endOverrideAndDraw();
	} else {
		font->draw(text, 0.0f, 0.0f, color);
	}
#else
	if (shadow)
		font->drawShadow(text, 0.0f, 0.0f, color);
	else
		font->draw(text, 0.0f, 0.0f, color);
#endif
	glPopMatrix2();
}
}

class CategoryButton: public ImageButton {
	typedef ImageButton super;
public:
	CategoryButton(int id, const ImageButton* const* selectedPtr, NinePatchLayer* stateNormal, NinePatchLayer* statePressed)
	:	super(id, ""),
		selectedPtr(selectedPtr),
		stateNormal(stateNormal),
		statePressed(statePressed)
	{}

	void renderBg(Minecraft* minecraft, int xm, int ym) {
		//fill(x+1, y+1, x+w-1, y+h-1, 0xff999999);
		
		bool hovered = active && (minecraft->useTouchscreen()?
			(_currentlyDown && xm >= x && ym >= y && xm < x + width && ym < y + height) : false);

		if (hovered || *selectedPtr == this)
			statePressed->draw(Tesselator::instance, (float)x, (float)y);
		else
			stateNormal->draw(Tesselator::instance, (float)x, (float)y);
	}
	bool isSecondImage(bool hovered) { return false; }

private:
	const ImageButton* const* selectedPtr;
	NinePatchLayer* stateNormal;
	NinePatchLayer* statePressed;
};

PaneCraftingScreen::PaneCraftingScreen(int craftingSize)
:	craftingSize(craftingSize),
	_ctrlRecipeIdx(0),
	currentCategory(-1),
	currentItem(NULL),
	pane(NULL),
	btnCraft(1),
	btnClose(2, ""),
	selectedCategoryButton(NULL),
	guiBackground(NULL),
	guiSlotCategory(NULL),
	guiSlotCategorySelected(NULL),
	numCategories(4)
{
	for (int i = 0; i < numCategories; ++i) {
		categoryBitmasks.push_back(1 << i);
		categoryIcons.push_back(i);
	}
}

PaneCraftingScreen::~PaneCraftingScreen() {
	for (unsigned int i = 0; i < _items.size(); ++i)
		delete _items[i];

	for (unsigned int i = 0; i < _categoryButtons.size(); ++i)
		delete _categoryButtons[i];

	clearCategoryItems();

	delete pane;
	delete guiBackground;

	// statics
	delete guiSlotCategory;
	delete guiSlotCategorySelected;
	delete guiPaneFrame;
}

void PaneCraftingScreen::init() {
	ImageDef def;
	def.name = "gui/spritesheet.png";
	def.x = 0;
	def.y = 1;
	def.width = def.height = 18;
	def.setSrc(IntRectangle(60, 0, 18, 18));
	btnClose.setImageDef(def, true);
	btnClose.scaleWhenPressed = false;

	btnCraft.init(minecraft->textures);

	buttons.push_back(&btnCraft);
	buttons.push_back(&btnClose);

	// GUI patches
	NinePatchFactory builder(minecraft->textures, "gui/spritesheet.png");

	guiBackground   = builder.createSymmetrical(IntRectangle(0, 0, 16, 16), 4, 4);
	guiPaneFrame    = builder.createSymmetrical(IntRectangle(0, 20, 8, 8), 1, 2)->setExcluded(1 << 4);
	guiSlotCategory = builder.createSymmetrical(IntRectangle(8, 32, 8, 8), 2, 2);
	guiSlotCategorySelected = builder.createSymmetrical(IntRectangle(0, 32, 8, 8), 2, 2);

	initCategories();
}

void PaneCraftingScreen::initCategories() {
	_categories.resize(numCategories);

	// Category buttons
	for (int i = 0; i < numCategories; ++i) {
		ImageButton* button = new CategoryButton(100 + i, &selectedCategoryButton, guiSlotCategory, guiSlotCategorySelected);
		_categoryButtons.push_back( button );
		buttons.push_back( button );
	}

	const RecipeList& all = Recipes::getInstance()->getRecipes();
	RecipeList filtered;
	filtered.reserve(all.size());

	// Apply size filter
	for (unsigned int i = 0; i < all.size(); ++i) {
		if (craftingSize >= all[i]->getCraftingSize())
			filtered.push_back(all[i]);
	}
	// Filter by subclass impl
	filterRecipes(filtered);

	// Add items from filtered recipes
	for (unsigned int i = 0; i < filtered.size(); ++i)
		addItem(filtered[i]);

#ifndef __3DS__
	recheckRecipes(-1);
#endif
}

void PaneCraftingScreen::setupPositions() {
#ifdef __3DS__
	setupPositions3ds();
	return;
#endif

	// Left  - Categories
	const int buttonHeight = getCategoryButtonSize(height, numCategories);
	for (unsigned c = 0; c < _categoryButtons.size(); ++c) {
		ImageButton* button = _categoryButtons[c];
		button->x = (int)BorderPixels;
		button->y = (int)BorderPixels + c * (1 + buttonHeight);
		button->width = (int)buttonHeight;
		button->height = (int)buttonHeight;

		int icon = categoryIcons[c];
		ImageDef def;
		def.x = 0;
		def.width = def.height = (float)buttonHeight;
		def.name = "gui/spritesheet.png";
		def.setSrc(IntRectangle(32 * (icon/2), 64 + (icon&1) * 32, 32, 32));
		button->setImageDef(def, false);
	}
	const int detailsWidth = getDescriptionPaneWidth(width);
	const int paneGap = 4;

	// Middle - Scrolling pane
	paneRect.x = buttonHeight + 2 * (int)BorderPixels;
	paneRect.y = (int)BorderPixels + 2;
	paneRect.w = Mth::Max(48, width - paneRect.x - detailsWidth - paneGap);
	paneRect.h = height - 2 * (int)BorderPixels - 4;

	// Right  - Description
	const int craftW = Mth::Max(detailsWidth - 2 * (int)BorderPixels - 4, 56);
	const int detailsX = paneRect.x + paneRect.w + paneGap;
	btnCraft.x = detailsX + (detailsWidth - craftW) / 2;
	btnCraft.y = 20;
	btnCraft.setSize((float)craftW, 62);

	btnClose.width = btnClose.height = 19;
	btnClose.x = width - btnClose.width;
	btnClose.y = 0;

	guiPaneFrame->setSize((float)paneRect.w + 2, (float)paneRect.h + 4);
	guiBackground->setSize((float)width, (float)height);
	guiSlotCategory->setSize((float)buttonHeight, (float)buttonHeight);
	guiSlotCategorySelected->setSize((float)buttonHeight, (float)buttonHeight);

	int oldCategory = currentCategory;
	currentCategory = -1;
	const int nextCategory = (pane && oldCategory >= 0) ? oldCategory : 0;
	buttonClicked(_categoryButtons[nextCategory]);
}

void PaneCraftingScreen::tick() {
	if (pane) pane->tick();
}

#ifdef __3DS__
void PaneCraftingScreen::setupPositions3ds() {
	const int margin = 4;
	const int buttonHeight = 23;
	const int gap = 4;

	for (unsigned c = 0; c < _categoryButtons.size(); ++c) {
		ImageButton* button = _categoryButtons[c];
		button->x = margin;
		button->y = kCraftingHeaderH3ds + c * (buttonHeight + 3);
		button->width = buttonHeight;
		button->height = buttonHeight;
	}

	const int detailsWidth = Mth::Max(76, Mth::Min(84, width / 3));
	paneRect.x = margin + buttonHeight + gap;
	paneRect.y = kCraftingHeaderH3ds;
	paneRect.w = Mth::Max(72, width - paneRect.x - detailsWidth - gap - margin);
	paneRect.h = height - paneRect.y - 4;

	const int detailsX = paneRect.x + paneRect.w + gap;
	btnCraft.x = detailsX + 5;
	btnCraft.y = paneRect.y + 8;
	btnCraft.setSize((float)Mth::Max(56, detailsWidth - 10), 48.0f);

	// Close button lives in the title bar, clear of the details panel
	// (which now starts at paneRect.y, below the header).
	btnClose.width = 22;
	btnClose.height = 20;
	btnClose.x = width - btnClose.width - 2;
	btnClose.y = 1;

	int oldCategory = currentCategory;
	currentCategory = -1;
	const int nextCategory = (pane && oldCategory >= 0) ? oldCategory : 0;
	buttonClicked(_categoryButtons[nextCategory]);
}

void PaneCraftingScreen::appendPanel3ds(int x, int y, int w, int h, int fillColor, int borderColor) {
	Tesselator& t = Tesselator::instance;
	const auto rect = [&](int l, int top, int r, int bottom, int color) {
		t.color(color, 255);
		t.vertex(l, bottom, 0);
		t.vertex(r, bottom, 0);
		t.vertex(r, top, 0);
		t.vertex(l, top, 0);
	};
	rect(x, y, x + w, y + h, fillColor);
	rect(x, y, x + w, y + 1, borderColor);
	rect(x, y + h - 1, x + w, y + h, 0xff151315);
	rect(x, y, x + 1, y + h, borderColor);
	rect(x + w - 1, y, x + w, y + h, 0xff151315);
}

void PaneCraftingScreen::renderButtonIcons3ds() {
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	TextureId texId = minecraft->textures->loadAndBindTexture("gui/spritesheet.png");
	const TextureData* data = Textures::isTextureIdValid(texId) ? minecraft->textures->getTemporaryTextureData(texId) : NULL;
	const float us = data ? (1.0f / (float)data->w) : (1.0f / 128.0f);
	const float vs = data ? (1.0f / (float)data->h) : (1.0f / 128.0f);

	Tesselator& t = Tesselator::instance;
	t.begin();
	t.colorABGR(0xffffffff);
	const auto sprite = [&](int x, int y, int w, int h, int sx, int sy, int sw, int sh) {
		t.vertexUV((float)x,     (float)(y + h), blitOffset, (float)sx * us,        (float)(sy + sh) * vs);
		t.vertexUV((float)(x+w), (float)(y + h), blitOffset, (float)(sx + sw) * us, (float)(sy + sh) * vs);
		t.vertexUV((float)(x+w), (float)y,       blitOffset, (float)(sx + sw) * us, (float)sy * vs);
		t.vertexUV((float)x,     (float)y,       blitOffset, (float)sx * us,        (float)sy * vs);
	};
	for (unsigned c = 0; c < _categoryButtons.size(); ++c) {
		ImageButton* button = _categoryButtons[c];

		const int icon = categoryIcons[c];
		const int iconPad = 3;
		sprite(button->x + iconPad, button->y + iconPad,
			button->width - 2 * iconPad, button->height - 2 * iconPad,
			32 * (icon / 2), 64 + (icon & 1) * 32, 32, 32);
	}
	sprite(btnClose.x + (btnClose.width - 18) / 2, btnClose.y + 1, 18, 18, 60, 0, 18, 18);
	t.draw();
	glDisable2(GL_BLEND);
}

void PaneCraftingScreen::renderCategoryBar3ds(int xm, int ym) {
	for (unsigned c = 0; c < _categoryButtons.size(); ++c) {
		ImageButton* button = _categoryButtons[c];
		const bool selected = selectedCategoryButton == button;
		const bool hovered = button->active && button->isInside(xm, ym);
		const int fillColor = selected ? 0xff59645d : (hovered ? 0xff4a4447 : 0xff2d292c);
		const int borderColor = selected ? 0xff93c47d : 0xff72676b;

		appendPanel3ds(button->x, button->y, button->width, button->height, fillColor, borderColor);
	}
}

void PaneCraftingScreen::renderDetails3ds(float a) {
	(void)a;

	const int detailsX = paneRect.x + paneRect.w + 4;
	const int detailsW = width - detailsX - 4;
	if (!currentItem)
		return;

	const float slotWidth = (float)btnCraft.width / 2.0f;
	const float slotHeight = (float)btnCraft.height / 2.0f;
	const float slotBx = (float)btnCraft.x + slotWidth / 2.0f - 8.0f;
	const float slotBy = (float)btnCraft.y + slotHeight / 2.0f - 9.0f;

	ItemInstance reqItem;
	for (unsigned int i = 0; i < currentItem->neededItems.size(); ++i) {
		const float xx = slotBx + slotWidth * (float)(i % 2);
		const float yy = slotBy + slotHeight * (float)(i / 2);
		CItem::ReqItem& req = currentItem->neededItems[i];
		reqItem = req.item;
		if (reqItem.getAuxValue() == -1) reqItem.setAuxValue(0);

		fill(xx - 2.0f, yy - 2.0f, xx + 18.0f, yy + 18.0f, 0xff1f1c1e);
		glEnable2(GL_BLEND);
		glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		ItemRenderer::renderGuiItem(NULL, minecraft->textures, &reqItem, xx, yy, 16, 16, true);
		glDisable2(GL_BLEND);
	}

	char buf[16];
	// 1.0 = 1 texel per physical pixel (Font already maps 1/GuiScale).
	const float scale = 1.0f;
	const int inactive3ds = 0xff9a9093;
	// Font glyphs (incl. the shadow pass) need blend explicitly: fill()
	// above leaves blend off, and inherited state cannot be trusted.
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	for (unsigned int i = 0; i < currentItem->neededItems.size(); ++i) {
		const float xx = Gui::floorAlignToScreenPixel(slotBx + slotWidth * (float)(i % 2) + 3.0f);
		const float yy = Gui::floorAlignToScreenPixel(slotBy + slotHeight * (float)(i / 2) + 15.0f);
		CItem::ReqItem& req = currentItem->neededItems[i];

		int bufIndex = 0;
		bufIndex += Gui::itemCountItoa(&buf[bufIndex], req.has);
		strcpy(&buf[bufIndex], "/"); bufIndex += 1;
		bufIndex += Gui::itemCountItoa(&buf[bufIndex], req.item.count);
		buf[bufIndex] = 0;

		if (req.enough())
			drawScaledFont(minecraft->font, buf, xx, yy, scale, rgbActive, true);
		else {
			drawScaledFont(minecraft->font, buf, xx, yy, scale, inactive3ds, true);
		}
	}

	// Клипуем по нижней грани правой панели — без этого длинное описание
	// (например, у Snow «A compact way to store snowballs») вылезает
	// за рамку панели вниз.
	const float descTop    = (float)(btnCraft.y + btnCraft.height + 8);
	const float descBottom = (float)(paneRect.y + paneRect.h - 2);
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	minecraft->font->drawWordWrapClipped(currentItemDesc,
		(float)detailsX + 4.0f,
		descTop,
		(float)detailsW - 8.0f,
		descBottom,
		rgbActive);
}

void PaneCraftingScreen::render3ds(int xm, int ym, float a) {
	(void)a;

	const bool blendWas = glIsEnabled(GL_BLEND);
	const bool alphaWas = glIsEnabled(GL_ALPHA_TEST);
	const bool texWas = glIsEnabled(GL_TEXTURE_2D);
	const TextureId previous = minecraft->textures->boundTextureId();
	glEnable2(GL_ALPHA_TEST);
	glColor4f2(1, 1, 1, 1);

	// Submit the background and opaque panels in painter order.
	glDisable2(GL_BLEND);
	glDisable2(GL_TEXTURE_2D);
	Tesselator& t = Tesselator::instance;
	t.begin();
	const auto band = [&](int top, int bottom, int color) {
		t.color(color, 255);
		t.vertex(0, bottom, 0);
		t.vertex(width, bottom, 0);
		t.vertex(width, top, 0);
		t.vertex(0, top, 0);
	};
	band(0, kCraftingHeaderH3ds - 1, 0xff2d292c);
	band(kCraftingHeaderH3ds - 1, kCraftingHeaderH3ds, 0xff151315);
	band(kCraftingHeaderH3ds, height, 0xff171416);
	renderCategoryBar3ds(xm, ym);

	appendPanel3ds(paneRect.x - 1, paneRect.y - 1, paneRect.w + 2, paneRect.h + 2, 0xff201d1f, 0xff72676b);
	const int detailsX = paneRect.x + paneRect.w + 4;
	const int detailsW = width - detailsX - 4;
	// Same outer rect as the list panel (paneRect inset by 1px) so the two
	// panels share top/bottom edges instead of ending unevenly.
	appendPanel3ds(detailsX - 1, paneRect.y - 1, detailsW + 2, paneRect.h + 2, 0xff2a2729, 0xff72676b);

	if (currentItem) {
		const bool craftable = currentItem->canCraft();
		appendPanel3ds(btnCraft.x, btnCraft.y, btnCraft.width, btnCraft.height,
			craftable ? 0xff40543b : 0xff353033,
			craftable ? 0xff93c47d : 0xff75676c);
	}
	const bool closeHover = btnClose.isInside(xm, ym);
	appendPanel3ds(btnClose.x, btnClose.y, btnClose.width, btnClose.height,
		closeHover ? 0xff72504f : 0xff3d3638, closeHover ? 0xffd08a83 : 0xff8c7e82);
	t.draw();
	glEnable2(GL_TEXTURE_2D);
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	{
		// 2x texels (16 physical px tall), vertically centred in the 20px bar.
		const float titleH = 16.0f / Gui::GuiScale;
		const float titleY = Gui::floorAlignToScreenPixel(
			((float)kCraftingHeaderH3ds - titleH) * 0.5f);
		drawScaledFont(minecraft->font, "Crafting",
			Gui::floorAlignToScreenPixel(6.0f), titleY, 2.0f, rgbActive, true);
	}

	renderButtonIcons3ds();
	if (pane)
		pane->render(xm, ym, a);

	glDisable2(GL_BLEND);
	glEnable2(GL_TEXTURE_2D);
	renderDetails3ds(a);

	if (previous != Textures::InvalidId) minecraft->textures->bind(previous);
	glColor4f2(1, 1, 1, 1);
	if (!texWas) glDisable2(GL_TEXTURE_2D);
	if (!alphaWas) glDisable2(GL_ALPHA_TEST);
	if (blendWas) glEnable2(GL_BLEND); else glDisable2(GL_BLEND);
}
#endif

void PaneCraftingScreen::render(int xm, int ym, float a) {
#ifdef __3DS__
	render3ds(xm, ym, a);
	return;
#endif

	const int N = 5;
	static StopwatchNLast r(N);
	//renderBackground();
	Tesselator& t = Tesselator::instance;
	guiBackground->draw(t, 0, 0);
	glEnable2(GL_ALPHA_TEST);

	// Buttons (Left side + crafting)
	super::render(xm, ym, a);

	// Mid
	r.start();
	// Blit frame
	guiPaneFrame->draw(t, (float)paneRect.x - 1, (float)paneRect.y - 2);
	if (pane) pane->render(xm, ym, a);
	r.stop();
	//r.printEvery(N, "test");

	const float slotWidth = (float)btnCraft.width / 2.0f;
	const float slotHeight = (float)btnCraft.height / 2.0f;
	const float slotBx = (float)btnCraft.x + slotWidth/2 - 8;
	const float slotBy = (float)btnCraft.y + slotHeight/2 - 9;

	ItemInstance reqItem;
	// Right side
	if (currentItem) {
		t.beginOverride();
		for (unsigned int i = 0; i < currentItem->neededItems.size(); ++i) {
			const float xx = slotBx + slotWidth  * (float)(i % 2);
			const float yy = slotBy + slotHeight * (float)(i / 2);
			CItem::ReqItem& req = currentItem->neededItems[i];
			reqItem = req.item;
			if (reqItem.getAuxValue() == -1) reqItem.setAuxValue(0);
			ItemRenderer::renderGuiItem(NULL, minecraft->textures, &reqItem, xx, yy, 16, 16, true);
		}
		t.endOverrideAndDraw();

		char buf[16];
		const float scale = 2.0f / 3.0f;
		for (unsigned int i = 0; i < currentItem->neededItems.size(); ++i) {
			const float xx = Gui::floorAlignToScreenPixel(slotBx + slotWidth  * (float)(i % 2) + 3.0f);
			const float yy = Gui::floorAlignToScreenPixel(slotBy + slotHeight * (float)(i / 2) + 15.0f);
			CItem::ReqItem& req = currentItem->neededItems[i];

			int bufIndex = 0;
			bufIndex += Gui::itemCountItoa(&buf[bufIndex], req.has);
			strcpy(&buf[bufIndex], "/"); bufIndex += 1;
			bufIndex += Gui::itemCountItoa(&buf[bufIndex], req.item.count);

			buf[bufIndex] = 0;
			if (req.enough())
				drawScaledFont(minecraft->font, buf, xx, yy, scale, rgbActive, true);
			else {
				drawScaledFont(minecraft->font, buf, xx + 1.0f, yy + 1.0f, scale, rgbInactiveShadow, false);
				drawScaledFont(minecraft->font, buf, xx, yy, scale, rgbInactive, false);
			}
		}

		//minecraft->font->drawWordWrap(currentItemDesc, rightBx + 2, (float)btnCraft.y + btnCraft.h + 6, descFrameWidth-4, rgbActive);
		minecraft->font->drawWordWrap(currentItemDesc, (float)btnCraft.x, (float)(btnCraft.y + btnCraft.height + 6), (float)btnCraft.width, rgbActive);
	}
	//glDisable2(GL_ALPHA_TEST);
}

void PaneCraftingScreen::buttonClicked(Button* button) {
	if (button == &btnCraft)
		craftSelectedItem();

	if (button == &btnClose)
		minecraft->setScreen(NULL);

	// Did we click a category?
	if (button->id >= 100 && button->id < 200) {
		int categoryId = button->id - 100;
		ItemList& cat = _categories[categoryId];
#ifdef __3DS__
		// Hidden categories only need fresh counts when selected.
		if (categoryId != currentCategory) recheckRecipes(categoryId);
#endif
		if (!cat.empty()) {
			onItemSelected(categoryId, cat[0]);
			pane->setSelected(0, true);
		}
		currentCategory = categoryId;
		selectedCategoryButton = (CategoryButton*)button;
	}
}

// --- Controller navigation -------------------------------------------------
// L/R (and LEFT/RIGHT) change category; UP/DOWN move in the recipe list
// (selection synced through the same ItemPane::onSelect tap path); A crafts
// the focused recipe; B closes.
bool PaneCraftingScreen::onMenuAction(MenuAction action)
{
	const int catCount = (int)_categoryButtons.size();
	if (catCount <= 0)
		return false;
	if (currentCategory < 0 || currentCategory >= catCount)
		currentCategory = 0;
	const int itemCount = currentCategory < (int)_categories.size()
		? (int)_categories[currentCategory].size() : 0;
	if (itemCount > 0)
		_ctrlRecipeIdx = Mth::clamp(_ctrlRecipeIdx, 0, itemCount - 1);
	else
		_ctrlRecipeIdx = 0;

	switch (action) {
	case MA_PREV_TAB:
	case MA_NEXT_TAB:
	case MA_LEFT:
	case MA_RIGHT: {
		const int dir = (action == MA_NEXT_TAB || action == MA_RIGHT) ? 1 : -1;
		int next = (currentCategory + dir) % catCount;
		if (next < 0) next += catCount;
		buttonClicked(_categoryButtons[next]);
		_ctrlRecipeIdx = 0;
		return true;
	}
	case MA_UP:
		if (_ctrlRecipeIdx > 0) _ctrlRecipeIdx--;
		break;
	case MA_DOWN:
		if (_ctrlRecipeIdx < itemCount - 1) _ctrlRecipeIdx++;
		break;
	case MA_ACCEPT:
		if (itemCount <= 0 || !pane)
			return false;
		pane->onSelect(_ctrlRecipeIdx, true); // sync details like a tap
		craftSelectedItem();
		return true;
	case MA_BACK:
		return activateMenuButton(&btnClose);
	default:
		return false;
	}
	if (pane && itemCount > 0) {
		pane->onSelect(_ctrlRecipeIdx, true);
		pane->ensureItemVisible(_ctrlRecipeIdx);
	}
	return true;
}

bool PaneCraftingScreen::getMenuFocusRect(int& x, int& y, int& w, int& h)
{
	if (!pane || currentCategory < 0 || currentCategory >= (int)_categories.size())
		return false;
	if (_ctrlRecipeIdx < 0 || _ctrlRecipeIdx >= (int)_categories[currentCategory].size())
		return false;
	ScrollingPane::GridItem gi;
	if (!pane->getGridItemFor_slow(_ctrlRecipeIdx, gi))
		return false;
	x = (int)gi.xf;
	y = (int)gi.yf;
	w = pane->getItemBoxWidth();
	h = pane->getItemBoxHeight();
	return w > 0 && h > 0;
}

static void randomlyFillItemPack(ItemPack* ip, int numItems) {
	int added = 0;
	ItemInstance item(0, 1, 0);
	while (added < numItems) {
		int t = Mth::random(512);
		if (!Item::items[t]) continue;

		item.id = t;
		int id = ItemPack::getIdForItemInstance(&item);
		int count = Mth::random(10);
		for (int i = 0; i < count; ++i)
			ip->add(id);
		++added;
	}
}

static bool sortCanCraftPredicate(const CItem* a, const CItem* b) {
	//if (a->maxBuildCount == 0 && b->maxBuildCount > 0) return false;
	//if (b->maxBuildCount == 0 && a->maxBuildCount > 0) return true;
	return a->sortText < b->sortText;
}

void PaneCraftingScreen::recheckRecipes(int category) {
	ItemPack ip;

	if (minecraft->player && minecraft->player->inventory) {
		Inventory* inv = (minecraft->player)->inventory;

		for (int i = Inventory::MAX_SELECTION_SIZE; i < inv->getContainerSize(); ++i) {
			if (ItemInstance* item = inv->getItem(i))
				ip.add(ItemPack::getIdForItemInstance(item), item->count);
		}
	} else {
		randomlyFillItemPack(&ip, 50);
	}

	ip.print();

	Stopwatch w;
	w.start();

	ItemList& visible = category < 0 ? _items : _categories[category];
	for (unsigned int i = 0; i < visible.size(); ++i) {
		CItem* item = visible[i];
		item->neededItems.clear();
		item->setCanCraft(true);

		Recipe* recipe = item->recipe;
		item->inventoryCount = ip.getCount(ItemPack::getIdForItemInstance(&item->item));
		//item->maxBuildCount = recipe->getMaxCraftCount(ip);
		// Override the canCraft thing, since I'm too lazy
		// to fix the above (commented out) function
		std::vector<ItemInstance> items = recipe->getItemPack().getItemInstances();
		for (unsigned int j = 0; j < items.size(); ++j) {
			ItemInstance& jtem = items[j];
			int has = 0;
			if (!Recipe::isAnyAuxValue(&jtem) && (jtem.getAuxValue() == Recipe::ANY_AUX_VALUE)) {
				// If the aux value on the item matters, but the recipe says it doesn't,
				// use this override (by fetching all items with aux-ids 0-15)
				ItemInstance aux(jtem);
				for (int i = 0; i < 16; ++i) {
					aux.setAuxValue(i);
					has += ip.getCount(ItemPack::getIdForItemInstance(&aux));
				}
			} else {
				// Else just use the normal aux-value rules
				has = ip.getCount(ItemPack::getIdForItemInstance(&jtem));
			}
			CItem::ReqItem req(jtem, has);
			item->neededItems.push_back(req);
			item->setCanCraft(item->canCraft() && req.enough());
		}
	}
	w.stop();
	w.printEvery(1, "> craft ");

	if (category >= 0) {
		std::stable_sort(visible.begin(), visible.end(), sortCanCraftPredicate);
		return;
	}
	for (unsigned int c = 0; c < _categories.size(); ++c)
		std::stable_sort(_categories[c].begin(), _categories[c].end(), sortCanCraftPredicate);
}

void PaneCraftingScreen::addItem( Recipe* recipe )
{
	ItemInstance instance = recipe->getResultItem();
	Item* item = instance.getItem();
	CItem* ci = new CItem(instance, recipe, instance.getName());//item->getDescriptionId());
	if (item->id == Tile::cloth->id)
		ci->sortText = "Wool " + ci->text;
	if (item->id == Item::dye_powder->id)
		ci->sortText = "ZDye " + ci->text;
	_items.push_back(ci);

	if (item->category < 0)
		return;

	for (int i = 0; i < (int)categoryBitmasks.size(); ++i) {
		int bitmask = categoryBitmasks[i];
		if ((bitmask & item->category) != 0)
			_categories[i].push_back( ci );
	}
}

void PaneCraftingScreen::onItemSelected(const ItemPane* forPane, int itemIndexInCurrentCategory) {
	if (currentCategory >= (int)_categories.size()) return;
	if (itemIndexInCurrentCategory >= (int)_categories[currentCategory].size()) return;
	onItemSelected(currentCategory, _categories[currentCategory][itemIndexInCurrentCategory]);
}

void PaneCraftingScreen::onItemSelected(int buttonIndex, CItem* item) {
	currentItem = item;
	currentItemDesc = I18n::getDescriptionString(currentItem->item);

	if (buttonIndex != currentCategory) {
		// Clear item buttons for this category
		clearCategoryItems();

		// Setup new buttons for the items in this category
		const int NumCategoryItems = _categories[buttonIndex].size();

		if (pane) delete pane;
		pane = new ItemPane(this, minecraft->textures, paneRect, NumCategoryItems, height, minecraft->height);
		pane->f = minecraft->font;

		currentCategory = buttonIndex;
	}
}

void PaneCraftingScreen::clearCategoryItems()
{
	for (unsigned int i = 0; i < currentCategoryButtons.size(); ++i) {
		delete currentCategoryButtons[i];
	}
	currentCategoryButtons.clear();
}

void PaneCraftingScreen::keyPressed( int eventKey )
{
	if (eventKey == Keyboard::KEY_ESCAPE) {
		minecraft->setScreen(NULL);
		//minecraft->grabMouse();
	} else {
		super::keyPressed(eventKey);
	}
}

void PaneCraftingScreen::craftSelectedItem()
{
	if (!currentItem)
		return;
    if (!currentItem->canCraft())
        return;

	ItemInstance resultItem = currentItem->item;

	if (minecraft->player) {
		// Remove all items required for the recipe and ...
		for (unsigned int i = 0; i < currentItem->neededItems.size(); ++i) {
			CItem::ReqItem& req = currentItem->neededItems[i];

            // If the recipe allows any aux-value as ingredients, first deplete
            // aux == 0 from inventory. Since I'm not sure if this always is
            // correct, let's only do it for ingredient sandstone for now.
            ItemInstance toRemove = req.item;

            if (Tile::sandStone->id == req.item.id
             && Recipe::ANY_AUX_VALUE == req.item.getAuxValue()) {
                 toRemove.setAuxValue(0);
                 toRemove.count = minecraft->player->inventory->removeResource(toRemove, true);
                 toRemove.setAuxValue(Recipe::ANY_AUX_VALUE);
            }

            if (toRemove.count > 0) {
                minecraft->player->inventory->removeResource(toRemove);
            }
		}
		// ... add the new one! (in this order, to fill empty slots better)
		// if it doesn't fit, throw it on the ground!
		if (!minecraft->player->inventory->add(&resultItem)) {
			minecraft->player->drop(new ItemInstance(resultItem), false);
		}

#ifdef __3DS__
		recheckRecipes(currentCategory);
#else
		recheckRecipes(-1);
#endif
	}
}

bool PaneCraftingScreen::renderGameBehind()
{
	return false;
}

bool PaneCraftingScreen::closeOnPlayerHurt() {
    return true;
}

void PaneCraftingScreen::filterRecipes(RecipeList& recipes) {
	for (int i = recipes.size() - 1; i >= 0; --i) {
		if (!filterRecipe(*recipes[i]))
			recipes.erase(recipes.begin() + i);
	}
}

const std::vector<CItem*>& PaneCraftingScreen::getItems(const ItemPane* forPane)
{
	return _categories[currentCategory];
}

void PaneCraftingScreen::setSingleCategoryAndIcon(int categoryBitmask, int categoryIcon) {
	assert(!minecraft && "setSingleCategoryAndIcon needs to be called from subclass constructor!\n");

	numCategories = 1;

	categoryIcons.clear();
	categoryIcons.push_back(categoryIcon);

	categoryBitmasks.clear();
	categoryBitmasks.push_back(categoryBitmask);
}

//
// Craft button
//
CraftButton::CraftButton( int id)
:	super(id, ""),
	bg(NULL),
	bgSelected(NULL),
	numItems(0)
{
}

CraftButton::~CraftButton()
{
	delete bg;
	delete bgSelected;
}

void CraftButton::setSize(float w, float h ) {
	this->width = (int)w;
	this->height = (int)h;

	if (bg && bgSelected) {
		bg->setSize(w, h);
		bgSelected->setSize(w, h);
	}
}

void CraftButton::init( Textures* textures)
{
	NinePatchFactory builder(textures, "gui/spritesheet.png");
	bg = builder.createSymmetrical(IntRectangle(112, 0, 8, 67), 2, 2);
	bgSelected = builder.createSymmetrical(IntRectangle(120, 0, 8, 67), 2, 2);
}

IntRectangle CraftButton::getItemPos( int i )
{
	return IntRectangle();
}

void CraftButton::renderBg(Minecraft* minecraft, int xm, int ym) {
	if (!bg || !bgSelected)
		return;
	//fill(x+1, y+1, x+w-1, y+h-1, 0xff999999);

	bool hovered = active && (minecraft->useTouchscreen()?
		(_currentlyDown && xm >= x && ym >= y && xm < x + width && ym < y + height) : false);

	if (hovered || selected)
		bgSelected->draw(Tesselator::instance, (float)x, (float)y);
	else
		bg->draw(Tesselator::instance, (float)x, (float)y);
}
