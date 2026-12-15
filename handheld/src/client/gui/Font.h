#ifndef NET_MINECRAFT_CLIENT_GUI__Font_H__
#define NET_MINECRAFT_CLIENT_GUI__Font_H__

//package net.minecraft.client.gui;

#include <string>
#include <vector>
#include <cctype>

#include "../renderer/gles.h"

class Textures;
class Options;

class Font
{
public:
    Font(Options* options, const std::string& name, Textures* textures);
	//Font(Options* options, const std::string& name, Textures* textures, int imgW, int imgH, int x, int y, int cols, int rows, unsigned char charOffset);
	
	void init(Options* options);
	void onGraphicsReset();

	void draw(const char* str, float x, float y, int color);
    void draw(const std::string& str, float x, float y, int color);
	void draw(const char* str, float x, float y, int color, bool darken);
    void draw(const std::string& str, float x, float y, int color, bool darken);
	void drawShadow(const std::string& str, float x, float y, int color);
	void drawShadow(const char* str, float x, float y, int color);
	void drawBatched(const char* str, float x, float y, int color, bool darken = false);
	// Binds the font atlas (drawBatched does not bind). For callers
	// batching several drawBatched passes into one override batch.
	void bindFontTexture();
	void drawShadowBatched(const char* str, float x, float y, int color);
	const std::string& getFontName() const { return fontName; }
#ifdef MCPE_TEST_FONT_GRID
	// TEST ONLY: like drawSlow but with NO snap-to-pixel (fractional
	// device positions reach buildChar unchanged) over a black fill,
	// so a framebuffer dump can be compared texel-exact vs the atlas.
	void drawTestGrid(float x, float y, int firstCh, int lastCh, float fillW, float fillH);
#endif
	void drawWordWrap(const std::string& str, float x, float y, float w, int col);
	// Тот же word-wrap, но обрезает текст по высоте `maxY` (последняя видимая
	// строка получает многоточие, если ниже неё ещё есть содержимое). Нужно
	// чтобы описания предметов в крафте/печке не вылезали за рамки своего
	// контейнера.
	void drawWordWrapClipped(const std::string& str, float x, float y, float w, float maxY, int col);

	int width(const std::string& str);
	int height(const std::string& str);

	// Возвращает строку, обрезанную до `maxWidth` пикселей с добавлением "..."
	// если не помещается. Если помещается целиком — возвращает её как есть.
	// Используется на узких кнопках/тулбарах, чтобы текст не вылезал за рамки.
	std::string clipToWidth(const std::string& str, int maxWidth);

	static std::string sanitize(const std::string& str);
private:
	void wrapClipped(const std::string& str, float y, float w, float maxY, std::vector<std::string>& lines);
	float getScale() const;
	int getScaledLineHeight() const;
	void buildChar(unsigned char i, float x = 0, float y = 0);
	void drawSlow(const std::string& str, float x, float y, int color, bool darken = false);
	void drawSlow(const char* str, float x, float y, int color, bool darken = false);
public:
	int fontTexture;
	int lineHeight;
	static const int DefaultLineHeight = 10;
private:
	int charWidths[256];
	float fcharWidths[256];
	int listPos;

	int index;
	int count;
	GLuint lists[1024];

	std::string fontName;
	Textures* _textures;

	Options* options;

	int _x, _y;
	int _cols;
	int _rows;
	unsigned char _charOffset;
};

#endif /*NET_MINECRAFT_CLIENT_GUI__Font_H__*/
