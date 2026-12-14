#ifndef NET_MINECRAFT_CLIENT_RENDERER__Tesselator_H__
#define NET_MINECRAFT_CLIENT_RENDERER__Tesselator_H__

//package net.minecraft.client.renderer;

#include <map>
#include <vector>
#include "RenderChunk.h"
#include "gles.h"
#include "VertecDecl.h"

// MCPE_SECOND_CORE (CMake option, default off): when 0, MCPE_TESSELLATOR()
// expands to Tesselator::instance exactly as before this experiment.
#ifndef MCPE_SECOND_CORE
#define MCPE_SECOND_CORE 0
#endif
#if MCPE_SECOND_CORE
#define MCPE_TESSELLATOR() Tesselator::current()
#else
#define MCPE_TESSELLATOR() Tesselator::instance
#endif

extern const int VertexSizeBytes;

typedef VertexDeclPTC VERTEX;
typedef std::map<GLuint, GLsizei> IntGLMap;


class Tesselator
{
#ifdef __3DS__
    // 8 MB рабочего буфера. Прошлый 4 MB давал maxVertices=~87k, а worst-case
    // чанк 16³ с открытыми гранями и quad→tri разворачиванием в Tesselator
    // переваливает за 140k. При переполнении исходный код звал clear() уже
    // ПОСЛЕ записи нового вертекса — то есть писал в чужую память, а потом
    // обнулял счётчики. Это и давало "случайные" растянутые треугольники.
    static const int MAX_MEMORY_USE = 8 * 1024 * 1024;
#else
    static const int MAX_MEMORY_USE = 16 * 1024 * 1024;
#endif
    static const int MAX_FLOATS = MAX_MEMORY_USE / 4 / 2;

	Tesselator(int size);

public:
	static const int ACCESS_DYNAMIC = 1;
	static const int ACCESS_STATIC = 2;

	static Tesselator instance;

	// MCPE_SECOND_CORE: worker-thread Tesselator. current() returns the
	// thread-local override when set (mesh worker), else instance. Main
	// thread never sets it, so main-thread behaviour is unchanged.
	static Tesselator& current();
	static void setCurrentForThread(Tesselator* t);
	// Factory for a worker-owned instance (ctor is private).
	static Tesselator* makeWorkerInstance(int maxMemoryBytes);
	// Capture mode (worker/hash-test only): end() copies the vertex array
	// into the per-layer buffers for this session instead of touching GL.
	// Layer index advances per end() call; overflow latches a flag.
	void beginCaptureSession(VERTEX* layerBufs[3], const int layerMaxVerts[3]);
	bool captureOverflowed() const { return _captureOverflow; }
	int captureLayerCount(int layer) const { return _captureCounts[layer]; }
	bool isCaptureMode() const { return _captureMode; }

	~Tesselator();

	void init();
    void clear();

    void begin();
    void begin(int mode);
	void draw();
	RenderChunk end(bool useMine, int bufferId);

	void color(int c);
	void color(int c, int alpha);
    void color(float r, float g, float b);
    void color(float r, float g, float b, float a);
    void color(int r, int g, int b);
    void color(int r, int g, int b, int a);
    void color(char r, char g, char b);
	void colorABGR( int c );

	void normal(float x, float y, float z);
	void voidBeginAndEndCalls(bool doVoid);
	
	void tex(float u, float v);
    
	void vertex(float x, float y, float z);
	void vertexUV(float x, float y, float z, float u, float v);
	
	void scale2d(float x, float y);
	void resetScale();

    void noColor();
	void enableColor();
private:
	void setAccessMode(int mode);
public:

    void offset(float xo, float yo, float zo);
	void offset(const Vec3& v);
    void addOffset(float x, float y, float z);
	void addOffset(const Vec3& v);

	int getVboCount();

	// Detach the current batch's vertices into `out` (appended) WITHOUT
	// drawing or uploading, and reset for the next begin(). Used by
	// resumable chunk rebuilds: emit a slice, takeBatch() it into CPU
	// accumulators, upload once at completion. No-op if not tesselating.
	void takeBatch(std::vector<VERTEX>& out);

	int getColor();

	__inline void beginOverride() {
		begin();
		voidBeginAndEndCalls(true);
	}
	__inline void endOverrideAndDraw() {
		voidBeginAndEndCalls(false);
		draw();
	}
	__inline bool isOverridden() {
		return _voidBeginEnd;
	}
	__inline RenderChunk endOverride(int bufferId) {
		voidBeginAndEndCalls(false);
		return end(true, bufferId);
	}

private:
	Tesselator(const Tesselator& rhs) {}
	Tesselator& operator=(const Tesselator& rhs) { return *this; }
	VERTEX* _varray;

	int vertices;

	float xo, yo, zo;
	float u, v;
	unsigned int _color;
	int _normal;
	float _sx, _sy;

	bool hasColor;
	bool hasTexture;
	bool hasNormal;
	bool _noColor;
	bool _voidBeginEnd;

	int p;
	int count;

	bool tesselating;

	bool vboMode;
	int vboCounts;
	int vboId;
	GLuint* vboIds;

	int size;
	int totalSize;
	int maxVertices;

	int mode;
	int accessMode;

	IntGLMap map;

	// Capture session state (see beginCaptureSession).
	bool _captureMode;
	VERTEX* _captureBufs[3];
	int _captureMax[3];
	int _captureCounts[3];
	int _captureLayer;
	bool _captureOverflow;
};

#endif /*NET_MINECRAFT_CLIENT_RENDERER__Tesselator_H__*/
