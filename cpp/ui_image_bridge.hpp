// GUI-only Sokol/ImGui texture upload bridge for image:: handles (kit 0.7.0).
// Separate from image_bridge.hpp so headless :console binaries requiring
// kit.image never pull in Sokol or Dear ImGui headers.
// Auto-inferred (along with image_bridge.cpp) when kit.imgui-image or
// ui_image_bridge.hpp is referenced in a :gui binary.
#pragma once

#include <string>

namespace ui_image
{

// Draw an image:: handle at w x h. Texture is uploaded once per handle and
// re-uploaded when its generation moves. On the null backend, draws a
// labelled placeholder box (no GPU) still recorded for test harnesses.
void draw(long handle, double w, double h, std::string const &label);

} // namespace ui_image
