#ifndef PJD_RENDERER_COMMANDLIST_INTERNAL_H
#define PJD_RENDERER_COMMANDLIST_INTERNAL_H

#include "renderer/commandlist.h"
#include "renderer/raster.h"
#include "renderer/raster_internal.h"

#define DEFAULT_ALIGNMENT 16

enum class CmdType : uint8_t
{
    CLEAR,
    SETPIXELSHADER,
    SETTEXTURE,
    SETTEXTUREFILTER,
    SETDRAWMODE,
    SETDEPTHWRITE,
    DRAWTRIANGLELIST,
    RESOLVE
};

typedef struct CmdDataHeader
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

PJD_BEGIN_COMMAND(SetPixelShader, SETPIXELSHADER)
    bool CanDiscard;
    PS Shader;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetSetTexture, SETTEXTURE)
    TextureView View;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetTextureFilter, SETTEXTUREFILTER)
    TextureFilter Filter;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetSetDrawMode, SETDRAWMODE)
    DrawMode Mode;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(SetDepthWrite, SETDEPTHWRITE)
    bool Enabled;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(DrawTriangleList, DRAWTRIANGLELIST)
    int NumPrimitives;
    InputLayoutHandle Layout;
    bool Parallel;
    const void* Vertices;
    const uint32_t* Indices;
    mat4 Transform;
PJD_END_COMMAND()

PJD_BEGIN_COMMAND(Resolve, RESOLVE)
PJD_END_COMMAND()

struct CommandList
{
    uint8_t* Base;
    size_t   Capacity;
    size_t   Offset;
    uint32_t NumCommands;
    bool     Overflowed;

    uint32_t ReferencedLifetimes;
    uint32_t ReleaseCounts[(int)Lifetime::COUNT];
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

void CmdSetTextureView(CommandList* list, const TextureView& view, Lifetime lifetime);

void ExecuteCommandList(const CommandList* list);
void SubmitImmediateCommands();

#endif // PJD_RENDERER_COMMANDLIST_INTERNAL_H