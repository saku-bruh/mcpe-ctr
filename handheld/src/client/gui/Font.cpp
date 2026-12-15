#include "Font.h" 

//#include "SharedConstants.h"
#include "../Options.h"
#include "Gui.h"
#include "../renderer/Textures.h"
#include "../renderer/Tesselator.h"
#include "../../AppPlatform.h"
#include "../../util/Mth.h"
#include <cstring>

namespace {
float getPlatformFontScale() {
#ifdef __3DS__
	// 1:1 texel-to-physical-pixel mapping: glyph texels are drawn at
	// 1/GuiScale GUI units, and the GUI is then scaled by GuiScale, so one
	// texel lands on exactly one physical pixel (the old 0.8 x 1.5 = 1.2
	// px/texel made glyph strokes uneven / crunched on every menu).
	return Gui::GuiScale > 0.0f ? 1.0f / Gui::GuiScale : 0.6667f;
#else
	return 1.0f;
#endif
}

// Shadow offset of exactly one physical pixel (in GUI units).
float shadowOffsetGui() {
#ifdef __3DS__
	return Gui::GuiScale > 0.0f ? 1.0f / Gui::GuiScale : 0.6667f;
#else
	return 1.0f;
#endif
}

float snapToPhysicalPixel(float v) {
#ifdef __3DS__
	return Gui::floorAlignToScreenPixel(v);
#else
	return v;
#endif
}

int scaleFontMetric(int value, float scale) {
	return (int)(value * scale + 0.5f);
}
}

Font::Font( Options* options, const std::string& name, Textures* textures )
:	options(options),
	fontTexture(0),
	fontName(name),
	index(0),
	count(0),
	_textures(textures),
	_x(0), _y(0),
	_cols(16), _rows(16),
	_charOffset(0),
	lineHeight(DefaultLineHeight)
{
	init(options);
}


//Font::Font( Options* options, const std::string& name, Textures* textures, int imgW, int imgH, int x, int y, int cols, int rows, unsigned char charOffset )
//:	options(options),
//	fontTexture(0),
//	fontName(name),
//	index(0),
//	count(0),
//	_textures(textures),
//	_x(x), _y(y),
//	_cols(cols), _rows(rows),
//	_charOffset(charOffset)
//{
//	init(options);
//}

void Font::onGraphicsReset()
{
	init(options);
}

void Font::init( Options* options )
{
	TextureId fontTexture = _textures->loadTexture(fontName);
	const TextureData* tex = _textures->getTemporaryTextureData(fontTexture);

	if (!tex)
		return;

	TextureData tempTex;
	if (tex->data == NULL && _textures->getPlatform() != NULL) {
		tempTex = _textures->getPlatform()->loadTexture(fontName, true);
		if (tempTex.data != NULL)
			tex = &tempTex;
	}

	unsigned char* rawPixels = tex->data;
	if (!rawPixels)
		return;

	const int numChars = _rows * _cols;
	for (int i = 0; i < numChars; i++) {
		int xt = i % _cols;
		int yt = i / _cols;

		int x = 7;
		for (; x >= 0; x--) {
			int xPixel = _x + xt * 8 + x;
			bool emptyColumn = true;
			for (int y = 0; y < 8 && emptyColumn; y++) {
				int yPixel = _y + (yt * 8 + y) * tex->w;
				unsigned char pixelalpha = rawPixels[(xPixel + yPixel) << 2];
				if (pixelalpha > 0) emptyColumn = false;
			}
			if (!emptyColumn) {
				break;
			}
		}

		if (i == ' ') x = 4 - 2;
		charWidths[i] = x + 2;
		fcharWidths[i] = (float) charWidths[i];
	}

	if (!tempTex.memoryHandledExternally && tempTex.data != NULL) {
		delete[] tempTex.data;
		tempTex.data = NULL;
	}

#if defined(USE_VBO) || defined (__CAFE__)
	return; // this <1
#endif

#ifndef USE_VBO
#ifndef __CAFE__
 	listPos = glGenLists(256 + 32);

	Tesselator& t = Tesselator::instance;
	for (int i = 0; i < 256; i++) {
		glNewList(listPos + i, GL_COMPILE);
		// @attn @huge @note: This is some dangerous code right here / Aron, added ^1
		t.begin();
		buildChar(i);
		t.end(false, -1);

		glTranslatef2((GLfloat)charWidths[i], 0.0f, 0.0f);
		glEndList();
	}

	for (int i = 0; i < 32; i++) {
		int br = ((i >> 3) & 1) * 0x55;
		int r = ((i >> 2) & 1) * 0xaa + br;
		int g = ((i >> 1) & 1) * 0xaa + br;
		int b = ((i >> 0) & 1) * 0xaa + br;
		if (i == 6) {
			r += 0x55;
		}
		bool darken = i >= 16;

		if (options->anaglyph3d) {
			int cr = (r * 30 + g * 59 + b * 11) / 100;
			int cg = (r * 30 + g * 70) / (100);
			int cb = (r * 30 + b * 70) / (100);

			r = cr;
			g = cg;
			b = cb;
		}

		// color = r << 16 | g << 8 | b;
		if (darken) {
			r /= 4;
			g /= 4;
			b /= 4;
		}

		glNewList(listPos + 256 + i, GL_COMPILE);
		glColor3f(r / 255.0f, g / 255.0f, b / 255.0f);
		glEndList();
	}
#endif
#endif
}

void Font::drawShadow( const std::string& str, float x, float y, int color )
{
	const float shadowOffset = shadowOffsetGui();
	draw(str, x + shadowOffset, y + shadowOffset, color, true);
	draw(str, x, y, color);
}
void Font::drawShadow( const char* str, float x, float y, int color )
{
	const float shadowOffset = shadowOffsetGui();
	draw(str, x + shadowOffset, y + shadowOffset, color, true);
	draw(str, x, y, color);
}

void Font::draw( const std::string& str, float x, float y, int color )
{
	draw(str, x, y, color, false);
}

void Font::draw( const char* str, float x, float y, int color )
{
	draw(str, x, y, color, false);
}

void Font::draw( const char* str, float x, float y, int color, bool darken )
{
#ifdef USE_VBO
	drawSlow(str, x, y, color, darken);
#endif
}

void Font::draw( const std::string& str, float x, float y, int color, bool darken )
{
#ifdef USE_VBO
	drawSlow(str, x, y, color, darken);
	return;
#endif

	if (str.empty()) return;

	if (darken) {
		int oldAlpha = color & 0xff000000;
		color = (color & 0xfcfcfc) >> 2;
		color += oldAlpha;
	}

	_textures->loadAndBindTexture(fontName);
	float r = ((color >> 16) & 0xff) / 255.0f;
	float g = ((color >> 8) & 0xff) / 255.0f;
	float b = ((color) & 0xff) / 255.0f;
	float a = ((color >> 24) & 0xff) / 255.0f;
	if (a == 0) a = 1;
	glColor4f2(r, g, b, a);

	static const std::string hex("0123456789abcdef");

	index = 0;
	glPushMatrix2();
	glTranslatef2((GLfloat)snapToPhysicalPixel(x), (GLfloat)snapToPhysicalPixel(y), 0.0f);
	const float scale = getScale();
	if (scale != 1.0f)
		glScalef2(scale, scale, 1.0f);
	for (unsigned int i = 0; i < str.length(); i++) {
		while (str.length() > i + 1 && str[i] == 0xfffd) {
			int cc = hex.find((char)tolower(str[i + 1]));
			if (cc < 0 || cc > 15) cc = 15;
			lists[index++] = listPos + 256 + cc + (darken ? 16 : 0);

			if (index == 1024) {
				count = index;
				index = 0;
#ifndef USE_VBO
#ifndef __CAFE__
				glCallLists(count, GL_UNSIGNED_INT, lists);
#endif
#endif
				count = 1024;
			}

			i += 2;
		}

		if (i < str.length()) {
			//int ch = SharedConstants.acceptableLetters.indexOf(str.charAt(i));
			char ch = str[i];
			if (ch >= 0) {
				//ib.put(listPos + ch + 32);
				lists[index++] = listPos + ch;
			}
		}

		if (index == 1024) {
			count = index;
			index = 0;
#ifndef USE_VBO
#ifndef __CAFE__
			glCallLists(count, GL_UNSIGNED_INT, lists);
#endif
#endif
			count = 1024;
		}
	}
	count = index;
	index = 0;
#ifndef USE_VBO
#ifndef __CAFE__
	glCallLists(count, GL_UNSIGNED_INT, lists);
#endif
#endif
	glPopMatrix2();
}

int Font::width( const std::string& str )
{
	int maxLen = 0;
	int len = 0;

	for (unsigned int i = 0; i < str.length(); i++) {
		if (str[i] == 0xfffd) { //'�'
			i++;
		} else {
			//int ch = SharedConstants.acceptableLetters.indexOf(str.charAt(i));
			//if (ch >= 0) {
			//    len += charWidths[ch + 32];
			//}
			if (str[i] == '\n') {
				if (len > maxLen) maxLen = len;
				len = 0;
			}
			else {
				int charWidth = charWidths[ (unsigned char) str[i] ];
				len += charWidth;
			}
		}
	}
	return scaleFontMetric(maxLen > len ? maxLen : len, getScale());
}

int Font::height( const std::string& str ) {
	int h = 0;
	bool hasLine = false;
	for (unsigned int i = 0; i < str.length(); ++i) {
		if (str[i] == '\n') hasLine = true;
		else {
			if (hasLine) h += lineHeight;
			hasLine = false;
		}
	}
	return scaleFontMetric(h, getScale());
}

std::string Font::sanitize( const std::string& str )
{
	std::string sanitized(str.length() + 1, 0);
	int j = 0;

	for (unsigned int i = 0; i < str.length(); i++) {
		if (str[i] == 0xfffd) { //'�'
			i++;
			//} else if (SharedConstants.acceptableLetters.indexOf(str.charAt(i)) >= 0) {
		} else {
			sanitized[j++] = str[i];
		}
	}
	return sanitized.erase(j);
}

void Font::drawWordWrap( const std::string& str, float x, float y, float w, int col )
{
	char* cstr = new char[str.length() + 1];
	strncpy(cstr, str.c_str(), str.length());
	cstr[str.length()] = 0;

	const char* lims = " \n\t\r";
	char* ptok = strtok(cstr, lims);

	std::vector<std::string> words;
	while (ptok != NULL) {
		words.push_back( ptok );
		ptok = strtok(NULL, lims);
	}

	delete[] cstr;

	int pos = 0;
	while (pos < (int)words.size()) {
		std::string line = words[pos++] + " ";
		while (pos < (int)words.size() && width(line + words[pos]) < w) {
			line += words[pos++] + " ";
		}
		drawShadow(line, x, y, col);
		y += getScaledLineHeight();
	}
}

std::string Font::clipToWidth( const std::string& str, int maxWidth )
{
	if (maxWidth <= 0 || str.empty()) return std::string();
	if (width(str) <= maxWidth) return str;
	// Откусываем символы с конца пока не влезет с многоточием.
	std::string clipped = str;
	while (!clipped.empty() && width(clipped + "...") > maxWidth) {
		clipped.erase(clipped.size() - 1);
	}
	return clipped + "...";
}

void Font::drawWordWrapClipped( const std::string& str, float x, float y, float w, float maxY, int col )
{
	if (str.empty()) return;

	// Crafting redraws one description until the selection or layout changes.
	static std::string text;
	static std::vector<std::string> lines;
	static float lastWidth, lastHeight, lastScale;
	static const Font* lastFont;
	if (text != str || lastWidth != w || lastHeight != maxY - y ||
		lastScale != getScale() || lastFont != this) {
		text = str;
		lastWidth = w;
		lastHeight = maxY - y;
		lastScale = getScale();
		lastFont = this;
		lines.clear();
		wrapClipped(str, y, w, maxY, lines);
	}
	if (lines.empty()) return;

	bindFontTexture();
	Tesselator& t = Tesselator::instance;
	t.beginOverride();
	for (const auto& line : lines) {
		drawShadowBatched(line.c_str(), x, y, col);
		y += getScaledLineHeight();
	}
	t.endOverrideAndDraw();
}

void Font::wrapClipped(const std::string& str, float y, float w, float maxY, std::vector<std::string>& lines)
{
	// Тот же разбор на слова, что и в обычном drawWordWrap.
	char* cstr = new char[str.length() + 1];
	strncpy(cstr, str.c_str(), str.length());
	cstr[str.length()] = 0;

	const char* lims = " \n\t\r";
	char* ptok = strtok(cstr, lims);

	std::vector<std::string> words;
	while (ptok != NULL) {
		words.push_back(ptok);
		ptok = strtok(NULL, lims);
	}
	delete[] cstr;

	const float lineH = (float)getScaledLineHeight();
	int pos = 0;
	while (pos < (int)words.size()) {
		// Если следующая строка уже не влезает по высоте — выходим.
		if (y + lineH > maxY) break;

		// Собираем строку по словам пока она не достигнет ширины w.
		std::string line = words[pos++] + " ";
		while (pos < (int)words.size() && width(line + words[pos]) < w) {
			line += words[pos++] + " ";
		}

		// Если это будет ПОСЛЕДНЯЯ влезающая строка, а слова ещё остались —
		// добавляем многоточие. Если оно само не помещается в ширину, режем
		// последнее слово пока не влезет.
		const bool isLastFitLine = (y + lineH * 2.0f) > maxY;
		if (isLastFitLine && pos < (int)words.size()) {
			while (!line.empty() && width(line + "...") >= w) {
				line.erase(line.size() - 1);
			}
			line += "...";
		}

		lines.push_back(line);
		y += lineH;
	}
}

void Font::drawSlow( const std::string& str, float x, float y, int color, bool darken /*= false*/ ) {
	drawSlow(str.c_str(), x, y, color, darken);
}
void Font::drawSlow( const char* str, float x, float y, int color, bool darken /*= false*/ )
{
	if (!str) return;
	x = snapToPhysicalPixel(x);
	y = snapToPhysicalPixel(y);

	if (darken) {
		int oldAlpha = color & 0xff000000;
		color = (color & 0xfcfcfc) >> 2;
		color += oldAlpha;
	}

	_textures->loadAndBindTexture(fontName);

	Tesselator& t = Tesselator::instance;
	glPushMatrix2();
	glTranslatef2((GLfloat)x, (GLfloat)y, 0.0f);
	const float scale = getScale();
	if (scale != 1.0f)
		glScalef2(scale, scale, 1.0f);
	t.begin();
	int alpha = (0xff000000 & color) >> 24;
	if (!alpha) alpha = 0xff;
	t.color((color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff, alpha);

	float xOffset = 0;
	float yOffset = 0;

	while (unsigned char ch = *(str++)) {
		if (ch == '\n') {
			xOffset = 0;
			yOffset += lineHeight;
		} else {
			buildChar(ch, xOffset, yOffset);
			xOffset += fcharWidths[ch];
		}
	}
	t.draw();
	glPopMatrix2();
}

void Font::bindFontTexture() {
	if (_textures)
		_textures->loadAndBindTexture(fontName);
}

void Font::drawBatched( const char* str, float x, float y, int color, bool darken /*= false*/ )
{
	if (!str || !*str) return;
	x = snapToPhysicalPixel(x);
	y = snapToPhysicalPixel(y);

	if (darken) {
		int oldAlpha = color & 0xff000000;
		color = (color & 0xfcfcfc) >> 2;
		color += oldAlpha;
	}

	Tesselator& t = Tesselator::instance;
	const float scale = getScale();
	const float invScale = (scale != 0.0f) ? (1.0f / scale) : 1.0f;
	t.scale2d(scale, scale);
	t.offset(x * invScale, y * invScale, 0.0f);

	int alpha = (0xff000000 & color) >> 24;
	if (!alpha) alpha = 0xff;
	t.color((color >> 16) & 0xff, (color >> 8) & 0xff, color & 0xff, alpha);

	float xOffset = 0;
	float yOffset = 0;
	while (unsigned char ch = *(str++)) {
		if (ch == '\n') {
			xOffset = 0;
			yOffset += lineHeight;
		} else {
			buildChar(ch, xOffset, yOffset);
			xOffset += fcharWidths[ch];
		}
	}

	t.resetScale();
	t.offset(0.0f, 0.0f, 0.0f);
}

void Font::drawShadowBatched( const char* str, float x, float y, int color )
{
	const float shadowOffset = shadowOffsetGui();
	drawBatched(str, x + shadowOffset, y + shadowOffset, color, true);
	drawBatched(str, x, y, color, false);
}

float Font::getScale() const {
	return getPlatformFontScale();
}

int Font::getScaledLineHeight() const {
	return scaleFontMetric(lineHeight, getScale());
}

void Font::buildChar( unsigned char i, float x /*= 0*/, float y /*=0*/ )
{
	// Space advances by fcharWidths like every glyph but draws nothing.
	if (i == ' ') return;

	Tesselator& t = Tesselator::instance;

	float ix = (float)((i & 15) * 8);
	float iy = (float)((i >> 4) * 8);

	// Draw only the glyph's own ink columns. charWidths[i] is the
	// rightmost ink column + 2, so ink spans charWidths[i]-1 columns.
	// The quad and the UV span shrink together (still 1 texel = 1 px),
	// so the quad never reaches the cell border — sampling there could
	// pull in pixel columns of the NEXT atlas cell (stray stems in
	// "Generating"/"Building" on the loading screen) — and consecutive
	// glyph quads no longer overlap (advance is charWidths[i], quad
	// is one texel narrower).
	float w = (float)(charWidths[i] - 1);
	if (w < 1.0f) w = 1.0f;
	if (w > 8.0f) w = 8.0f;

	float s = 8.00f; // char height in rows (ink may use all 8)
	float texSize = 128.0f;

	float u0 = (ix       / texSize);
    float u1 = ((ix + w) / texSize);
    float v0 = (iy       / texSize);
    float v1 = ((iy + 8) / texSize);

	// Shift the quad by -0.25 px in both axes (font-local units are
	// texels, and local->device is exactly 1:1 at every GuiScale, so
	// this is -0.25 physical px everywhere). Measured on the real
	// framebuffer (MCPE_TEST_FONT_GRID): with the quad edges exactly
	// on integer device pixels, float rounding in the transform chain
	// decides per glyph whether the edge texel column is covered —
	// right stems dropped on some glyphs (top screen) while the same
	// code bled a 9th column with the old 8-wide quads. At the -0.25
	// shift the sample points sit 0.25/0.75 px inside their texels
	// (never on an edge), leaving >=0.25 px margin for the different
	// rounding a real 2DS may do vs Azahar. UVs unchanged.
	const float pxShift = -0.25f;
	const float qx = x + pxShift;
	const float qy = y + pxShift;

	t.vertexUV(qx,     qy + s, 0,  u0, v1);
    t.vertexUV(qx + w, qy + s, 0,  u1, v1);
    t.vertexUV(qx + w, qy,     0,  u1, v0);
    t.vertexUV(qx,     qy,     0,  u0, v0);
}

#ifdef MCPE_TEST_FONT_GRID
// TEST ONLY (never in user builds): unsnapped glyph row over a black
// fill. x/y are GUI units (device px = x * GuiScale); fractional
// device positions pass through to buildChar exactly like drawSlow's
// transform minus the snap. The Gui hook dumps the framebuffer with
// glReadPixels; the host compares texel-exact against the atlas.
void Font::drawTestGrid(float x, float y, int firstCh, int lastCh, float fillW, float fillH)
{
	Tesselator& t = Tesselator::instance;
	glPushMatrix2();
	glTranslatef2(x, y, 0.0f);
	const float scale = getScale();
	if (scale != 1.0f)
		glScalef2(scale, scale, 1.0f);

	// Black fill (in font-local units: device px == local units at
	// the 1:1 mapping, so fillW/fillH in local units == device px).
	glDisable2(GL_TEXTURE_2D);
	glDisable2(GL_BLEND);
	glDisable2(GL_ALPHA_TEST);
	glDisable2(GL_DEPTH_TEST);
	t.begin();
	t.color(0, 0, 0);
	t.vertex(0, fillH, 0);
	t.vertex(fillW, fillH, 0);
	t.vertex(fillW, 0, 0);
	t.vertex(0, 0, 0);
	t.draw();

	_textures->loadAndBindTexture(fontName);
	glEnable2(GL_TEXTURE_2D);
	glEnable2(GL_ALPHA_TEST);
	glEnable2(GL_DEPTH_TEST);
	t.begin();
	t.color(255, 255, 255);
	float xOffset = 0;
	for (int ch = firstCh; ch <= lastCh; ch++) {
		buildChar((unsigned char)ch, xOffset, 0);
		xOffset += fcharWidths[ch];
	}
	t.draw();
	glPopMatrix2();
}
#endif

