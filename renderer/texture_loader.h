#ifndef PJD_RENDERER_TEXTURE_LOADER_H
#define PJD_RENDERER_TEXTURE_LOADER_H

#include "renderer/raster_types.h"
#include "math/mathlib.h"

enum class TextureMipFilter : uint8_t
{
    DEFAULT,
    BOX,
    BOX_BLACK_TRANSPARENT
};

struct TextureMipDesc
{
    TextureMipFilter Filter = TextureMipFilter::DEFAULT;
    int              MaxLevels = INT_MAX;
};

constexpr TextureMipDesc GEN_MIPS_OFF = { .MaxLevels = -1 };
constexpr TextureMipDesc GEN_MIPS_DEFAULT = { };

TextureHandle TextureGetCheckerboard();
TextureHandle TextureCreate(int width, int height, AllocationType allocType = AllocationType::SCENE);
TextureHandle TextureCreateColor(rgba8 color, AllocationType allocType = AllocationType::SCENE);
TextureHandle TextureCreateFromMemory(const void* rgba, int width, int height, const TextureMipDesc& mipDesc = GEN_MIPS_DEFAULT, AllocationType allocType = AllocationType::SCENE);
TextureHandle TextureLoadFromFile(const char* path, AllocationType allocType = AllocationType::SCENE);

// private texture resource API
size_t TexturesBuiltinMemorySize();
bool TexturesCreateBuiltins();
bool TextureResolve(TextureHandle texture, struct TextureView* view, LifetimeId* textureLifetime = NULL);

bool TextureGetSize(TextureHandle texture, int* width, int* height);

void ImageWriteTga(const char* filename, uint32_t width, uint32_t height, uint8_t* dataRGRA, uint8_t dataChannels = 4, uint8_t fileChannels = 3);

#endif // PJD_RENDERER_TEXTURE_LOADER_H