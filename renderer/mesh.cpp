#include "renderer/mesh.h"
#include "renderer/raster_internal.h"
#include "renderer/resources_internal.h"
#include "renderer/commandlist.h"
#include "common/handle_pool.h"

#define MESH_MAX_INPUT_ELEMENTS 3

struct MeshSlot
{
    BufferHandle           VertexBuffer;
    BufferHandle           FrameBuffer;
    uint32_t               NumVertices;
    uint32_t               NumVertsPerFrame;
    InputLayoutHandle      Layout;
    MeshSurfaceDesc*       Surfaces;
    int                    NumSurfaces;
    MeshAnimSeq*           AnimSeqs;
    int                    NumAnimSeqs;
    LifetimeId             AllocationType;
};

static void DestroySlot(MeshHandle mesh, MeshSlot* slot)
{
    BufferDestroy(slot->VertexBuffer);
    BufferDestroy(slot->FrameBuffer);
    InputLayoutDestroy(slot->Layout);
    for (int i = 0; i < slot->NumSurfaces; ++i) {
        BufferDestroy(slot->Surfaces[i].IndexBuffer);
    }
}

PJD_DEFINE_POOL(Mesh, MAX_MESHES, &DestroySlot);

template<typename T>
static bool CopyArray(Arena* allocator, const T* src, int count, T** dst)
{
    assert(src != NULL && dst != NULL);

    *dst = NULL;
    if (count == 0) {
        return true;
    }

    *dst = ArenaPushArray<T>(allocator, count);
    if (*dst == NULL) {
        return false;
    }

    memcpy(*dst, src, count * sizeof(T));
    
    return true;
}

MeshHandle MeshCreate(const MeshDesc& desc, AllocationType allocType /*= AllocationType::SCENE*/)
{
    assert(desc.NumInputElements <= MESH_MAX_INPUT_ELEMENTS);

    Arena* allocator = ResourcesGetMemory(allocType);
    size_t mark = ArenaMark(allocator);

    MeshSurfaceDesc* surfaces;
    MeshAnimSeq* animSeqs;
    if (!CopyArray(allocator, desc.Surfaces, desc.NumSurfaces, &surfaces) ||
        !CopyArray(allocator, desc.AnimSeqs, desc.NumAnimSeqs, &animSeqs))
    {
        return MeshHandle::INVALID;
    }

    InputLayoutHandle layout = InputLayoutCreate(desc.InputElements, desc.NumInputElements, allocType);
    if (!InputLayoutIsValid(layout))
    {
        ArenaPopTo(allocator, mark);
        return MeshHandle::INVALID;
    }

    MeshSlot* mesh;
    MeshHandle handle = MeshPool.Allocate(&mesh);
    if (handle == MeshHandle::INVALID) 
    {
        Trace("mesh pool full (%d meshes)\n", MAX_MESHES);
        InputLayoutDestroy(layout);
        ArenaPopTo(allocator, mark);
        return handle;
    }

    mesh->VertexBuffer = desc.VertexBuffer;
    mesh->NumVertices = desc.NumVertices;
    mesh->NumVertsPerFrame = desc.NumVertsPerFrame;
    mesh->Layout = layout;
    mesh->Surfaces = surfaces;
    mesh->NumSurfaces = desc.NumSurfaces;
    mesh->AnimSeqs = animSeqs;
    mesh->NumAnimSeqs = desc.NumAnimSeqs;
    mesh->AllocationType = ResourcesGetLifetimeId(allocType);

    return handle;
}

void MeshSetSurfaceTexture(MeshHandle mesh, int surface, TextureHandle texture)
{
    MeshSlot* slot = MeshPool.Get(mesh);
    if (slot && surface >= 0 && surface < slot->NumSurfaces) {
        slot->Surfaces[surface].Texture = texture;
    }
}

int MeshFindAnimSequence(MeshHandle mesh, const char* name)
{
    MeshSlot* slot = MeshPool.Get(mesh);
    if (slot == NULL) {
        return -1;
    }

    for (int i = 0; i < slot->NumAnimSeqs; ++i)
    {
        if (!strcmp(slot->AnimSeqs[i].Name, name)) {
            return i;
        }
    }

    return -1;
}

static void UpdateFramesExplicite(MeshSlot* slot, int frameOffset1, int frameOffset2, float blendFactor)
{
    const InputLayout* layout = InputLayoutResolve(slot->Layout);
    if (layout == NULL) {
        return;
    }
    size_t vertexSize = InputStreamStride(layout->Elements, layout->NumElements);

    BufferDestroy(slot->FrameBuffer);
    slot->FrameBuffer = BufferCreate(slot->NumVertsPerFrame * vertexSize, NULL, AllocationType::FRAME);

    float* target = (float*)BufferGetData(slot->FrameBuffer);
    if (target == NULL) {
        return;
    }

    const uint8_t* vertices = (const uint8_t*)BufferGetData(slot->VertexBuffer);
    float* uvReference = (float*)vertices;
    float* frame1Start = (float*)(vertices + (frameOffset1 * vertexSize));
    float* frame2Start = (float*)(vertices + (frameOffset2 * vertexSize));

    for (uint32_t i = 0; i < slot->NumVertsPerFrame; ++i)
    {
        // FIXME: proper lookup, this assumes position location
        float x1, y1, z1, x2, y2, z2;
        x1 = frame1Start[0]; y1 = frame1Start[1]; z1 = frame1Start[2];
        x2 = frame2Start[0]; y2 = frame2Start[1]; z2 = frame2Start[2];

        target[0] = x1 + (x2 - x1) * blendFactor;
        target[1] = y1 + (y2 - y1) * blendFactor;
        target[2] = z1 + (z2 - z1) * blendFactor;
        target[3] = uvReference[3];
        target[4] = uvReference[4];

        uvReference += vertexSize / sizeof(float);
        frame1Start += vertexSize / sizeof(float);
        frame2Start += vertexSize / sizeof(float);
        target += vertexSize / sizeof(float);
    }
}

void MeshUpdateFrame(MeshHandle mesh, int anim, float frame)
{
    MeshSlot* slot = MeshPool.Get(mesh);
    if (slot == NULL || anim < 0 || anim >= slot->NumAnimSeqs) {
        return;
    }

    const MeshAnimSeq* seq = &slot->AnimSeqs[anim];
    int firstFrame = (int)frame;
    int offset1 = (seq->StartFrame + ((firstFrame + 0) % seq->NumFrames)) * slot->NumVertsPerFrame;
    int offset2 = (seq->StartFrame + ((firstFrame + 1) % seq->NumFrames)) * slot->NumVertsPerFrame;
    UpdateFramesExplicite(slot, offset1, offset2, frame - firstFrame);
}

void MeshUpdateFrameBlendAnims(MeshHandle mesh, int anim1, int anim2, int frame1, int frame2, float blendFactor)
{
    MeshSlot* slot = MeshPool.Get(mesh);
    if (slot == NULL || anim1 < 0 || anim1 >= slot->NumAnimSeqs || anim2 < 0 || anim2 >= slot->NumAnimSeqs) {
        return;
    }

    const MeshAnimSeq* seq1 = &slot->AnimSeqs[anim1];
    const MeshAnimSeq* seq2 = &slot->AnimSeqs[anim2];
    int offset1 = (seq1->StartFrame + (frame1 % seq1->NumFrames)) * slot->NumVertsPerFrame;
    int offset2 = (seq2->StartFrame + (frame2 % seq2->NumFrames)) * slot->NumVertsPerFrame;
    UpdateFramesExplicite(slot, offset1, offset2, blendFactor);
}

InputLayoutHandle MeshGetInputLayout(MeshHandle mesh)
{
    MeshSlot* slot = MeshPool.Get(mesh);
    return slot != NULL ? slot->Layout : InputLayoutHandle::INVALID;
}

void MeshDraw(CommandList* commandList, MeshHandle mesh, mat4 worldViewProj)
{
    MeshSlot* slot = MeshPool.Get(mesh);
    if (slot == NULL) {
        return;
    }

    BufferHandle vertices = BufferIsValid(slot->FrameBuffer) ? slot->FrameBuffer : slot->VertexBuffer;

    for (int i = 0; i < slot->NumSurfaces; ++i)
    {
        const MeshSurfaceDesc* surface = &slot->Surfaces[i];
        CmdSetTexture(commandList, surface->Texture);
        CmdDrawTriangleListIndexed(commandList, vertices, surface->IndexBuffer, surface->NumPrimitives, worldViewProj);
    }
}