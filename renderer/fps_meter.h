#ifndef PJD_RENDERER_FPS_METER_H
#define PJD_RENDERER_FPS_METER_H

void FpsMeterInitialize();
void FpsMeterUpdate();
void FpsMeterDraw(struct CommandList* commandList, int x, int y, int width, int height);

#endif // PJD_RENDERER_FPS_METER_H