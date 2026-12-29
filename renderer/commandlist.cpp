#include "renderer/commandlist_internal.h"
#include "renderer/resources_internal.h"
#include "renderer/texture_loader.h"

static void CommandListReference(CommandList* commandList, LifetimeId lifetime)
{
    const uint32_t bit = 1u << lifetime;
    if ((commandList->ReferencedLifetimes & bit) == 0)
    {
        commandList->ReferencedLifetimes |= bit;
        commandList->ReleaseCounts[lifetime] = ResourcesGetReleaseCount(lifetime);
    }
}

CommandList* CommandListCreate(AllocationType allocType, size_t capacity)
{
    Arena* allocator = ResourcesGetMemory(allocType);
    size_t mark = ArenaMark(allocator);

    CommandList* commandList = ArenaPushArray<CommandList>(allocator, 1);
    void* memory = ArenaPush(allocator, capacity, DEFAULT_ALIGNMENT);
    if (commandList == NULL || memory == NULL)
    {
        ArenaPopTo(allocator, mark);
        return NULL;
    }

    CommandListInitialize(commandList, memory, capacity);
    commandList->MemoryLifetime = ResourcesGetLifetimeId(allocType);
    return commandList;
}

void CommandListReset(CommandList* commandList)
{
    FenceWait(commandList->LastSubmit);

    commandList->Offset = 0;
    commandList->NumCommands = 0;
    commandList->Overflowed = false;
    commandList->ReferencedLifetimes = 0;
}

bool CommandListIsValid(const CommandList* commandList)
{
    return !commandList->Overflowed;
}

void* CommandListAllocate(CommandList* commandList, CmdType type, size_t size)
{
    if (commandList->Overflowed || size > CommandListRemaining(commandList))
    {
        commandList->Overflowed = true;
        return NULL;
    }

    CmdDataHeader* header = (CmdDataHeader*)(commandList->Base + commandList->Offset);
    header->Type = type;
    header->Pad = 0;
    header->Size = (uint16_t)size;

    commandList->Offset += size;
    commandList->NumCommands += 1;

    return header;
}

void CommandListInitialize(CommandList* commandList, void* memory, size_t capacity)
{
    assert(((uintptr_t)memory % DEFAULT_ALIGNMENT) == 0);
    memset(commandList, 0, sizeof(CommandList));
    commandList->Base = (uint8_t*)memory;
    commandList->Capacity = capacity;
}

void CmdClear(CommandList* commandList, rgba8 color)
{
    if (auto* cmd = CommandListRecord<CmdDataClear>(commandList))
    {
        cmd->Color = color;
    }
}

void CmdSetPipeline(CommandList* commandList, PipelineHandle pipeline)
{
    LifetimeId lifetime;
    const Pipeline* pso = PipelineResolve(pipeline, &lifetime);
    if (auto* cmd = CommandListRecord<CmdDataSetPipeline>(commandList))
    {
        cmd->Pipeline = pso;
        if (pso != NULL) {
            CommandListReference(commandList, lifetime);
        }
    }
}

void CmdSetConstants(CommandList* commandList, const void* data, size_t size)
{
    assert(size <= MAX_DRAW_CONSTANTS);
    if (data == NULL || size > MAX_DRAW_CONSTANTS) {
        size = 0;
    }

    static_assert(sizeof(CmdDataSetConstants) % DEFAULT_ALIGNMENT == 0, "constants need 16 byte alignment");
    const size_t commandSize = (sizeof(CmdDataSetConstants) + size + DEFAULT_ALIGNMENT - 1) & ~(size_t)(DEFAULT_ALIGNMENT - 1);
    if (auto* cmd = (CmdDataSetConstants*)CommandListAllocate(commandList, CmdType::SETCONSTANTS, commandSize))
    {
        cmd->Size = (uint32_t)size;
        if (size != 0) {
            memcpy(cmd + 1, data, size);
        }
    }
}

void CmdSetTexture(CommandList* commandList, TextureHandle texture, int slot /*= 0*/)
{
    assert(slot >= 0 && slot < MAX_TEXTURE_SLOTS);
    if (slot < 0 || slot >= MAX_TEXTURE_SLOTS) {
        return;
    }

    TextureView view;
    LifetimeId lifetime;
    if (!TextureResolve(texture, &view, &lifetime)) {
        TextureResolve(TextureGetCheckerboard(), &view, &lifetime);
    }
    
    if (auto* cmd = CommandListRecord<CmdDataSetTexture>(commandList))
    {
        cmd->Slot = slot;
        cmd->View = view;
        CommandListReference(commandList, lifetime);
    }
}

void CmdSetSampler(CommandList* commandList, SamplerHandle sampler, int slot /*= 0*/)
{
    assert(slot >= 0 && slot < MAX_TEXTURE_SLOTS);
    if (slot < 0 || slot >= MAX_TEXTURE_SLOTS) {
        return;
    }

    Sampler state;
    if (!SamplerResolve(sampler, &state)) { 
        state = DefaultSampler;
    }

    if (auto* cmd = CommandListRecord<CmdDataSetSampler>(commandList)) 
    {
        cmd->Slot = slot;
        cmd->State = state;
    }
}

void CmdResolve(CommandList* commandList)
{
    CommandListRecord<CmdDataResolve>(commandList);
}

void CmdSetRenderTarget(CommandList* commandList, RenderTargetHandle target)
{
    RenderTargetView view = {};
    LifetimeId lifetime;
    const bool valid = RenderTargetResolve(target, &view, &lifetime);

    if (auto* cmd = CommandListRecord<CmdDataSetRenderTarget>(commandList))
    {
        cmd->Target = view;
        if (valid) {
            CommandListReference(commandList, lifetime);
        }
    }
}

void CmdResolveToTexture(CommandList* commandList, TextureHandle texture)
{
    TextureView view;
    LifetimeId lifetime;
    if (!TextureResolve(texture, &view, &lifetime)) {
        return;
    }

    if (auto* cmd = CommandListRecord<CmdDataResolveToTexture>(commandList))
    {
        cmd->Texture = view;
        CommandListReference(commandList, lifetime);
    }
}

void CmdDrawTriangleList(CommandList* commandList, BufferHandle vertices, int numPrimivives, mat4 transform)
{
    BufferView vertexBufferView;
    if (numPrimivives <= 0 || !BufferResolve(vertices, &vertexBufferView)) {
        return;
    }

    if (auto* cmd = CommandListRecord<CmdDataDrawTriangleList>(commandList))
    {
        cmd->NumPrimitives = numPrimivives;
        cmd->Vertices = vertexBufferView.Data;
        Matrix4Copy(transform, cmd->Transform);
        CommandListReference(commandList, vertexBufferView.AllocationType);
    }
}

void CmdDrawTriangleListIndexed(CommandList* commandList, BufferHandle vertices, BufferHandle indices, int numPrimivives, mat4 transform)
{
    BufferView vertexBufferView, indexBufferView;
    if (numPrimivives <= 0 || !BufferResolve(vertices, &vertexBufferView) || !BufferResolve(indices, &indexBufferView)) {
        return;
    }

    const bool ib16 = (BufferGetFlags(indices) & BufferFlags::IB16) != BufferFlags::NONE;

    assert(!BufferIsValid(indices) || (size_t)numPrimivives * 3 * (ib16 ? sizeof(uint16_t) : sizeof(uint32_t)) <= indexBufferView.Size);

    if (auto* cmd = CommandListRecord<CmdDataDrawTriangleListIndexed>(commandList))
    {
        cmd->NumPrimitives = numPrimivives;
        cmd->Vertices = vertexBufferView.Data;
        cmd->Indices = indexBufferView.Data;
        cmd->Flags = ib16 ? DrawFlags::INDEX_STREAM_16BIT : DrawFlags::NONE;
        Matrix4Copy(transform, cmd->Transform);
        CommandListReference(commandList, vertexBufferView.AllocationType);
        CommandListReference(commandList, indexBufferView.AllocationType);
    }
}

void CmdSetBlendFactor(CommandList* commandList, const float factor[4])
{
    if (auto* cmd = CommandListRecord<CmdDataSetBlendFactor>(commandList))
    {
        const float one[] = { 1, 1, 1, 1 };
        const float* rgba = factor != NULL ? factor : one;
        cmd->Factor[0] = rgba[2];
        cmd->Factor[1] = rgba[1];
        cmd->Factor[2] = rgba[0];
        cmd->Factor[3] = rgba[3];
    }
}

void CmdSet2DTarget(CommandList* commandList, Target2D target)
{
    if (auto* cmd = CommandListRecord<CmdDataSet2DTarget>(commandList)) {
        cmd->Target = target;
    }
}

void CmdDrawLine(CommandList* commandList, int x0, int y0, int x1, int y1, rgba8 color, uint8_t thickness /*= 1*/, LineStyle style /*= LineStyle::SOLID_LINE*/)
{
    if (auto* cmd = CommandListRecord<CmdDataDrawLine>(commandList)) {
        cmd->X0 = x0;
        cmd->Y0 = y0;
        cmd->X1 = x1;
        cmd->Y1 = y1;
        cmd->Color = color;
        cmd->Thickness = thickness;
        cmd->Style = style;
    }
}

static void Record2DShape(CommandList* commandList, CmdType type, int x, int y, int w, int h, rgba8 color, FillStyle style)
{
    static_assert(sizeof(CmdDataDrawShape2D) % DEFAULT_ALIGNMENT == 0, "bad command size");

    if (auto* cmd = (CmdDataDrawShape2D*)CommandListAllocate(commandList, type, sizeof(CmdDataDrawShape2D)))
    {
        cmd->X = x;
        cmd->Y = y;
        cmd->W = w;
        cmd->H = h;
        cmd->Color = color;
        cmd->Style = style;
    }
}

void CmdDrawRectangle(CommandList* commandList, int x, int y, int w, int h, rgba8 color, FillStyle style /*= FillStyle::SOLID_FILL*/)
{
    Record2DShape(commandList, CmdType::DRAWRECTANGLE, x, y, w, h, color, style);
}

void CmdDrawCircle(CommandList* commandList, int cx, int cy, int radius, uint32_t color, FillStyle style /*= FillStyle::SOLID_FILL*/)
{
    Record2DShape(commandList, CmdType::DRAWCIRCLE, cx, cy, radius, -1, color, style);
}

void CmdDrawEllipse(CommandList* commandList, int cx, int cy, int rx, int ry, uint32_t color, FillStyle style /*= FillStyle::SOLID_FILL*/)
{
    Record2DShape(commandList, CmdType::DRAWELLIPSE, cx, cy, rx, ry, color, style);
}

void CmdWriteString(CommandList* commandList, const char* text, int posX, int posY, uint32_t color /*= COLOR(1, 1, 1)*/)
{
    static_assert(sizeof(CmdDataWriteString) + MAX_2D_TEXT_LENGTH + DEFAULT_ALIGNMENT <= UINT16_MAX, "text too long for a command");

    const size_t length = text != NULL ? strnlen(text, MAX_2D_TEXT_LENGTH) : 0;
    if (length == 0) {
        return;
    }

    const size_t size = (sizeof(CmdDataWriteString) + length + DEFAULT_ALIGNMENT - 1) & ~(size_t)(DEFAULT_ALIGNMENT - 1);
    if (auto* cmd = (CmdDataWriteString*)CommandListAllocate(commandList, CmdType::WRITESTRING, size))
    {
        cmd->X = posX;
        cmd->Y = posY;
        cmd->Color = color;
        cmd->Length = (uint16_t)length;
        memcpy(cmd + 1, text, length);
    }
}