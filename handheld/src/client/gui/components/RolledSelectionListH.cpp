#include "RolledSelectionListH.h"
#include "../../Minecraft.h"
#include "../../renderer/Tesselator.h"
#include "../../renderer/gles.h"
#include "../../../platform/input/Mouse.h"
#include "../../../platform/input/Multitouch.h"
#include "../../../util/Mth.h"
#include "../../renderer/Textures.h"
#ifdef __3DS__
#include "../Gui.h"
#endif
#include <cmath>
#include <cstring>


RolledSelectionListH::RolledSelectionListH( Minecraft* minecraft, int width, int height, int x0, int x1, int y0, int y1, int itemWidth )
:	motionMode(MOTION_IDLE),
	minecraft(minecraft),
	width(width),
	height(height),
	x0((float)x0),
	x1((float)x1),
	y0((float)y0),
	y1((float)y1),
	itemWidth(itemWidth),
	selectionX(-1),
	lastSelectionTime(0),
	lastSelection(-1),
	renderSelection(true),
	doRenderHeader(false),
	headerWidth(0),
	dragState(DRAG_OUTSIDE),
	xDrag(0.0f),
	xo(0.0f),
	xoo(0.0f),
	xInertia(0.0f),
	_componentSelected(false),
	_renderTopBorder(true),
	_renderBottomBorder(true),
	_lastxoo(0),
	_xinertia(0),
	lastRenderMs(0),
	dragLastX(0.0f),
	dragLastMs(0),
	glideVel(0.0f),
	snapFrom(0.0f),
	snapTo(0.0f),
	snapStartMs(0),
	snapDurMs(0),
	velSampleCount(0)
{
	xo = xoo = (float)(itemWidth-width) * 0.5f;
	_lastxoo = xoo;
}

void RolledSelectionListH::setRenderSelection( bool _renderSelection )
{
	renderSelection = _renderSelection;
}

void RolledSelectionListH::setComponentSelected(bool selected) {
	_componentSelected = selected;
}

void RolledSelectionListH::setRenderHeader( bool _renderHeader, int _headerHeight )
{
	doRenderHeader = _renderHeader;
	headerWidth = _headerHeight;

	if (!doRenderHeader) {
		headerWidth = 0;
	}
}

int RolledSelectionListH::getMaxPosition()
{
	return getNumberOfItems() * itemWidth + headerWidth;
}

int RolledSelectionListH::getItemAtPosition( int x, int y )
{
	int clickSlotPos = (int)(x - x0 - headerWidth + (int) xo - 4);
	int isInsideY = y >= y0 && y <= y1;
	return isInsideY? getItemAtXPositionRaw(clickSlotPos) : -1;
}

int RolledSelectionListH::getItemAtXPositionRaw(int x) {
	int slot = x / itemWidth;
	bool isInsideX = slot >= 0 && x >= 0 && slot < getNumberOfItems();
	return isInsideX? slot : -1;
}

bool RolledSelectionListH::capXPosition()
{
	const float MinX = (float)(itemWidth-width)/2;
	const float MaxX = MinX + (getNumberOfItems()-1) * itemWidth;
	if (xo < MinX) { xo = MinX; xInertia = 0; glideVel = 0; return true; }
	if (xo > MaxX) { xo = MaxX; xInertia = 0; glideVel = 0; return true; }
	return false;
}

void RolledSelectionListH::cancelMotion()
{
	motionMode = MOTION_IDLE;
	glideVel = 0.0f;
	xInertia = 0.0f;
	_xinertia = 0.0f;
}

float RolledSelectionListH::snapTargetXoForIndex(int index)
{
	const int n = getNumberOfItems();
	if (n <= 0) return xo;
	if (index < 0) index = 0;
	if (index > n - 1) index = n - 1;
	return (float)(itemWidth - width) * 0.5f + (float)(index * itemWidth);
}

int RolledSelectionListH::nearestIndexForOffset(float xoPos)
{
	const int n = getNumberOfItems();
	if (n <= 0) return 0;
	const float minX = (float)(itemWidth - width) * 0.5f;
	int idx = (int)std::floor((xoPos - minX) / (float)itemWidth + 0.5f);
	if (idx < 0) idx = 0;
	if (idx > n - 1) idx = n - 1;
	return idx;
}

void RolledSelectionListH::startSnapTo(float targetXo, int durMs)
{
	// Clamp to the same bounds capXPosition() uses.
	const float MinX = (float)(itemWidth-width)/2;
	const float MaxX = MinX + (getNumberOfItems()-1) * itemWidth;
	if (targetXo < MinX) targetXo = MinX;
	if (targetXo > MaxX) targetXo = MaxX;

	glideVel = 0.0f;
	xInertia = 0.0f;
	_xinertia = 0.0f;
	if (Mth::abs(targetXo - xo) < 0.5f) {
		xo = targetXo;
		motionMode = MOTION_IDLE;
		return;
	}
	snapFrom = xo;
	snapTo = targetXo;
	snapStartMs = getTimeMs();
	snapDurMs = durMs < 1 ? 1 : durMs;
	motionMode = MOTION_SNAP;
}

float RolledSelectionListH::releaseVelocityPxPerSec() const
{
	if (velSampleCount < 2) return 0.0f;
	const int newestT = velSampleT[velSampleCount - 1];
	const float newestX = velSampleX[velSampleCount - 1];
	int oldest = velSampleCount - 1;
	while (oldest > 0 && (newestT - velSampleT[oldest - 1]) <= 120)
		oldest--;
	const float dt = (float)(newestT - velSampleT[oldest]) * 0.001f;
	if (dt < 0.02f) return 0.0f;
	float velMouse = (newestX - velSampleX[oldest]) / dt;
	if (velMouse > 3000.0f) velMouse = 3000.0f;
	if (velMouse < -3000.0f) velMouse = -3000.0f;
	// xo moves opposite to the finger.
	return -velMouse;
}

void RolledSelectionListH::tick() {
	// Motion is integrated in render() from real elapsed time now; tick()
	// only exists so subclasses can sync selection state once settled.
	xoo = xo;
	_lastxoo = xoo;
}

float RolledSelectionListH::getPos(float alpha) {
	(void)alpha;
	return xo;
}

static float easeInOutQuad(float t)
{
	if (t < 0.5f) return 2.0f * t * t;
	const float u = -2.0f * t + 2.0f;
	return 1.0f - (u * u) * 0.5f;
}

static int snapDurationForDistance(float distPx)
{
	int d = (int)(Mth::abs(distPx) * 1.5f);
	if (d < 80) d = 80;
	if (d > 300) d = 300;
	return d;
}

void RolledSelectionListH::render( int xm, int ym, float a )
{
	(void)a;
	renderBackground();

	const int nowMs = getTimeMs();
	float dtSec = 0.0f;
	if (lastRenderMs != 0) {
		const int dms = nowMs - lastRenderMs;
		if (dms > 0) dtSec = (float)dms * 0.001f;
		if (dtSec > 0.1f) dtSec = 0.1f;
	}
	lastRenderMs = nowMs;

	const bool down = Mouse::isButtonDown(MouseAction::ACTION_LEFT);
	const bool insideY = (ym >= y0 && ym <= y1);

	// On 3DS the touch X is available at physical-pixel resolution via Mouse;
	// the int xm passed in is truncated to whole GUI pixels (2-3 physical px
	// steps), which made slow drags step visibly. Use the float position for
	// dragging only; tap/slot logic below keeps using xm exactly as before.
	float mouseXF = (float)xm;
#ifdef __3DS__
	if (down)
		mouseXF = (float)Mouse::getX() * Gui::InvGuiScale;
#endif

	auto pushVelSample = [this](float x, int t) {
		if (velSampleCount >= 6) {
			std::memmove(&velSampleX[0], &velSampleX[1],
					sizeof(float) * (6 - 1));
			std::memmove(&velSampleT[0], &velSampleT[1],
					sizeof(int) * (6 - 1));
			velSampleCount = 5;
		}
		velSampleX[velSampleCount] = x;
		velSampleT[velSampleCount] = t;
		velSampleCount++;
	};

	if (down && insideY) {
		touched();
		if (motionMode != MOTION_DRAG) {
			motionMode = MOTION_DRAG;
			glideVel = 0.0f;
			xInertia = 0.0f;
			_xinertia = 0.0f;
			lastSelectionTime = nowMs;
			lastSelection = getItemAtPosition(xm, height/2);
			selectStart(lastSelection, 0, 0);
			selectionX = xm;
			dragLastX = mouseXF;
			dragLastMs = nowMs;
			velSampleCount = 0;
			pushVelSample(mouseXF, nowMs);
		} else {
			xo -= (mouseXF - dragLastX);
			pushVelSample(mouseXF, nowMs);
			dragLastX = mouseXF;
			dragLastMs = nowMs;
		}
		dragState = DRAG_NORMAL;
		capXPosition();
	} else {
		if (motionMode == MOTION_DRAG) {
			// Finger released (or slid out of the list band while down).
			const bool tapWindow = (nowMs - lastSelectionTime) < 300;
			const float vel = releaseVelocityPxPerSec(); // px/sec applied to xo
			dragState = NO_DRAG;
			if (!down && tapWindow) {
				int slot = getItemAtPosition(xm, height/2);
				if (slot >= 0 && slot == lastSelection &&
						Mth::abs((float)xm - (float)selectionX) < 10.0f) {
					cancelMotion();
					selectItem(slot, false);
				} else {
					selectCancel();
					if (Mth::abs(vel) > 1.0f) {
						glideVel = vel;
						motionMode = MOTION_GLIDE;
					} else {
						float target = snapTargetXoForIndex(nearestIndexForOffset(xo));
						startSnapTo(target, snapDurationForDistance(target - xo));
					}
				}
			} else if (!down) {
				selectCancel();
				if (Mth::abs(vel) > 1.0f) {
					glideVel = vel;
					motionMode = MOTION_GLIDE;
				} else {
					float target = snapTargetXoForIndex(nearestIndexForOffset(xo));
					startSnapTo(target, snapDurationForDistance(target - xo));
				}
			} else {
				// Still down but outside the band: freeze in place.
				selectCancel();
				cancelMotion();
			}
		}

		if (motionMode == MOTION_GLIDE) {
			xo += glideVel * dtSec;
			glideVel *= std::exp(-3.0f * dtSec);
			capXPosition(); // zeroes glideVel at the bounds
			if (Mth::abs(glideVel) < 40.0f) {
				float target = snapTargetXoForIndex(nearestIndexForOffset(xo));
				startSnapTo(target, snapDurationForDistance(target - xo));
			}
		} else if (motionMode == MOTION_SNAP) {
			const int elapsed = nowMs - snapStartMs;
			if (elapsed >= snapDurMs) {
				xo = snapTo;
				motionMode = MOTION_IDLE;
			} else {
				float t = (float)elapsed / (float)snapDurMs;
				xo = snapFrom + (snapTo - snapFrom) * easeInOutQuad(t);
			}
		}
		if (!down)
			dragState = NO_DRAG;
	}
	xDrag = mouseXF;
	xoo = xo;
	xInertia = (motionMode == MOTION_GLIDE) ? glideVel : 0.0f;
	_xinertia = xInertia;

	int itemCount = getNumberOfItems();

	Tesselator& t = Tesselator::instance;

	float by0 = _renderTopBorder?    y0 : 0;
	float by1 = _renderBottomBorder? y1 : height;

	minecraft->textures->loadAndBindTexture("gui/background.png");
	glColor4f2(1.0f, 1, 1, 1);
	float s = 32;
	t.begin();
	t.color(0x202020);
	t.vertexUV(x0, by1, 0, (x0 + (int) xo) / s, by1 / s);
	t.vertexUV(x1, by1, 0, (x1 + (int) xo) / s, by1 / s);
	t.vertexUV(x1, by0, 0, (x1 + (int) xo) / s, by0 / s);
	t.vertexUV(x0, by0, 0, (x0 + (int) xo) / s, by0 / s);
	t.draw();

	const int HalfHeight = 48;

	if (getNumberOfItems() == 0) xo = 0;

	int rowY = (int)(height / 2 - HalfHeight + 8);
	float rowBaseX = x0 - xo;

	if (doRenderHeader) {
		renderHeader((int)rowBaseX, rowY, t);
	}

	for (int i = 0; i < itemCount; i++) {

		float x = rowBaseX + (float)(i) * (float)itemWidth + (float)headerWidth;
		float h = (float)itemWidth;

		if (x > x1 || (x + h) < x0) {
			continue;
		}

		if (renderSelection && isSelectedItem(i)) {
			float selY0 = height / 2.0f - HalfHeight - 4;
			float selY1 = height / 2.0f + HalfHeight - 4;
			glColor4f2(1, 1, 1, 1);
			glDisable2(GL_TEXTURE_2D);

			int ew = 0;
			int color = 0x808080;
			if (_componentSelected) {
				ew = 0;
				color = 0x7F89BF;
			}
			t.begin();
			t.color(color);
			t.vertex(x - 1 - ew, selY0 - ew, 0);
			t.vertex(x - 1 - ew, selY1 + ew, 0);
			t.vertex(x + h + 1 + ew, selY1 + ew, 0);
			t.vertex(x + h + 1 + ew, selY0 - ew, 0);

			t.color(0x000000);
			t.vertex(x, selY0 + 1,  0);
			t.vertex(x, selY1 - 1,  0);
			t.vertex(x + h, selY1 - 1, 0);
			t.vertex(x + h, selY0 + 1, 0);

			t.draw();
			glEnable2(GL_TEXTURE_2D);
		}
		renderItem(i, x, rowY, (int)h, t);
	}

	glDisable2(GL_DEPTH_TEST);

	if (_renderTopBorder)
		renderHoleBackground(0, y0, 255, 255);
	if (_renderBottomBorder)
		renderHoleBackground(y1, (float)height, 255, 255);

	glEnable2(GL_DEPTH_TEST);
}

void RolledSelectionListH::renderHoleBackground( /*float x0, float x1,*/ float y0, float y1, int a0, int a1 )
{
	Tesselator& t = Tesselator::instance;
	minecraft->textures->loadAndBindTexture("gui/background.png");
	glColor4f2(1, 1, 1, 1);
	float s = 32;
	t.begin();
	t.color(0x505050, a1);
	t.vertexUV(0, y1, 0, 0, y1 / s);
	t.vertexUV((float)width, y1, 0, width / s, y1 / s);
	t.color(0x505050, a0);
	t.vertexUV((float)width, y0, 0, width / s, y0 / s);
	t.vertexUV(0, y0, 0, 0, y0 / s);
	t.draw();
}

void RolledSelectionListH::touched()
{
}
