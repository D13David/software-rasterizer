#define WIN32_LEAN_AND_MEAN
#include <Windows.h>
#include <shlobj.h>
#include <stdint.h>
#include <math.h>
#include <assert.h>
#include <stdlib.h>

#define THIRTEEN_IMPLEMENTATION
#include "external/thirteen.h"

#include "renderer/fps_meter.h"
#include "common/profile.h"
#include "renderer/render_stats.h"
#include "shared.h"
#include "renderer/raster.h"
#include "renderer/raster2d.h"
#include "renderer/raster_debug.h"
#include "renderer/texture_loader.h"
#include "renderer/resources.h"
#include "renderer/commandlist.h"
#include "renderer/debughud.h"

#define PROFILER_WIDTH      340
#define RENDER_STATS_WIDTH  280
#define FPS_METER_WIDTH     300
#define FPS_METER_HEIGHT    140

extern bool SceneInitialize();
extern void SceneDestroy();
extern void SceneRenderFrame(struct CommandList*, RenderTargetHandle renderTarget);
extern void SceneRenderOverlay2D(struct CommandList*, RenderTargetHandle renderTarget);

bool ShowPerformanceMetrics = true;
float DeltaTime;
float SceneTime;

static bool ShowHelp = false;
static bool WireFrameOverlay = false;
static bool ScreenshotRequested = false;
static ULONGLONG LastTime;
static char ApplicationDataPath[MAX_PATH];

static void CaptureScreenshot();
static bool PresentToWindow(const void* image);

typedef struct Command
{
    int                  KeyCode;
    const char* Help;
    void(*CommandFunc)();
} Command;

static Command Commands[] =
{
    { VK_F1, "Toggle Help",              []() { ShowHelp = !ShowHelp; }},
    { 'H',   "Toggle Perf Metrics",      []() { ShowPerformanceMetrics = !ShowPerformanceMetrics; } },
#if PJD_DEBUG_VIEW_ENABLED
    { '0',   "Scene Rendering",          []() { SetDebugMode(DebugMode::NONE); }},
    { '1',   "Show Face Mip-Levels",     []() { SetDebugMode(DebugMode::FACE_MIP_MAP_LEVEL); } },
    { '2',   "Show Face Derivatives",    []() { SetDebugMode(DebugMode::FACE_DERIVATIVES); } },
    { '3',   "Show Tile Classification", []() { SetDebugMode(DebugMode::TILE_CLASSIFICATION); } },
    { '4',   "Show Depth",               []() { SetDebugMode(DebugMode::DEPTH_BUFFER); } },
#endif
    { '5',   "Toggle Wireframe Overlay", []() { WireFrameOverlay = !WireFrameOverlay; SetWireframeOverlay(WireFrameOverlay); } },
    { VK_F11,"Save Screenshot",          []() { ScreenshotRequested = true; } },
    { 0, 0 }
};

static void HandleUserInput()
{
    for (int i = 0; Commands[i].Help; ++i)
    {
        if (Thirteen::GetKey(Commands[i].KeyCode) && !Thirteen::GetKeyLastFrame(Commands[i].KeyCode)) {
            Commands[i].CommandFunc();
        }
    }
}

int APIENTRY WinMain(HINSTANCE hInst, HINSTANCE hInstPrev, PSTR cmdline, int cmdshow)
{
    if (Thirteen::Init(PJD_FB_WIDTH, PJD_FB_HEIGHT, PJD_FULL_SCREEN) == NULL) 
    {
        MessageBoxA(NULL, "Failed to create the engine window", "Error", MB_OK | MB_ICONERROR);
        return 0;
    }

    Thirteen::SetVSync(false);

    ProfilerInitialize();

    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, ApplicationDataPath)))
    {
        strcat_s(ApplicationDataPath, "/SoftwareRasterizer");
        if (!CreateDirectoryA(ApplicationDataPath, NULL) && GetLastError() != ERROR_ALREADY_EXISTS) {
            return 0;
        }
    }

    RasterizerInitialize({
            .SwapChain = {
                .Width = PJD_FB_WIDTH,
                .Height = PJD_FB_HEIGHT,
                .BufferCount = 2
            },
        });

    RenderTargetHandle sceneTarget = RenderTargetCreate({ PJD_FB_WIDTH, PJD_FB_HEIGHT }, AllocationType::PERSISTENT);
    if (!RenderTargetIsValid(sceneTarget))
    {
        MessageBoxA(NULL, "Failed to create render target", "Error", MB_OK | MB_ICONERROR);
        return 0;
    }

    if (!SceneInitialize()) {
        MessageBox(NULL, L"Failed to load mesh", L"Error", MB_OK | MB_ICONERROR);
        return 0;
    }

    FpsMeterInitialize();

    LastTime = GetTickCount64();

    bool framePending = false;

    while (true)
    {
        ULONGLONG currentTime = GetTickCount64();
        DeltaTime = (currentTime - LastTime) / 1000.0f;
        LastTime = currentTime;
        SceneTime += DeltaTime;

        HandleUserInput();

        ProfilerReset();

        BeginFrame();

        CommandList* cmdBuffer = CommandListCreate(AllocationType::FRAME, PJD_FRAME_COMMAND_LIST_SIZE);
        CommandList* cmdOverlayBuffer = CommandListCreate(AllocationType::FRAME, PJD_OVERLAY_COMMAND_LIST_SIZE);
        if (cmdBuffer == NULL || cmdOverlayBuffer == NULL)
        {
            Trace("Failed to create the frame command lists");
            break;
        }

        {
            PROFILE_AUTO("Scene Frame Record");
            CmdSetRenderTarget(cmdBuffer, sceneTarget);
            SceneRenderFrame(cmdBuffer, sceneTarget);
            CmdResolve(cmdBuffer);
        }

        CommandListSubmit(cmdBuffer);

        {
            PROFILE_AUTO("Scene Overlay 2D");
            CmdSetRenderTarget(cmdOverlayBuffer, sceneTarget);
            SceneRenderOverlay2D(cmdOverlayBuffer, sceneTarget);
        }

        FpsMeterUpdate();

        if (ShowPerformanceMetrics)
        {
            const int fpsY = PJD_FB_HEIGHT - HUD_MARGIN - FPS_METER_HEIGHT;
            FpsMeterDraw(cmdOverlayBuffer, HUD_MARGIN, fpsY, FPS_METER_WIDTH, FPS_METER_HEIGHT);
            ExportBufferStatsDraw(cmdOverlayBuffer, GetExportBufferStats(), HUD_MARGIN, fpsY - HUD_MARGIN - ExportBufferStatsHeight(), FPS_METER_WIDTH);
#if PJD_USE_RENDER_STATS
            RenderStatsDraw(cmdOverlayBuffer, PJD_FB_WIDTH - HUD_MARGIN - RENDER_STATS_WIDTH, HUD_MARGIN, RENDER_STATS_WIDTH);
#endif // PJD_USE_RENDER_STATS
        }

        if (ShowHelp)
        {
            const int width = 300;
            const int height = 200;
            int top = (PJD_FB_HEIGHT - height) / 2;
            int left = (PJD_FB_WIDTH - width) / 2;
            CmdDrawRectangle(cmdOverlayBuffer, left, top, width, height, COLOR(0.4f, 0.4f, 0.4f), FillStyle::CLOSE_DOT_FILL);

            int offset = top + 5;
            for (int i = 0; Commands[i].Help; ++i)
            {
                char keyCodeName[128];
                UINT scanCode = MapVirtualKey(Commands[i].KeyCode, MAPVK_VK_TO_VSC);
                LONG result = GetKeyNameTextA(scanCode << 16, keyCodeName, sizeof(keyCodeName));
                CmdWriteString(cmdOverlayBuffer, Format("%-5s - %s", keyCodeName, Commands[i].Help), left + 5, offset), offset += 10;
            }
        }

        if (ShowPerformanceMetrics) {
            ProfilerDrawStats(cmdOverlayBuffer, HUD_MARGIN, HUD_MARGIN, PROFILER_WIDTH);
        }

        CommandListSubmit(cmdOverlayBuffer);

        if (framePending)
        {
            const void* image;
            {
                PROFILE_AUTO("Wait for Frame");
                image = PresentBegin();
            }
            if (ScreenshotRequested)
            {
                CaptureScreenshot();
                ScreenshotRequested = false;
            }

            bool running;
            {
                PROFILE_AUTO("Present");
                running = PresentToWindow(image);
            }

            PresentEnd();

            if (!running) {
                break;
            }
        }

        framePending = true;
    }
    
    WaitIdle();

    SceneDestroy();
    ResourcesRelease(AllocationType::SCENE);
    RasterizerDestroy();

    Thirteen::Shutdown();

    return 0;
}

static bool PresentToWindow(const void* image)
{
    uint8_t* windowPixels = Thirteen::Internal::Pixels;
    if (image != NULL) {
        Thirteen::Internal::Pixels = (uint8_t*)image;
    }

    const bool running = Thirteen::Render();
    Thirteen::Internal::Pixels = windowPixels;
    return running;
}

static void CaptureScreenshot()
{
    char filename[MAX_PATH];

    for (int i = 0; ; ++i)
    {
        sprintf_s(filename, "%s/Screenshot_%d.tga", ApplicationDataPath, i);
        DWORD attribs = GetFileAttributesA(filename);
        if (attribs == INVALID_FILE_ATTRIBUTES) {
            break;
        }
    }

    SaveScreenshot(filename);
}