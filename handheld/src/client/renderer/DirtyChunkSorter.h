#ifndef NET_MINECRAFT_CLIENT_RENDERER__DirtyChunkSorter_H__
#define NET_MINECRAFT_CLIENT_RENDERER__DirtyChunkSorter_H__

//package net.minecraft.client.renderer;

#include "../../world/entity/Entity.h"
#include "Chunk.h"
#include <math.h>

class DirtyChunkSorter
{
    Entity* cameraEntity;
    // Unit movement direction (prev->current pos), zero when idle.
    float moveX, moveZ;

    float score(Chunk* c) const {
        if (!c || !cameraEntity)
            return 1e30f;
        float d = c->distanceToSqr(cameraEntity);
        if (!(d >= 0.0f)) // NaN guard: corrupt coords must not break ordering
            return 1e30f;
        if (moveX == 0.0f && moveZ == 0.0f)
            return d;
        const float dx = (c->x + c->xs * 0.5f) - cameraEntity->x;
        const float dz = (c->z + c->zs * 0.5f) - cameraEntity->z;
        const float len = sqrtf(dx * dx + dz * dz);
        if (len <= 0.0001f)
            return d;
        const float facing = (dx * moveX + dz * moveZ) / len; // cos angle
        const float ahead = facing > 0.0f ? facing : 0.0f;
        // Sections ahead get up to 35% distance credit so they build
        // before equally-distant sections behind the player.
        return d * (1.0f - 0.35f * ahead);
    }

public:
    DirtyChunkSorter(Entity* cameraEntity) {
        this->cameraEntity = cameraEntity;
        float mx = 0.0f, mz = 0.0f;
        if (cameraEntity) {
            mx = cameraEntity->x - cameraEntity->xo;
            mz = cameraEntity->z - cameraEntity->zo;
            if (!(mx >= -1e30f && mx <= 1e30f)) mx = 0.0f;
            if (!(mz >= -1e30f && mz <= 1e30f)) mz = 0.0f;
        }
        const float len = sqrtf(mx * mx + mz * mz);
        if (len > 0.0001f) {
            moveX = mx / len;
            moveZ = mz / len;
        } else {
            moveX = 0.0f;
            moveZ = 0.0f;
        }
    }

	// @attn: c0 > c1
    bool operator() (Chunk* c0, Chunk* c1) {
        if (!c0 || !c1)
            return c0 != NULL && c1 == NULL;
        bool i0 = c0->visible;
        bool i1 = c1->visible;
        if (i0 && !i1) return false; //  1;
        if (i1 && !i0) return true;  // -1;

        float d0 = score(c0);
        float d1 = score(c1);

        if (d0 < d1) return false;  //  1;
        if (d0 > d1) return true;   // -1;

        return c0->id > c1->id;// ? -1 : 1;
    }
};

#endif /*NET_MINECRAFT_CLIENT_RENDERER__DirtyChunkSorter_H__*/
