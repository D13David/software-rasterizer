#ifndef PJD_RENDERER_COMMANDLIST_H
#define PJD_RENDERER_COMMANDLIST_H

#include "renderer/raster_types.h"
#include "math/mathlib.h"

typedef struct CommandList CommandList;

CommandList* CommandListCreate(Lifetime lifetime, size_t capacity);
void CommandListReset(CommandList* commandList);
bool CommandListIsValid(const CommandList* commandList);
void CommandListSubmit(const CommandList* commandList);

void CmdClear(CommandList* commandList, rgba8 color);
void CmdSetTexture(CommandList* commandList, TextureHandle texture);
void CmdSetPipeline(CommandList* commandList, PipelineHandle pipeline);
void CmdDrawTriangleList(CommandList* commandList, BufferHandle vertices, BufferHandle indices, int numPrimivives, mat4 transform, bool parallel);
void CmdResolve(CommandList* commandList);

#endif // PJD_RENDERER_COMMANDLIST_H