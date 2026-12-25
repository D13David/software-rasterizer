#include "shared.h"
#include "renderer/raster.h"
#include "renderer/texture_loader.h"
#include "renderer/resources.h"
#include "renderer/commandlist.h"

#if PJD_ACTIVE_SCENE == TEST_SCENE_R2T

struct QuadVertex
{
    vec3 Pos;
    vec2 Texcoord;
};

static const InputElementDescriptor QuadVertexLayout[] =
{
    { InputElementType::POSITION, 0, InputElementFormat::FLOAT3, 0, offsetof(QuadVertex, Pos) },
    { InputElementType::TEXCOORD, 0, InputElementFormat::FLOAT2, 0, offsetof(QuadVertex, Texcoord) },
};

struct PJD_ALIGN(16) TintConstant
{
    float Tint[4];
};

struct Mesh
{
    BufferHandle Vertices;
    BufferHandle Indices;
    int NumPrimitives;
};

static Mesh Quad;
static Mesh Cube;
static PipelineHandle QuadPipeline;
static RenderTargetHandle OffscreenTarget;
static TextureHandle OffscreenTexture;

static rgba8 ShadeTextured(float mipLevel, const Interpolants* interp, const void* constants, bool* discard)
{
    const TintConstant* tint = (const TintConstant*)constants;

    color4 texel;
    Color4FromRGBA8(SampleTextureLod(interp->px, interp->py, interp->u, interp->v, mipLevel), texel);

    return COLOR(Saturate(texel[0] * tint->Tint[0]), Saturate(texel[1] * tint->Tint[1]), Saturate(texel[2] * tint->Tint[2]));
}

static bool Upload(const void* vertices, size_t vertexBytes, const uint32_t* indices, size_t numIndices, Mesh* mesh)
{
    mesh->Vertices = BufferCreate(AllocationType::SCENE, vertexBytes, vertices);
    mesh->Indices = BufferCreate(AllocationType::SCENE, numIndices * sizeof(uint32_t), indices);
    mesh->NumPrimitives = (int)(numIndices / 3);
    return BufferIsValid(mesh->Vertices) && BufferIsValid(mesh->Indices);
}

static void ViewProjection(float distance, float aspect, mat4 out)
{
    vec3 eye = { 0, 0, -distance };
    vec3 target = { 0, 0, 1 - distance };
    vec3 up = { 0, 1, 0 };

    mat4 view, proj;
    Matrix4CreateMatrixLookAt(eye, target, up, view);
    Matrix4CreateMatrixPerspectiveFovLH(60.0f, aspect, 0.1f, 100.0f, proj);
    Matrix4Mul(view, proj, out);
}

static void Draw(CommandList* commandList, Mesh& mesh, mat4 world, mat4 viewProj)
{
    mat4 worldViewProj;
    Matrix4Mul(world, viewProj, worldViewProj);
    CmdDrawTriangleList(commandList, mesh.Vertices, mesh.Indices, mesh.NumPrimitives, worldViewProj);
}

bool SceneInitialize()
{
    const vec3 white = { 1,1,1 };

    InputLayoutHandle quadLayout = InputLayoutCreate(AllocationType::SCENE, QuadVertexLayout, PJD_ARRAY_SIZE(QuadVertexLayout));
    QuadPipeline = PipelineCreate(AllocationType::SCENE, { .PixelShader = ShadeTextured, .Layout = quadLayout });

    bool ok = true;

    const float h = 1.2f;

    const QuadVertex cubeVertices[] =
    {
        // Front
        { { -h,-h,-h },{ 0,1 } },
        { { h,-h,-h },{ 1,1 } },
        { { -h, h,-h },{ 0,0 } },
        { { h, h,-h },{ 1,0 } },

        // Back
        { { h,-h,h },{ 0,1 } },
        { { -h,-h,h },{ 1,1 } },
        { { h, h,h },{ 0,0 } },
        { { -h, h,h },{ 1,0 } },

        // Left
        { { -h,-h,h },{ 0,1 } },
        { { -h,-h,-h },{ 1,1 } },
        { { -h,h,h },{ 0,0 } },
        { { -h,h,-h },{ 1,0 } },

        // Right
        { { h,-h,-h },{ 0,1 } },
        { { h,-h,h },{ 1,1 } },
        { { h,h,-h },{ 0,0 } },
        { { h,h,h },{ 1,0 } },

        // Top
        { { -h,h,-h },{ 0,1 } },
        { { h,h,-h },{ 1,1 } },
        { { -h,h,h },{ 0,0 } },
        { { h,h,h },{ 1,0 } },

        // Bottom
        { { -h,-h,h },{ 0,1 } },
        { { h,-h,h },{ 1,1 } },
        { { -h,-h,-h },{ 0,0 } },
        { { h,-h,-h },{ 1,0 } }
    };

    const uint32_t cubeIndices[] =
    {
        0, 2, 1, 1, 2, 3,
        4, 6, 5, 5, 6, 7,
        8, 10, 9, 9, 10, 11,
        12, 14, 13, 13, 14, 15,
        16, 18, 17, 17, 18, 19,
        20, 22, 21, 21, 22, 23
    };

    ok &= Upload(cubeVertices, sizeof(cubeVertices), cubeIndices, PJD_ARRAY_SIZE(cubeIndices), &Cube);

    const QuadVertex quadVertices[] =
    {
        { { -h, -h, 0 },{ 0, 1 } },
        { {  h, -h, 0 },{ 1, 1 } },
        { { -h,  h, 0 },{ 0, 0 } },
        { {  h,  h, 0 },{ 1, 0 } }
    };
    const uint32_t quadIndices[6] = { 0, 2, 1, 1, 2, 3 };
    ok &= Upload(quadVertices, sizeof(quadVertices), quadIndices, PJD_ARRAY_SIZE(quadIndices), &Quad);

    OffscreenTarget = RenderTargetCreate(AllocationType::SCENE, { 256, 256 });
    OffscreenTexture = TextureCreate(AllocationType::SCENE, 256, 256);

    if (!ok || !PipelineIsValid(QuadPipeline) || !RenderTargetIsValid(OffscreenTarget) || !TextureIsValid(OffscreenTexture)) {
        return false;
    }

    return true;
}

void SceneDestroy()
{

}

void SceneRenderFrame(CommandList* commandList, RenderTargetHandle renderTarget)
{
    mat4 world, viewProj;

    // draw offscreen spinning quad
    CmdSetRenderTarget(commandList, OffscreenTarget);
    CmdClear(commandList, COLOR(0.15f, 0.2f, 0.3f));

    CmdSetPipeline(commandList, QuadPipeline);
    CmdSetTexture(commandList, TextureGetCheckerboard());

    ViewProjection(5.0f, 1.0f, viewProj);

    mat4 rotationX, rotationY, rotation, translate;
    Matrix4CreateMatrixRotateX(0.7f * SceneTime, rotationX);
    Matrix4CreateMatrixRotateY(1.1f * SceneTime, rotationY);
    Matrix4Mul(rotationX, rotationY, rotation);
    Matrix4CreateMatrixTransform(0, 0, 0, translate);
    Matrix4Mul(rotation, translate, world);

    TintConstant tint{ 1,1,1,1 };
    CmdSetConstants(commandList, &tint, sizeof(tint));

    Draw(commandList, Cube, world, viewProj);

    CmdResolveToTexture(commandList, OffscreenTexture);

    // draw quad with r2t texture mapped
    CmdSetRenderTarget(commandList, renderTarget);
    CmdClear(commandList, COLOR(0.08f, 0.09f, 0.12f));

    ViewProjection(9.0f, PJD_FB_WIDTH / (float)PJD_FB_HEIGHT, viewProj);

    static const float Tints[3][4] = { { 1,0.5f, 0.5f, 1 },{ 1,1,1,1 },{ 0.5f, 0.7f, 1, 1 } };

    CmdSetPipeline(commandList, QuadPipeline);
    CmdSetTexture(commandList, OffscreenTexture);
    for (int i = 0; i < 3; ++i)
    {
        float offset = (float)i * 1.7f;

        float wobbleX = sinf(SceneTime * 2.0f + offset) * 0.12f;
        float wobbleY = cosf(SceneTime * 1.7f + offset) * 0.10f;
        float wobbleZ = sinf(SceneTime * 2.3f + offset) * 0.08f;

        mat4 rotation;
        Matrix4CreateMatrixRotateY(sinf(SceneTime * 1.5f + offset) * 0.12f, rotation);

        mat4 translate;
        Matrix4CreateMatrixTransform((i - 1) * 3.0f + wobbleX, 1.5f + wobbleY, wobbleZ, translate);

        Matrix4Mul(rotation, translate, world);

        TintConstant tint;
        memcpy(tint.Tint, Tints[i], sizeof(tint.Tint));
        CmdSetConstants(commandList, &tint, sizeof(tint));

        Draw(commandList, Quad, world, viewProj);
    }
}

void SceneRenderOverlay2D(CommandList* commandList, RenderTargetHandle renderTarget)
{
}

#endif // TEST_SCENE_EMPTY