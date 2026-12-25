#include "shared.h"
#include "renderer/raster.h"
#include "renderer/commandlist.h"

#if PJD_ACTIVE_SCENE == TEST_SCENE_TRIANGLE

struct Vertex
{
    vec3 xyz;
    vec3 color;
};

BufferHandle Vertices;
BufferHandle Indices;
InputLayoutHandle InputLayout;
PipelineHandle Pipeline;

static InputElementDescriptor LayoutElements[] =
{
    { InputElementType::POSITION, 0, InputElementFormat::FLOAT3, 0, offsetof(Vertex, xyz) },
    { InputElementType::COLOR, 0, InputElementFormat::FLOAT3, 0, offsetof(Vertex, color) },
};

rgba8 ShadePixel(float mipLevel, const Interpolants* interp, const void* constants, bool* discard)
{
    return COLOR(interp->r, interp->g, interp->b);
}

bool SceneInitialize()
{
    Vertex vertices[] =
    {
        { {  0.0,   1.0f, 0.0f }, { 1.0f, 0.0f, 0.0f } },
        { { -1.0f, -1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f } },
        { {  1.0f, -1.0f, 0.0f }, { 0.0f, 0.0f, 1.0f } },
    };
    uint32_t indices[] = { 0,2,1 };

    Vertices = BufferCreate(AllocationType::SCENE, sizeof(vertices), vertices);
    Indices = BufferCreate(AllocationType::SCENE, sizeof(indices), indices);

    if (!BufferIsValid(Vertices) || !BufferIsValid(Indices)) {
        return false;
    }

    InputLayout = InputLayoutCreate(AllocationType::SCENE, LayoutElements, PJD_ARRAY_SIZE(LayoutElements));

    Pipeline = PipelineCreate(AllocationType::SCENE, { 
        .PixelShader = ShadePixel, .Layout = InputLayout,
        .RasterizerState = { .CullMode = CullMode::NONE }
    });

    return true;
}

void SceneDestroy()
{

}

void SceneRenderFrame(CommandList* commandList, RenderTargetHandle renderTarget)
{
    static float Angle = 0.0f;

    Angle += DeltaTime;
    if (Angle > 360.0f) {
        Angle -= 360.0f;
    }

    mat4 WorldMatrix, RotationMatrix;
    Matrix4CreateMatrixTransform(0, 0, 6.0f, WorldMatrix);
    Matrix4CreateMatrixRotateY(Angle,RotationMatrix);
    Matrix4Mul(RotationMatrix, WorldMatrix, WorldMatrix);

    mat4 ProjMatrix;
    Matrix4CreateMatrixPerspectiveFovLH(60.0f, PJD_FB_WIDTH / (float)PJD_FB_HEIGHT, 0.1f, 100.0f, ProjMatrix);

    mat4 WorldViewProj;
    Matrix4Mul(WorldMatrix, ProjMatrix, WorldViewProj);

    CmdClear(commandList, COLOR(0.1, 0.1, 0.1));
    CmdSetPipeline(commandList, Pipeline);
    CmdDrawTriangleList(commandList, Vertices, Indices, 1, WorldViewProj);
}

void SceneRenderOverlay2D(CommandList* commandList, RenderTargetHandle renderTarget)
{
}

#endif // TEST_SCENE_TRIANGLE