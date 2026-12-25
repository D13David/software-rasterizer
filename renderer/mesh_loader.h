#ifndef PJD_RENDERER_MESH_LOADER_H
#define PJD_RENDERER_MESH_LOADER_H

#include "renderer/mesh.h"

MeshHandle MeshGenerateTriangle(AllocationType allocType);
MeshHandle MeshGenerateQuad(float width, float height, AllocationType allocType = AllocationType::SCENE);
MeshHandle MeshLoadFromFile(const char* filename, AllocationType allocType = AllocationType::SCENE);

#endif // PJD_RENDERER_MESH_LOADER_H