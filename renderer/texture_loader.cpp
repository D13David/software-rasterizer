#include "renderer/texture_loader.h"
#include "renderer/raster.h"
#include "renderer/raster_internal.h"
#include "renderer/resources_internal.h"
#include "common/common.h"
#include "common/handle_pool.h"
#include "math/mathlib_common.h"

#define STBIR_MALLOC(size, user_data) ((void)(user_data), ArenaPush(ResourcesGetScratchMemory(), (size)))
#define STBIR_FREE(ptr, user_data)    ((void)(user_data), (void)(ptr))
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "external/stb_image_resize2.h"

struct TextureSlot
{
    TextureView View;
    LifetimeId  AllocationType;
};

#define CHECKERBOARD_SIZE 1024
#define CHECKERBOARD_CHECK_SIZE 64

PJD_DEFINE_POOL(Texture, MAX_TEXTURES);

static TextureHandle Checkerboard;

#pragma pack(push, 1)

struct TargaHeader {
    uint8_t     idlength;
    uint8_t     colourmaptype;
    uint8_t     datatypecode;
    uint16_t    colourmaporigin;
    uint16_t    colourmaplength;
    uint8_t     colourmapdepth;
    uint16_t    x_origin;
    uint16_t    y_origin;
    int16_t     width;
    int16_t     height;
    uint8_t     bitsperpixel;
    uint8_t     imagedescriptor;
};

#pragma pack(pop)

#define UNCOMPRESSED_RGB 2

static bool LoadTextureFromFileTGA(const char* filename, int& width, int& height, void*& dataBGRA)
{
    FILE* fp;
    TargaHeader header;
    bool result;
    size_t size;

    if (!filename) {
        return false;
    }

    result = true;

    fp = NULL;
    fopen_s(&fp, filename, "rb");
    if (!fp) {
        goto fail;
    }

    if (fread(&header, 1, sizeof(TargaHeader), fp) != sizeof(TargaHeader)) {
        goto fail;
    }

    if (header.datatypecode != UNCOMPRESSED_RGB) {
        goto fail;
    }

    width = header.width;
    height = header.height;

    if (header.bitsperpixel != 24 && header.bitsperpixel != 32) {
        goto fail;
    }

    size = header.width * header.height * sizeof(uint32_t);
    dataBGRA = ArenaPush(ResourcesGetScratchMemory(), size);
    if (!dataBGRA) {
        goto fail;
    }

    if (header.bitsperpixel == 32)
    {
        if (fread(dataBGRA, 1, size, fp) != size) {
            goto fail;
        }
    }
    else if (header.bitsperpixel == 24)
    {
        const size_t BUFFER_SIZE = 64 * 1024; // 64 KB
        uint32_t* dst = (uint32_t*)dataBGRA;
        size_t pixelsRemaining = header.width * header.height;

        uint8_t buffer[BUFFER_SIZE];
        while (pixelsRemaining > 0) 
        {
            size_t pixelsToRead = (BUFFER_SIZE / 3);
            if (pixelsToRead > pixelsRemaining) {
                pixelsToRead = pixelsRemaining;
            }

            size_t bytesRead = fread(buffer, 1, pixelsToRead * 3, fp);
            if (bytesRead != pixelsToRead * 3) {
                goto fail;
            }

            uint8_t* src = buffer;
            for (size_t i = 0; i < pixelsToRead; i++, src += 3) {
                *dst++ = RGB(src[0], src[1], src[2]);
            }

            pixelsRemaining -= pixelsToRead;
        }
    }

    goto cleanup;

fail:
    result = false;
    dataBGRA = NULL;
cleanup:
    if (fp) fclose(fp);

    return result;
}

static uint32_t ComputeMipMapSize(uint32_t width, uint32_t height, uint32_t bpp, uint32_t minDimension, uint32_t* maxLevels)
{
    uint32_t size = 0;
    uint32_t levels = 0;
    for (; width >= minDimension && height >= minDimension; )
    {
        size += width * height * bpp;
        levels++;
        width /= 2;
        height /= 2;
    }
    if (maxLevels) *maxLevels = levels;
    return size;
}

static rgba8 mipLevelDebugValues[20] = {
    COLOR(1.00, 0.00, 0.00),  // Red
    COLOR(0.00, 1.00, 0.00),  // Green
    COLOR(0.00, 0.00, 1.00),  // Blue
    COLOR(1.00, 1.00, 0.00),  // Yellow
    COLOR(1.00, 0.00, 1.00),  // Magenta
    COLOR(0.00, 1.00, 1.00),  // Cyan
    COLOR(1.00, 0.50, 0.00),  // Orange
    COLOR(0.50, 0.00, 1.00),  // Purple / Violet
    COLOR(0.00, 0.50, 1.00),  // Azure
    COLOR(0.50, 1.00, 0.00),  // Chartreuse
    COLOR(1.00, 0.00, 0.50),  // Rose / Pink
    COLOR(0.50, 0.50, 0.50),  // Gray (50%)
    COLOR(0.25, 0.25, 1.00),  // Periwinkle
    COLOR(1.00, 0.75, 0.00),  // Amber
    COLOR(0.75, 0.00, 1.00),  // Bright Violet
    COLOR(0.00, 0.75, 1.00),  // Sky Blue
    COLOR(0.75, 1.00, 0.00),  // Lime
    COLOR(1.00, 0.25, 0.25),  // Light Red / Salmon
    COLOR(0.25, 1.00, 0.25),  // Light Green
    COLOR(0.25, 0.25, 0.25),  // Dark Gray
};

static void DownsampleBoxAlphaWeighted(const rgba8* src, int srcWidth, int srcHeight, rgba8* dst)
{
    const int dstWidth = max(1, srcWidth / 2);
    const int dstHeight = max(1, srcHeight / 2);

    for (int y = 0; y < dstHeight; ++y)
    {
        for (int x = 0; x < dstWidth; ++x)
        {
            int r = 0, g = 0, b = 0, count = 0;
            for (int i = 0; i < 4; ++i)
            {
                const int sx = min(2 * x + (i & 1), srcWidth - 1);
                const int sy = min(2 * y + (i >> 1), srcHeight - 1);
                RGBA_UNPACK(src[sy * srcWidth + sx], sr, sg, sb, sa);
                r += sr * sa;
                g += sg * sa;
                b += sb * sa;
                count += sa;
            }

            const uint32_t half = count / 2;
            const uint32_t color = (count < 2) ? 0 : RGBA_PACK((r + half) / count, (g + half) / count, (b + half) / count, (count + half) / count);
            dst[y * dstWidth + x] = color;
        }
    }
}

static void DownsampleBoxBlackTransparent(const rgba8* src, int srcWidth, int srcHeight, rgba8* dst)
{
    const int dstWidth = max(1, srcWidth / 2);
    const int dstHeight = max(1, srcHeight / 2);

    for (int y = 0; y < dstHeight; ++y)
    {
        for (int x = 0; x < dstWidth; ++x)
        {
            int r = 0, g = 0, b = 0, a = 0, count = 0;
            for (int i = 0; i < 4; ++i)
            {
                const int sx = min(2 * x + (i & 1), srcWidth - 1);
                const int sy = min(2 * y + (i >> 1), srcHeight - 1);
                const rgba8 texel = src[sy * srcWidth + sx];
                if (texel == 0) {
                    continue;
                }

                RGBA_UNPACK(texel, sr, sg, sb, sa);
                r += sr * sa;
                g += sg * sa;
                b += sb * sa;
                a += sa;
                ++count;
            }

            const uint32_t half = count / 2;
            const uint32_t color = (count < 2) ? 0 : RGBA_PACK((r + half) / count, (g + half) / count, (b + half) / count, (a + half) / count);
            dst[y * dstWidth + x] = color;
        }
    }
}

static bool GenerateMipMaps(Arena* allocator, uint8_t* data, TextureView& texture, const TextureMipDesc& desc)
{
    assert(texture.Data == NULL && "texture already initialized...");

    uint32_t maxMipMapLevels;
    ComputeMipMapSize(texture.Width, texture.Height, 4, 1, &maxMipMapLevels);

    if (desc.MaxLevels < 0) {
        maxMipMapLevels = 1;
    }
    else {
        maxMipMapLevels = min(maxMipMapLevels, (uint32_t)desc.MaxLevels);
    }

    size_t bufferSize = 0;
    for (uint32_t level = 0; level < maxMipMapLevels; ++level) {
        bufferSize += (size_t)max(1, texture.Width >> level) * max(1, texture.Height >> level) * 4;
    }

    texture.MipOffsets = ArenaPushArray<size_t>(allocator, maxMipMapLevels);
    
    uint8_t* buffer = (uint8_t*)ArenaPush(allocator, bufferSize, 64);
    
    if (texture.MipOffsets == NULL || buffer == NULL) {
        return false;
    }

    int w = texture.Width;
    int h = texture.Height;

    if (data != NULL) {
        memcpy(buffer, data, w * h * 4);
    }
    else {
        memset(buffer, 0, w * h * 4);
    }
    texture.MipOffsets[0] = 0;

    uint8_t* prevMipMap = buffer;

    for (size_t level = 1; level < maxMipMapLevels; ++level)
    {
        uint8_t* nextMipMap = prevMipMap + (w * h * 4);

#define DEBUG_MIPMAPS 0
#if DEBUG_MIPMAPS
        for (int i = 0; i < (w / 2 * h / 2); ++i) {
            ((rgba8*)nextMipMap)[i] = mipLevelDebugValues[level];
        }
#else
        if (desc.Filter == TextureMipFilter::BOX) {
            DownsampleBoxAlphaWeighted((const rgba8*)prevMipMap, w, h, (rgba8*)nextMipMap);
        }
        else {
            stbir_resize(prevMipMap, w, h, 0, nextMipMap, w / 2, h / 2, 0, STBIR_RGBA, STBIR_TYPE_UINT8, STBIR_EDGE_CLAMP, STBIR_FILTER_DEFAULT);
        }
#endif
        w /= 2; h /= 2;

        texture.MipOffsets[level] = nextMipMap - buffer;

        prevMipMap = nextMipMap;
    }

    texture.MipLevels = maxMipMapLevels;
    texture.Data = buffer;

    return true;
}

static TextureHandle CreateCheckerboard(int width, int height, int checkSize, AllocationType allocType = AllocationType::SCENE)
{
    ArenaScope scratch(ResourcesGetScratchMemory());

    rgba8* buffer = ArenaPushArray<rgba8>(scratch.Target, width * height);
    if (!buffer) {
        return TextureHandle::INVALID;
    }

    for (int y = 0; y < height; ++y)
    {
        for (int x = 0; x < width; ++x)
        {
            int cx = x / checkSize;
            int cy = y / checkSize;
            uint8_t c = ((cx + cy) & 1) ? 255 : 0;
            buffer[y * width + x] = (0xff << 24) | (c << 16) | (c << 8) | (c);
        }
    }

    return TextureCreateFromMemory(buffer, width, height, GEN_MIPS_DEFAULT, allocType);
}

TextureHandle TextureGetCheckerboard()
{
    return Checkerboard;
}

TextureHandle TextureCreate(int width, int height, AllocationType allocType /*= AllocationType::SCENE*/)
{
    if (width <= 0 || height <= 0) {
        return TextureHandle::INVALID;
    }
    return TextureCreateFromMemory(NULL, width, height, GEN_MIPS_OFF, allocType);
}

TextureHandle TextureCreateColor(rgba8 color, AllocationType allocType /*= AllocationType::SCENE*/)
{
    const int size = 32;
    rgba8 buffer[size * size];

    for (int i = 0; i < PJD_ARRAY_SIZE(buffer); ++i) {
        buffer[i] = color;
    }

    return TextureCreateFromMemory(buffer, size, size, GEN_MIPS_DEFAULT, allocType);
}

TextureHandle TextureCreateFromMemory(const void* rgba, int width, int height, const TextureMipDesc& mipDesc /*= GEN_MIPS_DEFAULT*/, AllocationType allocType /*= AllocationType::SCENE*/)
{
    ArenaScope scope(ResourcesGetScratchMemory());

    TextureView view = 
    {
        .Width  = width,
        .Height = height
    };

    Arena* allocator = ResourcesGetMemory(allocType);
    size_t mark = ArenaMark(allocator);

    if (!GenerateMipMaps(allocator, (uint8_t*)rgba, view, mipDesc))
    {
        ArenaPopTo(allocator, mark);
        return TextureHandle::INVALID;
    }

    TextureSlot* slot;
    TextureHandle handle = TexturePool.Allocate(&slot);
    if (handle == TextureHandle::INVALID)
    {
        Trace("texture pool full (%d textures)\n", MAX_TEXTURES);
        ArenaPopTo(allocator, mark);
        return handle;
    }

    slot->View = view;
    slot->AllocationType = ResourcesGetLifetimeId(allocType);
    return handle;
}

TextureHandle TextureLoadFromFile(const char* path, AllocationType allocType /*= AllocationType::SCENE*/)
{
    ArenaScope scope(ResourcesGetScratchMemory());

    int width, height;
    void* loadingBuffer = NULL;
    if (!LoadTextureFromFileTGA(path, width, height, loadingBuffer)) {
        return TextureHandle::INVALID;
    }

    return TextureCreateFromMemory(loadingBuffer, width, height, GEN_MIPS_DEFAULT, allocType);
}

bool TextureGetSize(TextureHandle texture, int* width, int* height)
{
    TextureSlot* slot = TexturePool.Get(texture);
    if (slot == NULL) {
        return false;
    }

    *width = slot->View.Width;
    *height = slot->View.Height;

    return true;
}

size_t TexturesBuiltinMemorySize()
{
    uint32_t levels;
    size_t mips = ComputeMipMapSize(CHECKERBOARD_SIZE, CHECKERBOARD_SIZE, 4, 1, &levels);
    return ArenaPushSize(levels * sizeof(size_t)) + ArenaPushSize(mips, 64);
}

bool TexturesCreateBuiltins()
{
    bool result = true;

    Checkerboard = CreateCheckerboard(CHECKERBOARD_SIZE, CHECKERBOARD_SIZE, CHECKERBOARD_CHECK_SIZE, AllocationType::PERSISTENT);
    result = result & TextureIsValid(Checkerboard);

    return result;
}

bool TextureResolve(TextureHandle texture, TextureView* view, LifetimeId* textureLifetime /*= NULL*/)
{
    TextureSlot* slot = TexturePool.Get(texture);
    if (slot == NULL) {
        return false;
    }

    *view = slot->View;

    if (textureLifetime) {
        *textureLifetime = slot->AllocationType;
    }

    return true;
}

void ImageWriteTga(const char* filename, uint32_t width, uint32_t height, uint8_t* dataRGRA, uint8_t dataChannels /*= 4*/, uint8_t fileChannels /*= 3*/)
{
    FILE* fp = NULL;
    fopen_s(&fp, filename, "wb");
    if (fp == NULL) return;

    uint8_t header[18] = { 0,0,2,0,0,0,0,0,0,0,0,0, (uint8_t)(width % 256), (uint8_t)(width / 256), (uint8_t)(height % 256), (uint8_t)(height / 256), (uint8_t)(fileChannels * 8), 0x20 };
    fwrite(&header, 18, 1, fp);

    for (uint32_t i = 0; i < width * height; i++)
    {
        uint8_t pixel[4];
        memcpy(pixel, &dataRGRA[i * dataChannels], dataChannels);
        for (uint32_t b = 0; b < fileChannels; b++)
        {
            fputc(pixel[b % dataChannels], fp);
        }
    }
    fclose(fp);
}