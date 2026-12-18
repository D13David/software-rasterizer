#ifndef PJD_RENDERER_RASTER_INTERNAL_H
#define PJD_RENDERER_RASTER_INTERNAL_H

#include "renderer/raster.h"
#include "renderer/raster_debug.h"
#include "renderer/render_stats.h"

// enable checkerboard rendering (prototype)
#define ENABLE_CHECKERBOARD_RENDERING 0

// enable tiled framebuffer layout
#define ENABLE_TILED_FRAMEBUFFER_LAYOUT 1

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

#if ENABLE_TILED_FRAMEBUFFER_LAYOUT && ENABLE_CHECKERBOARD_RENDERING
#   error "nope"
#endif

#define PJD_FB_WIDTH    Ctx.Out.Width
#define PJD_FB_HEIGHT   Ctx.Out.Height

#if ENABLE_TILED_FRAMEBUFFER_LAYOUT
#define TILE_WIDTH          16
#define TILE_HEIGHT         16
#else
#define TILE_WIDTH          64
#define TILE_HEIGHT         16
#endif // ENABLE_TILED_FRAMEBUFFER_LAYOUT

// binning storage
#define MACRO_BIN_ARENA_ENTRIES (2 * 1024 * 1024)

#define TILE_BIN_ARENA_ENTRIES (8 * 1024 * 1024)

// draws recorded before a flush is forced
#define MAX_DRAWS_PER_FLUSH 4096

// one vertex transform pass handles at most this many input triangles
#define MAX_VERTEX_TRANSFORM_CHUNKS (16 * 1024)

#define ROUND_UP_DIV_INT(x, y) (((x) + (y)-1) / (y))

// micro tile definition
#define MAX_TILES           (ROUND_UP_DIV_INT(1920, TILE_WIDTH) * ROUND_UP_DIV_INT(1080, TILE_HEIGHT))
#define TILE_COUNT_X        ROUND_UP_DIV_INT(PJD_FB_WIDTH, TILE_WIDTH)
#define TILE_COUNT_Y        ROUND_UP_DIV_INT(PJD_FB_HEIGHT, TILE_HEIGHT)

#if ENABLE_TILED_FRAMEBUFFER_LAYOUT
#define FRAME_BUFFER_PIXEL_COUNT (TILE_COUNT_X * TILE_COUNT_Y * TILE_WIDTH * TILE_HEIGHT)
#else
#define FRAME_BUFFER_PIXEL_COUNT (PJD_FB_WIDTH * PJD_FB_HEIGHT)
#endif

// macro tile definition
#define MACRO_TILE_SIZE_IN_TILES 8
#define MACRO_TILE_WIDTH    (TILE_WIDTH * MACRO_TILE_SIZE_IN_TILES)
#define MACRO_TILE_HEIGHT   (TILE_HEIGHT * MACRO_TILE_SIZE_IN_TILES)
#define MAX_MACRO_TILES     (ROUND_UP_DIV_INT(1920, MACRO_TILE_WIDTH) * ROUND_UP_DIV_INT(1080, MACRO_TILE_HEIGHT))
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

struct RasterContext
{
    struct {
        int         Width;
        int         Height;
        void* CB;
        void* DB;
    } Out;
    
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
    const InputElementDescriptor* Color;
    const InputElementDescriptor* Normal;
};

struct Pipeline
{
    PS              PixelShader;
    bool            ShaderCanDiscard;
    bool            DepthWriteEnabled;
    TextureFilter   Filter;
    DrawMode        Mode;
    InputLayout     Layout;
};

struct DrawCallState
{
    PS              PixelShader;
    TextureView     Texture;
    TextureFilter   Filter;
    DrawMode        DrawMode;
    bool            DepthWriteEnabled;
    bool            ShaderCanDiscard;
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

struct PJD_ALIGN(64) TriSetup
{
    int     Edges[3][3];            // {A, B, C} per edge                           36 byte
    int8_t  Bias[3];                // edge bias per edge (0, -1)                    3 byte
    int8_t  Pad;                    //                                               1 byte
    float   InvArea;                // 1 / (2 * signed area), 0 mark a hole          4 byte
    int16_t MinX, MinY, MaxX, MaxY; // quad-aligned screen bounds                    8 byte
    int16_t X[3], Y[3];             // snapped vertex position, 28.4 fixed-point    12 byte
};

static_assert(sizeof(TriSetup), "TriSetup needs to stay within one cache-line");

struct ExportAttributes
{
    float Z;                   // z / w     4 byte
    float InvW;                // 1 / w     4 byte
    float UOverW;              // u / w     4 byte
    float VOverW;              // v / w     4 byte
    vec3  Color;               // rgb      12 byte
    vec3  Normal;              // xyz      12 byte
};

struct PJD_ALIGN(64) ExportTriangle
{
    TriSetup         Setup;     //  64 byte
    ExportAttributes Vertex[3]; // 120 byte (+8 padding)
    uint32_t         DrawIndex;
};

static_assert(sizeof(ExportTriangle) == 192, "ExportTriangle size changed");

struct ExportSpan
{
    uint64_t Key;
    uint32_t First;
    uint32_t Count;
};

struct VertexTransformDraw
{
    const void*         Data;
    const uint32_t*     Indices;
    const InputLayout*  Layout;
    uint32_t            DrawIndex;
    mat4                Transform;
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
extern ScreenTile            TileBins[MAX_TILES];
extern float                 TileZMax[MAX_TILES];
extern vec2i                 TileIndexToCoord[TILE_WIDTH * TILE_HEIGHT];
extern int                   CoordToTileIndex[TILE_WIDTH][TILE_HEIGHT];
extern DrawCallState         DrawStates[MAX_DRAWS_PER_FLUSH];

extern PJD_THREAD_LOCAL const DrawCallState* CurrentDrawState;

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

static PJD_INLINE bool SetupTriangle(float sx0, float sy0, float sx1, float sy1, float sx2, float sy2, TriSetup* outSetup)
{
    int x0 = TO_FP28_4(sx0), y0 = TO_FP28_4(sy0);
    int x1 = TO_FP28_4(sx1), y1 = TO_FP28_4(sy1);
    int x2 = TO_FP28_4(sx2), y2 = TO_FP28_4(sy2);

    int area = Edge(x0, y0, x1, y1, x2, y2);
    if (area <= 0) {
        return false;
    }

    outSetup->Edges[0][0] = y1 - y2; outSetup->Edges[0][1] = x2 - x1; outSetup->Edges[0][2] = x1 * y2 - y1 * x2;
    outSetup->Edges[1][0] = y2 - y0; outSetup->Edges[1][1] = x0 - x2; outSetup->Edges[1][2] = x2 * y0 - y2 * x0;
    outSetup->Edges[2][0] = y0 - y1; outSetup->Edges[2][1] = x1 - x0; outSetup->Edges[2][2] = x0 * y1 - y0 * x1;

    outSetup->Bias[0] = (int8_t)EdgeBias(x1, y1, x2, y2);
    outSetup->Bias[1] = (int8_t)EdgeBias(x2, y2, x0, y0);
    outSetup->Bias[2] = (int8_t)EdgeBias(x0, y0, x1, y1);

    outSetup->InvArea = 1.0f / area;

    vec4i bounds;
    ComputeAABB(x0, y0, x1, y1, x2, y2, bounds);
    outSetup->MinX = (int16_t)bounds[0];
    outSetup->MinY = (int16_t)bounds[1];
    outSetup->MaxX = (int16_t)bounds[2];
    outSetup->MaxY = (int16_t)bounds[3];

    outSetup->X[0] = (int16_t)x0; outSetup->X[1] = (int16_t)x1; outSetup->X[2] = (int16_t)x2;
    outSetup->Y[0] = (int16_t)y0; outSetup->Y[1] = (int16_t)y1; outSetup->Y[2] = (int16_t)y2;

    return true;
}

static PJD_INLINE bool IsExportedTriangle(const ExportTriangle* tri)
{
    return tri->Setup.InvArea > 0.0f;
}

static PJD_INLINE int EvalEdge(const int edge[3], int x, int y)
{
    return (int)((int64_t)edge[0] * x + (int64_t)edge[1] * y + edge[2]);
}

void WriteFramebufferDirect(int offset, rgba8 color);

void RasterSet2dTarget(bool direct);

rgba8 SampleTextureLod(int sx, int sy, float u, float v, float mipLevel);

void RunVertexTransform(bool parallelize, VertexTransformBatch* batch, int firstChunk RENDER_STATS_ONLY_ARG(VertexTransformStats* stats));

size_t BinningMemorySize();
void TriangleBinningInitialize(struct Arena* arena);
bool RunTriangleBinning(bool parallelize, const ExportTriangle* triangles, const ExportSpan* spans, int numSpans);

void RunRasterizeTriangles(bool parallelize, const ExportTriangle* triangles);

#if DEBUG_TILE_CLASSIFICATION
void DebugViewTileCoverage();
#endif // DEBUG_TILE_CLASSIFICATION

inline rgba8 ShadePixelDefault(float mipLevel, const Interpolants* interp, bool* discard)
{
    return SampleTextureLod(interp->px, interp->py, interp->u, interp->v, mipLevel);
}

#endif // PJD_RENDERER_RASTER_INTERNAL_H