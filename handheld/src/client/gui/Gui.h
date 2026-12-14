#ifndef NET_MINECRAFT_CLIENT_GUI__Gui_H__
#define NET_MINECRAFT_CLIENT_GUI__Gui_H__

//package net.minecraft.client.gui;

#include "GuiComponent.h"
#include "Font.h"
#include "../player/input/touchscreen/TouchAreaModel.h"
#include "../renderer/RenderChunk.h"
#include "../../util/Random.h"
#include "../IConfigListener.h"

class Minecraft;
class ItemInstance;
class Textures;
class Tesselator;
struct IntRectangle;

struct GuiMessage
{
	std::string message;
	int ticks;
};

typedef std::vector<GuiMessage> GuiMessageList;

class Gui: public GuiComponent, IConfigListener
{
public:
    Gui(Minecraft* minecraft);
	~Gui();

	int getSlotIdAt(int x, int y);
	void flashSlot(int slotId);
	bool isInside(int x, int y);
	RectangleArea getRectangleArea(int extendSide);
	void getSlotPos(int slot, int& posX, int& posY);
	int getNumSlots();

	void handleClick(int button, int x, int y);
	void handleKeyPressed( int key );

	void tick();
	void render(float a, bool mouseFree, int xMouse, int yMouse);
	int getGuiWidth() const;
	int getGuiHeight() const;
#ifdef __3DS__
	int getBottomGuiWidth() const;
	int getBottomGuiHeight() const;
	void renderTopHud(float a);
	void renderBottomHotbar(float a);
	void renderBottomDirt(float a);
	void renderHotbarOnTop(float a);
	void setBottomScreenLayout(bool enabled);
	void buildWorldMinimap();
	void renderWorldMinimap(float a);
	void renderCamZoneHint(float a);
	// Тач-кнопки нижнего экрана схем управления с кнопками (XYBA touch /
	// XYBA SELECT / C-Stick). getControlButtonRect — прямоугольник кнопки
	// в GUI-координатах (which: 1 = Jump, только XYBA touch; 2 = Inventory,
	// во всех кнопочных схемах; в XYBA SELECT/C-Stick — на всю ширину).
	// controlButtonAt — попадание тача (mouseX/Y в сыром Mouse-пространстве,
	// как у getSlotIdAt); возвращает 0 / 1 / 2.
	void getControlButtonRect(int which, int& x0, int& y0, int& x1, int& y1);
	int controlButtonAt(int mouseX, int mouseY);
#endif

	// barAlpha < 1 makes only the bar background translucent (top-screen
	// hotbar while a menu is open); items/counts/selection stay opaque.
	void renderToolBar( float a, int ySlot, const int screenWidth, float barAlpha = 1.0f );

	void renderChatMessages( const int screenHeight, unsigned int max, bool isChatting, Font* font );

	void renderOnSelectItemNameText( const int screenWidth, Font* font, int ySlot );

	void renderSleepAnimation( const int screenWidth, const int screenHeight );

	void renderBubbles();
	void renderHearts();
	void renderDebugInfo();

	void renderProgressIndicator( const bool isTouchInterface, const int screenWidth, const int screenHeight, float a, bool bowEquipped, bool itemInUse );

    void addMessage(const std::string& string);
	void postError(int errCode);

    void onGraphicsReset();
	void inventoryUpdated();

	void setNowPlaying(const std::string& string);
	void displayClientMessage(const std::string& messageId);
	void renderSlotText(const ItemInstance* item, float x, float y, bool hasFinite, bool shadow, float outlineDivisor = 1.0f);
	void texturesLoaded( Textures* textures );

	void onConfigChanged(const Config& config);
	void onLevelGenerated();

	void setScissorRect(const IntRectangle& rect);

	static float floorAlignToScreenPixel(float);
	static int itemCountItoa(char* buf, int count);
private:
	void renderInGameHud(float a, bool renderStatus, bool renderHotbar);
	int getHotbarYSlot(int screenHeight) const;
	void renderVignette(float br, int w, int h);
	void renderSlot(int slot, int x, int y, float a);
	void tickItemDrop();
	float cubeSmoothStep(float percentage, float min, float max);
public:
	float progress;
	std::string selectedName;
	static float InvGuiScale;
	static float GuiScale;
	static float ScissorScaleX;
	static float ScissorScaleY;

private:
#ifdef __3DS__
	bool _bottomScreenLayout;
#endif
	int MAX_MESSAGE_WIDTH;
	//ItemRenderer itemRenderer;
	GuiMessageList guiMessages;
	Random random;

	Minecraft* minecraft;
	int tickCount;
	float itemNameOverlayTime;
	std::string overlayMessageString;
	int overlayMessageTime;
	bool animateOverlayMessageColor;

	float tbr;

	RenderChunk _inventoryRc;
	bool _inventoryNeedsUpdate;
	
	int _flashSlotId;
	float _flashSlotStartTime;

	Font* _slotFont;
	int _numSlots;

	RenderChunk rcFeedbackOuter;
	RenderChunk rcFeedbackInner;

	// For dropping
	static const float DropTicks;
	float  _currentDropTicks;
	int    _currentDropSlot;

#ifdef __3DS__
	static const int kMinimapSize = 50;
	static const int kMinimapInnerSize = kMinimapSize - 2;
	static const int kMinimapTextureSize = 64;
	unsigned int _minimapPixels[kMinimapTextureSize * kMinimapTextureSize];
	unsigned int _minimapTexture;
	int _minimapChunkX;
	int _minimapChunkZ;
	bool _minimapReady;
	// Striped rebuild state: the 64x64 minimap texture is rebuilt over
	// several frames (16 rows/frame) instead of all at once, so walking
	// across a minimap boundary no longer hitches on one big rebuild+upload.
	int _minimapBuildRow;
	int _minimapBuildX;
	int _minimapBuildZ;
	bool _minimapBuilding;
#endif
};

#endif /*NET_MINECRAFT_CLIENT_GUI__Gui_H__*/
