#include "ui_image_bridge.hpp"
#include "image_bridge.hpp"
#include "plot_bridge.hpp"
#include "imgui.h"
#include "sokol_app.h" // must precede sokol_imgui.h
#include "sokol_gfx.h"
#include "util/sokol_imgui.h"
#ifdef KIT_UI_TEST_DRIVER
#include "kit_test_driver.hpp"
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
#include "imgui_te_bridge.hpp"
#endif

#include <cstdlib>
#include <cstring>
#include <map>

namespace
{

#if defined(KIT_UI_TEST_DRIVER) || defined(KIT_UI_IMGUI_TEST_ENGINE)
void record_image_widget(std::string const &label, float x, float y, float w, float h)
{
  if (!ImGui::IsItemVisible()) return;
#ifdef KIT_UI_TEST_DRIVER
  kit::test_driver::record_text_widget(label, "image", x, y, w, h);
#endif
#ifdef KIT_UI_IMGUI_TEST_ENGINE
  kit::imgui_te::record_text_widget(label, "image", x, y, w, h);
#endif
}
#endif

} // namespace

namespace ui_image
{

void draw(long handle, double w, double h, std::string const &label)
{
  ui::note_ui_call("image", label);
  char const *null_env = std::getenv("KIT_GUI_NULL");
  bool null_backend = null_env && null_env[0] && std::strcmp(null_env, "0") != 0;
  if (null_backend || !image::pixels(handle))
  {
    ImGui::Dummy(ImVec2(static_cast<float>(w), static_cast<float>(h)));
#if defined(KIT_UI_TEST_DRIVER) || defined(KIT_UI_IMGUI_TEST_ENGINE)
    ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
    record_image_widget(label, mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
    return;
  }
  // sokol_imgui does not take a raw sg_image id as ImTextureID: it
  // encodes an image+sampler pair in a simgui_image_t, converted via
  // simgui_imtextureid(). Casting sg_image.id directly rendered every
  // ui.image white (invalid handle -> fallback texture).
  struct Tex
  {
    sg_image img{};
    simgui_image_t sim{};
    unsigned long long gen = 0;
    int w = 0;
    int h = 0;
  };
  static std::map<long, Tex> textures;
  Tex &tex = textures[handle];
  int iw = static_cast<int>(image::width(handle));
  int ih = static_cast<int>(image::height(handle));
  if (tex.gen != image::generation(handle) || tex.w != iw || tex.h != ih)
  {
    if (tex.sim.id) simgui_destroy_image(tex.sim);
    if (tex.img.id) sg_destroy_image(tex.img);
    sg_image_desc desc{};
    desc.width = iw;
    desc.height = ih;
    desc.pixel_format = SG_PIXELFORMAT_RGBA8;
    desc.data.subimage[0][0].ptr = image::pixels(handle);
    desc.data.subimage[0][0].size = static_cast<size_t>(iw) * ih * 4;
    tex.img = sg_make_image(&desc);
    simgui_image_desc_t sim_desc{};
    sim_desc.image = tex.img; // zero sampler -> builtin linear sampler
    tex.sim = simgui_make_image(&sim_desc);
    tex.gen = image::generation(handle);
    tex.w = iw;
    tex.h = ih;
  }
  ImGui::Image(static_cast<ImTextureID>(simgui_imtextureid(tex.sim)),
               ImVec2(static_cast<float>(w), static_cast<float>(h)));
#if defined(KIT_UI_TEST_DRIVER) || defined(KIT_UI_IMGUI_TEST_ENGINE)
  ImVec2 mn = ImGui::GetItemRectMin(), mx = ImGui::GetItemRectMax();
  record_image_widget(label, mn.x, mn.y, mx.x - mn.x, mx.y - mn.y);
#endif
}

} // namespace ui_image
