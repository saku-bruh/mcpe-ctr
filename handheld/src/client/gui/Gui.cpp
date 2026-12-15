#include "Gui.h"
#include "Font.h"
#include "screens/IngameBlockSelectionScreen.h"
#include "../Minecraft.h"
#include "../player/LocalPlayer.h"
#include "../renderer/Tesselator.h"
#include "../renderer/TileRenderer.h"
#include "../renderer/LevelRenderer.h"
#include "../renderer/GameRenderer.h"
#include "../renderer/entity/ItemRenderer.h"
#include "../player/input/IInputHolder.h"
#include "../gamemode/GameMode.h"
#include "../gamemode/CreativeMode.h"
#include "../renderer/Textures.h"
#include "../../AppConstants.h"
#include "../../world/entity/player/Inventory.h"
#include "../../world/level/material/Material.h"
#include "../../world/item/Item.h"
#include "../../world/item/ItemInstance.h"
#include "../../platform/input/Mouse.h"
#include "../../platform/input/Multitouch.h"
#include "../../world/level/Level.h"
#include "../../world/level/chunk/LevelChunk.h"
#include "../../world/level/tile/Tile.h"
#include "../../util/Mth.h"
#include "../../world/PosTranslator.h"
#include <climits>
#include <cstdio>
#include "../../platform/time.h"

#ifdef __3DS__
#include "../../util/CheckNew3DS.h"
#include "../../util/CtrFrameTiming.h"
#include <3ds.h>
#endif

float Gui::InvGuiScale = 1.0f / 3.0f;
float Gui::GuiScale = 1.0f / Gui::InvGuiScale;
float Gui::ScissorScaleX = Gui::GuiScale;
float Gui::ScissorScaleY = Gui::GuiScale;
const float Gui::DropTicks = 40.0f;

//#include <android/log.h>

Gui::Gui(Minecraft* minecraft)
:	minecraft(minecraft),
	tickCount(0),
	progress(0),
	overlayMessageTime(0),
	animateOverlayMessageColor(false),
	tbr(1),
	_inventoryNeedsUpdate(true),
	_flashSlotId(-1),
	_flashSlotStartTime(-1),
	_slotFont(NULL),
	_numSlots(4),
	_currentDropTicks(-1),
	_currentDropSlot(-1),
	MAX_MESSAGE_WIDTH(240),
	itemNameOverlayTime(2)
#ifdef __3DS__
	, _bottomScreenLayout(false),
	_minimapTexture(0),
	_minimapChunkX(INT_MAX),
	_minimapChunkZ(INT_MAX),
	_minimapReady(false),
	_minimapBuildRow(0),
	_minimapBuildX(0),
	_minimapBuildZ(0),
	_minimapBuilding(false)
#endif
{
	glGenBuffers2(1, &_inventoryRc.vboId);
	glGenBuffers2(1, &rcFeedbackInner.vboId);
	glGenBuffers2(1, &rcFeedbackOuter.vboId);
	//Gui::InvGuiScale = 1.0f / (int) (3 * Minecraft::width / 854);
}

Gui::~Gui()
{
#ifdef __3DS__
	if (_minimapTexture) {
		GLuint tex = (GLuint)_minimapTexture;
		glDeleteTextures(1, &tex);
		_minimapTexture = 0;
	}
#endif
	if (_slotFont)
		delete _slotFont;
	glDeleteBuffers(1, &_inventoryRc.vboId);
}

void Gui::render(float a, bool mouseFree, int xMouse, int yMouse) {
	(void)mouseFree;
	(void)xMouse;
	(void)yMouse;

	renderInGameHud(a, true, true);
}

int Gui::getGuiWidth() const {
#ifdef __3DS__
	return _bottomScreenLayout ? getBottomGuiWidth() : (int)(minecraft->width * InvGuiScale);
#else
	return (int)(minecraft->width * InvGuiScale);
#endif
}

int Gui::getGuiHeight() const {
#ifdef __3DS__
	return _bottomScreenLayout ? getBottomGuiHeight() : (int)(minecraft->height * InvGuiScale);
#else
	return (int)(minecraft->height * InvGuiScale);
#endif
}

#ifdef __3DS__
int Gui::getBottomGuiWidth() const {
	return (int)(320 * InvGuiScale);
}

int Gui::getBottomGuiHeight() const {
	return (int)(240 * InvGuiScale);
}

void Gui::setBottomScreenLayout(bool enabled) {
	_bottomScreenLayout = enabled;
}

void Gui::renderTopHud(float a) {
	renderInGameHud(a, true, false);
#ifdef __3DS__
	// FPS / per-stage frame-time overlay. CtrFrameTiming has always collected
	// these numbers but nothing ever displayed them; draw them (batched, one
	// Tesselator upload) only while the debug flag is on.
	if (minecraft->options.renderDebug && minecraft->font) {
		char buf[640];
		int off = 0;
		off += snprintf(buf + off, sizeof(buf) - (size_t)off, "FPS %d  %.2fms\n",
				CtrFrameTiming::fps, (double)CtrFrameTiming::totalMs);
		for (int i = 0; i < CtrFrameTiming::STAGE_COUNT && off < (int)sizeof(buf) - 32; i++) {
			if (CtrFrameTiming::lastMs[i] > 0.05f)
				off += snprintf(buf + off, sizeof(buf) - (size_t)off, "%s %.2f\n",
						CtrFrameTiming::names[i], (double)CtrFrameTiming::lastMs[i]);
		}
		if (off > 0) {
			Tesselator& t = Tesselator::instance;
			minecraft->textures->loadAndBindTexture(minecraft->font->getFontName());
			t.beginOverride();
			minecraft->font->drawShadowBatched(buf, 2.0f, 2.0f, 0xffffff);
			t.endOverrideAndDraw();
		}
	}
#endif
#ifdef MCPE_TEST_FONT_GRID
	// TEST ONLY: fractional-offset glyph grid + framebuffer dump for
	// host-side texel-exact comparison (see Font::drawTestGrid).
	if (minecraft->font && minecraft->player) {
		static const float offs[][2] = {{0,0},{0.5f,0},{0,0.5f},{0.5f,0.5f},{0.25f,0.25f},{0.75f,0.75f}};
		const float inv = InvGuiScale;
		float yDev = 4.0f;
		for (unsigned oi = 0; oi < sizeof(offs)/sizeof(offs[0]); oi++) {
			for (int part = 0; part < 2; part++) {
				const int first = part ? 79 : 32, last = part ? 126 : 78;
				minecraft->font->drawTestGrid((4.0f + offs[oi][0]) * inv,
					(yDev + offs[oi][1]) * inv, first, last, 400.0f, 10.0f);
				yDev += 10.0f;
			}
			yDev += 2.0f;
		}
#ifdef MCPE_DEBUG_LOGS
		static unsigned char* s_buf = new unsigned char[400 * 240 * 4];
		glReadPixels(0, 0, 400, 240, GL_RGBA, GL_UNSIGNED_BYTE, s_buf);
		FILE* f = fopen("sdmc:/3ds/minecraftpe/fontgrid_top.raw", "wb");
		if (f) { fwrite(s_buf, 1, 400 * 240 * 4, f); fclose(f); }
#endif
	}
#endif
}

void Gui::renderBottomHotbar(float a) {
	renderInGameHud(a, false, true);
#ifdef MCPE_TEST_FONT_GRID
	// TEST ONLY: bottom-screen twin of the top grid (GuiScale 1.5 GUI
	// over 320x240 device px; font-local units still map 1:1 to px).
	if (minecraft->font && minecraft->player) {
		static const float offs[][2] = {{0,0},{0.5f,0},{0,0.5f},{0.5f,0.5f},{0.25f,0.25f},{0.75f,0.75f}};
		const float inv = InvGuiScale;
		float yDev = 4.0f;
		for (unsigned oi = 0; oi < sizeof(offs)/sizeof(offs[0]); oi++) {
			for (int part = 0; part < 2; part++) {
				const int first = part ? 79 : 32, last = part ? 126 : 78;
				minecraft->font->drawTestGrid((4.0f + offs[oi][0]) * inv,
					(yDev + offs[oi][1]) * inv, first, last, 320.0f, 10.0f);
				yDev += 10.0f;
			}
			yDev += 2.0f;
		}
#ifdef MCPE_DEBUG_LOGS
		static unsigned char* s_buf = new unsigned char[320 * 240 * 4];
		glReadPixels(0, 0, 320, 240, GL_RGBA, GL_UNSIGNED_BYTE, s_buf);
		FILE* f = fopen("sdmc:/3ds/minecraftpe/fontgrid_bot.raw", "wb");
		if (f) { fwrite(s_buf, 1, 320 * 240 * 4, f); fclose(f); }
#endif
	}
#endif
}

// Земляной фон под хотбар на нижнем экране, как в меню.
// Тайлится gui/background.png; цвет приглушённый, чтобы предметы хотбара
// читались сверху.
void Gui::renderBottomDirt(float a) {
	(void)a;

	const int screenWidth  = getGuiWidth();
	const int screenHeight = getGuiHeight();

	glDisable2(GL_FOG);
	glDisable2(GL_ALPHA_TEST);
	glDisable2(GL_BLEND);
	glColor4f2(1, 1, 1, 1);
	minecraft->textures->loadAndBindTexture("gui/background.png");

	Tesselator& t = Tesselator::instance;
	const float s = 32.0f;
	// Z=-200: глубже хотбара (blitOffset=-90) и тач-инпута, чтобы они
	// отрисовывались поверх. Без этого землянка перекрывает слоты.
	const float bgZ = -200.0f;
	t.begin();
	t.color(0x606060);
	t.vertexUV(0.0f,                 (float)screenHeight, bgZ, 0.0f,                 (float)screenHeight / s);
	t.vertexUV((float)screenWidth,   (float)screenHeight, bgZ, (float)screenWidth/s, (float)screenHeight / s);
	t.vertexUV((float)screenWidth,   0.0f,                bgZ, (float)screenWidth/s, 0.0f);
	t.vertexUV(0.0f,                 0.0f,                bgZ, 0.0f,                 0.0f);
	t.draw();

	glEnable2(GL_ALPHA_TEST);
	glEnable2(GL_BLEND);
}

// Хотбар на верхнем экране — вызывается когда нижний экран занят
// инвентарём/крафтом/креатив-меню.
//
// Внутри renderToolBar() прибиты гвоздями getSlotPos()/getHotbarYSlot(),
// которые на 3DS всегда дают y=3 (верх нижнего экрана). Если вызвать
// renderToolBar(ySlot=58, ...) — слот-фреймы окажутся на y=3 (старая
// позиция), а предметы — на y=58 (новая). Получается раздвоение, что и
// видно в Креатив-меню: пустые рамки сверху, иконки снизу.
//
// Решение — не править renderToolBar, а просто сдвинуть всю
// model-view матрицу на нужный delta. Тогда фреймы, селект, предметы,
// счётчики едут вниз одним блоком.
void Gui::renderHotbarOnTop(float a) {
	if (!minecraft->level || !minecraft->player)
		return;

	const int screenWidth  = getGuiWidth();
	const int screenHeight = getGuiHeight();

	const int defaultYSlot = getHotbarYSlot(screenHeight);   // 6 на 3DS
	const int wantYSlot    = screenHeight - 22;              // y нижней кромки
	const float dy         = (float)(wantYSlot - defaultYSlot);

	// Bar at ~60% alpha while a menu is open (blend enabled here and
	// restored after; renderToolBar passes the alpha as vertex colour for
	// the bar blits only -- items, counts and selection stay opaque).
	const bool blendWas = glIsEnabled(GL_BLEND) != 0;
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	glPushMatrix();
	glTranslatef2(0.0f, dy, 0.0f);
	renderToolBar(a, defaultYSlot, screenWidth, 0.6f);
	glPopMatrix();

	if (!blendWas) glDisable2(GL_BLEND);
}

// Простой палеточный mapping tile-id → RGB-цвет для мини-карты. Если тайла
// нет в таблице, спрашиваем у Tile::getColor (medium-cost). Воздух = 0.
// Возвращает ARGB (alpha=ff в верхних битах для непрозрачности).
static unsigned int minimap_color_for_tile(int tileId, Level* level, int x, int y, int z) {
	if (tileId <= 0) return 0;
	switch (tileId) {
		case 1:  return 0xff7f7f7f; // stone
		case 2:  return 0xff5db050; // grass
		case 3:  return 0xff8b6038; // dirt
		case 4:  return 0xff606060; // cobblestone
		case 5:  return 0xffb88f4f; // planks
		case 7:  return 0xff202020; // bedrock
		case 8: case 9:   return 0xff3060c0; // water
		case 10: case 11: return 0xffe05010; // lava
		case 12: return 0xffded3a3; // sand
		case 13: return 0xff8a8378; // gravel
		case 14: return 0xff9d8060; // gold ore
		case 15: return 0xff806d5f; // iron ore
		case 16: return 0xff333333; // coal ore
		case 17: return 0xff6b4f2e; // log
		case 18: return 0xff406030; // leaves
		case 20: return 0xffc0d8e0; // glass
		case 24: return 0xffd9d294; // sandstone
		case 31: return 0xff63a14a; // tallgrass
		case 35: return 0xffe0e0e0; // wool
		case 38: case 37: return 0xffe04050; // flower red / yellow
		case 41: return 0xffe9d24c; // gold block
		case 42: return 0xffdddddd; // iron block
		case 49: return 0xff1a0d30; // obsidian
		case 56: return 0xff7ad6dc; // diamond ore
		case 78: return 0xffffffff; // snow layer (top snow)
		case 79: return 0xffa0c0e0; // ice
		case 80: return 0xffeeeeff; // snow
		case 82: return 0xff9099a9; // clay
		default: {
			Tile* tile = Tile::tiles[tileId];
			if (!tile) return 0;
			int c = tile->getColor(level, x, y, z);
			return (unsigned int)(c | 0xff000000);
		}
	}
}

static int minimap_floor_chunk(int block) {
	return block >= 0 ? block / 16 : (block - 15) / 16;
}

static unsigned int minimap_argb_to_abgr(unsigned int argb) {
	return (argb & 0xff00ff00)
		| ((argb & 0x00ff0000) >> 16)
		| ((argb & 0x000000ff) << 16);
}

void Gui::buildWorldMinimap() {
	if (!minecraft->level || !minecraft->player) {
		_minimapReady = false;
		_minimapBuilding = false;
		return;
	}

	// Striped rebuild: 16 of 64 rows per call (one call per frame while the
	// view is outside the current texture). Rows are filled into the CPU
	// buffer only; the texture is uploaded ONCE when the build completes
	// and the origin switches in the same frame. (Uploading each stripe
	// into the visible texture while the old origin was still in use
	// made the map rows jump up/down until the last stripe landed.)
	if (!_minimapBuilding) {
		_minimapBuildX = Mth::floor(minecraft->player->x) - (kMinimapTextureSize / 2);
		_minimapBuildZ = Mth::floor(minecraft->player->z) - (kMinimapTextureSize / 2);
		_minimapBuildRow = 0;
		_minimapBuilding = true;

		if (!_minimapTexture) {
			for (int i = 0; i < kMinimapTextureSize * kMinimapTextureSize; i++)
				_minimapPixels[i] = 0xff181820;
			GLuint tex = 0;
			glGenTextures(1, &tex);
			_minimapTexture = tex;
			glBindTexture2(GL_TEXTURE_2D, tex);
			glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
			glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
			glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
			glTexParameteri2(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
			glTexImage2D2(GL_TEXTURE_2D, 0, GL_RGBA, kMinimapTextureSize, kMinimapTextureSize, 0, GL_RGBA, GL_UNSIGNED_BYTE, _minimapPixels);
			minecraft->textures->resetBoundTexture();
		}
	}

	Level* level = minecraft->level;
	const int startBlockX = _minimapBuildX;
	const int startBlockZ = _minimapBuildZ;
	const int rowBegin = _minimapBuildRow;
	const int rowEnd = Mth::Min(kMinimapTextureSize, rowBegin + 16);

	int cachedCx = INT_MAX;
	int cachedCz = INT_MAX;
	LevelChunk* cachedChunk = NULL;

	for (int my = rowBegin; my < rowEnd; my++) {
		for (int mx = 0; mx < kMinimapTextureSize; mx++) {
			const int wx = startBlockX + mx;
			const int wz = startBlockZ + my;
			const int cx = minimap_floor_chunk(wx);
			const int cz = minimap_floor_chunk(wz);

			if (cx != cachedCx || cz != cachedCz) {
				cachedCx = cx;
				cachedCz = cz;
				cachedChunk = level->hasChunk(cx, cz) ? level->getChunk(cx, cz) : NULL;
			}

			unsigned int abgr = 0xff181820;
			if (cachedChunk) {
				const int lx = wx - cx * 16;
				const int lz = wz - cz * 16;
				const int h = cachedChunk->getHeightmap(lx, lz);
				if (h > 0) {
					int tileId = cachedChunk->getTile(lx, h - 1, lz);
					// Тонкий снежный слой (topSnow) часто не поднимает heightmap —
					// поверхностью числится трава под ним. Подглядываем на блок
					// выше: если там снег, рисуем точку белой.
					if (h < 128 && cachedChunk->getTile(lx, h, lz) == 78)
						tileId = 78;
					const unsigned int argb = minimap_color_for_tile(tileId, level, wx, h - 1, wz);
					if ((argb & 0xff000000) != 0)
						abgr = minimap_argb_to_abgr(argb);
				}
			}

			_minimapPixels[mx + my * kMinimapTextureSize] = abgr;
		}
	}

	_minimapBuildRow = rowEnd;
	if (_minimapBuildRow >= kMinimapTextureSize) {
		_minimapBuilding = false;
		// Single upload + origin switch, same frame: until now the old
		// texture/origin pair kept rendering coherently.
		glBindTexture2(GL_TEXTURE_2D, (GLuint)_minimapTexture);
		glTexSubImage2D2(GL_TEXTURE_2D, 0, 0, 0, kMinimapTextureSize, kMinimapTextureSize, GL_RGBA, GL_UNSIGNED_BYTE, _minimapPixels);
		minecraft->textures->resetBoundTexture();
		_minimapChunkX = startBlockX;
		_minimapChunkZ = startBlockZ;
		_minimapReady = true;
	}
}

void Gui::renderWorldMinimap(float a) {
	(void)a;
	if (!minecraft->level || !minecraft->player) return;

	const int screenWidth  = getGuiWidth();
	const int screenHeight = getGuiHeight();

	const int mapInner = kMinimapInnerSize;
	const int mapOuter = kMinimapSize;
	const int x0 = screenWidth - mapOuter - 4;
	const int y0 = screenHeight - mapOuter - 4;
	const int ix0 = x0 + 1;
	const int iy0 = y0 + 1;
	const int panelY0 = getHotbarYSlot(screenHeight) + 25;
	const int coordY0 = panelY0;
	const int coordY1 = y0 - 2;
	const bool hasCoordPanel = (coordY1 - coordY0) >= 24;

	glDisable2(GL_TEXTURE_2D);
	glDisable2(GL_ALPHA_TEST);
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	Tesselator& t = Tesselator::instance;

	const int playerBlockX = Mth::floor(minecraft->player->x);
	const int playerBlockY = Mth::floor(minecraft->player->y);
	const int playerBlockZ = Mth::floor(minecraft->player->z);
	
	const float viewStartX = minecraft->player->x - (mapInner / 2.0f);
	const float viewStartZ = minecraft->player->z - (mapInner / 2.0f);

	if (_minimapBuilding || !_minimapReady || viewStartX < _minimapChunkX || viewStartZ < _minimapChunkZ ||
	    viewStartX + mapInner > _minimapChunkX + kMinimapTextureSize ||
	    viewStartZ + mapInner > _minimapChunkZ + kMinimapTextureSize) {
		buildWorldMinimap();
	}

	const float pxF = mapInner / 2.0f;
	const float pzF = mapInner / 2.0f;
	const float pix = (float)ix0 + pxF;
	const float piy = (float)iy0 + pzF;
	const bool haveTex = (_minimapReady && _minimapTexture != 0);

	int infoY0 = hasCoordPanel ? coordY0 : y0 + 2;
	int infoY1 = hasCoordPanel ? coordY1 : y0 + 29;
	if (infoY1 > y0 + mapOuter - 2)
		infoY1 = y0 + mapOuter - 2;
	const bool hasInfoPanel = (infoY1 - infoY0 >= 20);

	// --- Батч 1: фон-плашки под картой ---
	t.begin();
	if (panelY0 < y0 - 2) {
		t.colorABGR(0x90202028);
		t.vertex((float)x0,              (float)(y0 - 2), 0);
		t.vertex((float)(x0 + mapOuter), (float)(y0 - 2), 0);
		t.vertex((float)(x0 + mapOuter), (float)panelY0,  0);
		t.vertex((float)x0,              (float)panelY0,  0);
	}
	const float border = 2.0f * InvGuiScale;
	const float left = ix0 - border;
	const float bottom = iy0 + mapInner + border;
	t.colorABGR(0xc0000000);
	t.vertex(left,                   bottom, 0);
	t.vertex((float)(x0 + mapOuter), bottom, 0);
	t.vertex((float)(x0 + mapOuter), (float)y0,              0);
	t.vertex(left,                   (float)y0,              0);
	t.draw();

	// --- Карта (текстура) — отдельный батч, нужен GL_TEXTURE_2D ---
	if (haveTex) {
		const float u0 = (viewStartX - _minimapChunkX) / (float)kMinimapTextureSize;
		const float v0 = (viewStartZ - _minimapChunkZ) / (float)kMinimapTextureSize;
		const float uRange = (float)mapInner / (float)kMinimapTextureSize;
		
		glEnable2(GL_TEXTURE_2D);
		glColor4f2(1, 1, 1, 1);
		glBindTexture2(GL_TEXTURE_2D, (GLuint)_minimapTexture);
		t.begin();
		t.vertexUV((float)ix0,            (float)(iy0 + mapInner), 0, u0,          v0 + uRange);
		t.vertexUV((float)(ix0 + mapInner), (float)(iy0 + mapInner), 0, u0 + uRange, v0 + uRange);
		t.vertexUV((float)(ix0 + mapInner), (float)iy0,            0, u0 + uRange, v0);
		t.vertexUV((float)ix0,            (float)iy0,            0, u0,          v0);
		t.draw();
		glDisable2(GL_TEXTURE_2D);
	}

	// --- Батч 2: всё поверх карты — маркер игрока, плашка координат ---
	t.begin();

	// Player marker — small white square (3x3 pixels) with black outline
	const float markerSize = 1.5f;
	const float outlineSize = 2.5f;
	t.colorABGR(0xff000000); // black
	t.vertex(pix - outlineSize, piy + outlineSize, 0);
	t.vertex(pix + outlineSize, piy + outlineSize, 0);
	t.vertex(pix + outlineSize, piy - outlineSize, 0);
	t.vertex(pix - outlineSize, piy - outlineSize, 0);

	t.colorABGR(0xffffffff); // white
	t.vertex(pix - markerSize, piy + markerSize, 0);
	t.vertex(pix + markerSize, piy + markerSize, 0);
	t.vertex(pix + markerSize, piy - markerSize, 0);
	t.vertex(pix - markerSize, piy - markerSize, 0);
	if (hasInfoPanel) {
		t.colorABGR(0xd0202028);
		t.vertex((float)x0,              (float)infoY1, 0);
		t.vertex((float)(x0 + mapOuter), (float)infoY1, 0);
		t.vertex((float)(x0 + mapOuter), (float)infoY0, 0);
		t.vertex((float)x0,              (float)infoY0, 0);
		t.colorABGR(0xff606078);
		const auto edge = [&](float l, int top, float r, int bottom) {
			t.vertex(l, bottom, 0);
			t.vertex(r, bottom, 0);
			t.vertex(r, top, 0);
			t.vertex(l, top, 0);
		};
		const int right = x0 + mapOuter;
		edge(x0, infoY0, right, infoY0 + 1);
		edge(x0, infoY1 - 1, right, infoY1);
		edge(x0, infoY0 + 1, x0 + 2.0f * InvGuiScale, infoY1 - 1);
		edge(right - 1, infoY0 + 1, right, infoY1 - 1);
	}
	t.draw();

	// Right-side rail: readable coordinates above the chunk minimap.
	glEnable2(GL_TEXTURE_2D);
	glEnable2(GL_ALPHA_TEST);

	// Мини-карта биндила свою GL-текстуру напрямую, в обход Textures —
	// кэш менеджера протух. Сбрасываем его, иначе Font::draw() решит, что
	// текстура шрифта уже привязана, и текст отрендерится кусками карты.
	minecraft->textures->resetBoundTexture();

	Font* f = minecraft->font;
	if (f && infoY1 - infoY0 >= 20) {
		char buf[64];
		const int textX = x0 + 3;
		int textY = infoY0 + 3;
		const int lineH = 8;

#ifdef __3DS__
		// На O3DS отказываемся от тени у координат — экономит ровно половину
		// draw call'ов на текст HUD. Цвет компенсируем: вместо белого с
		// чёрной тенью используем жёлтый (контраст к dirt-фону bottom-screen).
		const bool useShadow = IsNew3DS();
		const int  coordColor = !IsNew3DS() ? 0xffffe060 : 0xffffffff;
#else
		const bool useShadow = true;
		const int  coordColor = 0xffffffff;
#endif

		// Draw X/Y/Z together in a single Font draw call (Font::drawSlow handles '\n' at lineHeight*0.8 == 8).
		snprintf(buf, sizeof(buf), "X:%d\nY:%d\nZ:%d", playerBlockX, playerBlockY, playerBlockZ);
		if (useShadow) f->drawShadow(buf, textX, textY, coordColor);
		else           f->draw(buf, textX, textY, coordColor);
		textY += lineH * 3;
		if (textY + lineH <= infoY1) {
			snprintf(buf, sizeof(buf), "C:%d,%d", playerBlockX >> 4, playerBlockZ >> 4);
			if (useShadow) f->drawShadow(buf, textX, textY, 0xffaaccff);
			else           f->draw(buf, textX, textY, 0xffaaccff);
		}
	}
}

// Hint-плашка "Cam Zone" в левой-нижней части bottom-screen — показывает
// игроку, что свободная область используется для управления камерой стилусом.
// Шейп: octagon-like (прямоугольник + горизонтальная полоса = крест без углов)
// → выглядит как rect со скруглёнными углами 2px.
void Gui::getControlButtonRect(int which, int& x0, int& y0, int& x1, int& y1) {
	const int screenWidth  = getBottomGuiWidth();
	const int screenHeight = getBottomGuiHeight();
	const int mapX0 = screenWidth - kMinimapSize - 4;
	const int gap = 4;
	const int px0 = 4;
	const int px1 = mapX0 - gap;
	const int py0 = getHotbarYSlot(screenHeight) + 25;
	const int py1 = screenHeight - 4;
	const int mid = (px0 + px1) / 2;
	// XYBA touch: Jump left half, Inventory right half. C-Stick and
	// XYBA SELECT have no Jump button: Inventory fills the whole area.
	// (which==1 is then an empty rect; callers must gate it on the scheme.)
	const bool touchJump = minecraft && minecraft->options.hasTouchJumpButton();
	if (which == 1) {
		if (touchJump) { x0 = px0; y0 = py0; x1 = mid - 2; y1 = py1; } // Jump
		else           { x0 = px0; y0 = py0; x1 = px0;     y1 = py0; } // none
	} else if (touchJump) {
		x0 = mid + 2; y0 = py0; x1 = px1; y1 = py1; // Inventory
	} else {
		x0 = px0; y0 = py0; x1 = px1; y1 = py1; // Inventory (full width)
	}
}

int Gui::controlButtonAt(int mouseX, int mouseY) {
	if (!minecraft->options.hasBottomButtons()) return 0;
	if (!minecraft->level || !minecraft->player) return 0;
	// Кнопки рисуются только когда нижний экран не занят меню/инвентарём.
	if (minecraft->screen != NULL) return 0;
	// mouseX/Y приходят в сыром Mouse-пространстве — переводим в GUI-координаты
	// тем же множителем, что и getSlotIdAt().
	const int gx = (int)(mouseX * InvGuiScale);
	const int gy = (int)(mouseY * InvGuiScale);
	// Jump exists only in the XYBA touch scheme; the other button
	// schemes have a single full-width Inventory button (its rect).
	const int first = minecraft->options.hasTouchJumpButton() ? 1 : 2;
	for (int which = first; which <= 2; which++) {
		int bx0, by0, bx1, by1;
		getControlButtonRect(which, bx0, by0, bx1, by1);
		if (gx >= bx0 && gx < bx1 && gy >= by0 && gy < by1)
			return which;
	}
	return 0;
}

void Gui::renderCamZoneHint(float a) {
	(void)a;
	if (!minecraft->level || !minecraft->player) return;

	const int screenWidth  = getGuiWidth();
	const int screenHeight = getGuiHeight();

	const int mapX0 = screenWidth - kMinimapSize - 4;
	const int gap = 4;
	const int x0 = 4;
	const int x1 = mapX0 - gap;
	const int y0 = getHotbarYSlot(screenHeight) + 25;
	const int y1 = screenHeight - 4;

	if (x1 - x0 < 24 || y1 - y0 < 12) return; // слишком мало места

	const int r = 2; // chamfer-radius

	glDisable2(GL_TEXTURE_2D);
	glDisable2(GL_ALPHA_TEST);
	glEnable2(GL_BLEND);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

	Tesselator& t = Tesselator::instance;

	// Схемы с тач-кнопками (XYBA touch / XYBA SELECT / C-Stick): нижний
	// экран занят не подсказкой Cam Zone, а кнопками. XYBA touch рисует
	// Jump (слева, удержание) и Inventory (справа, тап); остальные —
	// один Inventory на всю ширину (rect из getControlButtonRect).
	if (minecraft->options.hasBottomButtons()) {
		const bool touchJump = minecraft->options.hasTouchJumpButton();
		const int btnIds[2] = { touchJump ? 1 : 2, 2 };
		const int btnCount = touchJump ? 2 : 1;
		int b[2][4];
		for (int i = 0; i < btnCount; i++)
			getControlButtonRect(btnIds[i], b[i][0], b[i][1], b[i][2], b[i][3]);

		t.begin();
		for (int i = 0; i < btnCount; i++) {
			const float bx0 = (float)b[i][0], by0 = (float)b[i][1];
			const float bx1 = (float)b[i][2], by1 = (float)b[i][3];
			t.colorABGR(0xb0303040); // заливка
			t.vertex(bx0, by1, 0); t.vertex(bx1, by1, 0);
			t.vertex(bx1, by0, 0); t.vertex(bx0, by0, 0);
			const float leftWidth = touchJump ? 2.0f * InvGuiScale : 1.0f;
			t.colorABGR(0xff707088);
			t.vertex(bx0, by0 + 1, 0); t.vertex(bx1, by0 + 1, 0);
			t.vertex(bx1, by0,     0); t.vertex(bx0, by0,     0);
			t.vertex(bx0, by1,     0); t.vertex(bx1, by1,     0);
			t.vertex(bx1, by1 - 1, 0); t.vertex(bx0, by1 - 1, 0);
			t.vertex(bx0,     by1, 0); t.vertex(bx0 + leftWidth, by1, 0);
			t.vertex(bx0 + leftWidth, by0, 0); t.vertex(bx0,     by0, 0);
			t.vertex(bx1 - 1, by1, 0); t.vertex(bx1,     by1, 0);
			t.vertex(bx1,     by0, 0); t.vertex(bx1 - 1, by0, 0);
		}
		t.draw();

		glEnable2(GL_TEXTURE_2D);
		glEnable2(GL_ALPHA_TEST);

		Font* f = minecraft->font;
		if (f) {
			const char* labels[2] = { touchJump ? "Jump" : "Inventory", "Inventory" };
			for (int i = 0; i < btnCount; i++) {
				int tw = f->width(labels[i]);
				int tx = (b[i][0] + b[i][2]) / 2 - tw / 2;
				int ty = (b[i][1] + b[i][3]) / 2 - 4;
				f->drawShadow(labels[i], tx, ty, 0xffe8e8f0);
			}
		}
		return;
	}

	// "Скруглённый" rect = два overlap'ящих rect-а (вертикальный + горизонтальный),
	// углы по r×r остаются "обкусанными" — выглядит как rounded.
	// Заливка + рамка одним батчем — на 3DS каждый draw-call дорогой.
	t.begin();
	t.colorABGR(0x90202028); // полупрозрачный тёмно-синий
	// Узкий вертикальный (центральный)
	t.vertex(x0 + r, y1,     0);
	t.vertex(x1 - r, y1,     0);
	t.vertex(x1 - r, y0,     0);
	t.vertex(x0 + r, y0,     0);
	// Широкий горизонтальный (центральный по высоте)
	t.vertex(x0,     y1 - r, 0);
	t.vertex(x1,     y1 - r, 0);
	t.vertex(x1,     y0 + r, 0);
	t.vertex(x0,     y0 + r, 0);

	// 1-пиксельная рамка чуть посветлее — обводим тот же шейп.
	t.colorABGR(0xff606078);
	// Верх (между chamfer'ами)
	t.vertex(x0 + r, y0 + 1, 0); t.vertex(x1 - r, y0 + 1, 0);
	t.vertex(x1 - r, y0,     0); t.vertex(x0 + r, y0,     0);
	// Низ
	t.vertex(x0 + r, y1,     0); t.vertex(x1 - r, y1,     0);
	t.vertex(x1 - r, y1 - 1, 0); t.vertex(x0 + r, y1 - 1, 0);
	// Левый бок
	t.vertex(x0,     y1 - r, 0); t.vertex(x0 + 1, y1 - r, 0);
	t.vertex(x0 + 1, y0 + r, 0); t.vertex(x0,     y0 + r, 0);
	// Правый бок
	t.vertex(x1 - 1, y1 - r, 0); t.vertex(x1,     y1 - r, 0);
	t.vertex(x1,     y0 + r, 0); t.vertex(x1 - 1, y0 + r, 0);
	t.draw();

	glEnable2(GL_TEXTURE_2D);
	glEnable2(GL_ALPHA_TEST);

	// Заполняем панель полезной инфой: координаты + направление взгляда.
	// Шрифт ~8px tall, нативный размер — читаемо. Зона тача камеры при этом
	// остаётся (текст не перехватывает stylus), просто перестаёт быть пустой.
	Font* f = minecraft->font;
	if (f) {
		const char* msg = "Cam Zone";
		int tw = f->width(msg);
		int tx = (x0 + x1) / 2 - tw / 2;
		int ty = (y0 + y1) / 2 - 4;
		f->drawShadow(msg, tx, ty, 0xffd0d0e0);
	}
	return;
#if 0
	if (!f) return;

	const int padL = 5;       // отступ слева
	const int padT = 3;       // отступ сверху
	const int lineH = 9;      // высота строки (шрифт 8 + 1px зазор)
	int textX = x0 + padL;
	int textY = y0 + padT;

	// Заголовок-маркер "Cam Zone" мелким акцентным цветом — пользователь
	// помнит, что это всё ещё touch-area для камеры.
	const char* hdr = "Cam Zone";
	int hdrW = f->width(hdr);
	f->drawShadow(hdr, x1 - hdrW - padL, textY, 0xff909098);

	// Игрок: координаты блока (целочисленные).
	const int px = Mth::floor(minecraft->player->x);
	const int py = Mth::floor(minecraft->player->y);
	const int pz = Mth::floor(minecraft->player->z);

	char buf[32];
	int ry = textY;

	// Подпись + значения по столбцу — крупно и читаемо.
	f->drawShadow("Coords:", textX, ry, 0xffc8c8e0);
	ry += lineH;
	snprintf(buf, sizeof(buf), "X %d", px);
	f->drawShadow(buf, textX, ry, 0xffffffff);
	ry += lineH;
	snprintf(buf, sizeof(buf), "Y %d", py);
	f->drawShadow(buf, textX, ry, 0xffffffff);
	ry += lineH;
	snprintf(buf, sizeof(buf), "Z %d", pz);
	f->drawShadow(buf, textX, ry, 0xffffffff);
	ry += lineH + 2; // небольшой разделитель

	// Направление взгляда. yRot в MC: 0=юг, 90=запад, 180=север, 270=восток.
	float yaw = minecraft->player->yRot;
	yaw = yaw - 360.0f * Mth::floor(yaw / 360.0f); // нормализация в [0, 360)
	const char* dir;
	if      (yaw < 22.5f  || yaw >= 337.5f) dir = "S";
	else if (yaw < 67.5f )                  dir = "SW";
	else if (yaw < 112.5f)                  dir = "W";
	else if (yaw < 157.5f)                  dir = "NW";
	else if (yaw < 202.5f)                  dir = "N";
	else if (yaw < 247.5f)                  dir = "NE";
	else if (yaw < 292.5f)                  dir = "E";
	else                                    dir = "SE";

	if (ry + lineH <= y1) {
		snprintf(buf, sizeof(buf), "Facing  %s", dir);
		f->drawShadow(buf, textX, ry, 0xffaaccff);
		ry += lineH;
	}

	// Время дня (тики мира: 24000 = полный цикл, 0=рассвет).
	if (ry + lineH <= y1 && minecraft->level) {
		long t_ticks = minecraft->level->getTime();
		int hour = (int)(((t_ticks + 6000) / 1000) % 24);
		int minute = (int)((((t_ticks + 6000) % 1000) * 60) / 1000);
		snprintf(buf, sizeof(buf), "Time  %02d:%02d", hour, minute);
		f->drawShadow(buf, textX, ry, 0xffe0d088);
	}
#endif
}
#endif

void Gui::renderInGameHud(float a, bool renderStatus, bool renderHotbar) {

	if (!minecraft->level || !minecraft->player)
		return;

	//minecraft->gameRenderer->setupGuiScreen();
	Font* font = minecraft->font;

	const bool isTouchInterface = minecraft->useTouchscreen();
	const int screenWidth = getGuiWidth();
	const int screenHeight = getGuiHeight();
	blitOffset = -90;

	// H: 4
	// T: 7
    // L: 6
    // F: 3
	int ySlot = getHotbarYSlot(screenHeight);

	// Прицел в центре экрана — туда, куда смотрит игрок. Рисуем только на
	// основном экране (renderStatus); на нижнем хотбаре прицел не нужен.
	// Инвертирующий блендинг (ONE_MINUS_DST_COLOR) делает крест видимым на
	// любом фоне — и на небе, и на блоках.
	if (renderStatus) {
		ItemInstance* currentItem = minecraft->player->inventory->getSelected();
		bool bowEquipped = currentItem != NULL ? currentItem->getItem() == Item::bow : false;
		bool itemInUse = currentItem != NULL ? currentItem->getItem() == minecraft->player->getUseItem()->getItem() : false;

		if (!isTouchInterface || minecraft->options.isJoyTouchArea || (bowEquipped && itemInUse)) {
			Tesselator& tc = Tesselator::instance;
			const float cx = Mth::floor(screenWidth  * 0.5f);
			const float cy = Mth::floor(screenHeight * 0.5f);
			glDisable2(GL_TEXTURE_2D);
			glDisable2(GL_ALPHA_TEST);
			glEnable2(GL_BLEND);
			glBlendFunc2(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR);
			tc.begin();
			tc.colorABGR(0xffffffff);

			// Center pixel
			tc.vertex(cx,        cy + 1.0f, 0);
			tc.vertex(cx + 1.0f, cy + 1.0f, 0);
			tc.vertex(cx + 1.0f, cy,        0);
			tc.vertex(cx,        cy,        0);
			
			// Left arm
			tc.vertex(cx - 4.0f, cy + 1.0f, 0);
			tc.vertex(cx,        cy + 1.0f, 0);
			tc.vertex(cx,        cy,        0);
			tc.vertex(cx - 4.0f, cy,        0);
			
			// Right arm
			tc.vertex(cx + 1.0f, cy + 1.0f, 0);
			tc.vertex(cx + 5.0f, cy + 1.0f, 0);
			tc.vertex(cx + 5.0f, cy,        0);
			tc.vertex(cx + 1.0f, cy,        0);

			// Top arm
			tc.vertex(cx,        cy + 5.0f, 0);
			tc.vertex(cx + 1.0f, cy + 5.0f, 0);
			tc.vertex(cx + 1.0f, cy + 1.0f, 0);
			tc.vertex(cx,        cy + 1.0f, 0);
			
			// Bottom arm
			tc.vertex(cx,        cy,        0);
			tc.vertex(cx + 1.0f, cy,        0);
			tc.vertex(cx + 1.0f, cy - 4.0f, 0);
			tc.vertex(cx,        cy - 4.0f, 0);
			tc.draw();
			glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
			glEnable2(GL_TEXTURE_2D);
			glEnable2(GL_ALPHA_TEST);
		}

		renderProgressIndicator(isTouchInterface, screenWidth, screenHeight, a, bowEquipped, itemInUse);

		glColor4f2(1, 1, 1, 1);

		if (minecraft->gameMode->canHurtPlayer()) {
			minecraft->textures->loadAndBindTexture("gui/icons.png");
			Tesselator& t = Tesselator::instance;
			t.beginOverride();
			t.colorABGR(0xffffffff);
			renderHearts();
			renderBubbles();
			t.endOverrideAndDraw();
		}

		if(minecraft->player->getSleepTimer() > 0) {
			glDisable(GL_DEPTH_TEST);
			glDisable(GL_ALPHA_TEST);

			renderSleepAnimation(screenWidth, screenHeight);

			glEnable(GL_ALPHA_TEST);
			glEnable(GL_DEPTH_TEST);
		}
	}

	if (renderHotbar)
		renderToolBar(a, ySlot, screenWidth);

	//font->drawShadow(APP_NAME, 2, 2, 0xffffffff);
	//font->drawShadow("This is a demo, not the finished product", 2, 10 + 2, 0xffffffff);
	#ifdef APPLE_DEMO_PROMOTION
		if (renderStatus)
			font->drawShadow("Demo version", 2, 0 + 2, 0xffffffff);
	#endif /*APPLE_DEMO_PROMOTION*/
	if (renderStatus) {
		glEnable(GL_BLEND);
		unsigned int max = 10;
		bool isChatting = false;
		renderChatMessages(screenHeight, max, isChatting, font);
	}
#if !defined(RPI)
	if (renderHotbar)
		renderOnSelectItemNameText(screenWidth, font, ySlot);
#endif
#if defined(RPI)
	if (renderStatus)
		renderDebugInfo();
#endif


//        glPopMatrix2();
//
//        glEnable(GL_ALPHA_TEST);
	glDisable(GL_BLEND);
	glEnable2(GL_ALPHA_TEST);
}

int Gui::getHotbarYSlot(int screenHeight) const {
#ifdef __3DS__
	(void)screenHeight;
	return 6;
#else
	int ySlot = screenHeight - 16 - 3;
	return ySlot;
#endif
}

int Gui::getSlotIdAt(int x, int y) {
#ifdef __3DS__
	int screenWidth = getBottomGuiWidth();
	int screenHeight = getBottomGuiHeight();
#else
	int screenWidth = getGuiWidth();
	int screenHeight = getGuiHeight();
#endif
	x = (int)(x * InvGuiScale);
	y = (int)(y * InvGuiScale);

	const int yBase = getHotbarYSlot(screenHeight) - 3;
	if (y < yBase || y > yBase + 25)
		return -1;

	int xBase = 2 + screenWidth / 2 - getNumSlots() * 10;
	int xRel  = (x - xBase);
	if (xRel < 0)
		return -1;

	int slot = xRel / 20;
	return (slot >= 0 && slot < getNumSlots())? slot : -1;
}

bool Gui::isInside(int x, int y) {
	if (getSlotIdAt(x, y) != -1) return true;
#ifdef __3DS__
	const int screenWidth  = getBottomGuiWidth();
	const int screenHeight = getBottomGuiHeight();
	const int mapX0 = screenWidth - kMinimapSize - 4;
	const int px0 = 4;
	const int px1 = mapX0 - 4;
	const int py0 = getHotbarYSlot(screenHeight) + 25;
	const int py1 = screenHeight - 4;

	int gx = (int)(x * InvGuiScale);
	int gy = (int)(y * InvGuiScale);

	// Consume inputs OUTSIDE the cam zone
	if (!(gx >= px0 && gx < px1 && gy >= py0 && gy < py1)) {
		return true; 
	}
	
	// Buttons Jump/Inv absorb touch via controlButtonAt in button schemes,
	// but the rest of the cam zone should NOT be consumed.
#endif
	return false;
}

int Gui::getNumSlots() {
	return _numSlots;
}

void Gui::flashSlot(int slotId) {
	_flashSlotId = slotId;
	_flashSlotStartTime = getTimeS();
}

void Gui::getSlotPos(int slot, int& posX, int& posY) {
	int screenWidth = getGuiWidth();
	int screenHeight = getGuiHeight();
	posX = screenWidth / 2 - getNumSlots() * 10 + slot * 20, 
	posY = getHotbarYSlot(screenHeight) - 3;
}

RectangleArea Gui::getRectangleArea(int extendSide) {
	const int Spacing = 3;
#ifdef __3DS__
	const int screenWidth = getBottomGuiWidth();
	const int screenHeight = getBottomGuiHeight();
#else
	const int screenWidth = getGuiWidth();
	const int screenHeight = getGuiHeight();
#endif
	const float pixelWidth = (float)(screenWidth * Gui::GuiScale);
	const float pCenterX   = 2.0f + pixelWidth * 0.5f;
	const float pHalfWidth = (1.0f + (getNumSlots() * 10 + Spacing)) * Gui::GuiScale;
	const float pHeight    = (22 + Spacing) * Gui::GuiScale;
	const float pTop = getHotbarYSlot(screenHeight) * Gui::GuiScale;
	const float pBottom = pTop + pHeight;

	if (extendSide < 0)
		return RectangleArea(0, pTop, pCenterX+pHalfWidth+2, pBottom);
	if (extendSide > 0)
		return RectangleArea(pCenterX-pHalfWidth, pTop, pixelWidth, pBottom);
	
	return RectangleArea(pCenterX-pHalfWidth, pTop, pCenterX+pHalfWidth+2, pBottom);
}

void Gui::handleClick(int button, int x, int y) {
	if (button != MouseAction::ACTION_LEFT)	return;

	int slot = getSlotIdAt(x, y);
	if (slot != -1)
	{
		if (slot == (getNumSlots()-1))
		{
			minecraft->screenChooser.setScreen(SCREEN_BLOCKSELECTION);
		}
		else
		{
			minecraft->player->inventory->selectSlot(slot);
			itemNameOverlayTime = 0;
		}
	}
}

void Gui::handleKeyPressed(int key)
{
	if (key == 99)
	{
		if (minecraft->player->inventory->selected > 0)
		{
			minecraft->player->inventory->selected--;
		}
	}
	else if (key == 4)
	{
		if (minecraft->player->inventory->selected < (getNumSlots() - 2))
		{
			minecraft->player->inventory->selected++;
		}
	}
	else if (key == 100)
	{
		minecraft->screenChooser.setScreen(SCREEN_BLOCKSELECTION);
	}
}

void Gui::tick() {
	if (overlayMessageTime > 0) overlayMessageTime--;
	tickCount++;
	if(itemNameOverlayTime < 2)
		itemNameOverlayTime += 1.0f / SharedConstants::TicksPerSecond;
	for (unsigned int i = 0; i < guiMessages.size(); i++) {
	    guiMessages.at(i).ticks++;
	}

    if (!minecraft->isCreativeMode())
        tickItemDrop();
}

void Gui::addMessage(const std::string& _string) {
	if (!minecraft->font)
		return;

	std::string string = _string;
	while (minecraft->font->width(string) > MAX_MESSAGE_WIDTH) {
		unsigned int i = 1;
		while (i < string.length() && minecraft->font->width(string.substr(0, i + 1)) <= MAX_MESSAGE_WIDTH) {
			i++;
		}
		addMessage(string.substr(0, i));
		string = string.substr(i);
	}
	GuiMessage message;
	message.message = string;
	message.ticks = 0;
	guiMessages.insert(guiMessages.begin(), message);
	while (guiMessages.size() > 30) {
		guiMessages.pop_back();
	}
}

void Gui::setNowPlaying(const std::string& string) {
	overlayMessageString = "Now playing: " + string;
	overlayMessageTime = 20 * 3;
	animateOverlayMessageColor = true;
}

void Gui::displayClientMessage(const std::string& messageId) {
	//Language language = Language.getInstance();
	//std::string languageString = language.getElement(messageId);
	addMessage(std::string("Client message: ") + messageId);
}

void Gui::renderVignette(float br, int w, int h) {
	br = 1 - br;
	if (br < 0) br = 0;
	if (br > 1) br = 1;
	tbr += (br - tbr) * 0.01f;

	glDisable(GL_DEPTH_TEST);
	glDepthMask(false);
	glBlendFunc2(GL_ZERO, GL_ONE_MINUS_SRC_COLOR);
	glColor4f2(tbr, tbr, tbr, 1);
	minecraft->textures->loadAndBindTexture("misc/vignette.png");

	Tesselator& t = Tesselator::instance;
	t.begin();
	t.vertexUV(0, (float)h, -90, 0, 1);
	t.vertexUV((float)w, (float)h, -90, 1, 1);
	t.vertexUV((float)w, 0, -90, 1, 0);
	t.vertexUV(0, 0, -90, 0, 0);
	t.draw();
	glDepthMask(true);
	glEnable(GL_DEPTH_TEST);
	glColor4f2(1, 1, 1, 1);
	glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
}

void Gui::renderSlot(int slot, int x, int y, float a) {
	ItemInstance* item = minecraft->player->inventory->getItem(slot);
	if (!item) {
		//LOGW("Warning: item @ Gui::renderSlot is NULL\n");
		return;
	}

	const bool fancy = true;
	ItemRenderer::renderGuiItem(minecraft->font, minecraft->textures, item, (float)x, (float)y, fancy);
}

void Gui::renderSlotText( const ItemInstance* item, float x, float y, bool hasFinite, bool shadow, float outlineDivisor )
{
	//if (!item || item->getItem()->getMaxStackSize() <= 1) {
	if (item->count <= 1) {
		return;
	}

	int c = item->count;

	char buffer[4] = {0,0,0,0};
	if (hasFinite)
		itemCountItoa(buffer, c);
	else
		buffer[0] = (char)157;

	// White count digits with a full dark outline on all sides (not
	// just the single drop shadow), at whole physical pixels: offsets
	// are 1 physical px = InvGuiScale GUI units, and Font snaps origins
	// to the physical grid. Batched: if the caller already runs an
	// override batch we append into it (no extra draw calls); otherwise
	// we open/close one batch around the text. `shadow` kept for call
	// compatibility — the outline now replaces the drop shadow.
	Font* font = minecraft->font;
	const bool ownBatch = !Tesselator::instance.isOverridden();
	Tesselator& t = Tesselator::instance;
	// drawBatched does NOT bind the font texture (or enable blend):
	// when we own the batch, bind the atlas ourselves. Without this,
	// inventory/chest counts sample whatever item atlas was last
	// bound by renderGuiItem -- garbled digits on HW (the hotbar
	// paths bound explicitly, which is why only they were crisp).
	bool blendWas = false;
	TextureId prevTex = Textures::InvalidId;
	if (ownBatch) {
		prevTex = minecraft->textures->boundTextureId();
		minecraft->textures->loadAndBindTexture(font->getFontName());
		blendWas = glIsEnabled(GL_BLEND) != 0;
		glEnable2(GL_BLEND);
		t.beginOverride();
	}
	const int textColor = item->count > 0 ? 0xffffffff : 0x60ffffff;
	const int outlineColor = 0xff000000;
	// 1 physical px in final pixels: callers that draw under an extra
	// scale matrix (InventoryPane ikText) pass it as outlineDivisor so
	// the outline stays exactly 1px after that matrix applies.
	const float o = Gui::InvGuiScale / (outlineDivisor != 0.0f ? outlineDivisor : 1.0f);
	const float kOut[8][2] = {
		{-o, 0.0f}, {o, 0.0f}, {0.0f, -o}, {0.0f, o},
		{-o, -o}, {-o, o}, {o, -o}, {o, o},
	};
	for (int i = 0; i < 8; i++)
		font->drawBatched(buffer, x + kOut[i][0], y + kOut[i][1], outlineColor);
	font->drawBatched(buffer, x, y, textColor);
	if (ownBatch) {
		t.endOverrideAndDraw();
		if (!blendWas) glDisable2(GL_BLEND);
		// Restore the caller's texture binding: leaving the font
		// atlas bound made following slot/button blits (which assume
		// their texture was bound by the screen) sample the atlas --
		// black/garbage rectangles on furnace/chest/crafting (r10 HW).
		if (prevTex != Textures::InvalidId)
			minecraft->textures->bind(prevTex);
	}
	(void)shadow;
}

void Gui::inventoryUpdated() {
	_inventoryNeedsUpdate = true;
}

void Gui::onGraphicsReset() {
    inventoryUpdated();
#ifdef __3DS__
	_minimapTexture = 0;
	_minimapReady = false;
	_minimapChunkX = INT_MAX;
	_minimapChunkZ = INT_MAX;
#endif
}

void Gui::texturesLoaded( Textures* textures ) {
	//_slotFont = new Font(&minecraft->options, "gui/gui_blocks.png", textures, 0, 504, 10, 1, '0');
}

void Gui::onConfigChanged( const Config& c ) {
	Tesselator& t = Tesselator::instance;
	t.begin();

	//
	// Create outer feedback circle
	//
#ifdef ANDROID
	const float mm = 12;
#else
	const float mm = 12;
#endif
	const float maxRadius = minecraft->pixelCalcUi.millimetersToPixels(mm);
	const float radius = Mth::Min(80.0f/2, maxRadius);
	//LOGI("radius, maxradius: %f, %f\n", radius, maxRadius);
	const float radiusInner = radius * 0.95f;

	const int steps = 24;
	const float fstep = Mth::TWO_PI / steps;
	for (int i = 0; i < steps; ++i) {
		float a = i * fstep;;
		float b = a + fstep;

		float aCos = Mth::cos(a);
		float bCos = Mth::cos(b);
		float aSin = Mth::sin(a);
		float bSin = Mth::sin(b);
		float x00 = radius * aCos;
		float x01 = radiusInner * aCos;
		float x10 = radius * bCos;
		float x11 = radiusInner * bCos;
		float y00 = radius * aSin;
		float y01 = radiusInner * aSin;
		float y10 = radius * bSin;
		float y11 = radiusInner * bSin;

		t.vertexUV(x01, y01, 0, 0, 1);
		t.vertexUV(x11, y11, 0, 1, 1);
		t.vertexUV(x10, y10, 0, 1, 0);
		t.vertexUV(x00, y00, 0, 0, 0);
	}
	rcFeedbackOuter = t.end(true, rcFeedbackOuter.vboId);

	//
	// Create the inner feedback ring
	//
	t.begin(GL_TRIANGLE_FAN);
	t.vertex(0, 0, 0);
	for (int i = 0; i < steps + 1; ++i) {
		float a = -i * fstep;
		float xx = radiusInner * Mth::cos(a);
		float yy = radiusInner * Mth::sin(a);
		t.vertex(xx, yy, 0);
		//LOGI("x,y: %f, %f\n", xx, yy);
	}
	rcFeedbackInner = t.end(true, rcFeedbackInner.vboId);

	if (c.minecraft->useTouchscreen()) {
		// I'll bump this up to 6.
		int num = 6; // without "..." dots
		if (!c.minecraft->options.isJoyTouchArea && c.width > 480) {
			while (num < Inventory::MAX_SELECTION_SIZE - 1) {
				int x0, x1, y;
				getSlotPos(0, x0, y);
				getSlotPos(num, x1, y);
				int width = x1 - x0;
				float leftoverPixels = c.width - c.guiScale*width;
				if (c.pixelCalc.pixelsToMillimeters(leftoverPixels) < 80)
					break;
				num++;
			}
		}
		_numSlots = num;
#if defined(__APPLE__)
		_numSlots = Mth::Min(7, _numSlots);
#endif
	} else {
		_numSlots = Inventory::MAX_SELECTION_SIZE; // Xperia Play
	}
#if defined(__VITA__) || defined(__SWITCH__) || defined(__3DS__)
	_numSlots = Inventory::MAX_SELECTION_SIZE;
#endif
	MAX_MESSAGE_WIDTH = c.guiWidth;
}

float Gui::floorAlignToScreenPixel(float v) {
	return (int)(v * Gui::GuiScale) * Gui::InvGuiScale;
}

int Gui::itemCountItoa( char* buffer, int count )
{
	if (count < 0)
		return 0;

	if (count < 10) { // 1 digit
		buffer[0] = '0' + count;
		buffer[1] = 0;
		return 1;
	} else if (count < 100) { // 2 digits
		int digit = count/10;
		buffer[0] = '0' + digit;
		buffer[1] = '0' + count - digit*10;
		buffer[2] = 0;
	} else { // 3 digits -> "99+"
		buffer[0] = buffer[1] = '9';
		buffer[2] = '+';
		buffer[3] = 0;
		return 3;
	}
	return 2;
}

void Gui::tickItemDrop()
{
	// Handle item drop
	static bool isCurrentlyActive = false;
	isCurrentlyActive = false;
	if (Mouse::isButtonDown(MouseAction::ACTION_LEFT)) {
		int slot = getSlotIdAt(Mouse::getX(), Mouse::getY());
		if (slot >= 0 && slot < getNumSlots()-1) {
			if (slot != _currentDropSlot) {
				_currentDropTicks = 0;
				_currentDropSlot = slot;
			}
			isCurrentlyActive = true;
			if ((_currentDropTicks += 1.0f) >= DropTicks) {
				minecraft->player->inventory->dropSlot(slot, false);
				minecraft->level->playSound(minecraft->player, "random.pop", 0.3f, 1);
				isCurrentlyActive = false;
			}
		}
	}
	if (!isCurrentlyActive) {
		_currentDropSlot = -1;
		_currentDropTicks = -1;
	}
}

void Gui::postError( int errCode )
{
	static std::set<int> posted;
	if (posted.find(errCode) != posted.end())
		return;

	posted.insert(errCode);

	std::stringstream s;
	s << "Something went wrong! (errcode " << errCode << ")\n";
	addMessage(s.str());
}

void Gui::setScissorRect( const IntRectangle& bbox )
{
	GLuint x = (GLuint)(ScissorScaleX * bbox.x);
	GLuint targetHeight = (GLuint)(getGuiHeight() * Gui::GuiScale);
	GLuint y = targetHeight - (GLuint)(ScissorScaleY * (bbox.y + bbox.h));
	GLuint w = (GLuint)(ScissorScaleX * bbox.w);
	GLuint h = (GLuint)(ScissorScaleY * bbox.h);
	glScissor(x, y, w, h);
}

float Gui::cubeSmoothStep(float percentage, float min, float max) {
	//percentage = percentage * percentage;
	//return (min * percentage) + (max * (1 - percentage));
	return (percentage) * (percentage) * (3 - 2 * (percentage));
}

void Gui::renderProgressIndicator( const bool isTouchInterface, const int screenWidth, const int screenHeight, float a, bool bowEquipped, bool itemInUse ) {
	if (!bowEquipped && (isTouchInterface && !minecraft->options.isJoyTouchArea)) {
		const float tprogress = minecraft->gameMode->destroyProgress;
		const float alpha = Mth::clamp(minecraft->inputHolder->alpha, 0.0f, 1.0f);
		if (tprogress <= 0 && minecraft->inputHolder->alpha < 0)
			return;

		const bool isBreaking = (tprogress > 0 && Multitouch::getFirstActivePointerIdExThisUpdate() >= 0);
		if (tprogress > 0 && !isBreaking)
			return;

		const float maxRadius = minecraft->pixelCalcUi.millimetersToPixels(12.0f);
		const float radius = Mth::Min(40.0f, maxRadius);
		const float radiusInner = radius * 0.95f;
		const int steps = 24;
		const float fstep = Mth::TWO_PI / steps;

		const float cx = InvGuiScale * minecraft->inputHolder->mousex;
		const float cy = InvGuiScale * minecraft->inputHolder->mousey;
		const float outerAlpha = isBreaking ? (0.8f * alpha) : (minecraft->hitResult.isHit() ? (0.8f * alpha) : Mth::Min(0.4f, alpha * 0.4f));

		glDisable2(GL_TEXTURE_2D);
		glDisable2(GL_DEPTH_TEST);
		glDisable2(GL_ALPHA_TEST);
		glDisable2(GL_CULL_FACE);
		glEnable2(GL_BLEND);
		glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

		Tesselator& t = Tesselator::instance;
		t.begin();
		t.color(1.0f, 1.0f, 1.0f, outerAlpha);
		for (int i = 0; i < steps; ++i) {
			float ang0 = i * fstep;
			float ang1 = ang0 + fstep;
			float c0 = Mth::cos(ang0), s0 = Mth::sin(ang0);
			float c1 = Mth::cos(ang1), s1 = Mth::sin(ang1);
			t.vertex(cx + radiusInner * c0, cy + radiusInner * s0, 0);
			t.vertex(cx + radiusInner * c1, cy + radiusInner * s1, 0);
			t.vertex(cx + radius * c1,      cy + radius * s1,      0);
			t.vertex(cx + radius * c0,      cy + radius * s0,      0);
		}
		t.draw();

		if (isBreaking) {
			const float oProgress = minecraft->gameMode->oDestroyProgress;
			const float progress = 0.5f * (oProgress + (tprogress - oProgress) * a);
			const float innerScale = 0.5f + progress;
			const float rIn = radiusInner * innerScale;

			glBlendFunc2(GL_ONE_MINUS_DST_COLOR, GL_ONE_MINUS_SRC_COLOR);
			t.begin(GL_TRIANGLES);
			t.color(1.0f, 1.0f, 1.0f, 1.0f);
			for (int i = 0; i < steps; ++i) {
				float ang0 = i * fstep;
				float ang1 = ang0 + fstep;
				t.vertex(cx, cy, 0);
				t.vertex(cx + rIn * Mth::cos(ang0), cy + rIn * Mth::sin(ang0), 0);
				t.vertex(cx + rIn * Mth::cos(ang1), cy + rIn * Mth::sin(ang1), 0);
			}
			t.draw();
			glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
		}

		glDisable(GL_BLEND);
		glEnable2(GL_CULL_FACE);
		glEnable2(GL_ALPHA_TEST);
		glEnable2(GL_DEPTH_TEST);
		glEnable2(GL_TEXTURE_2D);
	}
}

void Gui::renderHearts() {
	bool blink = (minecraft->player->invulnerableTime / 3) % 2 == 1;
	if (minecraft->player->invulnerableTime < 10) blink = false;
	int h = minecraft->player->health;
	int oh = minecraft->player->lastHealth;
	random.setSeed(tickCount * 312871);

	// Whole physical pixels: 9-texel icons on an 8-texel step at
	// GuiScale 1.5 stretched to 13.5 px every 12 px (uneven texels,
	// touching outlines). Draw at 2 physical px per texel where the
	// screen is wide enough (top 400 px: hearts + armour rows are
	// 2 x 162 px), otherwise 1 (bottom 320 px). Sizes/positions below
	// are converted from physical pixels to GUI units (x InvGuiScale),
	// so every icon lands on integer physical pixels with whole texels.
	// Blits below pass edgeTrim=1/32 texel (not the 0.5 default): at
	// 2 px/texel the half-texel UV trim stretched 8.5 texels over
	// 18 px, making the middle row/column thick and the outline thin.
	const float ts = (Gui::GuiScale >= 1.5f) ? 2.0f : 1.0f;
	const float inv = Gui::InvGuiScale;
	const float icon = 9.0f * ts * inv;
	const float step = 8.0f * ts * inv;
	const float xx = 2.0f * ts * inv;
	const float yo0 = 2.0f * ts * inv;
	// Armour row: same row as the hearts, right-aligned like the
	// New 3DS Edition hunger bar — the last armour icon ends exactly
	// `xx` (the hearts' left margin) from the right edge. Fill stays
	// left-to-right (i=0 is the leftmost armour icon).
	const float armorX0 = (float)getGuiWidth() - xx - 9.0f * step - icon;

	int armor = minecraft->player->getArmorValue();
	for (int i = 0; i < Player::MAX_HEALTH / 2; i++) {
		float yo = yo0;
		int ip2 = i + i + 1;

		if (armor > 0) {
		    float xo = armorX0 + i * step;
		    if (ip2 < armor) blit(xo, yo, 16 + 2 * 9, 9 * 1, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		    else if (ip2 == armor) blit(xo, yo, 16 + 4 * 9, 9 * 1, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		    else if (ip2 > armor) blit(xo, yo, 16 + 0 * 9, 9 * 1, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		}

		int bg = 0;
		if (blink) bg = 1;
		float xo = xx + i * step;
		if (h <= 4) {
			yo += (random.nextInt(2) - 1) * ts * inv;
		}
		// One draw per layer: background, blink flash, foreground.
		blit(xo, yo, 16 + bg * 9, 9 * 0, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		if (blink) {
			if (ip2 < oh) blit(xo, yo, 16 + 6 * 9, 9 * 0, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
			else if (ip2 == oh) blit(xo, yo, 16 + 7 * 9, 9 * 0, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		}
		if (ip2 < h) blit(xo, yo, 16 + 4 * 9, 9 * 0, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		else if (ip2 == h) blit(xo, yo, 16 + 5 * 9, 9 * 0, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
	}
}

void Gui::renderBubbles() {
	if (minecraft->player->isUnderLiquid(Material::water)) {
		// Same whole-physical-pixel sizing as renderHearts (below the
		// hearts row: 2 + 9 + 1 texels from the top).
		const float ts = (Gui::GuiScale >= 1.5f) ? 2.0f : 1.0f;
		const float inv = Gui::InvGuiScale;
		const float icon = 9.0f * ts * inv;
		const float step = 8.0f * ts * inv;
		const float yo = 12.0f * ts * inv;
		int count = (int) std::ceil((minecraft->player->airSupply - 2) * 10.0f / Player::TOTAL_AIR_SUPPLY);
		int extra = (int) std::ceil((minecraft->player->airSupply) * 10.0f / Player::TOTAL_AIR_SUPPLY) - count;
		for (int i = 0; i < count + extra; i++) {
			float xo =  i * step + 2.0f * ts * inv;
			if (i < count) blit(xo, yo, 16, 9 * 2, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
			else blit(xo, yo, 16 + 9, 9 * 2, icon, icon, 9, 9, 1.0f, 1.0f/32.0f);
		}
	}
}

static OffsetPosTranslator posTranslator;
void Gui::onLevelGenerated() {
	if (Level* level = minecraft->level) {
		Pos p = level->getSharedSpawnPos();
		posTranslator = OffsetPosTranslator((float)-p.x, (float)-p.y, (float)-p.z);
	}
#ifdef __3DS__
	_minimapReady = false;
	_minimapChunkX = INT_MAX;
	_minimapChunkZ = INT_MAX;
#endif
}

void Gui::renderDebugInfo() {
	static char buf[256];
	float xx = minecraft->player->x;
	float yy = minecraft->player->y - minecraft->player->heightOffset;
	float zz = minecraft->player->z;
	posTranslator.to(xx, yy, zz);
	sprintf(buf, "pos: %3.1f, %3.1f, %3.1f\n", xx, yy, zz);
	Tesselator& t = Tesselator::instance;
	t.beginOverride();
	t.scale2d(InvGuiScale, InvGuiScale);
	minecraft->font->draw(buf, 2, 2, 0xffffff);
	t.resetScale();
	t.endOverrideAndDraw();
}

void Gui::renderSleepAnimation( const int screenWidth, const int screenHeight ) {
	int timer = minecraft->player->getSleepTimer();
	float amount = (float) timer / (float) Player::SLEEP_DURATION;
	if (amount > 1) {
		// waking up
		amount = 1.0f - ((float) (timer - Player::SLEEP_DURATION) / (float) Player::WAKE_UP_DURATION);
	}

	int color = (int) (220.0f * amount) << 24 | (0x101020);
	fill(0, 0, screenWidth, screenHeight, color);
}

void Gui::renderOnSelectItemNameText( const int screenWidth, Font* font, int ySlot ) {
	if(itemNameOverlayTime < 1.0f) {
		ItemInstance* item = minecraft->player->inventory->getSelected();
		if(item != NULL) {
			float x = float(screenWidth / 2 - font->width(item->getName()) / 2);
			float y = float(ySlot - 22);
			int alpha = 255;
			if(itemNameOverlayTime > 0.75) {
				float time = 0.25f - (itemNameOverlayTime - 0.75f);
				float percentage = cubeSmoothStep(time *  4, 0.0f, 1.0f);
				alpha = int(percentage * 255);
			}
			if(alpha != 0)
				font->drawShadow(item->getName(), x, y, 0x00ffffff + (alpha << 24));
		}
	}
}

void Gui::renderChatMessages( const int screenHeight, unsigned int max, bool isChatting, Font* font ) {
	//        if (minecraft.screen instanceof ChatScreen) {
	//            max = 20;
	//            isChatting = true;
	//        }
	//
	//        glEnable(GL_BLEND);
	//        glBlendFunc2(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	//        glDisable(GL_ALPHA_TEST);
	//
	//        glPushMatrix2();
	//        glTranslatef2(0, screenHeight - 48, 0);
	//        // glScalef2(1.0f / ssc.scale, 1.0f / ssc.scale, 1);
	glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	int baseY = screenHeight - 48;
	for (unsigned int i = 0; i < guiMessages.size() && i < max; i++) {
		if (guiMessages.at(i).ticks < 20 * 10 || isChatting) {
			float t = guiMessages.at(i).ticks / (20 * 10.0f);
			t = 1 - t;
			t = t * 10;
			if (t < 0) t = 0;
			if (t > 1) t = 1;
			t = t * t;
			int alpha = (int) (255 * t);
			if (isChatting) alpha = 255;

			if (alpha > 0) {
				const float x = 2;
				const float y = (float)(baseY - i * 9);
				std::string msg = guiMessages.at(i).message;
				this->fill(x, y - 1, x + MAX_MESSAGE_WIDTH, y + 8, (alpha / 2) << 24);
				glEnable(GL_BLEND);

				font->drawShadow(msg, x, y, 0xffffff + (alpha << 24));
			}
		}
	}
}

void Gui::renderToolBar( float a, int ySlot, const int screenWidth, float barAlpha ) {
	glColor4f2(1, 1, 1, .5);
	minecraft->textures->loadAndBindTexture("gui/gui.png");

	Inventory* inventory = minecraft->player->inventory;

	int xBase, yBase;
	getSlotPos(0, xBase, yBase);
	const float baseItemX = (float)xBase + 3;
	const int slotsWidth = 20 * getNumSlots();
	Tesselator& t = Tesselator::instance;

	// Left + right side of the selection bar (+ selection box when not dropping)
	if (_currentDropSlot >= 0 && inventory->getItem(_currentDropSlot)) {
		t.beginOverride();
		blit(xBase, yBase, 0, 0, slotsWidth, 22, 0, 0, barAlpha);
		blit(xBase + slotsWidth, yBase, 180, 0, 2, 22, 0, 0, barAlpha);
		t.endOverrideAndDraw();

		int x = xBase + 3 + _currentDropSlot * 20;
		int color = 0x8000ff00;
		int yy = (int)(17.0f * (_currentDropTicks + a) / DropTicks);

		if (_currentDropTicks >= 3) {
			glColor4f2(0, 1, 0, 0.5f);
		}
		fill(x, ySlot+16-yy, x+16, ySlot+16, color);
		blit(xBase-1 + 20*inventory->selected, yBase - 1, 0, 22, 24, 22);
	} else {
		t.beginOverride();
		blit(xBase, yBase, 0, 0, slotsWidth, 22, 0, 0, barAlpha);
		blit(xBase + slotsWidth, yBase, 180, 0, 2, 22, 0, 0, barAlpha);
		// Selection box stays opaque even when the bar is translucent.
		blit(xBase-1 + 20*inventory->selected, yBase - 1, 0, 22, 24, 22);
		t.endOverrideAndDraw();
	}
	glColor4f2(1, 1, 1, 1);

	// Flash a slot background
	if (_flashSlotId >= 0) {
		const float since = getTimeS() - _flashSlotStartTime;
		if (since > 0.2f) _flashSlotId = -1;
		else {
			int x = screenWidth / 2 - getNumSlots() * 10 + _flashSlotId * 20 + 2;
			int color = 0xffffff + (((int)(/*0x80 * since +*/ 0x51 - 0x50 * Mth::cos(10 * 6.28f * since))) << 24);
			//LOGI("Color: %.8x\n", color);
			fill(x, ySlot, x+16, ySlot+16, color);
		}
	}
	glColor4f2(1, 1, 1, 1);

	//static Stopwatch w;
	//w.start();

	t.beginOverride();

	float x = baseItemX;
	for (int i = 0; i < getNumSlots()-1; i++) {
		renderSlot(i, (int)x, ySlot, a);
		x += 20;
	}
	_inventoryNeedsUpdate = false;
	//_inventoryRc = t.end(_inventoryRc.vboId);

	//drawArrayVTC(_inventoryRc.vboId, _inventoryRc.vertexCount);

	//renderSlotWatch.stop();
	//renderSlotWatch.printEvery(100, "Render slots:");

	//int x = screenWidth / 2 + getNumSlots() * 10 + (getNumSlots()-1) * 20 + 2;
	blit(screenWidth / 2 + 10 * getNumSlots() - 20 + 4, ySlot + 6, 242, 252, 14, 4, 14, 4);

	minecraft->textures->loadAndBindTexture("gui/gui_blocks.png");
	t.endOverrideAndDraw();

	// Render damaged items (@todo: investigate if it's faster by drawing in same batch)
	glDisable2(GL_DEPTH_TEST);
	glDisable2(GL_TEXTURE_2D);
	t.beginOverride();
	x = baseItemX;
	for (int i = 0; i < getNumSlots()-1; i++) {
		ItemRenderer::renderGuiItemDecorations(minecraft->player->inventory->getItem(i), x, (float)ySlot);
		x += 20;
	}
	t.endOverrideAndDraw();
	glEnable(GL_DEPTH_TEST);
	glEnable(GL_TEXTURE_2D);

	//w.stop();
	//w.printEvery(100, "gui-slots");

	// Draw counts unscaled (1 texel = 1 device px) with the same
	// full dark outline as the top-screen hotbar (renderSlotText).
	// The old path drew under an extra 2*InvGuiScale matrix with a
	// drop shadow only: ~1.33 px/texel magnification sampled digits
	// unevenly and white-on-light icons (snowballs/glass) swallowed
	// the strokes -- garbled counts on HW.
	if (minecraft->gameMode->isSurvivalType()) {
		minecraft->textures->loadAndBindTexture(minecraft->font->getFontName());
		t.beginOverride();
		x = baseItemX;
		for (int i = 0; i < getNumSlots()-1; i++) {
			ItemInstance* item = minecraft->player->inventory->getItem(i);
			if (item && item->count > 1) {
				renderSlotText(item, x, (float)ySlot, true, true, 1.0f);
			}
			x += 20;
		}
		t.endOverrideAndDraw();
	}
}
