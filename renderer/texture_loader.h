#ifndef PJD_RENDERER_TEXTURE_LOADER_H
#define PJD_RENDERER_TEXTURE_LOADER_H

#include "renderer/raster_common.h"

TextureView TextureCreateCheckerboard();
TextureView TextureCreateColor(rgba8 color);
TextureView TextureCreateFromMemory(void* buffer, int width, int height, bool generateMips = true);
TextureView TextureLoadFromFile(const char* path);
void TextureDestroy(TextureView texture);
void ImageWriteTga(const char* filename, uint32_t width, uint32_t height, uint8_t* dataRGRA, uint8_t dataChannels = 4, uint8_t fileChannels = 3);

#endif // PJD_RENDERER_TEXTURE_LOADER_H