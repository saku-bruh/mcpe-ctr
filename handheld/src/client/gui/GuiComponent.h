#ifndef NET_MINECRAFT_CLIENT_GUI__GuiComponent_H__
#define NET_MINECRAFT_CLIENT_GUI__GuiComponent_H__

//package net.minecraft.client.gui;

#include <string>
class Font;
class Minecraft;

class GuiComponent
{
public:
	GuiComponent();
	virtual ~GuiComponent();

	void drawString(Font* font, const std::string& str, int x, int y, int color);
	void drawCenteredString(Font* font, const std::string& str, int x, int y, int color);

	// alpha scales the vertex colour (1 = opaque). Used by the translucent
	// top-screen hotbar; default keeps every existing call site opaque.
	// edgeTrim (float blit only): texels trimmed from the right/bottom UV
	// edges to stop neighbour-cell bleed at fractional scales. Default
	// 0.5 texel; whole-physical-pixel icons pass a much smaller trim so
	// their texels stay even (see renderHearts).
	void blit(int x, int y, int sx, int sy, int w, int h, int sw=0, int sh=0, float alpha=1.0f);
	void blit(float x, float y, int sx, int sy, float w, float h, int sw=0, int sh=0, float alpha=1.0f, float edgeTrim=0.5f);

protected:
    void fill(int x0, int y0, int x1, int y1, int col);
	void fill(float x0, float y0, float x1, float y1, int col);
    void fillGradient(int x0, int y0, int x1, int y1, int col1, int col2);
	void fillGradient(float x0, float y0, float x1, float y1, int col1, int col2);
	void fillHorizontalGradient(int x0, int y0, int x1, int y1, int col1, int col2);
	void fillHorizontalGradient(float x0, float y0, float x1, float y1, int col1, int col2);

	float blitOffset;
	
};

#endif /*NET_MINECRAFT_CLIENT_GUI__GuiComponent_H__*/
