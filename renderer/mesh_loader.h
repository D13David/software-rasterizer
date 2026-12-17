#ifndef PJD_RENDERER_MESH_LOADER_H
#define PJD_RENDERER_MESH_LOADER_H

#include "renderer/mesh.h"

MeshHandle MeshGenerateTriangle(Lifetime lifetime);
MeshHandle MeshGenerateQuad(Lifetime lifetime, float width, float height);
MeshHandle MeshLoadFromFile(Lifetime lifetime, const char* filename);

#endif // PJD_RENDERER_MESH_LOADER_H