#ifndef PJD_RENDERER_COMMANDLIST_H
#define PJD_RENDERER_COMMANDLIST_H

#include "renderer/raster_types.h"
#include "math/mathlib.h"

typedef struct CommandList CommandList;

CommandList* CommandListCreate(AllocationType allocType, size_t capacity);
void CommandListReset(CommandList* commandList);
bool CommandListIsValid(const CommandList* commandList);
FenceValue CommandListSubmit(CommandList* commandList);

bool FenceIsComplete(FenceValue fence);
void FenceWait(FenceValue fence);
FenceValue GetLastSubmittedFence();
void WaitIdle();

void CmdClear(CommandList* commandList, rgba8 color);
void CmdSetTexture(CommandList* commandList, TextureHandle texture, int slot = 0);
void CmdSetSampler(CommandList* commandList, SamplerHandle sampler, int slot = 0);
void CmdSetRenderTarget(CommandList* commandList, RenderTargetHandle target);
void CmdSetPipeline(CommandList* commandList, PipelineHandle pipeline);
void CmdSetConstants(CommandList* commandList, const void* data, size_t size);
void CmdDrawTriangleList(CommandList* commandList, BufferHandle vertices, int numPrimivives, mat4 transform);
void CmdDrawTriangleListIndexed(CommandList* commandList, BufferHandle vertices, BufferHandle indices, int numPrimivives, mat4 transform);
void CmdSetBlendFactor(CommandList* commandList, const float factor[4]);
void CmdResolve(CommandList* commandList);
void CmdResolveToTexture(CommandList* commandList, TextureHandle texture);

#endif // PJD_RENDERER_COMMANDLIST_H