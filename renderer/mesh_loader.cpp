#include "renderer/mesh_loader.h"
#include "renderer/texture_loader.h"
#include "renderer/mesh.h"
#include "renderer/resources.h"

#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <math.h>

#define TINYOBJ_LOADER_C_IMPLEMENTATION
#include "external/tinyobj_loader.h"

static char* mmap_file(size_t* len, const char* filename) {
    HANDLE file =
        CreateFileA(filename, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);

    if (file == INVALID_HANDLE_VALUE) { /* E.g. Model may not have materials. */
        return NULL;
    }

    HANDLE fileMapping = CreateFileMapping(file, NULL, PAGE_READONLY, 0, 0, NULL);
    assert(fileMapping != INVALID_HANDLE_VALUE);

    LPVOID fileMapView = MapViewOfFile(fileMapping, FILE_MAP_READ, 0, 0, 0);
    char* fileMapViewChar = (char*)fileMapView;
    assert(fileMapView != NULL);

    DWORD file_size = GetFileSize(file, NULL);
    (*len) = (size_t)file_size;

    return fileMapViewChar;
}

static void get_file_data(void* ctx, const char* filename, const int is_mtl, const char* obj_filename, char** data, size_t* len)
{
    (void)ctx;

    if (!filename) {
        (*data) = NULL;
        (*len) = 0;
        return;
    }

    size_t data_len = 0;

    *data = mmap_file(&data_len, filename);
    (*len) = data_len;
}

static void CalcNormal(float N[3], float v0[3], float v1[3], float v2[3]) {
    float v10[3];
    float v20[3];
    float len2;

    v10[0] = v1[0] - v0[0];
    v10[1] = v1[1] - v0[1];
    v10[2] = v1[2] - v0[2];

    v20[0] = v2[0] - v0[0];
    v20[1] = v2[1] - v0[1];
    v20[2] = v2[2] - v0[2];

    N[0] = v20[1] * v10[2] - v20[2] * v10[1];
    N[1] = v20[2] * v10[0] - v20[0] * v10[2];
    N[2] = v20[0] * v10[1] - v20[1] * v10[0];

    len2 = N[0] * N[0] + N[1] * N[1] + N[2] * N[2];
    if (len2 > 0.0f) {
        float len = (float)sqrt((double)len2);

        N[0] /= len;
        N[1] /= len;
    }
}

static const InputElementDescriptor PosUvLayout[] =
{
    { InputElementType::POSITION, 0, InputElementFormat::FLOAT3, 0,  0 },
    { InputElementType::TEXCOORD, 0, InputElementFormat::FLOAT2, 0, 12 }
};
static const int PosUvLayoutCount = PJD_ARRAY_SIZE(PosUvLayout);
static const int PosUvVertexSize  = sizeof(vec3) + sizeof(vec2);

static MeshHandle CreateSingleSurfaceMesh(BufferHandle vertices, uint32_t numVertices, BufferHandle indices, uint32_t numPrimitives, TextureHandle texture, AllocationType allocType = AllocationType::SCENE)
{
    if (!BufferIsValid(vertices) || !BufferIsValid(indices))
    {
        BufferDestroy(vertices);
        BufferDestroy(indices);
        return MeshHandle::INVALID;
    }

    MeshSurfaceDesc surface =
    {
        .IndexBuffer = indices,
        .NumPrimitives = numPrimitives,
        .Texture = texture
    };

    MeshDesc desc =
    {
        .VertexBuffer = vertices,
        .NumVertices = numVertices,
        .InputElements = PosUvLayout,
        .NumInputElements = PosUvLayoutCount,
        .Surfaces = &surface,
        .NumSurfaces = 1
    };

    MeshHandle handle = MeshCreate(desc, allocType);
    if (!MeshIsValid(handle))
    {
        BufferDestroy(vertices);
        BufferDestroy(indices);
    }

    return handle;
}

MeshHandle MeshGenerateTriangle(AllocationType allocType)
{
    const float vertices[] =
    {
         0.0f,  1.0f, 0.0f, 0.5f, 0.0f,
         1.0f, -1.0f, 0.0f, 1.0f, 1.0f,
        -1.0f, -1.0f, 0.0f, 0.0f, 1.0f
    };
    const uint32_t indices[] = { 0, 1, 2 };

    return CreateSingleSurfaceMesh(BufferCreate(sizeof(vertices), vertices, allocType), PJD_ARRAY_SIZE(vertices),
        BufferCreate(sizeof(indices), indices, allocType), 1, TextureGetCheckerboard(), allocType);
}

MeshHandle MeshGenerateQuad(float width, float height, AllocationType allocType /*= AllocationType::SCENE*/)
{
    float hw = width * 0.5f;
    float hh = height * 0.5f;
    float uScale = 1.0f;
    float vScale = 1.0f;

    if (width > height) {
        uScale = width / height;
    } 
    else {
        vScale = height / width;
    }

    const float vertices[] =
    {
        -hw,  hh, 0.0f, 0.0f, 0.0f,
         hw,  hh, 0.0f, uScale, 0.0f,
         hw, -hh, 0.0f, uScale, vScale,
        -hw, -hh, 0.0f, 0.0f, vScale
    };
    const uint32_t indices[] = { 0, 1, 2, 0, 2, 3 };

    return CreateSingleSurfaceMesh(BufferCreate(sizeof(vertices), vertices, allocType), PJD_ARRAY_SIZE(vertices),
        BufferCreate(sizeof(indices), indices, allocType), 2, TextureGetCheckerboard(), allocType);
}

MeshHandle MeshLoadFromFile(const char* filename, AllocationType allocType /*= AllocationType::SCENE*/)
{
    tinyobj_attrib_t attrib;
    tinyobj_shape_t* shapes = NULL;
    size_t num_shapes;
    tinyobj_material_t* materials = NULL;
    size_t num_materials;

    unsigned int flags = TINYOBJ_FLAG_TRIANGULATE;
    int ret = tinyobj_parse_obj(&attrib, &shapes, &num_shapes, &materials, &num_materials, filename, get_file_data, NULL, flags);
    if (ret != TINYOBJ_SUCCESS) {
        return MeshHandle::INVALID;
    }

    BufferHandle vertexBuffer = BufferCreate((size_t)PosUvVertexSize * attrib.num_vertices, NULL, allocType);
    BufferHandle indexBuffer = BufferCreate((size_t)attrib.num_face_num_verts * 3 * sizeof(uint32_t), NULL, allocType);

    TextureHandle texture;
    if (num_materials >= 1) {
        texture = TextureLoadFromFile(materials[0].diffuse_texname, allocType);
    }

    uint8_t* vertexBufferStart = (uint8_t*)BufferGetData(vertexBuffer);
    uint32_t* indices = (uint32_t*)BufferGetData(indexBuffer);

    size_t face_offset = 0;
    for (unsigned int i = 0; vertexBufferStart && indices&& i < attrib.num_face_num_verts; ++i)
    {
        assert(attrib.face_num_verts[i] % 3 == 0);

        for (int j = 0; j < attrib.face_num_verts[i]; ++j)
        {
            tinyobj_vertex_index_t index = attrib.faces[face_offset + j];

            indices[face_offset + j] = index.v_idx;

            float* vertex = (float*)&vertexBufferStart[index.v_idx * PosUvVertexSize];

            // pos
            *vertex++ = attrib.vertices[3 * index.v_idx + 0];
            *vertex++ = attrib.vertices[3 * index.v_idx + 1];
            *vertex++ = attrib.vertices[3 * index.v_idx + 2];

            // FIXME: shared uv issue
            // uv
            if (attrib.num_texcoords != 0)
            {
                *vertex++ = attrib.texcoords[2 * index.vt_idx + 0];
                *vertex++ = attrib.texcoords[2 * index.vt_idx + 1];
            }
            else
            {
                *vertex++ = 0.0f;
                *vertex++ = 0.0f;
            }
        }

        face_offset += attrib.face_num_verts[i];
    }

    MeshHandle mesh = CreateSingleSurfaceMesh(vertexBuffer, attrib.num_vertices, indexBuffer, attrib.num_face_num_verts, texture, allocType);

    tinyobj_attrib_free(&attrib);
    tinyobj_shapes_free(shapes, num_shapes);
    tinyobj_materials_free(materials, num_materials);

    return mesh;
}