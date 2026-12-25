#include "common/profile.h"
#include "renderer/raster.h"
#include "shared.h"
#include "renderer/mesh.h"
#include "test_scenes/uarch_loader.h"
#include "renderer/texture_loader.h"
#include "renderer/commandlist.h"

#if PJD_ACTIVE_SCENE == TEST_SCENE_UNREAL

MeshHandle Gmesh[10];
PipelineHandle MeshPipelines[10];
SamplerHandle MeshSampler;
int numMeshes;

bool SceneInitialize()
{
    MeshSampler = SamplerCreate(AllocationType::SCENE, { .Filter = SamplerFilter::UNREAL });

    auto archive = OpenArchive("../Unreal/System/UnrealI.u");
    if (archive)
    {
        //DumpExportTable(archive, "Mesh");
        struct LoadInfo
        {
            const char* name;
            const char* skin;
        };
        LoadInfo loadInfos[] = {
            { "Skaarjw", "./meshes/textures/Skaarjw3.tga" },
            { "Merc", "./meshes/textures/JMerc1.tga" },
            { "Male2", "./meshes/textures/Ash.tga" },
            { "Female2", "./meshes/textures/F2Female2.tga" },
            { "Female1", "./meshes/textures/gina.tga" },
            { "Brute1", "./meshes/textures/jBrute1.tga" },
            { "GasBagM", "./meshes/textures/GasBag2.tga" },
            { NULL, NULL }
        };
        for (int i = 0; loadInfos[numMeshes].name; ++i) 
        {
            MeshHandle mesh = LoadMeshFromArchive(archive, loadInfos[i].name, AllocationType::SCENE);
            if (MeshIsValid(mesh)) 
            {
                MeshSetSurfaceTexture(mesh, 0, TextureLoadFromFile(AllocationType::SCENE, loadInfos[i].skin));
                MeshPipelines[numMeshes] = PipelineCreate(AllocationType::SCENE, { .Layout = MeshGetInputLayout(mesh), .DepthWrite = true });
                Gmesh[numMeshes] = mesh;
                numMeshes++;
            }
        }
        CloseArchive(archive);
    }

    if (!Gmesh) {
        return false;
    }

    return true;
}

void SceneDestroy()
{
    for (int i = 0; i < numMeshes; ++i) {
        MeshDestroy(Gmesh[i]);
    }
    numMeshes = 0;
}

static void DrawMesh(CommandList* commandList, MeshHandle mesh, PipelineHandle pipeline, float tx, float ty, float tz)
{
    PROFILE_AUTO("DrawMesh");

    // object transform
    mat4 ObjectTransform;
    Matrix4CreateMatrixTransform(tx, ty, tz, ObjectTransform);

    static float angle = 180;
    angle += 10 * DeltaTime;
    if (angle > 360.0f) angle -= 360.0f;

    /*mat4_t ObjectRotateX;
    CreateMatrixRotateX(DEG2RAD(-20.0f), ObjectRotateX);*/

    mat4 ObjectRotateY;
    Matrix4CreateMatrixRotateY(DEG2RAD(angle), ObjectRotateY);

    mat4 WorldMat;
    //MatrixMultiply(ObjectRotateX, ObjectRotateY, WorldMat);
    Matrix4Mul(ObjectRotateY, ObjectTransform, WorldMat);

    //// projection
    mat4 ProjectionMat;
    Matrix4CreateMatrixPerspectiveFovLH(60.0f, PJD_FB_WIDTH / (float)PJD_FB_HEIGHT, 0.1f, 2000.0f, ProjectionMat);

    // world view projection
    mat4 WorldViewProj;
    Matrix4Mul(WorldMat, ProjectionMat, WorldViewProj);

    CmdSetPipeline(commandList, pipeline);
    CmdSetSampler(commandList, MeshSampler);

    MeshDraw(commandList, mesh, WorldViewProj);
}

void SceneRenderFrame(CommandList* commandList, RenderTargetHandle renderTarget)
{
    {
        PROFILE_AUTO("Update Animations");

        static float frame = 0;
        frame += DeltaTime * 10;

        for (int i = 0; i < numMeshes; ++i)
        {
            int anim = MeshFindAnimSequence(Gmesh[i], "Walk");
            if (anim < 0) {
                anim = MeshFindAnimSequence(Gmesh[i], "Float");
            }
            MeshUpdateFrame(Gmesh[i], anim, frame);
        }
    }

    CmdClear(commandList, RGB(0, 0, 0));

    for (int i = 0; i < numMeshes; ++i) {
        DrawMesh(commandList, Gmesh[i], MeshPipelines[i], (i - numMeshes / 2) * 250, 0, 400);
    }
}

void SceneRenderOverlay2D(CommandList* commandList, RenderTargetHandle renderTarget)
{
}

#endif // TEST_SCENE_UNREAL