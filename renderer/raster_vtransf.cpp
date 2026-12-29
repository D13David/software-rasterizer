#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/export_buffer.h"
#include "renderer/render_stats.h"
#include "common/profile.h"
#include "common/thread_pool.h"
#include "common/parallel_for.h"

struct ClipVertex
{
    vec4    ClipSpacePos;
    vec2    TexCoords;
    vec2    TexCoords1;
    vec3    Color;
    vec3    Normal;
};

#if PJD_USE_RENDER_STATS
struct PJD_ALIGN(64) WorkerStats
{
    VertexTransformStats Stats;
};

#define MAX_VERTEX_TRANSFORM_WORKERS 256
static WorkerStats TransformWorkerStats[MAX_VERTEX_TRANSFORM_WORKERS];
#endif // PJD_USE_RENDER_STATS

ExportBufferHandle ExportBuffer;

static PJD_INLINE uint8_t VertexOutcode(vec4 p)
{
    uint8_t outcode = 0;
    if (p[0] < -p[3]) outcode |= (1 << 0);
    if (p[0] >  p[3]) outcode |= (1 << 1);
    if (p[1] < -p[3]) outcode |= (1 << 2);
    if (p[1] >  p[3]) outcode |= (1 << 3);
    //if (p[2] < -p[3]) outcode |= (1 << 4);
    if (p[2] < 0.0f) outcode |= (1 << 4);
    if (p[2] >  p[3]) outcode |= (1 << 5);
    return outcode;
}

static PJD_INLINE ClipVertex Clip(const ClipVertex* v0, const ClipVertex* v1, float dot0, float dot1)
{
    ClipVertex out;
    float alpha = dot0 / (dot0 - dot1);
    Vec4Lerp(v0->ClipSpacePos, v1->ClipSpacePos, alpha, out.ClipSpacePos);
    Vec2Lerp(v0->TexCoords, v1->TexCoords, alpha, out.TexCoords);
    Vec2Lerp(v0->TexCoords1, v1->TexCoords1, alpha, out.TexCoords1);
    Vec3Lerp(v0->Color, v1->Color, alpha, out.Color);
    Vec3Lerp(v0->Normal, v1->Normal, alpha, out.Normal);
    return out;
}

static int ClipPolygonAgainstPlane(const vec4 plane, const ClipVertex* verts, int numVertices, ClipVertex* clippedVerts)
{
    assert(numVertices != 0);

    ClipVertex prev = verts[numVertices - 1];
    float prevDist = Vec4Dot(prev.ClipSpacePos, plane);
    int prevInside = prevDist >= 0.0f;
    int count = 0;

    for (int i = 0; i < numVertices; ++i)
    {
        ClipVertex curr = verts[i];
        float currDist = Vec4Dot(curr.ClipSpacePos, plane);
        int currInside = currDist >= 0.0f;

        if (currInside)
        {
            if (!prevInside) {
                clippedVerts[count++] = Clip(&prev, &curr, prevDist, currDist);
            }
            clippedVerts[count++] = curr;
        }
        else if (prevInside)
        {
            clippedVerts[count++] = Clip(&prev, &curr, prevDist, currDist);
        }

        prev = curr;
        prevInside = currInside;
        prevDist = currDist;
    }

    return count;
}

static int ClipTriangleAgainstFrustum(ClipVertex verts[3], uint8_t m0, uint8_t m1, uint8_t m2, ClipVertex clippedVerts[12])
{
    // assume only intersecting triangles are processed here
    assert((m0 & m1 & m2) == 0 && (m0 | m1 | m2) != 0);

    static const vec4 FrustumPlanes[6] =
    {
        {  1,  0,  0,  1 }, // Left
        { -1,  0,  0,  1 }, // Right
        {  0,  1,  0,  1 }, // Bottom
        {  0, -1,  0,  1 }, // Top
        {  0,  0,  1,  1 }, // Near
        {  0,  0, -1,  1 }  // Far
    };

    ClipVertex buffer[2][12];

    memcpy(buffer[0], verts, sizeof(ClipVertex) * 3);

    int count = 3;
    int source = 0, target = 1;
    uint8_t mask = (m0 | m1 | m2);

    for (int i = 0; i < 6; ++i)
    {
        if (!(mask & (1 << i))) {
            continue;
        }

        count = ClipPolygonAgainstPlane(FrustumPlanes[i], buffer[source], count, buffer[target]);
        if (count == 0) {
            return 0;
        }

        // pingpong index update
        target = 1 - target, source = 1 - source;
    }

    memcpy(clippedVerts, buffer[source], sizeof(ClipVertex) * count);

    return count;
}

static PJD_INLINE void ExportTriangleAttributes(const TriSetup* setup, const ClipVertex& v0, const ClipVertex& v1, const ClipVertex& v2, ExportAttributes* out, ExportTexcoord1* outTexcoord1)
{
    TriEdges edges;
    TriSetupComputeEdges(setup, &edges);

    const float invW0 = v0.ClipSpacePos[3];
    const float invW1 = v1.ClipSpacePos[3];
    const float invW2 = v2.ClipSpacePos[3];

    out->Z[0]   = v0.ClipSpacePos[2];
    out->Z[1]   = v1.ClipSpacePos[2];
    out->Z[2]   = v2.ClipSpacePos[2];
    out->InvW   = SetupAttributePlane(setup, &edges, invW0, invW1, invW2);
    out->UOverW = SetupAttributePlane(setup, &edges, v0.TexCoords[0] * invW0, v1.TexCoords[0] * invW1, v2.TexCoords[0] * invW2);
    out->VOverW = SetupAttributePlane(setup, &edges, v0.TexCoords[1] * invW0, v1.TexCoords[1] * invW1, v2.TexCoords[1] * invW2);

    if (outTexcoord1)
    {
        outTexcoord1->UOverW = SetupAttributePlane(setup, &edges, v0.TexCoords1[0] * invW0, v1.TexCoords1[0] * invW1, v2.TexCoords1[0] * invW2);
        outTexcoord1->VOverW = SetupAttributePlane(setup, &edges, v0.TexCoords1[1] * invW0, v1.TexCoords1[1] * invW1, v2.TexCoords1[1] * invW2);
    }

    const ClipVertex* vertices[] = { &v0, &v1, &v2 };
    for (int v = 0; v < 3; ++v)
    {
        for (int i = 0; i < 3; ++i)
        {
            out->ColorAndNormal.Vertex[v][0 + i] = HalfFromFloatClamped(vertices[v]->Color[i]);
            out->ColorAndNormal.Vertex[v][3 + i] = HalfFromFloatClamped(vertices[v]->Normal[i]);
        }
    }
}

static vec2 TexCoordDefault = { 0, 0 };
static vec3 ColorDefault = { 0, 0, 0 };
static vec3 NormalDefault = { 0, 0, 0 };

static void UpdateSpillKey(VertexTransformBatch* batch, uint64_t key)
{
    auto& spillKey = batch->SpillKey;
    uint64_t current = spillKey.load(std::memory_order_relaxed);

    while (key < current && !spillKey.compare_exchange_weak(current, key, std::memory_order_relaxed)) 
    {
        /* just wait */
    }
}

enum class VertexFetchTag : uint8_t { VB, IB16, IB32 };

template<VertexFetchTag Tag>
static void TransformChunk(VertexTransformBatch* batch, int chunkIndex DEBUG_VIEW_ONLY_ARG(VertexTransformStats* workerStats))
{
    const VertexTransformChunk chunk = batch->Chunks[chunkIndex];
    VertexTransformDraw* draw = &batch->Draws[chunk.Draw];

    // setup vertex attribute streams
    const InputLayout* layout = draw->Layout;
    size_t stride = layout->Stride;

    const InputElementDescriptor* inputElementPosition = layout->Position;
    assert(inputElementPosition != NULL);

    const InputElementDescriptor* inputElementTexcoord = layout->Texcoord;
    const InputElementDescriptor* inputElementTexcoord1 = layout->Texcoord1;
    const InputElementDescriptor* inputElementColor    = layout->Color;
    const InputElementDescriptor* inputElementNormal   = layout->Normal;

    const ExportTriangle* exportBase = (const ExportTriangle*)ExportBufferBase(ExportBuffer);
    const uint64_t chunkKey = (uint64_t)chunkIndex << 32;

    int index = (int)chunk.FirstPrimitive;
    const int end = index + (int)chunk.NumPrimitives;
    int allocationHint = 0;
    uint32_t reservation = 0;

#if PJD_USE_RENDER_STATS
    uint32_t numCulled = 0, numClipped = 0, numExported = 0;
    auto writeStats = [&]() {
        batch->ChunkStats[chunkIndex] = { numCulled, numClipped, numExported };
        workerStats->Culled += numCulled;
        workerStats->Clipped += numClipped;
        workerStats->Exported += numExported;
    };
#endif // PJD_USE_RENDER_STATS

    do {
        // allocate a chunk of memory for our transformed vertex exports
        int allocatedTriangleCount = allocationHint > 0 ? allocationHint : (end - index);
        const Range* range = ExportBufferReserve(ExportBuffer, allocatedTriangleCount * sizeof(ExportTriangle));

        const int slot = range != NULL ? batch->NumSpans.fetch_add(1, std::memory_order_relaxed) : batch->MaxSpans;
        if (slot >= batch->MaxSpans)
        {
            UpdateSpillKey(batch, chunkKey | (uint32_t)(index - (int)chunk.FirstPrimitive));
#if PJD_USE_RENDER_STATS
            writeStats();
#endif // PJD_USE_RENDER_STATS
            return;
        }

        ExportSpan& span = batch->Spans[slot];
        span.Key = chunkKey | reservation++;
        span.First = (uint32_t)((const ExportTriangle*)range->Ptr - exportBase);
        span.Count = (uint32_t)(range->Size / sizeof(ExportTriangle));

        ExportTriangle* exportPtr = (ExportTriangle*)range->Ptr;
        ExportTriangle* exportEndPtr = (ExportTriangle*)(range->Ptr + range->Size);

        allocationHint = 0;

        for (; index < end && exportPtr < exportEndPtr; ++index)
        {
            int addr0 = index * 3 + 0;
            int addr1 = index * 3 + 1;
            int addr2 = index * 3 + 2;

            if constexpr (Tag == VertexFetchTag::IB16) 
            {
                addr0 = ((uint16_t*)draw->Indices)[index * 3 + 0];
                addr1 = ((uint16_t*)draw->Indices)[index * 3 + 1];
                addr2 = ((uint16_t*)draw->Indices)[index * 3 + 2];
            } 
            else if constexpr (Tag == VertexFetchTag::IB32) 
            {
                addr0 = ((uint32_t*)draw->Indices)[index * 3 + 0];
                addr1 = ((uint32_t*)draw->Indices)[index * 3 + 1];
                addr2 = ((uint32_t*)draw->Indices)[index * 3 + 2];
            }

            float* pos0 = (float*)InputStreamElementPtr(draw->Data, inputElementPosition, stride, addr0);
            float* pos1 = (float*)InputStreamElementPtr(draw->Data, inputElementPosition, stride, addr1);
            float* pos2 = (float*)InputStreamElementPtr(draw->Data, inputElementPosition, stride, addr2);

            vec4 pos[3];
            Matrix4MulVec3(draw->Transform, pos0, 1, pos[0]);
            Matrix4MulVec3(draw->Transform, pos1, 1, pos[1]);
            Matrix4MulVec3(draw->Transform, pos2, 1, pos[2]);

            // compute vertex outcode for trivial reject
            uint8_t out0 = VertexOutcode(pos[0]);
            uint8_t out1 = VertexOutcode(pos[1]);
            uint8_t out2 = VertexOutcode(pos[2]);

            // triangle is fully outside, we can skip it
            if ((out0 & out1 & out2) != 0)
            {
                RENDER_STATS_ONLY(++numCulled);
                continue;
            }

            float *tex[3]  = { TexCoordDefault, TexCoordDefault, TexCoordDefault },
                  *tex1[3] = { TexCoordDefault, TexCoordDefault, TexCoordDefault },
                  *col[3]  = { ColorDefault, ColorDefault, ColorDefault },
                  *norm[3] = { NormalDefault, NormalDefault, NormalDefault };

            if (inputElementTexcoord) {
                tex[0] = (float*)InputStreamElementPtr(draw->Data, inputElementTexcoord, stride, addr0);
                tex[1] = (float*)InputStreamElementPtr(draw->Data, inputElementTexcoord, stride, addr1);
                tex[2] = (float*)InputStreamElementPtr(draw->Data, inputElementTexcoord, stride, addr2);
            }
            if (inputElementTexcoord1) {
                tex1[0] = (float*)InputStreamElementPtr(draw->Data, inputElementTexcoord1, stride, addr0);
                tex1[1] = (float*)InputStreamElementPtr(draw->Data, inputElementTexcoord1, stride, addr1);
                tex1[2] = (float*)InputStreamElementPtr(draw->Data, inputElementTexcoord1, stride, addr2);
            }
            if (inputElementColor) {
                col[0] = (float*)InputStreamElementPtr(draw->Data, inputElementColor, stride, addr0);
                col[1] = (float*)InputStreamElementPtr(draw->Data, inputElementColor, stride, addr1);
                col[2] = (float*)InputStreamElementPtr(draw->Data, inputElementColor, stride, addr2);
            }
            if (inputElementNormal) {
                norm[0] = (float*)InputStreamElementPtr(draw->Data, inputElementNormal, stride, addr0);
                norm[1] = (float*)InputStreamElementPtr(draw->Data, inputElementNormal, stride, addr1);
                norm[2] = (float*)InputStreamElementPtr(draw->Data, inputElementNormal, stride, addr2);
            }

            ClipVertex input[3], clipped[12];
            int numClippedVertices = 0;
            if ((out0 | out1 | out2) != 0)
            {
                // estimate upper bound of triangles after clipping and triangulating
                int maxTriangles = min(12, 3 + (int)__popcnt(out0 | out1 | out2)) - 2;

                // not enough buffer space remaining to hold all triangles, start over
                ptrdiff_t numFreeTriangles = exportEndPtr - exportPtr;
                if (numFreeTriangles < maxTriangles)
                {
                    allocationHint = maxTriangles;
                    break;
                }

                RENDER_STATS_ONLY(++numClipped);

                // enough space left for export, then clip triangle
                for (int i = 0; i < 3; ++i)
                {
                    Vec4Copy(pos[i], input[i].ClipSpacePos);
                    Vec2Copy(tex[i], input[i].TexCoords);
                    Vec2Copy(tex1[i], input[i].TexCoords1);
                    Vec3Copy(col[i], input[i].Color);
                    Vec3Copy(norm[i], input[i].Normal);
                }

                numClippedVertices = ClipTriangleAgainstFrustum(input, out0, out1, out2, clipped);
            }
            else
            {
                // fully inside, no clipping needed
                for (int i = 0; i < 3; ++i)
                {
                    Vec4Copy(pos[i], clipped[i].ClipSpacePos);
                    Vec2Copy(tex[i], clipped[i].TexCoords);
                    Vec2Copy(tex1[i], clipped[i].TexCoords1);
                    Vec3Copy(col[i], clipped[i].Color);
                    Vec3Copy(norm[i], clipped[i].Normal);
                }
                numClippedVertices = 3;
            }

            ClipVertex v0 = clipped[0];
            ClipToScreen(v0.ClipSpacePos, PJD_FB_WIDTH, PJD_FB_HEIGHT, v0.ClipSpacePos);

            for (int i = 1; i < numClippedVertices - 1; ++i)
            {
                ClipVertex v1 = clipped[i];
                ClipToScreen(v1.ClipSpacePos, PJD_FB_WIDTH, PJD_FB_HEIGHT, v1.ClipSpacePos);

                ClipVertex v2 = clipped[i + 1];
                ClipToScreen(v2.ClipSpacePos, PJD_FB_WIDTH, PJD_FB_HEIGHT, v2.ClipSpacePos);

                int x0 = TO_FP28_4(v0.ClipSpacePos[0]), y0 = TO_FP28_4(v0.ClipSpacePos[1]);
                int x1 = TO_FP28_4(v1.ClipSpacePos[0]), y1 = TO_FP28_4(v1.ClipSpacePos[1]);
                int x2 = TO_FP28_4(v2.ClipSpacePos[0]), y2 = TO_FP28_4(v2.ClipSpacePos[1]);

                int area = Edge(x0, y0, x1, y1, x2, y2);
                // degenerated triangle
                if (area == 0) {
                    continue;
                }

                bool frontFacing = area > 0;
                switch (draw->Rasterizer->CullMode)
                {
                case CullMode::BACK: 
                    if (!frontFacing) continue;
                    break;

                case CullMode::FRONT: 
                    if (frontFacing) continue;
                    break;
                }

                if (area < 0) 
                {
                    Swap(x1, x2); Swap(y1, y2); Swap(v1, v2);
                    area = -area;
                }

                SetupTriangle(x0, y0, x1, y1, x2, y2, area, &exportPtr->Setup);

                ExportTexcoord1* exportTexcoord1 = inputElementTexcoord1 ? &ExportTexcoords1[exportPtr - exportBase] : NULL;
                ExportTriangleAttributes(&exportPtr->Setup, v0, v1, v2, &exportPtr->Planes, exportTexcoord1);
                exportPtr->DrawIndex = (uint16_t)draw->DrawIndex;
                exportPtr->Pad1 = 0;
                exportPtr->Pad2 = 0;

                ++exportPtr;

                RENDER_STATS_ONLY(++numExported);
            }
        }

        ptrdiff_t numFreeTriangles = exportEndPtr - exportPtr;
        memset(exportPtr, 0, numFreeTriangles * sizeof(ExportTriangle));

        // publish the written range
        ExportBufferPublish(ExportBuffer, range);

    } while (index < end); // // previously allocated range is full but still vertices left to transform.. let's start over

    RENDER_STATS_ONLY(writeStats());
}

static void TransformChunks(size_t id, int chunkStart, int chunkEnd, void* context)
{
    assert(id < MAX_VERTEX_TRANSFORM_WORKERS);

    VertexTransformBatch* batch = (VertexTransformBatch*)context;
    for (int chunk = chunkStart; chunk < chunkEnd; ++chunk) 
    {
        const uint32_t drawIndex = batch->Chunks[chunk].Draw;
        VertexTransformDraw* draw = &batch->Draws[drawIndex];
        if (draw->Indices == NULL) {
            TransformChunk<VertexFetchTag::VB>(batch, chunk RENDER_STATS_ONLY_ARG(&TransformWorkerStats[id].Stats));
        }
        else {
            if (draw->Flags & DrawFlags::INDEX_STREAM_16BIT) {
                TransformChunk<VertexFetchTag::IB16>(batch, chunk RENDER_STATS_ONLY_ARG(&TransformWorkerStats[id].Stats));
            }
            else {
                TransformChunk<VertexFetchTag::IB32>(batch, chunk RENDER_STATS_ONLY_ARG(&TransformWorkerStats[id].Stats));
            }
        }
    }
}

void RunVertexTransform(bool parallelize, VertexTransformBatch* batch, int firstChunk RENDER_STATS_ONLY_ARG(VertexTransformStats* stats))
{
    PROFILE_AUTO("Vertex Transform");

#if PJD_USE_RENDER_STATS
    const int numWorkers = min(ThreadPoolGetNumWorkers(ThreadPool) + 1, MAX_VERTEX_TRANSFORM_WORKERS);
    for (int i = 0; i < numWorkers; ++i) {
        TransformWorkerStats[i].Stats = {};
    }
#endif // PJD_USE_RENDER_STATS

    const int numChunk = batch->NumChunks - firstChunk;
    if (parallelize && numChunk > 2)
    {
        ParallelFor(ThreadPool, firstChunk, batch->NumChunks, 1, &TransformChunks, true, batch);
    }
    else
    {
        TransformChunks(0, firstChunk, batch->NumChunks, batch);
    }

#if PJD_USE_RENDER_STATS
    *stats = {};
    for (int i = 0; i < numWorkers; ++i)
    {
        stats->Culled += TransformWorkerStats[i].Stats.Culled;
        stats->Clipped += TransformWorkerStats[i].Stats.Clipped;
        stats->Exported += TransformWorkerStats[i].Stats.Exported;
    }
#endif // PJD_USE_RENDER_STATS
}