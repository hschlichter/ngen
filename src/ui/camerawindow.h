#pragma once

#include "camera.h"
#include "debugcamera.h"
#include "ground.h"

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

// Camera window: current pose in the --camera flag syntax, jump, the cameras the scene authors, and the view's bookmarks (CameraBookmarks,
// camera.h).
struct CameraWindowState {
    std::vector<CameraBookmark> sceneCameras; // the cameras the scene authors, named by prim path; set by the view
    char jumpText[128] = "";
    char newName[64] = "";
    bool requestFrameScene = false;
    bool requestFrameSelected = false;
};

// The Camera window: the main camera's pose and the scene's cameras, the view's bookmarks, the camera modes (`modes`, their switches by
// name) and the debug camera (`debug`, likewise).
void drawCameraWindow(bool& show, Camera& camera, CameraWindowState& state, CameraBookmarks& bookmarks, DebugCameraState& debug, CameraModesState& modes);
