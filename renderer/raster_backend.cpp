#include "renderer/raster_internal.h"
#include "renderer/raster2d_internal.h"
#include "renderer/commandlist_internal.h"
#include "common/profile.h"

uint32_t*    SwapChainBuffers[MAX_SWAPCHAIN_BUFFERS];
int          SwapChainHeight;
int          SwapChainWidth;
int          SwapChainBufferCount;
uint32_t*    FrameBuffer;

static bool Begin2D(Target2D* target)
{
    *target = Exec2DTarget;
    if (Exec2DTarget == Target2D::COLOR_BUFFER) 
    {
        if (!HasRenderTarget()) {
            return false;
        }
        FlushPendingDraws(true);
    }
    else {
        RenderThreadAcquireFrameBuffer();
    }
    return true;
}

static void ExecuteShape2D(CmdType type, const CmdDataDrawShape2D* cmd)
{
    Target2D target;
    if (!Begin2D(&target)) {
        return;
    }

    switch (type)
    {
    case CmdType::DRAWRECTANGLE:
        Raster2DRectangle(target, cmd->X, cmd->Y, cmd->W, cmd->H, cmd->Color, cmd->Style);
        break;
    case CmdType::DRAWCIRCLE:
        Raster2DCircle(target, cmd->X, cmd->Y, cmd->W, cmd->Color, cmd->Style);
        break;
    case CmdType::DRAWELLIPSE:
        Raster2DEllipse(target, cmd->X, cmd->Y, cmd->W, cmd->H, cmd->Color, cmd->Style);
        break;
    }
}

bool HasRenderTarget()
{
    return Ctx.Target.Color != NULL;
}

uint32_t* AcquireFrameBuffer()
{
    if (FrameBuffer == NULL) {
        FrameBuffer = SwapChainBuffers[RenderThreadAcquireFrameBuffer()];
    }
    return FrameBuffer;
}

void ExecuteSetRenderTarget(const RenderTargetView& target)
{
    if (target.Color != Ctx.Target.Color && NumPendingDraws > 0) {
        FlushPendingDraws(true);
    }
    Ctx.Target = target;
}

void ExecuteClear(rgba8 color)
{
    if (!HasRenderTarget()) {
        return;
    }

    FlushPendingDraws(true);

    PROFILE_AUTO("Frame Buffer Clear");

    const int numTiles = RenderTargetTileCount(Ctx.Target.Width, Ctx.Target.Height);
    const int bufferSize = numTiles * TILE_WIDTH * TILE_HEIGHT;

    rgba8* colorBuffer = (rgba8*)Ctx.Target.Color;
    for (int i = 0; i < bufferSize; ++i) {
        colorBuffer[i] = color;
    } 

    float* depthBuffer = (float*)Ctx.Target.Depth;
    for (int i = 0; i < bufferSize; ++i) {
        depthBuffer[i] = 1.0f;
    }

    ++*Ctx.Target.HiZGeneration;
}

void DrawPixelToScreen(int x, int y, rgba8 color)
{
    if (x < 0 || x >= SwapChainWidth || y < 0 || y >= SwapChainHeight) {
        return;
    }
    ((rgba8*)AcquireFrameBuffer())[y * PJD_FB_WIDTH + x] = color;
}

void ExecuteCommandList(const CommandList* list, size_t endOffset, const ExecuteSettings& settings)
{
    assert(!IsExecuting && "command list can't be submitted while on runs");
    if (IsExecuting) {
        return;
    }
    IsExecuting = true;

    ExecSettings = settings;
#if PJD_DEBUG_VIEW_ENABLED
    Ctx.DebugMode = (DebugMode)settings.DebugMode;
#endif // PJD_DEBUG_VIEW_ENABLED

    ExecPipeline = NULL;
    for (int slot = 0; slot < MAX_TEXTURE_SLOTS; ++slot)
    {
        ExecTextures[slot].Sampler = DefaultSampler;
        ExecuteSetTexture(slot, CheckerboardView);
    }
    ExecConstants = NULL;
    for (float& factor : ExecBlendFactor) {
        factor = 1.0f;
    }
    Exec2DTarget = Target2D::SCREEN;
    Ctx.Target = {};

    const uint8_t* ptr = list->Base;
    const uint8_t* end = list->Base + endOffset;

    while (ptr < end)
    {
        const CmdDataHeader* header = (const CmdDataHeader*)ptr;
        assert(header->Size > 0 && ptr + header->Size <= end);

        switch (header->Type)
        {
        case CmdType::CLEAR:
            ExecuteClear(((const CmdDataClear*)ptr)->Color);
            break;
        case CmdType::SETPIPELINE:
            ExecPipeline = ((const CmdDataSetPipeline*)ptr)->Pipeline;
            break;
        case CmdType::SETBLENDFACTOR:
            memcpy(ExecBlendFactor, ((const CmdDataSetBlendFactor*)ptr)->Factor, sizeof(ExecBlendFactor));
            break;
        case CmdType::SETTEXTURE:
            ExecuteSetTexture(((const CmdDataSetTexture*)ptr)->Slot, ((const CmdDataSetTexture*)ptr)->View);
            break;
        case CmdType::SETSAMPLER:
            ExecuteSetSampler(((const CmdDataSetSampler*)ptr)->Slot, ((const CmdDataSetSampler*)ptr)->State);
            break;
        case CmdType::SETRENDERTARGET:
            ExecuteSetRenderTarget(((const CmdDataSetRenderTarget*)ptr)->Target);
            break;
        case CmdType::SETCONSTANTS:
            ExecConstants = ((const CmdDataSetConstants*)ptr)->Data();
            break;
        case CmdType::DRAWTRIANGLELIST:
            ExecuteDrawTriangleList((const CmdDataDrawTriangleList*)ptr);
            break;
        case CmdType::DRAWTRIANGLELISTINDEXED:
            ExecuteDrawTriangleList((const CmdDataDrawTriangleListIndexed*)ptr);
            break;
        case CmdType::RESOLVE:
            ExecuteResolveFrameBuffer();
            break;
        case CmdType::RESOLVETOTEXTURE:
            ExecuteResolveToTexture(((const CmdDataResolveToTexture*)ptr)->Texture);
            break;
        case CmdType::SET2DTARGET:
            Exec2DTarget = ((const CmdDataSet2DTarget*)ptr)->Target;
            break;
        case CmdType::DRAWLINE:
        {
            auto* cmd = (const CmdDataDrawLine*)ptr;
            Target2D target;
            if (Begin2D(&target)) {
                Raster2DLine(target, cmd->X0, cmd->Y0, cmd->X1, cmd->Y1, cmd->Color, cmd->Thickness, cmd->Style);
            }
            break;
        }
        case CmdType::DRAWRECTANGLE:
        case CmdType::DRAWCIRCLE:
        case CmdType::DRAWELLIPSE:
            ExecuteShape2D(header->Type, (const CmdDataDrawShape2D*)ptr);
            break;
        case CmdType::WRITESTRING:
        {
            auto* cmd = (const CmdDataWriteString*)ptr;
            Target2D target;
            if (Begin2D(&target)) {
                Raster2DString(target, cmd->Text(), cmd->Length, cmd->X, cmd->Y, cmd->Color);
            }
            break;
        }
        default:
            assert(false && "unknown command\n");
            break;
        }

        ptr += header->Size;
    }

    if (NumPendingDraws > 0) {
        FlushPendingDraws(true);
    }

    IsExecuting = false;
}