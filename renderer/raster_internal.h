#ifndef PJD_RENDERER_RASTER_INTERNAL_H
#define PJD_RENDERER_RASTER_INTERNAL_H

#include "renderer/raster.h"
#include "renderer/raster2d.h"
#include "renderer/raster_debug.h"
#include "renderer/render_stats.h"
#include "math/half.h"

// enable checkerboard rendering (prototype)
#define ENABLE_CHECKERBOARD_RENDERING 0

#if PJD_DEBUG_VIEW_ENABLED
    // enable for rendering color coded mip-map levels
    #define DEBUG_MIP_LEVELS 1

    // enable for rendering screenspace derivatives accross polygons
    #define DEBUG_SCREENSPACE_DERIVATIVES 1

    // enable tile classification drawing
    #define DEBUG_TILE_CLASSIFICATION 1
#else
    #define DEBUG_MIP_LEVELS 0
    #define DEBUG_SCREENSPACE_DERIVATIVES 0
    #define DEBUG_TILE_CLASSIFICATION 0
#endif

#define PJD_FB_WIDTH    Ctx.Target.Width
#define PJD_FB_HEIGHT   Ctx.Target.Height

#define TILE_WIDTH          16
#define TILE_HEIGHT         16

// binning storage
#define MACRO_BIN_ARENA_ENTRIES (2 * 1024 * 1024)

#define TILE_BIN_ARENA_ENTRIES (8 * 1024 * 1024)

// draws recorded before a flush is forced
#define MAX_DRAWS_PER_FLUSH 4096

// one vertex transform pass handles at most this many input triangles
#define MAX_VERTEX_TRANSFORM_CHUNKS (16 * 1024)

#define ROUND_UP_DIV_INT(x, y) (((x) + (y)-1) / (y))

#define HIZ_BLOCK_SIZE      8
#define HIZ_BLOCKS_PER_TILE 4
#define HIZ_BLOCK_PIXELS    (HIZ_BLOCK_SIZE * HIZ_BLOCK_SIZE)

static_assert(TILE_WIDTH == 2 * HIZ_BLOCK_SIZE && TILE_HEIGHT == 2 * HIZ_BLOCK_SIZE, "hi-z expects 2x2 blocks per tile");

// micro tile definition
#define MAX_TILES           (ROUND_UP_DIV_INT(MAX_RENDER_TARGET_WIDTH, TILE_WIDTH) * ROUND_UP_DIV_INT(MAX_RENDER_TARGET_HEIGHT, TILE_HEIGHT))
#define TILE_COUNT_X        ROUND_UP_DIV_INT(PJD_FB_WIDTH, TILE_WIDTH)
#define TILE_COUNT_Y        ROUND_UP_DIV_INT(PJD_FB_HEIGHT, TILE_HEIGHT)

#define FRAME_BUFFER_PIXEL_COUNT (TILE_COUNT_X * TILE_COUNT_Y * TILE_WIDTH * TILE_HEIGHT)

// macro tile definition
#define MACRO_TILE_SIZE_IN_TILES 8
#define MACRO_TILE_WIDTH    (TILE_WIDTH * MACRO_TILE_SIZE_IN_TILES)
#define MACRO_TILE_HEIGHT   (TILE_HEIGHT * MACRO_TILE_SIZE_IN_TILES)
#define MAX_MACRO_TILES     (ROUND_UP_DIV_INT(MAX_RENDER_TARGET_WIDTH, MACRO_TILE_WIDTH) * ROUND_UP_DIV_INT(MAX_RENDER_TARGET_HEIGHT, MACRO_TILE_HEIGHT))
#define MACRO_TILE_COUNT_X  ROUND_UP_DIV_INT(PJD_FB_WIDTH, MACRO_TILE_WIDTH)
#define MACRO_TILE_COUNT_Y  ROUND_UP_DIV_INT(PJD_FB_HEIGHT, MACRO_TILE_HEIGHT)

#define THREAD_GROUP_SIZE_BINNING      32
#define THREAD_GROUP_SIZE_VTRANSFORM  128
#define THREAD_GROUP_SIZE_RASTERIZE    16

#define TILE_BIN_FULL_COVERAGE         0x80000000u
#define TILE_BIN_INDEX_MASK            0x7fffffffu

struct TextureView
{
    int         Width;
    int         Height;
    uint32_t    MipLevels;
    void*       Data;
    size_t*     MipOffsets;
};

enum class SamplePath : uint8_t
{
    GENERIC,
    POINT_WRAP,
    UNREAL_WRAP,
    BILINEAR_CLAMP
};

struct Sampler
{
    SamplerFilter       Filter;
    TextureAddressMode  AddressU;
    TextureAddressMode  AddressV;
    rgba8               BorderColor;
    float               MipLODBias;
    float               MinLOD;
    float               MaxLOD;
    SamplePath          Path;
};

inline constexpr Sampler DefaultSampler =
{
    SamplerFilter::POINT, TextureAddressMode::WRAP, TextureAddressMode::WRAP, 0, 0.0f, 0.0f, SAMPLER_LOD_MAX, SamplePath::POINT_WRAP
};

struct TextureBinding
{
    TextureView View;
    Sampler     Sampler;
    float       LodMin;
    float       LodMax;
};

struct PJD_ALIGN(64) HiZTile
{
    float       ZMax[HIZ_BLOCKS_PER_TILE];
    uint64_t    Coverage[HIZ_BLOCKS_PER_TILE];
    uint32_t    FullBlocks;
    uint32_t    DirtyBlocks;
    uint32_t    Generation;
};

static_assert(sizeof(HiZTile) == 64, "HiZTile needs to stay within one cache-line");

struct RenderTargetView
{
    int         Width;
    int         Height;
    uint32_t*   Color;
    float*      Depth;
    HiZTile*    HiZ;
    uint32_t*   HiZGeneration;
};

struct RasterContext
{
    RenderTargetView Target;
#if PJD_DEBUG_VIEW_ENABLED
    DebugMode       DebugMode;
#endif
};

struct InputLayout
{
    InputElementDescriptor        Elements[MAX_INPUT_ELEMENTS];
    int                           NumElements;
    uint32_t                      Stride;
    const InputElementDescriptor* Position;
    const InputElementDescriptor* Texcoord;
    const InputElementDescriptor* Texcoord1;
    const InputElementDescriptor* Color;
    const InputElementDescriptor* Normal;
};

typedef int (*MergeQuadFn)(const struct DrawCallState* state, int x, int y, int mask, const rgba8 colors[4], rgba8* target);

struct OutputMergerState
{
    bool            Opaque;
    bool            AlphaToCoverage;
    RenderTargetBlendDesc Blend;
    uint32_t        WriteMask;
    MergeQuadFn     MergeQuad;
};

struct RasterizerState
{
    DrawMode        DrawMode;
    CullMode        CullMode;
};

struct DepthStencilState
{
    bool            DepthEnabled;
    bool            DepthWriteEnabled;
    bool            HiZCull;
    ComparisonFunc  DepthFunc;
};

struct Pipeline
{
    PS                PixelShader;
    bool              ShaderCanDiscard;
    OutputMergerState OutputMerger;
    RasterizerState   Rasterizer;
    DepthStencilState DepthStencil;
    InputLayout       Layout;
};

struct DrawCallState
{
    PS                       PixelShader;
    const void*              Constants;
    const OutputMergerState* OutputMerger;
    const RasterizerState*   Rasterizer;
    const DepthStencilState* DepthStencil;
    TextureBinding           Textures[MAX_TEXTURE_SLOTS];
    bool                     ShaderCanDiscard;
    bool                     OpaqueOutput;
    bool                     HasTexcoord1;
    PJD_ALIGN(16) float      BlendFactor[4];
};

enum class TileCoverage : uint8_t
{
    TILE_PARTIAL_COVERAGE,
    TILE_FULL_COVERAGE,
    TILE_NO_COVERAGE
};

struct ScreenTile
{
    uint32_t* BinnedTriangles;
    int       NumTriangles;
};

struct TriSetup
{
    int16_t X[3], Y[3];             // snapped vertex position, 28.4 fixed-point    12 byte
    int16_t MinX, MinY, MaxX, MaxY; // quad-aligned screen bounds                    8 byte
    float   InvArea;                // 1 / (2 * signed area), 0 marks a hole         4 byte
    int     EdgeC[3];               // constant term C per edge                     12 byte
};

static_assert(sizeof(TriSetup) == 36, "TriSetup size changed");

struct TriEdges
{
    int Edges[3][3];          // edge coefficients: A, B, C
    int Bias[3];              // fill rule bias per edge (0 or -1)
};

struct AttrPlane
{
    float Value;
    float Ddx;
    float Ddy;
};

struct HalfVertexAttributes
{
    uint16_t Vertex[3][6];    // r, g, b, nx, ny, nz per vertex
};

struct ExportAttributes
{
    float           Z[3];                   // 12 byte, z / w
    AttrPlane       InvW;                   // 12 byte, 1 / w
    AttrPlane       UOverW;                 // 12 byte, u / w
    AttrPlane       VOverW;                 // 12 byte, v / w
    HalfVertexAttributes ColorAndNormal;    // 36 byte
};

struct PJD_ALIGN(64) ExportTriangle
{
    TriSetup         Setup;     //  36 byte
    uint16_t         DrawIndex; //   2 byte
    uint16_t         Pad1;       //  2 byte
    ExportAttributes Planes;    //  84 byte
    uint32_t         Pad2;      //   4 byte
};

static_assert(sizeof(ExportTriangle) == 128, "ExportTriangle needs to stay within two cache-lines");
static_assert(MAX_DRAWS_PER_FLUSH <= 65536, "ExportTriangle DrawIndex is 16 bits");

struct ExportTexcoord1
{
    AttrPlane UOverW;
    AttrPlane VOverW;
};

struct ExportSpan
{
    uint64_t Key;
    uint32_t First;
    uint32_t Count;
};

enum DrawFlags
{
    NONE = 0,
    INDEX_STREAM_16BIT = 1
};

struct VertexTransformDraw
{
    const void*         Data;
    const void*         Indices;
    const RasterizerState* Rasterizer;
    const InputLayout*  Layout;
    uint32_t            DrawIndex;
    mat4                Transform;
    int                 Flags;
};

struct VertexTransformChunk
{
    uint32_t Draw;
    uint32_t FirstPrimitive;
    uint32_t NumPrimitives;
};

#if PJD_USE_RENDER_STATS
struct VertexTransformStats
{
    uint32_t Culled;
    uint32_t Clipped;
    uint32_t Exported;
};
#endif // PJD_USE_RENDER_STATS

struct VertexTransformBatch
{
    VertexTransformDraw*    Draws;
    VertexTransformChunk*   Chunks;
#if PJD_USE_RENDER_STATS
    VertexTransformStats*   ChunkStats;
#endif // PJD_USE_RENDER_STATS
    int                     NumChunks;

    ExportSpan*             Spans;
    AtomicInt               NumSpans;
    int                     MaxSpans;

    // first chunk that couldn't be fully exported, upper 32 bits: chunk index, lower 32 bits: number of exported primitives
    AtomicUInt64            SpillKey;
};

#if PJD_DEBUG_VIEW_ENABLED
struct DebugParams
{
    float dudx;
    float dudy;
    float dvdx;
    float dvdy;
};
#endif

#if PJD_DEBUG_VIEW_ENABLED
#define DEBUG_VIEW_ONLY_ARG(...) ,__VA_ARGS__
#else
#define DEBUG_VIEW_ONLY_ARG(...)
#endif

// 24:8 fixed point
constexpr int SUBPIXEL_BITS = 4;
constexpr int SUBPIXEL_SCALE = 1 << SUBPIXEL_BITS;

#define TO_FP28_4(v) (int)(roundf((v) * SUBPIXEL_SCALE))

extern struct ThreadPool*    ThreadPool;
extern RasterContext         Ctx;
extern struct ExportBuffer*  ExportBuffer;
extern ExportTexcoord1*      ExportTexcoords1;
extern ScreenTile            TileBins[MAX_TILES];
extern vec2i                 TileIndexToCoord[TILE_WIDTH * TILE_HEIGHT];
extern int                   CoordToTileIndex[TILE_WIDTH][TILE_HEIGHT];
extern DrawCallState         DrawStates[MAX_DRAWS_PER_FLUSH];

extern PJD_THREAD_LOCAL const DrawCallState* CurrentDrawState;

static PJD_INLINE int RenderTargetTileCount(int width, int height)
{
    return ((width + TILE_WIDTH - 1) / TILE_WIDTH) * ((height + TILE_HEIGHT - 1) / TILE_HEIGHT);
}

static PJD_INLINE int Edge(int x0, int y0, int x1, int y1, int x, int y)
{
    return ((y - y0) * (x1 - x0)) - ((x - x0) * (y1 - y0));
}

static PJD_INLINE void ComputeAABB(int x0, int y0, int x1, int y1, int x2, int y2, vec4i out)
{
    int minx = min3(x0, x1, x2);
    int maxx = max3(x0, x1, x2);
    int miny = min3(y0, y1, y2);
    int maxy = max3(y0, y1, y2);

    int minxp = minx >> SUBPIXEL_BITS;
    int minyp = miny >> SUBPIXEL_BITS;
    int maxxp = (maxx + SUBPIXEL_SCALE - 1) >> SUBPIXEL_BITS;
    int maxyp = (maxy + SUBPIXEL_SCALE - 1) >> SUBPIXEL_BITS;

    int xmin = max(minxp & ~1, 0);
    int ymin = max(minyp & ~1, 0);

    int xmax = min((maxxp + 1) & ~1, (PJD_FB_WIDTH + 1) & ~1);
    int ymax = min((maxyp + 1) & ~1, (PJD_FB_HEIGHT + 1) & ~1);

    out[0] = xmin;
    out[1] = ymin;
    out[2] = xmax;
    out[3] = ymax;
}

static PJD_INLINE int EdgeBias(int x1, int y1, int x2, int y2)
{
    return -((y1 < y2) || (y1 == y2 && x1 > x2));
}

static TileCoverage ClassifyTile(int tileMinX, int tileMinY, int tileMaxX, int tileMaxY, const int edges[3][3])
{
    int allInside = 1;
    int allOutside = 0;

#define TEST_EDGE(index) do {                           \
        int A = edges[index][0];                        \
        int B = edges[index][1];                        \
        int C = edges[index][2];                        \
                                                        \
        int e0 = A * tileMinX + B * tileMinY + C;       \
        int e1 = A * tileMaxX + B * tileMinY + C;       \
        int e2 = A * tileMinX + B * tileMaxY + C;       \
        int e3 = A * tileMaxX + B * tileMaxY + C;       \
                                                        \
        allInside &= min(e0, min3(e1, e2, e3)) >= 0;    \
        allOutside |= max(e0, max3(e1, e2, e3)) < 0;    \
    } while(0)

    TEST_EDGE(0);
    TEST_EDGE(1);
    TEST_EDGE(2);

    assert(!(allOutside && allInside));

    return (TileCoverage)((allOutside << 1) | allInside);
}

static PJD_INLINE TileCoverage ClassifyScreenTile(int tileX, int tileY, const int edges[3][3])
{
    const int minX = (tileX * TILE_WIDTH) << SUBPIXEL_BITS;
    const int minY = (tileY * TILE_HEIGHT) << SUBPIXEL_BITS;
    return ClassifyTile(minX, minY, minX + (TILE_WIDTH << SUBPIXEL_BITS), minY + (TILE_HEIGHT << SUBPIXEL_BITS), edges);
}

static PJD_INLINE void SetupTriangle(int x0, int y0, int x1, int y1, int x2, int y2, float area, TriSetup* outSetup)
{
    assert(area > 0.0f && "trying to process negative area triangle");
    outSetup->InvArea = 1.0f / area;

    outSetup->EdgeC[0] = x1 * y2 - y1 * x2;
    outSetup->EdgeC[1] = x2 * y0 - y2 * x0;
    outSetup->EdgeC[2] = x0 * y1 - y0 * x1;

    vec4i bounds;
    ComputeAABB(x0, y0, x1, y1, x2, y2, bounds);
    outSetup->MinX = (int16_t)bounds[0];
    outSetup->MinY = (int16_t)bounds[1];
    outSetup->MaxX = (int16_t)bounds[2];
    outSetup->MaxY = (int16_t)bounds[3];

    outSetup->X[0] = (int16_t)x0; outSetup->X[1] = (int16_t)x1; outSetup->X[2] = (int16_t)x2;
    outSetup->Y[0] = (int16_t)y0; outSetup->Y[1] = (int16_t)y1; outSetup->Y[2] = (int16_t)y2;
}

static PJD_INLINE void TriSetupComputeEdges(const TriSetup* setup, TriEdges* out)
{
    const int x0 = setup->X[0], y0 = setup->Y[0];
    const int x1 = setup->X[1], y1 = setup->Y[1];
    const int x2 = setup->X[2], y2 = setup->Y[2];

    out->Edges[0][0] = y1 - y2; out->Edges[0][1] = x2 - x1; out->Edges[0][2] = setup->EdgeC[0];
    out->Edges[1][0] = y2 - y0; out->Edges[1][1] = x0 - x2; out->Edges[1][2] = setup->EdgeC[1];
    out->Edges[2][0] = y0 - y1; out->Edges[2][1] = x1 - x0; out->Edges[2][2] = setup->EdgeC[2];

    out->Bias[0] = EdgeBias(x1, y1, x2, y2);
    out->Bias[1] = EdgeBias(x2, y2, x0, y0);
    out->Bias[2] = EdgeBias(x0, y0, x1, y1);
}

static PJD_INLINE AttrPlane SetupAttributePlane(const TriSetup* setup, const TriEdges* edges, float a0, float a1, float a2)
{
    const float scale = SUBPIXEL_SCALE * setup->InvArea;
    const float d1 = a1 - a0;
    const float d2 = a2 - a0;
    return { a0, (edges->Edges[1][0] * d1 + edges->Edges[2][0] * d2) * scale, (edges->Edges[1][1] * d1 + edges->Edges[2][1] * d2) * scale };
}

static PJD_INLINE uint16_t HalfFromFloatClamped(float value)
{
    return HalfFromFloat(Clamp(value, -65504.0f, 65504.0f));
}

static PJD_INLINE void PlanesFromHalfVertexAttributes(const TriSetup* setup, const TriEdges* edges, const HalfVertexAttributes* in, float dx, float dy, AttrPlane out[6])
{
    const float scale = SUBPIXEL_SCALE * setup->InvArea;
#if PJD_HALF_F16C
    const uint16_t* src = in->Vertex[0];

    // load the three vertices into separate AVX registers. the final vertex requires a partial load because the attributes
    // occupy 18 half-floats rather than 24
    int v2Tail;
    memcpy(&v2Tail, src + 16, sizeof(v2Tail));

    const __m256 v0 = _mm256_cvtph_ps(_mm_loadu_si128((const __m128i*)(src + 0)));
    const __m256 v1 = _mm256_cvtph_ps(_mm_loadu_si128((const __m128i*)(src + 6)));
    const __m256 v2 = _mm256_cvtph_ps(_mm_unpacklo_epi64(_mm_loadu_si128((const __m128i*)(src + 12)), _mm_cvtsi32_si128(v2Tail)));

    // attribute interpolation: a = a0 + w1 * (a1 - a0) + w2 * (a2 - a0), where w1 and w2 are the barycentric edge weights
    const __m256 d1 = _mm256_sub_ps(v1, v0);
    const __m256 d2 = _mm256_sub_ps(v2, v0);

    const __m256 edge1Dx = _mm256_set1_ps((float)edges->Edges[1][0]);
    const __m256 edge2Dx = _mm256_set1_ps((float)edges->Edges[2][0]);
    const __m256 edge1Dy = _mm256_set1_ps((float)edges->Edges[1][1]);
    const __m256 edge2Dy = _mm256_set1_ps((float)edges->Edges[2][1]);

    const __m256 scaleVec = _mm256_set1_ps(scale);
    const __m256 ddx = _mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(edge1Dx, d1), _mm256_mul_ps(edge2Dx, d2)), scaleVec);
    const __m256 ddy = _mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(edge1Dy, d1), _mm256_mul_ps(edge2Dy, d2)), scaleVec);

    const __m256 value = _mm256_add_ps(v0, _mm256_add_ps(_mm256_mul_ps(ddx, _mm256_set1_ps(dx)), _mm256_mul_ps(ddy, _mm256_set1_ps(dy))));

    float values[3][8];
    _mm256_storeu_ps(values[0], value);
    _mm256_storeu_ps(values[1], ddx);
    _mm256_storeu_ps(values[2], ddy);

    for (int i = 0; i < 6; ++i) {
        out[i] = { values[0][i], values[1][i], values[2][i] };
    }

#else
    for (int i = 0; i < 6; ++i)
    {
        const float a0 = FloatFromHalf(in->Vertex[0][i]);
        const float d1 = FloatFromHalf(in->Vertex[1][i]) - a0;
        const float d2 = FloatFromHalf(in->Vertex[2][i]) - a0;
        const float ddx = (edges->Edges[1][0] * d1 + edges->Edges[2][0] * d2) * scale;
        const float ddy = (edges->Edges[1][1] * d1 + edges->Edges[2][1] * d2) * scale;
        out[i] = { a0 + ddx * dx + ddy * dy, ddx, ddy };
    }
#endif
}

static PJD_INLINE float PlaneEval(const AttrPlane& plane, float dx, float dy)
{
    return plane.Value + plane.Ddx * dx + plane.Ddy * dy;
}

static PJD_INLINE AttrPlane PlaneRebase(const AttrPlane& plane, float dx, float dy)
{
    return { PlaneEval(plane, dx, dy), plane.Ddx,  plane.Ddy };
}

static PJD_INLINE bool IsExportedTriangle(const ExportTriangle* tri)
{
    return tri->Setup.InvArea > 0.0f;
}

static PJD_INLINE int EvalEdge(const int edge[3], int x, int y)
{
    return (int)((int64_t)edge[0] * x + (int64_t)edge[1] * y + edge[2]);
}

static PJD_INLINE void HiZTileClear(HiZTile* tile, float depth, uint32_t generation)
{
    tile->Generation = generation;
    for (int i = 0; i < HIZ_BLOCKS_PER_TILE; ++i)
    {
        tile->ZMax[i] = depth;
        tile->Coverage[i] = 0;
    }
    tile->FullBlocks = 0;
    tile->DirtyBlocks = 0;
}

void WriteFramebufferDirect(int offset, rgba8 color);

void RunVertexTransform(bool parallelize, VertexTransformBatch* batch, int firstChunk RENDER_STATS_ONLY_ARG(VertexTransformStats* stats));

size_t BinningMemorySize();
void TriangleBinningInitialize(struct Arena* arena);
bool RunTriangleBinning(bool parallelize, const ExportTriangle* triangles, const ExportSpan* spans, int numSpans);

void RunRasterizeTriangles(bool parallelize, const ExportTriangle* triangles);

#if DEBUG_TILE_CLASSIFICATION
void DebugViewTileCoverage();
#endif // DEBUG_TILE_CLASSIFICATION

inline rgba8 ShadePixelDefault(float mipLevel, const Interpolants* interp, const void* constants, bool* discard)
{
    return SampleTextureLod(interp->px, interp->py, interp->u, interp->v, mipLevel);
}

// raster common
extern TextureView  CheckerboardView;

// raster backend
bool HasRenderTarget();
uint32_t* AcquireFrameBuffer();
void ExecuteSetRenderTarget(const RenderTargetView& target);
void ExecuteClear(rgba8 color);

extern uint32_t*    SwapChainBuffers[MAX_SWAPCHAIN_BUFFERS];
extern int          SwapChainHeight;
extern int          SwapChainWidth;
extern int          SwapChainBufferCount;
extern uint32_t*    FrameBuffer;

// raster draw
struct ExecuteSettings
{
    bool        WireframeOverlay;
    uint8_t     DebugMode;
};

void ExecuteSetTexture(int slot, const TextureView& view);
void ExecuteSetSampler(int slot, const Sampler& sampler);
void ExecuteDrawTriangleList(const struct CmdDataDrawTriangleList* cmd);
void ExecuteDrawTriangleList(const struct CmdDataDrawTriangleListIndexed* cmd);
void FlushPendingDraws(bool resetExportBuffer);

extern const Pipeline* ExecPipeline;
extern TextureBinding  ExecTextures[MAX_TEXTURE_SLOTS];
extern const void*     ExecConstants;
extern float           ExecBlendFactor[4];
extern Target2D        Exec2DTarget;
extern ExecuteSettings ExecSettings;
extern bool            IsExecuting;

extern VertexTransformDraw  BatchDraws[MAX_DRAWS_PER_FLUSH];
extern VertexTransformChunk BatchChunks[MAX_VERTEX_TRANSFORM_CHUNKS];
#if PJD_USE_RENDER_STATS
extern VertexTransformStats BatchChunkStats[MAX_VERTEX_TRANSFORM_CHUNKS];
#endif // PJD_USE_RENDER_STATS
extern VertexTransformBatch Batch;
extern int                  TransformedChunks;

extern uint32_t         NumPendingDraws;
extern bool             PendingWireframe;
extern bool             FlushInProgress;

// raster output merger
MergeQuadFn SelectMergeQuad(const OutputMergerState* om);

// raster resolve
void ExecuteResolveFrameBuffer();
void ExecuteResolveToTexture(const TextureView& view);
void DrawPixel(int x, int y, rgba8 color);

// raster debug
void TouchTile(int tileIndex, TileCoverage coverage);
rgba8 DebugViewScreenSpaceDerivatives(float dudx, float dudy, float dvdx, float dvdy);
rgba8 DebugViewMipLevel(float mipLevel);

#endif // PJD_RENDERER_RASTER_INTERNAL_H