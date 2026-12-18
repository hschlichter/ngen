#pragma once

#include <imgui.h>

#include <string_view>

// A tab a caller asked a window to show (view.window's `tab`, the console's `window <name> <tab>`), taken by that window's tab bar the next
// time it draws. Main thread only; one request per window, the last one winning.

// Asks `window` (a view.window name) to show the tab labelled `tab` (any case).
auto requestTab(std::string_view window, std::string_view tab) -> void;

// The flags for the tab item labelled `label` of `window`: SetSelected once, when it is the tab asked for; none otherwise.
auto tabFlags(std::string_view window, std::string_view label) -> ImGuiTabItemFlags;
