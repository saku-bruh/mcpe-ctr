#ifndef NET_MINECRAFT_CLIENT_RENDERER__MeshSnapshot_H__
#define NET_MINECRAFT_CLIENT_RENDERER__MeshSnapshot_H__

// MCPE_SECOND_CORE: immutable section snapshot copied on the main thread
// and meshed on the worker thread without touching Level. Stored range:
// x/z = section +/-1 halo (18, matching Region's clipping exactly), y =
// section +/-2 (20 -- Region does NOT clip y to the section, and face/AO/
// slab probes reach 2 cells past the section in y). Out-of-stored-range
// queries must not happen; SnapshotSource counts them (hash test logs).
// rawBright stores the UNDERLYING per-cell brightness (LevelChunk
// raw brightness, no slab propagation); SnapshotSource re-applies the
// propagation rule exactly like Region::computeRawBrightness.

#include <stdint.h>

static const int MCPE_SNAP_XZ = 18; // section (16) + halo (2)
static const int MCPE_SNAP_Y = 20;  // section (16) + 2 each side
static const int MCPE_SNAP_CELLS = MCPE_SNAP_XZ * MCPE_SNAP_Y * MCPE_SNAP_XZ;

struct MeshSnapshot
{
	int x0, y0, z0; // section origin (block coords, x0/z0 16-aligned)
	uint8_t tile[MCPE_SNAP_CELLS];
	uint8_t data[MCPE_SNAP_CELLS];
	int8_t rawBright[MCPE_SNAP_CELLS];
	// Bit per cell (index() order): underlying skyLight > 0. Lets the
	// snapshot source reproduce LevelChunk::touchedSky accounting.
	uint8_t skyBit[(MCPE_SNAP_CELLS + 7) / 8];
	int16_t heightmap[MCPE_SNAP_XZ * MCPE_SNAP_XZ]; // [lx*18+lz], lx = x-(x0-1)
	float brightnessRamp[16];
	int skyDarken;
	bool farPreview;

	MeshSnapshot()
		: x0(0), y0(0), z0(0), skyDarken(0), farPreview(false)
	{
	}

	// lx: x-(x0-1) in [0,18); ly: y-(y0-2) in [0,20); lz: z-(z0-1) in [0,18)
	static int index(int lx, int ly, int lz)
	{
		return ((lx * MCPE_SNAP_Y) + ly) * MCPE_SNAP_XZ + lz;
	}
};

// Per-layer captured vertices for one worker job.
static const int MCPE_MESH_MAX_VERTS = 16384;

struct MeshResult
{
	int counts[3]; // expanded triangle vertices per layer (0 = empty)
	bool rendered[3];
	bool overflow;
	bool skyLit;
	bool solidCached;
	bool solidValue;

	MeshResult() : overflow(false), skyLit(false), solidCached(false), solidValue(false)
	{
		counts[0] = counts[1] = counts[2] = 0;
		rendered[0] = rendered[1] = rendered[2] = false;
	}
};

#endif /*NET_MINECRAFT_CLIENT_RENDERER__MeshSnapshot_H__*/
