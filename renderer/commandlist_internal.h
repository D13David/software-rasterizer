#ifndef PJD_RENDERER_COMMANDLIST_INTERNAL_H
#define PJD_RENDERER_COMMANDLIST_INTERNAL_H

#include "renderer/commandlist.h"
#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/raster2d.h"
#include "renderer/resources_internal.h"

#define DEFAULT_ALIGNMENT 16

enum class CmdType : uint8_t
{
    CLEAR,
    SETPIPELINE,
    SETTEXTURE,
    SETSAMPLER,
    SETRENDERTARGET,
    SETCONSTANTS,
    SETBLENDFACTOR,
    DRAWTRIANGLELIST,
    DRAWTRIANGLELISTINDEXED,
    RESOLVE,
    RESOLVETOTEXTURE,
    SET2DTARGET,
    DRAWLINE,
    DRAWRECTANGLE,
    DRAWCIRCLE,
    DRAWELLIPSE,
    WRITESTRING
};

struct CmdDataHeader
{
    CmdType  Type;
    uint8_t  Pad;
    uint16_t Size;
};

#define PJD_BEGIN_COMMAND(Name, CommandType)                    \
    struct PJD_ALIGN(DEFAULT_ALIGNMENT) CmdData##Name {         \
        static constexpr CmdType Type = CmdType::CommandType;   \
        CmdDataHeader header;

#define PJD_END_COMMAND() };

PJD_BEGIN_COMMAND(Clear, CLEAR)
    rgba8 Color;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetPipeline, SETPIPELINE)
    const Pipeline* Pipeline;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetTexture, SETTEXTURE)
    int Slot;
    TextureView View;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetSampler, SETSAMPLER)
    int Slot;
    Sampler State;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetRenderTarget, SETRENDERTARGET)
    RenderTargetView Target;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetConstants, SETCONSTANTS)
    uint32_t Size;
    const void* Data() const { return Size != 0 ? (const void*)(this + 1) : NULL; }
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetBlendFactor, SETBLENDFACTOR)
    float Factor[4];
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(DrawTriangleList, DRAWTRIANGLELIST)
    const void* Vertices;
    uint32_t NumPrimitives;
    mat4 Transform;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(DrawTriangleListIndexed, DRAWTRIANGLELISTINDEXED)
    const void* Vertices;
    const void* Indices;
    uint32_t NumPrimitives;
    int Flags;
    mat4 Transform;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(Resolve, RESOLVE)
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(ResolveToTexture, RESOLVETOTEXTURE)
    TextureView Texture;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(Set2DTarget, SET2DTARGET)
    Target2D Target;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(DrawLine, DRAWLINE)
    int X0, Y0, X1, Y1;
    rgba8 Color;
    uint8_t Thickness;
    LineStyle Style;
PJD_END_COMMAND()

struct PJD_ALIGN(DEFAULT_ALIGNMENT) CmdDataDrawShape2D
{
    CmdDataHeader header;
    int X, Y, W, H;
    rgba8 Color;
    FillStyle Style;
};

PJD_BEGIN_COMMAND(WriteString, WRITESTRING)
    int X, Y;
    rgba8 Color;
    uint16_t Length;
    const char* Text() const { return (const char*)(this + 1); }
PJD_END_COMMAND()

struct CommandList
{
    uint8_t* Base;
    size_t   Capacity;
    size_t   Offset;
    uint32_t NumCommands;
    bool     Overflowed;

    uint32_t ReferencedLifetimes;
    uint32_t ReleaseCounts[LIFETIME_ID_COUNT];

    LifetimeId MemoryLifetime;
    FenceValue LastSubmit;
};

void* CommandListAllocate(CommandList* list, CmdType type, size_t size);

template<typename T>
T* CommandListRecord(CommandList* list)
{
    static_assert(sizeof(T) % DEFAULT_ALIGNMENT == 0 && sizeof(T) <= UINT16_MAX, "bad command size");
    return (T*)CommandListAllocate(list, T::Type, sizeof(T));
}

static PJD_INLINE size_t CommandListRemaining(CommandList* list)
{
    assert(list != NULL);
    return list->Capacity - list->Offset;
}

void CommandListInitialize(CommandList* list, void* memory, size_t capacity);

//-----------------------------------------------------------------------------
// Render Thread
//-----------------------------------------------------------------------------
void RenderThreadStart(int swapChainImageCount);
void RenderThreadStop();
void RenderThreadBeginFrame();
uint32_t RenderThreadAcquireFrameBuffer();
uint32_t RenderThreadPresentBegin();
void RenderThreadPresentEnd();
bool RenderThreadIsPresenting();

//-----------------------------------------------------------------------------
// Backend
//-----------------------------------------------------------------------------
ExecuteSettings RasterGetExecuteSettings();
void ExecuteCommandList(const CommandList* commandList, size_t end, const ExecuteSettings& settings);
void ExecuteFrameBegin();

#endif // PJD_RENDERER_COMMANDLIST_INTERNAL_H