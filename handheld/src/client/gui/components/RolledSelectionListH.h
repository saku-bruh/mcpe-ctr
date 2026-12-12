#ifndef NET_MINECRAFT_CLIENT_GUI_COMPONENTS__RolledSelectionListH_H__
#define NET_MINECRAFT_CLIENT_GUI_COMPONENTS__RolledSelectionListH_H__

#include "../GuiComponent.h"
class Minecraft;
class Tesselator;


class RolledSelectionListH : public GuiComponent
{
	static const int NO_DRAG		= -1;
	static const int DRAG_OUTSIDE	= -2;
	static const int DRAG_NORMAL	=  0;
public:
	RolledSelectionListH(Minecraft* minecraft, int width, int height, int x0, int x1, int y0, int y1, int itemWidth);

	virtual int getItemAtPosition(int x, int y);

	virtual bool capXPosition();

	virtual void tick();
	virtual void render(int xm, int ym, float a);
	virtual void renderHoleBackground(/*float x0, float x1,*/ float y0, float y1, int a0, int a1);
	virtual void setRenderSelection(bool _renderSelection);
	virtual void setComponentSelected(bool selected);
protected:
	void setRenderHeader(bool _renderHeader, int _headerHeight);

	virtual int getNumberOfItems() = 0;
	virtual void selectStart(int item, int localX, int localY) {}
	virtual void selectCancel() {}
	virtual void selectItem(int item, bool doubleClick) = 0;
	virtual bool isSelectedItem(int item) = 0;

	virtual int getMaxPosition();
	virtual float getPos(float alpha);
	virtual void touched();

	virtual void renderItem(int i, float x, int y, int h, Tesselator& t) = 0;
	virtual void renderHeader(int x, int y, Tesselator& t) {}
	virtual void renderBackground() = 0;
	virtual void renderDecorations(int mouseX, int mouseY) {}

	virtual void clickedHeader(int headerMouseX, int headerMouseY) {}
	int getItemAtXPositionRaw(int x);

	// --- Motion model (render-rate integrated, dt-based) ---
	// All horizontal movement (drag, glide/inertia, snap-to-item) is advanced
	// once per render() call from the real elapsed time. The old model split
	// the work between tick() (20 Hz) and getPos(alpha) interpolation, which
	// made swiping judder badly: the interpolated position jumped back at
	// every tick boundary. Subclasses no longer drive tweens in tick();
	// they only sync their selectedItem when the base reports the list idle.
	enum MotionMode {
		MOTION_IDLE = 0,
		MOTION_DRAG,
		MOTION_GLIDE,
		MOTION_SNAP
	};
	MotionMode motionMode;
	bool isMotionActive() const { return motionMode != MOTION_IDLE; }
	float getSnapTargetXo() const { return snapTo; }
	bool isDragging() const { return motionMode == MOTION_DRAG; }
	float getXo() const { return xo; }
	void cancelMotion();
	// Item i is centred when xo == snapTargetXoForIndex(i).
	float snapTargetXoForIndex(int index);
	int nearestIndexForOffset(float xoPos);
	void startSnapTo(float targetXo, int durMs);
protected:
	Minecraft* minecraft;

	float x0;
	float x1;
	int itemWidth;
	int width;
	int height;
//private:
	float y0;
	float y1;

	int dragState;
	float xDrag;
	float xo;
	float xoo;
	float xInertia;
	float _xinertia;

	int selectionX;
	bool renderSelection;
	bool _componentSelected;

	bool _renderTopBorder;
	bool _renderBottomBorder;

private:
	int headerWidth;
	bool doRenderHeader;
	long lastSelectionTime;
	int lastSelection;

	float _lastxoo;

	// Motion state (see above).
	int lastRenderMs;
	float dragLastX;
	int dragLastMs;
	float glideVel;        // px/sec applied to xo during MOTION_GLIDE
	float snapFrom, snapTo;
	int snapStartMs, snapDurMs;
	// Ring of recent drag samples for release-velocity estimation.
	float velSampleX[6];
	int velSampleT[6];
	int velSampleCount;
	float releaseVelocityPxPerSec() const;
};

#endif /*NET_MINECRAFT_CLIENT_GUI_COMPONENTS__RolledSelectionListH_H__*/
