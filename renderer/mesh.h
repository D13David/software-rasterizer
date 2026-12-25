#ifndef PJD_RENDERER_MESH_H
#define PJD_RENDERER_MESH_H

#include "renderer/raster_types.h"
#include "math/mathlib.h"

struct MeshAnimSeq
{
    char        Name[16];
    uint32_t    StartFrame;
    uint32_t    NumFrames;
    float       Rate;
};

struct MeshSurfaceDesc
{
    BufferHandle  IndexBuffer;
    uint32_t      NumPrimitives;
    TextureHandle Texture;
};

struct MeshDesc
{
    BufferHandle  VertexBuffer;
    uint32_t      NumVertices;
    uint32_t      NumVertsPerFrame;

    const InputElementDescriptor* InputElements;
    int NumInputElements;

    const MeshSurfaceDesc* Surfaces;
    int NumSurfaces;

    const MeshAnimSeq* AnimSeqs;
    int NumAnimSeqs;
};

MeshHandle MeshCreate(const MeshDesc& desc, AllocationType allocType = AllocationType::SCENE);

void MeshSetSurfaceTexture(MeshHandle mesh, int surface, TextureHandle texture);

int MeshFindAnimSequence(MeshHandle mesh, const char* name);

void MeshUpdateFrame(MeshHandle mesh, int anim, float frame);
void MeshUpdateFrameBlendAnims(MeshHandle mesh, int anim1, int anim2, int frame1, int frame2, float blendFactor);

InputLayoutHandle MeshGetInputLayout(MeshHandle mesh);

void MeshDraw(struct CommandList* commandList, MeshHandle mesh, mat4 worldViewProj);

#endif // PJD_RENDERER_MESH_H