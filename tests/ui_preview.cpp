// Draws the plugin's window and settings into BMP files, with a stand-in for the host:
//   ui_preview.exe <plugin folder with data/ and lang/> <item.txt> <output prefix>
// Searches the real trade site once. Never touches the desktop: without a game window the plugin
// registers no hotkey.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "../sdk/plugin_sdk/PluginSDK.h"
#include "../sdk/plugin_sdk/PluginUi.h"
#include "../Plugins/PriceCheck/lib/nlohmann/json.hpp"

#define private public   // the preview opens an item as the hotkey would
#include "../Plugins/PriceCheck/src/PriceCheck.cpp"
#undef private

static constexpr int kWidth = 900, kHeight = 900;

static void Render(const std::string& path) {
    ImGui::Render();
    std::vector<float> image(static_cast<size_t>(kWidth) * kHeight * 3, 0.16f);
    unsigned char* atlas = nullptr;
    int atlasW = 0, atlasH = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas, &atlasW, &atlasH);
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists) {
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; ++k) v[k] = &list->VtxBuffer[cmd.VtxOffset + list->IdxBuffer[cmd.IdxOffset + i + k]];
                const auto edge = [](ImVec2 a, ImVec2 b, float x, float y) { return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x); };
                const float area = edge(v[0]->pos, v[1]->pos, v[2]->pos.x, v[2]->pos.y);
                if (area == 0.0f) continue;
                const int x0 = (std::max)(0, (int)(std::max)(cmd.ClipRect.x, (std::min)({ v[0]->pos.x, v[1]->pos.x, v[2]->pos.x })));
                const int y0 = (std::max)(0, (int)(std::max)(cmd.ClipRect.y, (std::min)({ v[0]->pos.y, v[1]->pos.y, v[2]->pos.y })));
                const int x1 = (std::min)(kWidth, (int)std::ceil((std::min)(cmd.ClipRect.z, (std::max)({ v[0]->pos.x, v[1]->pos.x, v[2]->pos.x }))));
                const int y1 = (std::min)(kHeight, (int)std::ceil((std::min)(cmd.ClipRect.w, (std::max)({ v[0]->pos.y, v[1]->pos.y, v[2]->pos.y }))));
                for (int y = y0; y < y1; ++y) for (int x = x0; x < x1; ++x) {
                    float w[3] = { edge(v[1]->pos, v[2]->pos, x + 0.5f, y + 0.5f) / area, edge(v[2]->pos, v[0]->pos, x + 0.5f, y + 0.5f) / area, 0 };
                    w[2] = 1.0f - w[0] - w[1];
                    if (w[0] < 0 || w[1] < 0 || w[2] < 0) continue;
                    float c[4] = {}, u = 0, t = 0;
                    for (int k = 0; k < 3; ++k) {
                        for (int n = 0; n < 4; ++n) c[n] += w[k] * ((v[k]->col >> (8 * n)) & 255) / 255.0f;
                        u += w[k] * v[k]->uv.x; t += w[k] * v[k]->uv.y;
                    }
                    const unsigned char* texel = atlas + 4 * (std::clamp((int)(t * atlasH), 0, atlasH - 1) * atlasW + std::clamp((int)(u * atlasW), 0, atlasW - 1));
                    const float a = c[3] * texel[3] / 255.0f;
                    float* pixel = &image[3 * (static_cast<size_t>(y) * kWidth + x)];
                    for (int n = 0; n < 3; ++n) pixel[n] = pixel[n] * (1 - a) + a * c[n] * texel[n] / 255.0f;
                }
            }
        }
    }
    BITMAPFILEHEADER file{ 0x4D42, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) + kWidth * kHeight * 4, 0, 0, sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER) };
    BITMAPINFOHEADER info{ sizeof(info), kWidth, -kHeight, 1, 32, BI_RGB };
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<char*>(&file), sizeof(file)).write(reinterpret_cast<char*>(&info), sizeof(info));
    for (size_t i = 0; i < image.size(); i += 3) {
        const unsigned char p[4] = { (unsigned char)(image[i + 2] * 255), (unsigned char)(image[i + 1] * 255), (unsigned char)(image[i] * 255), 0 };
        out.write(reinterpret_cast<const char*>(p), 4);
    }
}

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2(kWidth, kHeight);
    io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0f);
    unsigned char* pixels = nullptr;
    int atlasW = 0, atlasH = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasW, &atlasH);   // builds the atlas, as a renderer would

    static HostAbi host{};
    host.version = PLUGIN_SDK_VERSION;
    host.size_bytes = sizeof(HostAbi);
    host.imgui_context = ImGui::GetCurrentContext();
    host.prices.get_rates = [](float* divine, float* exalted) { *divine = 60.0f; *exalted = 0.2f; };
    host.prices.get_status = [](PriceStatusAbi* s) { *s = {}; s->loaded = 1; };
    host.prices.lookup_price = [](const char*, PriceResultAbi* r) { *r = {}; r->found = 1; r->chaos = 0.05f; return 1; };
    host.get_ui_language = [](char* out, int32_t size, uint64_t* revision) -> int32_t {
        if (revision) *revision = 1;
        return std::snprintf(out, static_cast<size_t>(size), "pt_BR");
    };

    PriceCheckPlugin plugin;
    const std::u8string folder = std::filesystem::path(argv[1]).u8string();   // the host gives UTF-8
    PluginSDK_AttachHost(&plugin, &host, reinterpret_cast<const char*>(folder.c_str()));
    PluginSDK_BindImGui(&plugin, host.imgui_context);
    plugin.OnEnable(true);
    while (!plugin.m_service->Data() && plugin.m_service->DataError().empty()) Sleep(10);

    std::ifstream file(argv[2], std::ios::binary);
    const std::string text{ std::istreambuf_iterator<char>(file), {} };
    const auto frames = [&](int count, const std::function<void()>& draw) {
        for (int i = 0; i < count; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            io.AddMousePosEvent(60.0f, 60.0f);
            ImGui::NewFrame();
            draw();
            if (i + 1 < count) ImGui::EndFrame();
        }
    };
    plugin.Open(text);
    if (plugin.HasListedPrice() || plugin.m_problem) frames(4, [&] { plugin.DrawUI(); });
    else {
        do { frames(4, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(50); }
        while (plugin.m_service->State().status == SearchStatus::Searching);
        frames(4, [&] { plugin.DrawUI(); });
    }
    Render(std::string(argv[3]) + "_window.bmp");

    // The mouse on the item's last line and on the box of its minimum.
    int failed = 0;
    if (!plugin.m_rows.empty()) {
        const auto frame = [&](ImVec2 mouse, int button, bool down) {
            io.DeltaTime = 1.0f / 60.0f;
            io.AddMousePosEvent(mouse.x, mouse.y);
            if (button >= 0) io.AddMouseButtonEvent(button, down);
            for (int i = 0; i < 3; ++i) { ImGui::NewFrame(); plugin.DrawUI(); ImGui::EndFrame(); }
        };
        const auto row = plugin.m_rows.back();
        const Filter& f = plugin.m_filters[row.filter];
        const float y = (row.top + row.bottom) * 0.5f;
        const ImVec2 line((plugin.m_window.low.x + plugin.m_window.high.x) * 0.5f, y), box(plugin.m_bounds.low.x + 30.0f, y);
        const auto expect = [&](bool ok, const char* what) { if (!ok) { ++failed; std::printf("FAILED: %s\n", what); } };

        const bool was = f.enabled;
        frame(line, -1, false); frame(line, 0, true); frame(line, 0, false);
        expect(f.enabled != was, "a click on a line toggles it");
        if (f.enabled) { frame(line, 0, true); frame(line, 0, false); }
        const std::optional<double> before = f.minimum;
        frame(box, -1, false); frame(box, 0, true); frame(ImVec2(box.x + 80.0f, y), -1, true); frame(ImVec2(box.x + 80.0f, y), 0, false);
        expect(f.minimum && f.minimum != before && f.enabled, "dragging a minimum changes it and turns the line on");
        frame(box, -1, false); frame(box, 1, true); frame(box, 1, false);
        expect(!f.minimum, "a right click clears it");
        expect(plugin.m_changed && plugin.m_open, "the search is marked as changed");
        if (!failed) std::puts("clicks: all passed");
    }

    frames(4, [&] {
        ImGui::SetNextWindowPos(ImVec2(20, 20));
        ImGui::SetNextWindowSize(ImVec2(640, 0));
        ImGui::Begin("Settings");
        plugin.DrawSettings();
        ImGui::End();
    });
    Render(std::string(argv[3]) + "_settings.bmp");
    plugin.OnDisable();
    ImGui::DestroyContext();
    return failed ? 1 : 0;
}
