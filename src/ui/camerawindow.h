#pragma once

#include "camera.h"
#include "debugcamera.h"
#include "ground.h"

#include <glm/glm.hpp>

#include <optional>
#include <string>
#include <vector>

// One camera the scene authors, as the Camera window lists it: its prim path and the pose it places the camera at.
struct SceneCameraEntry {
    std::string path;
    float pose[5] = {}; // x, y, z, yaw, pitch, as the --camera flag gives them
};

// Camera window: current pose in the --camera flag syntax, jump, and the cameras the scene authors.
struct CameraWindowState {
    std::vector<SceneCameraEntry> sceneCameras; // set by the view
    char jumpText[128] = "";
    bool requestFrameScene = false;
    bool requestFrameSelected = false;
};

// The Camera window: the main camera's pose and the scene's cameras, the camera modes (`modes`, their switches by name) and the debug
// camera (`debug`, likewise). A camera is added to the scene by the editor, which authors USD; the view lists and goes to them.
void drawCameraWindow(bool& show, Camera& camera, CameraWindowState& state, DebugCameraState& debug, CameraModesState& modes);
