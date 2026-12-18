#include "renderer/commandlist_internal.h"
#include "renderer/resources_internal.h"
#include "renderer/texture_loader.h"

static void CommandListReference(CommandList* list, Lifetime lifetime)
{
    const uint32_t bit = 1u << (int)lifetime;
    if ((list->ReferencedLifetimes & bit) == 0)
    {
        list->ReferencedLifetimes |= bit;
        list->ReleaseCounts[(int)lifetime] = ResourcesGetReleaseCount(lifetime);
    }
}

CommandList* CommandListCreate(Lifetime lifetime, size_t capacity)
{
    Arena* allocator = ResourcesGetMemory(lifetime);
    size_t mark = ArenaMark(allocator);

    CommandList* list = ArenaPushArray<CommandList>(allocator, 1);
    void* memory = ArenaPush(allocator, capacity, DEFAULT_ALIGNMENT);
    if (list == NULL || memory == NULL)
    {
        ArenaPopTo(allocator, mark);
        return NULL;
    }

    CommandListInitialize(list, memory, capacity);
    return list;
}

void CommandListReset(CommandList* list)
{
    list->Offset = 0;
    list->NumCommands = 0;
    list->Overflowed = false;
    list->ReferencedLifetimes = 0;
}

bool CommandListIsValid(const CommandList* list)
{
    return !list->Overflowed;
}

void CommandListSubmit(const CommandList* list)
{
    assert(list != NULL);

    SubmitImmediateCommands();

    if (list->Overflowed)
    {
        Trace("command list overflowed (%zu bytes), cannot be submitted\n", list->Capacity);
        return;
    }

    if (list->NumCommands == 0) {
        return;
    }

    for (int i = 0; i < (int)Lifetime::COUNT; ++i)
    {
        if ((list->ReferencedLifetimes & (1u << i)) != 0 && list->ReleaseCounts[i] != ResourcesGetReleaseCount((Lifetime)i))
        {
            assert(false && "command list references a released resource lifetime");
            Trace("command list outlived a resource release, cannot be submitted\n");
            return;
        }
    }

    ExecuteCommandList(list);
}

void* CommandListAllocate(CommandList* list, CmdType type, size_t size)
{
    if (list->Overflowed || size > CommandListRemaining(list))
    {
        list->Overflowed = true;
        return NULL;
    }

    CmdDataHeader* header = (CmdDataHeader*)(list->Base + list->Offset);
    header->Type = type;
    header->Pad = 0;
    header->Size = (uint16_t)size;

    list->Offset += size;
    list->NumCommands += 1;

    return header;
}

void CommandListInitialize(CommandList* list, void* memory, size_t capacity)
{
    assert(((uintptr_t)memory % DEFAULT_ALIGNMENT) == 0);
    memset(list, 0, sizeof(CommandList));
    list->Base = (uint8_t*)memory;
    list->Capacity = capacity;
}

void CmdClear(CommandList* list, rgba8 color)
{
    if (auto* cmd = CommandListRecord<CmdDataClear>(list))
    {
        cmd->Color = color;
    }
}
void CmdSetPixelShader(CommandList* list, PS shader, bool canDiscard /*= false*/)
{
    if (auto* cmd = CommandListRecord<CmdDataSetPixelShader>(list))
    {
        cmd->CanDiscard = canDiscard;
        cmd->Shader = shader;
    }
}
void CmdSetTextureView(CommandList* list, const TextureView& view, Lifetime lifetime)
{
    if (auto* cmd = CommandListRecord<CmdDataSetSetTexture>(list))
    {
        cmd->View = view;
    }
}
void CmdSetTexture(CommandList* list, TextureHandle texture)
{
    TextureView view;
    Lifetime lifetime;
    if (!TextureResolve(texture, &view, &lifetime)) {
        TextureResolve(TextureGetCheckerboard(), &view, &lifetime);
    }
    CmdSetTextureView(list, view, lifetime);
}
void CmdSetTextureFilter(CommandList* list, TextureFilter filter)
{
    if (auto* cmd = CommandListRecord<CmdDataSetTextureFilter>(list))
    {
        cmd->Filter = filter;
    }
}
void CmdSetDrawMode(CommandList* list, DrawMode drawMode)
{
    if (auto* cmd = CommandListRecord<CmdDataSetSetDrawMode>(list))
    {
        cmd->Mode = drawMode;
    }
}
void CmdSetDepthWrite(CommandList* list, bool enabled)
{
    if (auto* cmd = CommandListRecord<CmdDataSetDepthWrite>(list))
    {
        cmd->Enabled = enabled;
    }
}
void CmdResolve(CommandList* list)
{
    CommandListRecord<CmdDataResolve>(list);
}
void CmdDrawTriangleList(CommandList* list, BufferHandle vertices, BufferHandle indices, InputLayoutHandle layout, int numPrimivives, mat4 transform, bool parallel)
{
    BufferView vertexBufferView, indexBufferView;
    if (numPrimivives <= 0 || !BufferResolve(vertices, &vertexBufferView) || !BufferResolve(indices, &indexBufferView)) {
        return;
    }

    assert((size_t)numPrimivives * 3 * sizeof(uint32_t) <= indexBufferView.Size);

    if (auto* cmd = CommandListRecord<CmdDataDrawTriangleList>(list))
    {
        cmd->NumPrimitives = numPrimivives;
        cmd->Layout = layout;
        cmd->Parallel = parallel;
        cmd->Vertices = vertexBufferView.Data;
        cmd->Indices = (const uint32_t*)indexBufferView.Data;
        Matrix4Copy(transform, cmd->Transform);
        CommandListReference(list, vertexBufferView.Lifetime);
        CommandListReference(list, indexBufferView.Lifetime);
    }
}