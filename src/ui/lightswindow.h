#pragma once

#include "scenelights.h"

#include <optional>
#include <string>

struct LightsWindowState {
    std::string selected;                  // the row whose details show, by path; empty for the preview's sun or none
    std::optional<std::string> selectPrim; // a light's prim to select in the view, asked for by a double click; the caller takes it
};

// The Lights window: the lighting mode's switch, what the last frame was lit by, and every light from its prim through the placement to the
// frame: state and why, strength, direction or position, its place among the frame's lights, and the one that casts shadows.
void drawLightsWindow(bool& show, LightsWindowState& state, const LightsReport& report);

// A marker over the view: "Preview lighting" while it is on, with a button back; and over a scene that has nothing to light it, a button that
// turns it on. Nothing otherwise.
void drawLightingMarker(LightingMode mode, bool sceneUnlit, bool sceneHasLights);
