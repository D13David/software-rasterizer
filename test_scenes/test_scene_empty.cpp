#include "shared.h"
#include "renderer/commandlist.h"

#if PJD_ACTIVE_SCENE == TEST_SCENE_EMPTY

bool SceneInitialize()
{
    return true;
}

void SceneDestroy()
{

}

void SceneRenderFrame(CommandList* commandList, RenderTargetHandle renderTarget)
{

}

void SceneRenderOverlay2D(CommandList* commandList, RenderTargetHandle renderTarget)
{
}

#endif // TEST_SCENE_EMPTY