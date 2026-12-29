#include "renderer/raster_internal.h"
#include "renderer/raster2d_internal.h"
#include "renderer/commandlist_internal.h"

#include <algorithm>

const Pipeline* ExecPipeline;
TextureBinding  ExecTextures[MAX_TEXTURE_SLOTS];
const void*     ExecConstants;
float           ExecBlendFactor[4];
Target2D        Exec2DTarget;
ExecuteSettings ExecSettings;
bool            IsExecuting;

VertexTransformDraw  BatchDraws[MAX_DRAWS_PER_FLUSH];
VertexTransformChunk BatchChunks[MAX_VERTEX_TRANSFORM_CHUNKS];
#if PJD_USE_RENDER_STATS
VertexTransformStats BatchChunkStats[MAX_VERTEX_TRANSFORM_CHUNKS];
#endif // PJD_USE_RENDER_STATS
VertexTransformBatch Batch;
int                  TransformedChunks;

uint32_t        NumPendingDraws;
bool            PendingWireframe;
bool            FlushInProgress;

static void RunDrawTrianglesWireframe(const ExportSpan* spans, int numSpans, rgba8 color)
{
    const ExportTriangle* triangles = (const ExportTriangle*)ExportBufferBase(ExportBuffer);

    for (int spanIndex = 0; spanIndex < numSpans; ++spanIndex)
    {
        for (uint32_t i = spans[spanIndex].First; i < spans[spanIndex].First + spans[spanIndex].Count; ++i)
        {
            const ExportTriangle* triangle = &triangles[i];
            if (!IsExportedTriangle(triangle) || DrawStates[triangle->DrawIndex].Rasterizer->DrawMode != DrawMode::WIREFRAME) {
                continue;
            }

            const int16_t* X = triangle->Setup.X;
            const int16_t* Y = triangle->Setup.Y;

            Raster2DLine(Target2D::COLOR_BUFFER, X[0] >> SUBPIXEL_BITS, Y[0] >> SUBPIXEL_BITS, X[1] >> SUBPIXEL_BITS, Y[1] >> SUBPIXEL_BITS, color, 1);
            Raster2DLine(Target2D::COLOR_BUFFER, X[1] >> SUBPIXEL_BITS, Y[1] >> SUBPIXEL_BITS, X[2] >> SUBPIXEL_BITS, Y[2] >> SUBPIXEL_BITS, color, 1);
            Raster2DLine(Target2D::COLOR_BUFFER, X[2] >> SUBPIXEL_BITS, Y[2] >> SUBPIXEL_BITS, X[0] >> SUBPIXEL_BITS, Y[0] >> SUBPIXEL_BITS, color, 1);
        }
    }
}

static void BinAndRasterize(bool parallel, const ExportSpan* spans, int numSpans)
{
    const ExportTriangle* triangles = (const ExportTriangle*)ExportBufferBase(ExportBuffer);

    if (RunTriangleBinning(parallel, triangles, spans, numSpans))
    {
        RunRasterizeTriangles(parallel, triangles);
        return;
    }

    // bins overflowed, reduce the workload and retry: first try splitting the list of spans in half to preserve
    // lerger contiguous ranges
    if (numSpans > 1)
    {
        const int half = numSpans / 2;
        BinAndRasterize(parallel, spans, half);
        BinAndRasterize(parallel, spans + half, numSpans - half);
        return;
    }

    // even a single span is too large. split it's primtives in half, this guarantees progress as long as the span
    // contains more than one primitive
    assert(numSpans == 1 && spans[0].Count > 1);

    const uint32_t half = spans[0].Count / 2;
    const ExportSpan parts[2] =
    {
        { spans[0].Key, spans[0].First, half },
        { spans[0].Key, spans[0].First + half, spans[0].Count - half }
    };

    BinAndRasterize(parallel, &parts[0], 1);
    BinAndRasterize(parallel, &parts[1], 1);
}

static void DrawExportedSpans()
{
    const int numSpans = Batch.NumSpans.load(std::memory_order_relaxed);
    if (numSpans == 0) {
        return;
    }

    BinAndRasterize(true, Batch.Spans, numSpans);

    if (PendingWireframe) {
        RunDrawTrianglesWireframe(Batch.Spans, numSpans, COLOR(0.7, 0.7, 0.7));
    }

    Batch.NumSpans.store(0, std::memory_order_relaxed);
}

#if PJD_USE_RENDER_STATS
static void AddTransformStats(VertexTransformStats stats, int firstDropped)
{
    for (int i = firstDropped; i < Batch.NumChunks; ++i)
    {
        stats.Culled -= Batch.ChunkStats[i].Culled;
        stats.Clipped -= Batch.ChunkStats[i].Clipped;
        stats.Exported -= Batch.ChunkStats[i].Exported;
    }
    RENDER_STATS_ADD(TrianglesCulled, (int)stats.Culled);
    RENDER_STATS_ADD(TrianglesClipped, (int)stats.Clipped);
    RENDER_STATS_ADD(TrianglesRendered, (int)stats.Exported);
}
#endif // PJD_USE_RENDER_STATS

static void TransformPendingDraws()
{
    bool retriedEmpty = false;

    while (TransformedChunks < Batch.NumChunks)
    {
        const int firstSpan = Batch.NumSpans.load(std::memory_order_relaxed);
        Batch.SpillKey.store(UINT64_MAX, std::memory_order_relaxed);

        RENDER_STATS_ONLY(VertexTransformStats stats);
        RunVertexTransform(true, &Batch, TransformedChunks RENDER_STATS_ONLY_ARG(&stats));

        int numSpans = min(Batch.NumSpans.load(std::memory_order_relaxed), Batch.MaxSpans);
        std::sort(Batch.Spans + firstSpan, Batch.Spans + numSpans, [](const ExportSpan& a, const ExportSpan& b) {
            return a.Key < b.Key;
        });

        // if no spilling happened everything was transformed and we are done here
        const uint64_t spillKey = Batch.SpillKey.load(std::memory_order_relaxed);
        if (spillKey == UINT64_MAX)
        {
            RENDER_STATS_ONLY(AddTransformStats(stats, Batch.NumChunks));
            Batch.NumSpans.store(numSpans, std::memory_order_relaxed);
            TransformedChunks = Batch.NumChunks;
            return;
        }

        // when a chunk stopped at it's spill poit (out of export-buffer space), discard spans belonging to chunks after
        // the spilling chunk and transform then again after a export-buffer flush
        const uint32_t spillChunk = (uint32_t)(spillKey >> 32);
        const uint32_t exported = (uint32_t)spillKey;
        while (numSpans > firstSpan && (uint32_t)(Batch.Spans[numSpans - 1].Key >> 32) > spillChunk) {
            --numSpans;
        }
        Batch.NumSpans.store(numSpans, std::memory_order_relaxed);

        RENDER_STATS_ONLY(AddTransformStats(stats, (int)spillChunk + 1));

        // if the chunk can't make any progress, even after flushing th export-buffer, the chunk doesn't fit at all
        // skip the chunk after a retry to avoid getting stuck with this chunk forever
        const bool noProgress = numSpans == 0 && exported == 0 && (int)spillChunk == TransformedChunks;
        assert(!(noProgress && retriedEmpty) && "vertex transform chunk does not fit the export buffer");
        if (noProgress && retriedEmpty)
        {
            TransformedChunks = Batch.NumChunks;
            return;
        }
        retriedEmpty = noProgress;

        // process everything successfully exported so far, then retry the unfinished chunk
        DrawExportedSpans();
        ExportBufferReset(ExportBuffer, true);

        // advance the spilling chunk past the primitives that where already exported
        VertexTransformChunk& chunk = Batch.Chunks[spillChunk];
        chunk.FirstPrimitive += exported;
        chunk.NumPrimitives -= exported;

        // resume from the spilling chunk
        TransformedChunks = (int)spillChunk;
    }
}

static void UpdateLodRange(TextureBinding* binding)
{
    const float lastMip = (float)(binding->View.MipLevels - 1);
    binding->LodMin = min(binding->Sampler.MinLOD, lastMip);
    binding->LodMax = min(binding->Sampler.MaxLOD, lastMip);
}

void ExecuteSetTexture(int slot, const TextureView& view)
{
    ExecTextures[slot].View = view;
    UpdateLodRange(&ExecTextures[slot]);
}

void ExecuteSetSampler(int slot, const Sampler& sampler)
{
    ExecTextures[slot].Sampler = sampler;
    UpdateLodRange(&ExecTextures[slot]);
}

static void ExecuteDrawTriangleList_(int numPrimitives, const void* vertices, const void* indices, int flags, const mat4 transform)
{
    const Pipeline* pipeline = ExecPipeline;
    if (pipeline == NULL || !HasRenderTarget()) {
        return;
    }

    DrawCallState state;
    state.PixelShader = pipeline->PixelShader;
    state.Constants = ExecConstants;
    memcpy(state.Textures, ExecTextures, sizeof(state.Textures));
    state.ShaderCanDiscard = pipeline->ShaderCanDiscard;
    state.OutputMerger = &pipeline->OutputMerger;
    state.Rasterizer = &pipeline->Rasterizer;
    state.DepthStencil = &pipeline->DepthStencil;
    state.OpaqueOutput = pipeline->OutputMerger.Opaque;
    state.HasTexcoord1 = pipeline->Layout.Texcoord1 != NULL;
    memcpy(state.BlendFactor, ExecBlendFactor, sizeof(state.BlendFactor));

    int first = 0;

    while (first < numPrimitives)
    {
        if (NumPendingDraws == MAX_DRAWS_PER_FLUSH || Batch.NumChunks == MAX_VERTEX_TRANSFORM_CHUNKS) {
            FlushPendingDraws(true);
        }

        const uint32_t drawIndex = NumPendingDraws++;
        DrawStates[drawIndex] = state;

        VertexTransformDraw& draw = BatchDraws[drawIndex];
        draw.Data = vertices;
        draw.Indices = indices;
        draw.Rasterizer = &pipeline->Rasterizer;
        draw.Layout = &pipeline->Layout;
        draw.DrawIndex = drawIndex;
        draw.Flags = flags;
        Matrix4Copy(transform, draw.Transform);

        PendingWireframe |= (state.Rasterizer->DrawMode == DrawMode::WIREFRAME);

        // split the draw into fixed size chunks so vertex transformation can be distributed across worker threads and processed incrementally
        for (; first < numPrimitives && Batch.NumChunks < MAX_VERTEX_TRANSFORM_CHUNKS; first += THREAD_GROUP_SIZE_VTRANSFORM)
        {
            BatchChunks[Batch.NumChunks++] =
            {
                drawIndex, (uint32_t)first, (uint32_t)min(THREAD_GROUP_SIZE_VTRANSFORM, numPrimitives - first)
            };
        }
    }
}

void ExecuteDrawTriangleList(const struct CmdDataDrawTriangleList* cmd)
{
    ExecuteDrawTriangleList_(cmd->NumPrimitives, cmd->Vertices, NULL, 0, cmd->Transform);
}
void ExecuteDrawTriangleList(const struct CmdDataDrawTriangleListIndexed* cmd)
{
    ExecuteDrawTriangleList_(cmd->NumPrimitives, cmd->Vertices, cmd->Indices, cmd->Flags, cmd->Transform);
}

void FlushPendingDraws(bool resetExportBuffer)
{
    if (FlushInProgress) {
        return;
    }

    FlushInProgress = true;

    TransformPendingDraws();
    DrawExportedSpans();

    NumPendingDraws = 0;
    Batch.NumChunks = 0;
    TransformedChunks = 0;
    PendingWireframe = false;

    FlushInProgress = false;

    if (resetExportBuffer) {
        ExportBufferReset(ExportBuffer, true);
    }
}