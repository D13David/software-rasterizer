#ifndef PJD_RENDERER_MESH_LOADER_H
#define PJD_RENDERER_MESH_LOADER_H

#include "renderer/raster.h"
#include "renderer/mesh.h"

int MeshGenerateTriangle(Mesh** mesh);
int MeshGenerateQuad(Mesh** outputMesh, float width, float height);
int MeshLoadFromFile(const char* filename, Mesh** outputMesh);

#endif // PJD_RENDERER_MESH_LOADER_H