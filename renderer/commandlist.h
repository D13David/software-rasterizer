#ifndef PJD_RENDERER_COMMANDLIST_H
#define PJD_RENDERER_COMMANDLIST_H

#include "renderer/raster_types.h"
#include "math/mathlib.h"

typedef struct CommandList CommandList;

CommandList* CommandListCreate(Lifetime lifetime, size_t capacity);
void CommandListReset(CommandList* list);
bool CommandListIsValid(const CommandList* list);
void CommandListSubmit(const CommandList* list);

void CmdClear(CommandList* list, rgba8 color);
void CmdSetTexture(CommandList* list, TextureHandle texture);
void CmdSetPipeline(CommandList* list, PipelineHandle pipeline);
void CmdDrawTriangleList(CommandList* list, BufferHandle vertices, BufferHandle indices, InputLayoutHandle layout, int numPrimivives, mat4 transform, bool parallel);
void CmdResolve(CommandList* list);

#endif // PJD_RENDERER_COMMANDLIST_H