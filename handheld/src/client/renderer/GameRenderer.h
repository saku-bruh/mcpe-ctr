#ifndef NET_MINECRAFT_CLIENT_RENDERER__GameRenderer_H__
#define NET_MINECRAFT_CLIENT_RENDERER__GameRenderer_H__

//package net.minecraft.client.renderer;

#include "gles.h"
#include <cstddef>
#include "../../util/SmoothFloat.h"
#include "../../world/phys/Vec3.h"
#include "../gui/components/ImageButton.h"

class Minecraft;
class Entity;
class ItemInHandRenderer;
class LevelRenderer;

extern int g_stereoEyeCount;
extern float g_stereoSlider;
extern bool g_stereoNativeActive;

#ifdef __3DS__
// Explicit fog-end step (blocks) per viewDistance setting (0..3 -> 64/48/32/24).
// Single source of truth for fog, grid size, eviction and far plane.
float getMcpeFogEnd(int viewDistance);
// Creates the half-res offscreen target ONCE, outside any open frame
// (called from platform init). Idempotent; on failure the half-res path
// stays disabled for the session and rendering falls back to native.
void prepareLowResTop3ds(class Textures* textures);
#endif

class GameRenderer
{
public:
	GameRenderer(Minecraft* mc_);
	~GameRenderer();

	void pick(float a);

	void updateAllChunks();

	void zoomRegion(float zoom, float xa, float ya);
	void unZoomRegion();
	void setupGuiScreen(bool clearColorBuffer);
	void setupGuiScreen(bool clearColorBuffer, int targetWidth, int targetHeight);

	void tick(int nTick, int maxTick);
	void render(float a);
	void renderLevel(float a);
	void renderItemInHand(float a, int eye);

	void onGraphicsReset();

	void setupCamera(float a, int eye);
	void moveCameraToPlayer(float a);

	void setupClearColor(float a);
	float getFov(float a, bool applyEffects);
private:
	void setupFog(int i);

	void tickFov();

	void bobHurt(float a);
	void bobView(float a);

#ifdef __3DS__
	void renderDualScreen3ds(float a);
	void renderLevelTop3ds(float a);
#endif

	bool updateFreeformPickDirection(float a, Vec3& outDir);
	void prepareAndRenderClouds(LevelRenderer* levelRenderer, float a);

public:
	ItemInHandRenderer* itemInHandRenderer;

private:
	Minecraft* mc;

	float renderDistance;
	int _tick;
	Vec3 pickDirection;

	// smooth camera movement
	SmoothFloat smoothTurnX;
	SmoothFloat smoothTurnY;

	//    // third-person distance etc
	//    SmoothFloat smoothDistance = /*new*/ SmoothFloat();
	//    SmoothFloat smoothRotation = /*new*/ SmoothFloat();
	//    SmoothFloat smoothTilt = /*new*/ SmoothFloat();
	//    SmoothFloat smoothRoll = /*new*/ SmoothFloat();

	float thirdDistance;
	float thirdDistanceO;
	float thirdRotation;
	float thirdRotationO;
	float thirdTilt;
	float thirdTiltO;

	// zoom
	float zoom;
	float zoom_x;
	float zoom_y;

	// fov modification
	float fov, oFov;
	float fovOffset;
	float fovOffsetO;
	float _setupCameraFov;

	// roll modification
	float cameraRoll;
	float cameraRollO;

	float fr;
	float fg;
	float fb;

	float fogBrO, fogBr;

	float _rotX;
	float _rotY;
	float _rotXlast;
	float _rotYlast;
	float _lastTickT;

	void saveMatrices();
	float lastProjMatrix[16];
	float lastModelMatrix[16];

	// Scissor area that Minecraft::screen defines
	bool useScreenScissor;
	IntRectangle screenScissorArea;
};

#endif /*NET_MINECRAFT_CLIENT_RENDERER__GameRenderer_H__*/
