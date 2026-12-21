#ifndef PJD_RENDERER_TEXTURE_LOADER_H
#define PJD_RENDERER_TEXTURE_LOADER_H

#include "renderer/raster_types.h"
#include "math/mathlib.h"

TextureHandle TextureGetCheckerboard();
TextureHandle TextureCreate(Lifetime lifetime, int width, int height);
TextureHandle TextureCreateColor(Lifetime lifetime, rgba8 color);
TextureHandle TextureCreateFromMemory(Lifetime lifetime, const void* rgba, int width, int height, bool generateMips = true);
TextureHandle TextureLoadFromFile(Lifetime lifetime, const char* path);

// private texture resource API
size_t TexturesBuiltinMemorySize();
bool TexturesCreateBuiltins();
bool TextureResolve(TextureHandle texture, struct TextureView* view, LifetimeId* textureLifetime = NULL);

bool TextureGetSize(TextureHandle texture, int* width, int* height);

void ImageWriteTga(const char* filename, uint32_t width, uint32_t height, uint8_t* dataRGRA, uint8_t dataChannels = 4, uint8_t fileChannels = 3);

#endif // PJD_RENDERER_TEXTURE_LOADER_H