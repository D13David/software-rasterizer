#ifndef PJD_RENDERER_MESH_H
#define PJD_RENDERER_MESH_H

#include "renderer/raster_types.h"

struct Surface
{
    uint32_t*   IndexBuffer;
    uint16_t    NumPrimitives;
    TextureView Texture;
};

struct MeshAnimSeq
{
    char        Name[16];
    uint32_t    StartFrame;
    uint32_t    NumFrames;
    float       Rate;
};

struct Mesh 
{
    void*        VertexBuffer;
    uint32_t     NumVertices;
    Surface*     Surfaces;
    uint16_t     NumSurfaces;
    MeshAnimSeq* AnimSeqs;
    uint16_t     NumAnimSeqs;

    // FIXME: detach this from mesh
    InputElementDescriptor InputDesc[3];
    int          NumInputElements;

    uint32_t     NumVertsPerFrame;
    void*        FrameCache;
};

Mesh* MeshCreate(uint8_t vertexSize, uint32_t numVertices, uint32_t numSurfaces);
void MeshDestroy(Mesh* mesh);
const MeshAnimSeq* MeshFindAnimSequence(Mesh* mesh, const char* name);
void MeshUpdateFrame(Mesh* mesh, const MeshAnimSeq* anim, float frame);
void MeshUpdateFrameBlendAnims(Mesh* mesh, const MeshAnimSeq* anim1, const MeshAnimSeq* anim2, int frame1, int frame2, float blendFactor);

#endif // PJD_RENDERER_MESH_H