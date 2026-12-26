// Draws the plugin's window and settings into BMP files, with a stand-in for the host:
//   ui_preview.exe <plugin folder with data/ and lang/> <item.txt> <output prefix> [language]
// Searches the real trade site once; with a language of the program ("ru") it only draws, without
// the network when <plugin folder>/config/settings.json turns "updates" and "searchAtOnce" off. Never touches the desktop: without a game window the plugin
// registers no hotkey.
#include <algorithm>
#include <atomic>
#include <chrono>
#include <ctime>
#include <deque>
#include <exception>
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
#include <unordered_set>
#include <vector>
#include <d3d11.h>
#include "../POEFixer/plugin_sdk/PluginSDK.h"
#include "../POEFixer/plugin_sdk/PluginUi.h"
#include "../Plugins/PriceCheck/lib/nlohmann/json.hpp"

#define GetAsyncKeyState(key) 0   // not the mouse of whoever is at the computer
static HWND g_front = nullptr;   // of the pretended desktop
#define GetForegroundWindow() g_front
#define private public   // the preview opens an item as the hotkey would
#include "../Plugins/PriceCheck/src/PriceCheck.cpp"
#undef private

static constexpr int kWidth = 900, kHeight = 900;

static std::string g_language = "pt_BR";

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;

struct Pixels { std::vector<unsigned char> data; int width = 0, height = 0; };

// The pixels of a texture the plugin made.
static const Pixels& ReadTexture(ImTextureID id) {
    static std::map<ImTextureID, Pixels> read;
    Pixels& p = read[id];
    if (!p.data.empty()) return p;
    ID3D11Resource* resource = nullptr;
    reinterpret_cast<ID3D11ShaderResourceView*>(id)->GetResource(&resource);
    auto* texture = static_cast<ID3D11Texture2D*>(resource);
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    p.width = static_cast<int>(desc.Width);
    p.height = static_cast<int>(desc.Height);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    ID3D11Texture2D* copy = nullptr;
    g_device->CreateTexture2D(&desc, nullptr, &copy);
    g_context->CopyResource(copy, texture);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    g_context->Map(copy, 0, D3D11_MAP_READ, 0, &mapped);
    for (int y = 0; y < p.height; ++y) {
        const auto* row = static_cast<const unsigned char*>(mapped.pData) + static_cast<size_t>(y) * mapped.RowPitch;
        p.data.insert(p.data.end(), row, row + static_cast<size_t>(p.width) * 4);
    }
    g_context->Unmap(copy, 0);
    copy->Release();
    texture->Release();
    return p;
}

// What the host's inventory reads: one tab with cells of 50 pixels at 100, 100.
static bool g_automation = false;
static HWND g_game = nullptr;
static std::vector<InventoryItemAbi> g_items;
static InventoryItemAbi Cell(int x, const char* unique, int level) {
    InventoryItemAbi i{};
    i.slot_x = x;
    i.width = i.height = 1;
    i.rarity = 3;
    i.item_level = level;
    i.is_corrupted = 1;
    i.base_type_name_addr = reinterpret_cast<uintptr_t>("Diamond");
    i.unique_name_addr = reinterpret_cast<uintptr_t>(unique);
    return i;
}

static void Render(const std::string& path) {
    ImGui::Render();
    std::vector<float> image(static_cast<size_t>(kWidth) * kHeight * 3, 0.16f);
    unsigned char* atlas = nullptr;
    int atlasW = 0, atlasH = 0;
    ImGui::GetIO().Fonts->GetTexDataAsRGBA32(&atlas, &atlasW, &atlasH);
    const ImDrawData* data = ImGui::GetDrawData();
    for (const ImDrawList* list : data->CmdLists) {
        for (const ImDrawCmd& cmd : list->CmdBuffer) {
            // The atlas is no texture here (nobody uploads it): its command has no id.
            const ImTextureID id = cmd.TexRef._TexData ? ImTextureID_Invalid : cmd.TexRef._TexID;
            const Pixels* picture = id != ImTextureID_Invalid ? &ReadTexture(id) : nullptr;
            const unsigned char* pixels = picture ? picture->data.data() : atlas;
            const int texW = picture ? picture->width : atlasW, texH = picture ? picture->height : atlasH;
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
                    const unsigned char* texel = pixels + 4 * (std::clamp((int)(t * texH), 0, texH - 1) * texW + std::clamp((int)(u * texW), 0, texW - 1));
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
    const bool drawOnly = argc > 4;
    if (drawOnly) g_language = argv[4];
    static const ImWchar latin[] = { 0x20, 0x52F, 0x2010, 0x2122, 0 }, thai[] = { 0xE00, 0xE7F, 0 }, asian[] = { 0x3000, 0x30FF, 0x4E00, 0x9FFF, 0xFF00, 0xFFEF, 0 },
                         korean[] = { 0x1100, 0x11FF, 0x3000, 0x318F, 0xAC00, 0xD7A3, 0 };
    io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0f, nullptr, latin);
    ImFontConfig more;
    more.MergeMode = true;
    if (g_language == "th") io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\LeelawUI.ttf", 18.0f, &more, thai);
    if (g_language == "ja") io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\msgothic.ttc", 18.0f, &more, asian);
    if (g_language == "ko") io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\malgun.ttf", 18.0f, &more, korean);
    unsigned char* pixels = nullptr;
    int atlasW = 0, atlasH = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &atlasW, &atlasH);   // builds the atlas, as a renderer would

    static HostAbi host{};
    host.version = PLUGIN_SDK_VERSION;
    host.size_bytes = sizeof(HostAbi);
    host.imgui_context = ImGui::GetCurrentContext();
    D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &g_device, nullptr, &g_context);
    host.d3d_device = g_device;
    host.prices.get_rates = [](float* divine, float* exalted) { *divine = 60.0f; *exalted = 0.2f; };
    host.prices.get_status = [](PriceStatusAbi* s) { *s = {}; s->loaded = 1; };
    host.prices.lookup_price = [](const char*, PriceResultAbi* r) { *r = {}; r->found = 1; r->chaos = 0.05f; return 1; };
    host.memory.read_string = [](uintptr_t address, char* out, size_t size) -> size_t {
        const char* text = reinterpret_cast<const char*>(address);
        if (out) std::snprintf(out, size, "%s", text);
        return std::strlen(text) + 1;
    };
    host.get_host_automation_active = []() -> int32_t { return g_automation; };
    host.game.get_game_window = []() -> HWND { return g_game; };
    host.inventory.scan = [](int32_t) {};
    host.inventory.enumerate = [](PsdkInventoryVisitorFn visit, void* data) {
        InventoryAbi tab{};
        tab.inventory_id = 1;
        tab.grid_screen_x = tab.grid_screen_y = 100.0f;
        tab.cell_size = 50.0f;
        tab.grid_valid = 1;
        visit(&tab, data);
    };
    host.inventory.enumerate_items = [](int32_t, PsdkInventoryItemVisitorFn visit, void* data) { for (const auto& i : g_items) visit(&i, data); };
    host.get_ui_language = [](char* out, int32_t size, uint64_t* revision) -> int32_t {
        if (revision) *revision = 1;
        return std::snprintf(out, static_cast<size_t>(size), "%s", g_language.c_str());
    };

    PriceCheckPlugin plugin;
    const std::u8string folder = std::filesystem::path(argv[1]).u8string();   // the host gives UTF-8
    PluginSDK_AttachHost(&plugin, &host, reinterpret_cast<const char*>(folder.c_str()));
    PluginSDK_BindImGui(&plugin, host.imgui_context);
    plugin.OnEnable(true);
    const auto updated = [&] { const DataStatus s = plugin.m_store->Status(); return s.generation && !s.working && (s.checked || !s.problem.empty() || !plugin.m_settings.updates); };
    for (int i = 0; i < 300 && !updated(); ++i) Sleep(100);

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
    if (drawOnly) {
        for (int i = 0; i < 100 && plugin.m_waitingText; ++i) { frames(1, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(20); }
        frames(40, [&] { plugin.DrawUI(); });
        ImGui::EndFrame();
        Render(std::string(argv[3]) + "_window.bmp");
        {   // made-up listings
            std::lock_guard lock(plugin.m_service->m_mutex);
            SearchState& s = plugin.m_service->m_state;
            s.status = SearchStatus::Done;
            s.total = 1234;
            for (int i = 0; i < 6; ++i) {
                Listing l;
                l.id = std::to_string(i);
                l.amount = i + 1.5;
                l.currency = i % 2 ? "exalted" : "divine";
                l.account = i ? "Seller#1234" : "AVeryLongSellerName#9876";
                l.indexed = i % 3 ? "2026-12-20T16:17:31Z" : "2026-11-02T03:04:05Z";
                l.itemLevel = 80 + i;
                l.quality = 20;
                l.online = i != 4;
                l.instant = i < 3;
                s.listings.push_back(l);
                s.ids.push_back(l.id);
            }
            s.fetched = s.ids.size();
            ++plugin.m_service->m_version;
        }
        plugin.m_showMinor = false;
        frames(40, [&] { plugin.DrawUI(); });
        ImGui::EndFrame();
        // The link to the site and the button never touch, whatever is counted and in every state.
        int failed = 0;
        const auto footer = [&](const char* state) {
            frames(6, [&] { plugin.DrawUI(); });
            ImGui::EndFrame();
            const auto& link = plugin.m_footer[0];
            const auto& button = plugin.m_footer[1];
            const bool apart = link.high.x <= button.low.x || link.high.y <= button.low.y;
            const bool inside = link.low.x >= plugin.m_window.low.x && link.high.x <= plugin.m_window.high.x && button.high.x <= plugin.m_window.high.x;
            if (!apart || !inside) { ++failed; std::printf("FAILED: %s: the link and the button, %s\n", argv[4], state); }
        };
        const auto change = [&](const std::function<void(SearchState&)>& to) {
            std::lock_guard lock(plugin.m_service->m_mutex);
            to(plugin.m_service->m_state);
            ++plugin.m_service->m_version;
        };
        const std::string tag = plugin.m_item.tradeTag;
        for (const char* offers : { "", "chaos" }) {
            plugin.m_item.tradeTag = offers;
            for (const int total : { 7, 1234, 10000 }) {
                change([&](SearchState& s) { s.total = total; });
                footer(*offers ? "offers" : "listings");
            }
        }
        const SearchState good = plugin.m_state;
        const std::pair<SearchError, const char*> errors[] = { { SearchError::Held, "held" }, { SearchError::Blocked, "blocked" } };
        for (const auto& [error, name] : errors) {
            change([&](SearchState& s) { s.status = SearchStatus::Failed; s.error = error; s.detail.clear(); s.retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(715); });
            footer(name);
            frames(6, [&] { plugin.DrawUI(); });
            Render(std::string(argv[3]) + "_" + name + ".bmp");
            ImGui::EndFrame();
        }
        change([&](SearchState& s) { s = good; });
        plugin.m_item.tradeTag = tag;
        frames(6, [&] { plugin.DrawUI(); });
        Render(std::string(argv[3]) + "_results.bmp");
        ImGui::EndFrame();
        frames(4, [&] {
            ImGui::SetNextWindowPos(ImVec2(20, 0));
            ImGui::SetNextWindowSize(ImVec2(700, 0));
            ImGui::Begin("Settings");
            plugin.DrawSettings();
            ImGui::End();
        });
        Render(std::string(argv[3]) + "_settings.bmp");
        const bool shown = !plugin.m_problem && plugin.m_item.language == LanguageOf(text) && (plugin.m_translated || plugin.m_item.language == "en");
        if (!shown) std::printf("FAILED: %s: %s, item in %s\n", argv[4], plugin.m_problem ? plugin.m_problem : "-", plugin.m_item.language.c_str());
        plugin.OnDisable();
        return shown && !failed ? 0 : 1;
    }
    if (plugin.HasOffers()) plugin.Search();
    {
        do { frames(4, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(50); }
        while (plugin.m_naming || plugin.m_service->State().status == SearchStatus::Searching);
        for (int i = 0; i < 30; ++i) { frames(4, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(100); }   // pictures, trends
        frames(4, [&] { plugin.DrawUI(); });
    }
    Render(std::string(argv[3]) + "_window.bmp");
    int failed = 0;
    const auto expect = [&](bool ok, const char* what) { if (!ok) { ++failed; std::printf("FAILED: %s\n", what); } };
    const auto middle = [&] { return (plugin.m_window.low.x + plugin.m_window.high.x) * 0.5f; };
    expect(std::fabs(middle() - kWidth * 0.5f) < 2.0f, "the window opens in the middle");
    expect(plugin.m_window.low.y >= 0.0f && plugin.m_window.high.y <= kHeight + 1.0f, "the window is on the screen");

    if (!plugin.m_state.listings.empty()) {   // the mouse on one of the last listings
        ImGui::EndFrame();
        for (int i = 0; i < 40; ++i) {
            io.DeltaTime = 1.0f / 60.0f;
            io.AddMousePosEvent(plugin.m_window.low.x + 40.0f, plugin.m_window.high.y - ImGui::GetFontSize() * 4.0f);
            ImGui::NewFrame();
            plugin.DrawUI();
            if (i + 1 < 40) { ImGui::EndFrame(); Sleep(50); }
        }
        Render(std::string(argv[3]) + "_listing.bmp");
    }

    // The mouse on the item's last line and on the box of its minimum.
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

        const auto type = [&](std::initializer_list<int> keys) {
            { std::lock_guard lock(plugin.m_copier->m_mutex); plugin.m_copier->m_keys.assign(keys); }
            frame(box, -1, false);
        };
        const auto click = [&](ImVec2 at) { frame(at, -1, false); frame(at, 0, true); frame(at, 0, false); };
        click(box);
        expect(plugin.m_edit && !plugin.m_edit->box.upper && plugin.m_copier->m_typing, "a click opens the box for typing");
        type({ '4', VK_NUMPAD2, '7', VK_BACK });
        expect(plugin.m_edit && plugin.m_edit->text == "42" && !f.minimum, "digits and Backspace reach the box");
        ImGui::NewFrame(); plugin.DrawUI(); Render(std::string(argv[3]) + "_typing.bmp"); ImGui::EndFrame();
        type({ VK_TAB });
        expect(f.minimum == 42.0 && plugin.m_edit && plugin.m_edit->box.upper, "Tab keeps the number and goes to the maximum");
        type({ '9', '0' });
        click(line);
        if (!f.enabled) click(line);
        expect(f.maximum == 90.0 && !plugin.m_edit && !plugin.m_copier->m_typing, "a click elsewhere keeps the number");
        click(box);
        type({ VK_DELETE });
        const ImVec2 upper(plugin.m_bounds.high.x - 30.0f, y);
        click(upper);
        expect(!f.minimum && plugin.m_edit && plugin.m_edit->box.upper && plugin.m_edit->text == "90", "an emptied box is no limit");
        plugin.m_edit.reset();

        // The game comes to the front while a number is typed: the number stays, the typing ends.
        const HWND game = reinterpret_cast<HWND>(0x7001), overlay = reinterpret_cast<HWND>(0x7002);
        g_game = game;
        g_front = overlay;
        click(box);
        type({ '3', '3' });
        expect(plugin.m_edit && plugin.m_copier->m_typing, "typing goes on while the overlay is in front");
        g_front = game;
        frame(box, -1, false);
        expect(!plugin.m_edit && !plugin.m_copier->m_typing && f.minimum == 33.0 && plugin.m_open, "typing ends when the game is in front again");
        g_game = g_front = nullptr;
    }
    {   // Updates turned on again are looked for at once; a picture that failed gets another try, but not at once.
        DataStore& store = *plugin.m_store;
        store.SetUpdates(false);
        store.m_nextCheck = std::time(nullptr) + 9999;
        store.SetUpdates(true);
        expect(store.m_nextCheck == 0, "updates turned on are looked for at once");
        store.SetUpdates(plugin.m_settings.updates);
        Images images(std::filesystem::path(argv[1]) / "cache" / "images");
        const std::string path = "/gen/image/none/none.png";
        auto* device = static_cast<ID3D11Device*>(host.d3d_device);
        auto& entry = images.m_entries["10x10" + path];
        entry.stage = Images::Stage::Failed;
        images.m_failed[path] = std::chrono::steady_clock::now() + std::chrono::minutes(1);
        images.Get(path, 10, 10, device);
        expect(images.Failed(path) && entry.stage == Images::Stage::Failed, "a picture that just failed is left alone");
        images.m_failed[path] = std::chrono::steady_clock::now();
        expect(!images.Failed(path), "a failure is forgotten");
        images.Get(path, 10, 10, device);
        std::lock_guard lock(images.m_mutex);
        expect(entry.stage == Images::Stage::Loading, "and the picture tried again");
    }
    // The other places.
    plugin.m_settings.place = kFixed;
    plugin.m_settings.x = 30;
    plugin.m_settings.y = 25;
    plugin.Open(text);
    frames(20, [&] { plugin.DrawUI(); }); ImGui::EndFrame();
    expect(plugin.m_window.low.x == 30.0f && (plugin.m_window.low.y == 25.0f || plugin.m_window.high.y >= kHeight - 1.0f), "a fixed window is at its coordinates");
    plugin.m_settings.x = 5000;
    plugin.Open(text);
    frames(20, [&] { plugin.DrawUI(); }); ImGui::EndFrame();
    expect(plugin.m_window.high.x <= kWidth + 1.0f, "coordinates off the screen are brought back");
    // An item copied before its tables were there, then another: the second one's window has its place too.
    plugin.m_settings.x = 60;
    plugin.m_waitingText = text;
    plugin.m_open = false;
    plugin.Open(text);
    frames(20, [&] { plugin.DrawUI(); }); ImGui::EndFrame();
    expect(plugin.m_window.low.x == 60.0f, "a new item's window goes to its place after one that waited for the tables");
    plugin.m_settings.place = kCenter;
    plugin.m_settings.x = plugin.m_settings.y = 100;
    for (int i = 0; i < 100 && plugin.m_state.status != SearchStatus::Done; ++i) { frames(2, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(50); }
    if (!plugin.m_uniques.empty()) {   // without a search: only the name matters here
        plugin.m_settings.searchAtOnce = false;
        const auto open = [&](int cell) {
            plugin.m_copier->m_pressedAt = POINT{ 100 + cell * 50 + 20, 120 };
            plugin.Open(text);
            for (int i = 0; i < 100 && plugin.m_naming; ++i) { frames(2, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(10); }
            return plugin.m_options.uniqueName;
        };
        g_items = { Cell(0, "The Adorned", 82), Cell(1, "From Nothing", 82), Cell(2, "Megalomaniac", 80), Cell(3, "Headhunter", 82), Cell(4, "Megalomaniac", 82) };
        g_items[4].is_identified = 1;
        expect(open(1) == "From Nothing" && plugin.m_recognised, "an unidentified unique is recognised under the cursor");
        frames(4, [&] { plugin.DrawUI(); });
        Render(std::string(argv[3]) + "_recognised.bmp");
        ImGui::EndFrame();
        expect(open(0) == "The Adorned", "and its neighbour is another one");
        expect(open(2).empty() && !plugin.m_recognised, "another item level is another item");
        expect(open(3).empty(), "a unique of another base is refused");
        expect(open(4).empty(), "an identified one is not the item");
        expect(open(7).empty() && !plugin.m_naming, "nothing under the cursor leaves the choice to the player");
        g_items.clear();
        plugin.m_settings.searchAtOnce = true;
    }
    {
        const auto drawn = [&](bool show) {
            plugin.m_settings.showMinor = show;
            const bool search = std::exchange(plugin.m_settings.searchAtOnce, false);
            plugin.Open(text);
            frames(4, [&] { plugin.DrawUI(); }); ImGui::EndFrame();
            plugin.m_settings.searchAtOnce = search;
            return plugin.m_rows.size();
        };
        const size_t hidden = drawn(false), shown = drawn(true);
        const auto extra = std::count_if(plugin.m_filters.begin(), plugin.m_filters.end(), [](const Filter& f) { return f.minor && !f.enabled && !f.id.empty() && f.hasValue; });
        expect(shown == hidden + static_cast<size_t>(extra), "the option shows every hidden mod");
        std::printf("hidden mods: %zu lines without, %zu with\n", hidden, shown);
        frames(4, [&] { plugin.DrawUI(); });
        Render(std::string(argv[3]) + "_hidden.bmp");
        ImGui::EndFrame();
        plugin.m_settings.showMinor = false;
    }
    {
        const bool search = std::exchange(plugin.m_settings.searchAtOnce, false);
        const auto dragged = [&](bool locked) {   // by its title
            plugin.m_settings.locked = locked;
            plugin.Open(text);
            for (int i = 0; i < 100 && (i < 20 || plugin.m_naming || plugin.m_holding); ++i) { frames(1, [&] { plugin.DrawUI(); }); ImGui::EndFrame(); Sleep(10); }
            const ImVec2 from = plugin.m_window.low;
            const auto mouse = [&](float x, float y, int button, bool down) {
                io.AddMousePosEvent(from.x + x, from.y + y);
                if (button >= 0) io.AddMouseButtonEvent(button, down);
                for (int i = 0; i < 3; ++i) { io.DeltaTime = 1.0f / 60.0f; ImGui::NewFrame(); plugin.DrawUI(); ImGui::EndFrame(); }
            };
            mouse(20.0f, 14.0f, -1, false);
            mouse(20.0f, 14.0f, 0, true);
            mouse(-20.0f, 14.0f, -1, true);
            mouse(-20.0f, 14.0f, 0, false);
            return from.x - plugin.m_window.low.x;
        };
        expect(std::fabs(dragged(false) - 40.0f) < 1.0f, "the window can be dragged");
        expect(dragged(true) == 0.0f, "a locked window cannot");
        plugin.m_settings.locked = false;
        plugin.m_settings.searchAtOnce = search;
    }
    expect(plugin.m_open, "the window is open");
    g_automation = true;
    ImGui::NewFrame(); plugin.DrawUI(); ImGui::EndFrame();
    expect(!plugin.m_open, "it closes when the program takes the mouse");
    g_automation = false;
    plugin.Open("\xE7\x89\xA9\r\n--------\r\nx");
    expect(plugin.m_problem == std::string("problem_not_understood"), "an item in an unknown language says so");
    plugin.Open(text);
    if (!failed) std::puts("clicks: all passed");

    frames(4, [&] {
        ImGui::SetNextWindowPos(ImVec2(20, 20));
        ImGui::SetNextWindowSize(ImVec2(700, 0));
        ImGui::Begin("Settings");
        plugin.DrawSettings();
        ImGui::End();
    });
    Render(std::string(argv[3]) + "_settings.bmp");
    plugin.OnDisable();
    ImGui::DestroyContext();
    return failed ? 1 : 0;
}
