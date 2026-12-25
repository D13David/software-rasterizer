#ifndef PJD_SHARED_H
#define PJD_SHARED_H

#define TEST_SCENE_EMPTY          0
#define TEST_SCENE_UNREAL         1
#define TEST_SCENE_2D             2
#define TEST_SCENE_SPONZA         3
#define TEST_SCENE_TR3            4
#define TEST_SCENE_R2T            5
#define TEST_SCENE_TRIANGLE       6

// change this to change scene
#define PJD_ACTIVE_SCENE TEST_SCENE_TR3

extern float DeltaTime;
extern float SceneTime;

#define PJD_FB_WIDTH 1920
#define PJD_FB_HEIGHT 1080
#define PJD_FULL_SCREEN TRUE

#define PJD_FRAME_COMMAND_LIST_SIZE (4 * 1024 * 1024)
#define PJD_OVERLAY_COMMAND_LIST_SIZE (256 * 1024)

#endif // PJD_SHARED_H