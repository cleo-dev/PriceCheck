// Price Check: a hotkey (Alt+E) prices the item under the cursor, in a window over the game.
//
// ItemCopier copies the item's text, TradeService parses the data and searches the trade site on
// its own thread, and this file draws. Nothing here waits.

#include "../../../sdk/plugin_sdk/PluginSDK.h"
#include "lang_en.generated.h"
#include "../../../sdk/imgui/imgui.h"
#include "../../../sdk/imgui/IconsFontAwesome6.h"
#include "../../../sdk/plugin_sdk/PluginUi.h"

#include "../lib/nlohmann/json.hpp"

#include "GameData.h"
#include "ItemCopier.h"
#include "ItemParser.h"
#include "TradeQuery.h"
#include "TradeService.h"
#include "Widgets.h"

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")

namespace I18n = PluginSDK::I18n;
using nlohmann::json;

namespace {

constexpr const char* kStatusIds[] = { "securable", "available", "online", "any" };
constexpr const char* kStatusKeys[] = { I18n::Key("status_securable"), I18n::Key("status_available"),
                                        I18n::Key("status_online"), I18n::Key("status_any") };

constexpr const char* kCurrencyIds[] = { "", "exalted_divine", "exalted", "divine", "chaos" };
constexpr const char* kCurrencyKeys[] = { I18n::Key("currency_any"), I18n::Key("currency_exalted_divine"),
                                          I18n::Key("currency_exalted"), I18n::Key("currency_divine"), I18n::Key("currency_chaos") };
constexpr const char* kTimeIds[] = { "", "1hour", "12hours", "1day", "3days", "1week", "2weeks", "1month" };
constexpr const char* kTimeKeys[] = { I18n::Key("time_any"), I18n::Key("time_1hour"), I18n::Key("time_12hours"),
                                      I18n::Key("time_1day"), I18n::Key("time_3days"), I18n::Key("time_1week"),
                                      I18n::Key("time_2weeks"), I18n::Key("time_1month") };

std::string Num(const char* format, double value) {
    char buffer[64];
    std::snprintf(buffer, sizeof(buffer), format, value);
    return buffer;
}

// 12 -> "12", 1.5 -> "1.5", 0.25 -> "0.25"
std::string Short(double value) {
    std::string text = Num(std::fabs(value) >= 100.0 ? "%.0f" : std::fabs(value) >= 10.0 ? "%.1f" : "%.2f", value);
    if (text.find('.') != std::string::npos) {
        while (text.back() == '0') text.pop_back();
        if (text.back() == '.') text.pop_back();
    }
    return text;
}

void Show(const std::string& text) { ImGui::TextUnformatted(text.c_str()); }

ImVec4 RarityColor(Rarity rarity) {
    switch (rarity) {
    case Rarity::Magic:    return ImVec4(0.53f, 0.53f, 1.00f, 1.0f);
    case Rarity::Rare:     return ImVec4(1.00f, 1.00f, 0.47f, 1.0f);
    case Rarity::Unique:   return ImVec4(0.82f, 0.47f, 0.24f, 1.0f);
    case Rarity::Currency: return ImVec4(0.78f, 0.71f, 0.53f, 1.0f);
    case Rarity::Gem:      return ImVec4(0.25f, 0.76f, 0.70f, 1.0f);
    default:               return ImVec4(0.88f, 0.88f, 0.88f, 1.0f);
    }
}

const char* RarityText(Rarity rarity) {
    switch (rarity) {
    case Rarity::Normal: return I18n::Tr("rarity_normal");
    case Rarity::Magic:  return I18n::Tr("rarity_magic");
    case Rarity::Rare:   return I18n::Tr("rarity_rare");
    case Rarity::Unique: return I18n::Tr("rarity_unique");
    default:             return "";
    }
}

// "2026-12-20T16:17:31Z" -> "2 h"
std::string Age(const std::string& indexed) {
    std::tm t{};
    if (std::sscanf(indexed.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min,
                    &t.tm_sec) != 6)
        return {};
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    const double minutes = (std::max)(0.0, std::difftime(std::time(nullptr), _mkgmtime(&t)) / 60.0);
    if (minutes < 60.0) return I18n::TrF("age_minutes", { { "count", Num("%.0f", minutes) } });
    if (minutes < 60.0 * 24.0) return I18n::TrF("age_hours", { { "count", Num("%.0f", minutes / 60.0) } });
    return I18n::TrF("age_days", { { "count", Num("%.0f", minutes / 60.0 / 24.0) } });
}

const char* TypeText(const std::string& type) {
    if (type == "implicit") return I18n::Tr("type_implicit");
    if (type == "enchant") return I18n::Tr("type_enchant");
    if (type == "rune") return I18n::Tr("type_rune");
    if (type == "fractured") return I18n::Tr("type_fractured");
    if (type == "desecrated") return I18n::Tr("type_desecrated");
    if (type == "crafted") return I18n::Tr("type_crafted");
    if (type == "skill") return I18n::Tr("type_skill");
    return "";
}

const char* PropertyText(const std::string& key) {
    static constexpr const char* kKeys[] = {
        I18n::Key("prop_dps"), I18n::Key("prop_pdps"), I18n::Key("prop_edps"), I18n::Key("prop_crit"),
        I18n::Key("prop_aps"), I18n::Key("prop_armour"), I18n::Key("prop_evasion"), I18n::Key("prop_energy_shield"),
        I18n::Key("prop_ward"), I18n::Key("prop_block"), I18n::Key("prop_spirit"), I18n::Key("prop_sockets"),
        I18n::Key("prop_gem_level"), I18n::Key("prop_quality"), I18n::Key("prop_item_level") };
    for (const char* k : kKeys)
        if (key == k) return I18n::Tr(k);
    return "";
}

struct Settings {
    int  key = 'E';
    bool alt = true, ctrl = false, shift = false;
    std::string league;                // empty: the current softcore league
    int  status = 0;                   // index of kStatusIds
    int  currency = 0;                 // index of kCurrencyIds
    int  percentBelow = 10;
    bool searchAtOnce = true;
    float opacity = 0.95f;

    unsigned Modifiers() const { return (alt ? MOD_ALT : 0u) | (ctrl ? MOD_CONTROL : 0u) | (shift ? MOD_SHIFT : 0u); }
};

}  // namespace

class PriceCheckPlugin : public PluginSDK::Plugin {
public:
    ~PriceCheckPlugin() override { Stop(); }

    const char* GetName() const override { return "Price Check"; }
    bool WantsOverlay() const override { return true; }

    void OnEnable(bool) override {
        BindImGui();
        LoadSettings();
        m_service = std::make_unique<TradeService>(DirectoryPath() / "data");
        m_copier = std::make_unique<ItemCopier>();
        ApplyHotkey();
    }

    void OnDisable() override {
        SaveSettings();
        Stop();
    }

    void DrawUI() override {
        if (!m_service || !m_copier) return;
        BindImGui();
        m_copier->SetGameWindow(ctx()->Game.GetGameWindow());
        m_copier->SetPaused(ctx()->Game.IsHostAutomationActive() || PluginUi::IsCapturingHotkey());

        if (const auto copied = m_copier->TakeCopy()) Open(*copied);
        if (m_copier->TakeClose() || (m_open && ClickedOutside())) m_open = false;
        if (m_open) DrawWindow();
        m_copier->SetCloseKey(m_open);
        ctx()->Overlay.SetWantsOverlayInput(m_open);
    }

    void DrawSettings() override {
        using namespace PluginUi;
        BindImGui();
        bool changed = false;

        BeginCard("##hotkey");
        Heading(ICON_FA_KEYBOARD, I18n::Tr("settings_hotkey"), I18n::Tr("settings_hotkey_help"));
        bool hotkeyChanged = Check("Alt", "alt", &m_settings.alt);
        ImGui::SameLine();
        hotkeyChanged |= Check("Ctrl", "ctrl", &m_settings.ctrl);
        ImGui::SameLine();
        hotkeyChanged |= Check("Shift", "shift", &m_settings.shift);
        ImGui::SameLine();
        int key = m_settings.key;
        if (HotkeyCapture("##key", &key, I18n::Tr("settings_key_tip")) && (key == 0 || key > VK_XBUTTON2)) {
            m_settings.key = key;   // a mouse button cannot be a system hotkey
            hotkeyChanged = true;
        }
        if (m_copier && m_copier->HotkeyTaken()) Hint(I18n::Tr("settings_hotkey_taken"));
        if (hotkeyChanged) ApplyHotkey();
        EndCard();

        ImGui::Spacing();
        BeginCard("##search");
        Heading(ICON_FA_MAGNIFYING_GLASS, I18n::Tr("settings_search"));
        {
            const char* league = I18n::Tr("settings_league");
            const char* status = I18n::Tr("settings_status");
            const char* currency = I18n::Tr("settings_currency");
            const char* margin = I18n::Tr("settings_margin");
            const char* opacity = I18n::Tr("settings_opacity");
            const LabelColumn col({ league, status, currency, margin, opacity });
            col.Row(league);
            changed |= LeagueCombo();
            Tip(I18n::Tr("settings_league_tip"));
            col.Row(status);
            changed |= KeyCombo("##status", m_settings.status, kStatusKeys);
            col.Row(currency);
            changed |= KeyCombo("##currency", m_settings.currency, kCurrencyKeys);
            changed |= SliderIntRow(col, margin, "##margin", &m_settings.percentBelow, 0, 50, "%d%%",
                                    I18n::Tr("settings_margin_tip"));
            changed |= SliderFloatRow(col, opacity, "##opacity", &m_settings.opacity, 0.5f, 1.0f, "%.2f");
        }
        changed |= Check(I18n::Tr("settings_search_at_once"), "searchAtOnce", &m_settings.searchAtOnce,
                         I18n::Tr("settings_search_at_once_tip"));
        EndCard();

        if (m_service && !m_service->DataError().empty()) {
            ImGui::Spacing();
            Hint(I18n::TrF("error_data", { { "detail", m_service->DataError() } }).c_str());
        }
        if (changed || hotkeyChanged) SaveSettings();
    }

    void SaveSettings() override {
        if (!m_settingsLoaded) return;
        std::error_code error;
        const std::filesystem::path folder = DirectoryPath() / "config";
        std::filesystem::create_directories(folder, error);
        std::ofstream file(folder / "settings.json", std::ios::binary | std::ios::trunc);
        file << json{ { "key", m_settings.key }, { "alt", m_settings.alt }, { "ctrl", m_settings.ctrl },
                      { "shift", m_settings.shift }, { "league", m_settings.league },
                      { "status", kStatusIds[m_settings.status] },
                      { "currency", kCurrencyIds[m_settings.currency] }, { "percentBelow", m_settings.percentBelow },
                      { "searchAtOnce", m_settings.searchAtOnce }, { "opacity", m_settings.opacity } }.dump(2);
    }

private:
    void BindImGui() const {
        if (ctx()->ImGuiContext) ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
    }

    void Stop() {
        m_copier.reset();
        m_service.reset();
        m_open = false;
    }

    void ApplyHotkey() { if (m_copier) m_copier->SetHotkey(m_settings.key, m_settings.Modifiers()); }

    void LoadSettings() {
        m_settings = Settings();
        m_settingsLoaded = true;
        std::ifstream file(DirectoryPath() / "config" / "settings.json", std::ios::binary);
        if (!file) return;
        try {
            const json j = json::parse(file);
            Settings s;
            s.key = j.value("key", s.key);
            s.alt = j.value("alt", s.alt);
            s.ctrl = j.value("ctrl", s.ctrl);
            s.shift = j.value("shift", s.shift);
            s.league = j.value("league", s.league);
            s.percentBelow = std::clamp(j.value("percentBelow", s.percentBelow), 0, 50);
            s.searchAtOnce = j.value("searchAtOnce", s.searchAtOnce);
            s.opacity = std::clamp(j.value("opacity", s.opacity), 0.5f, 1.0f);
            const std::string status = j.value("status", std::string(kStatusIds[0]));
            for (int i = 0; i < IM_ARRAYSIZE(kStatusIds); ++i)
                if (status == kStatusIds[i]) s.status = i;
            const std::string currency = j.value("currency", std::string());
            for (int i = 0; i < IM_ARRAYSIZE(kCurrencyIds); ++i)
                if (currency == kCurrencyIds[i]) s.currency = i;
            m_settings = s;
        } catch (const json::exception& e) {
            ctx()->Log.Warn((std::string("PriceCheck: settings.json ignored: ") + e.what()).c_str());
        }
    }

    bool LeagueCombo() {
        const std::vector<std::string> leagues = m_service ? m_service->Leagues() : std::vector<std::string>();
        const std::string current = leagues.empty() ? std::string(I18n::Tr("league_current"))
                                                    : I18n::TrF("league_current_named", { { "league", leagues.front() } });
        bool changed = false;
        if (ImGui::BeginCombo("##league", m_settings.league.empty() ? current.c_str() : m_settings.league.c_str())) {
            if (ImGui::Selectable(current.c_str(), m_settings.league.empty())) { m_settings.league.clear(); changed = true; }
            for (const std::string& league : leagues) {
                ImGui::PushID(league.c_str());
                if (ImGui::Selectable(league.c_str(), m_settings.league == league)) { m_settings.league = league; changed = true; }
                ImGui::PopID();
            }
            ImGui::EndCombo();
        }
        return changed;
    }

    template <int N>
    static bool KeyCombo(const char* id, int& index, const char* const (&keys)[N]) {
        const char* names[N];
        for (int i = 0; i < N; ++i) names[i] = I18n::Tr(keys[i]);
        return PluginUi::Combo(id, index, names, N);
    }

    // ---- The checked item --------------------------------------------------------------------

    void Open(const std::string& text) {
        m_service->Reset();
        m_problem = nullptr;
        m_filters.clear();
        m_item = Item();
        m_hostPriceRead = false;
        m_hostPrice = {};
        m_codeChaos.clear();
        m_place = true;
        m_open = true;

        const GameData* data = m_service->Data();
        if (text.empty()) { m_problem = I18n::Key("problem_no_item"); return; }
        if (!data) { m_problem = I18n::Key("problem_no_data"); return; }
        if (!ParseItem(text, *data, m_item)) { m_problem = I18n::Key("problem_not_understood"); return; }

        m_filters = BuildFilters(m_item);
        m_options = SearchOptions();
        m_profile = DefaultProfile(m_item);
        ApplyProfile(m_item, m_profile, m_settings.percentBelow, m_filters, m_options);
        m_status = m_settings.status;
        m_currency = m_settings.currency;
        m_time = 0;
        m_changed = false;
        m_showMinor = false;
        // What the host prices by name needs no search.
        if (m_settings.searchAtOnce && !HasListedPrice()) Search();
    }

    bool HasListedPrice() const {
        return m_item.rarity == Rarity::Currency || !m_item.tradeTag.empty();
    }

    std::string Query() const {
        SearchOptions options = m_options;
        options.status = kStatusIds[m_status];
        options.currency = kCurrencyIds[m_currency];
        options.listedWithin = kTimeIds[m_time];
        return BuildQuery(m_item, m_filters, options);
    }

    void Search() {
        m_changed = false;
        m_service->Search(m_settings.league, Query());
    }

    void OpenInBrowser(const SearchState& state) const {
        std::string league = !state.league.empty() ? state.league : m_settings.league;
        if (league.empty()) {
            const auto leagues = m_service->Leagues();
            league = leagues.empty() ? "Standard" : leagues.front();
        }
        std::string url = "https://www.pathofexile.com/trade2/search/poe2/" + UrlEncode(league);
        url += state.queryId.empty() || m_changed ? "?q=" + UrlEncode(Query())
                                     : "/" + UrlEncode(state.queryId);
        ShellExecuteW(nullptr, L"open", std::wstring(url.begin(), url.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    // The chaos value of one unit of a trade currency code; 0 when the host has no price for it.
    double ChaosValue(const std::string& code) {
        if (const auto it = m_codeChaos.find(code); it != m_codeChaos.end()) return it->second;
        const PluginSDK::PriceRates rates = ctx()->Prices.GetRates();
        double chaos = 0.0;
        if (code == "chaos") chaos = 1.0;
        else if (code == "divine") chaos = rates.divineInChaos;
        else if (code == "exalted") chaos = rates.exaltedInChaos;
        else if (const GameData* data = m_service->Data())
            if (const ItemInfo* info = data->FindByTradeTag(code))
                if (const auto price = ctx()->Prices.LookupPrice(info->name); price.found) chaos = price.chaos;
        return m_codeChaos[code] = chaos;
    }

    // "3.2 div" from one divine up, "45 ex" below; "" without rates.
    std::string PriceText(double chaos) const {
        const PluginSDK::PriceRates rates = ctx()->Prices.GetRates();
        if (rates.divineInChaos > 0.0f && chaos >= rates.divineInChaos) return Short(chaos / rates.divineInChaos) + " div";
        if (rates.exaltedInChaos > 0.0f) return Short(chaos / rates.exaltedInChaos) + " ex";
        return {};
    }

    // ---- The window --------------------------------------------------------------------------

    struct Area {
        ImVec2 low, high;
        bool Has(ImVec2 p) const { return p.x >= low.x && p.y >= low.y && p.x < high.x && p.y < high.y; }
    };

    static Area WindowArea() {
        const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        return { pos, ImVec2(pos.x + size.x, pos.y + size.y) };
    }

    bool ClickedOutside() {
        const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        const bool clicked = down && !m_mouseWasDown;
        m_mouseWasDown = down;
        if (!clicked || m_place || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return false;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        return !m_window.Has(mouse) && !m_bounds.Has(mouse);
    }

    void DrawWindow() {
        const Widgets::Theme theme(m_settings.opacity);
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float em = ImGui::GetFontSize();
        const float width = (std::min)(em * 27.0f, screen.x);
        if (m_place) {
            // Beside the cursor, on the side with more room, so the item stays visible.
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float all = width + em * kBoundsWidth;
            const float x = mouse.x > screen.x * 0.5f ? mouse.x - all - em * 3.0f : mouse.x + em * 3.0f;
            ImGui::SetNextWindowPos(ImVec2(std::clamp(x, 0.0f, (std::max)(0.0f, screen.x - all)),
                                           std::clamp(mouse.y - em * 8.0f, 0.0f, screen.y * 0.5f)));
            m_place = false;
        }
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, screen.y * 0.98f));
        const SearchState state = m_service->State();
        m_rows.clear();
        ImGui::Begin("###priceCheck", nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings);
        DrawTitle(state);
        if (m_problem) {
            ImGui::PushTextWrapPos(0.0f);
            Show(I18n::Tr(m_problem));
            if (!m_service->DataError().empty()) Show(I18n::TrF("error_data", { { "detail", m_service->DataError() } }));
            ImGui::PopTextWrapPos();
        } else {
            DrawItem();
            DrawValue(state);
            DrawResults(state);
        }
        // Results make the window taller: keep it on the screen.
        m_window = WindowArea();
        const float height = m_window.high.y - m_window.low.y;
        if (m_window.low.y > 0.0f && m_window.high.y > screen.y)
            ImGui::SetWindowPos(ImVec2(m_window.low.x, (std::max)(0.0f, screen.y - height)));
        ImGui::End();
        DrawBounds();
    }

    void DrawTitle(const SearchState& state) {
        std::string league = !state.league.empty() ? state.league : m_settings.league;
        if (league.empty())
            if (const auto leagues = m_service->Leagues(); !leagues.empty()) league = leagues.front();
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        Widgets::Centered(std::string(I18n::Tr("window_title")) + (league.empty() ? "" : " (" + league + ")"), Widgets::kDim);
        const ImVec2 next = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(pos.x + width - ImGui::GetFontSize(), pos.y));
        if (Widgets::CloseButton()) m_open = false;
        ImGui::SetCursorScreenPos(next);
    }

    // The item as the game shows it. A click on a line takes it into the search or out of it.
    void DrawItem() {
        using namespace Widgets;
        BeginCard("##item");
        const float em = ImGui::GetFontSize();
        const float left = ImGui::GetCursorScreenPos().x, width = ImGui::GetContentRegionAvail().x;
        const float center = left + width * 0.5f, inner = width - em * 7.4f;

        const bool anyBase = CanSearchCategory(m_item);
        const std::string base = m_item.base != m_item.name ? m_item.base : std::string();
        if (Plate(m_item.name, base, ImGui::GetColorU32(RarityColor(m_item.rarity)), m_options.useBase, anyBase)) {
            m_options.useBase = !m_options.useBase;
            m_changed = true;
        }
        if (anyBase) PluginUi::Tip(I18n::Tr("only_base_tip"));
        if (!m_item.known) Centered(I18n::Tr("item_unknown"), kWarn, 0.9f);

        if (m_item.rarity >= Rarity::Normal && m_item.rarity <= Rarity::Unique) {
            const bool choice = m_item.rarity == Rarity::Magic || m_item.rarity == Rarity::Rare;
            if (Line("##rarity", { { std::string(I18n::Tr("item_rarity")) + ": ", kDim },
                                   { RarityText(m_item.rarity), ImGui::GetColorU32(RarityColor(m_item.rarity)) } },
                     center, width, !choice || m_options.exactRarity, choice)) {
                m_options.exactRarity = !m_options.exactRarity;
                m_changed = true;
            }
            if (choice) PluginUi::Tip(I18n::Tr("item_rarity_tip"));
        }
        if (m_item.stack > 1) Centered(I18n::TrF("item_stack", { { "count", Num("%.0f", m_item.stack) } }), kDim);

        int minor = 0;
        int group = 0;   // 0 properties, 1 what the base brings, 2 the modifiers
        for (size_t i = 0; i < m_filters.size(); ++i) {
            Filter& f = m_filters[i];
            if (f.minor) ++minor;
            if (f.minor && !m_showMinor && !f.enabled) continue;
            const bool property = f.kind == Filter::Kind::Property;
            const int now = property ? 0 : f.type == "implicit" || f.type == "enchant" || f.type == "rune" || f.type == "skill" ? 1 : 2;
            if (now != group) { Rule(); group = now; }
            ImGui::PushID(static_cast<int>(i));
            const float top = ImGui::GetCursorScreenPos().y;
            const std::vector<Span> spans = property
                ? std::vector<Span>{ { std::string(PropertyText(f.text)) + ": ", kDim }, { Short(f.value), kText } }
                : std::vector<Span>{ { f.text, f.id.empty() ? kFaint : f.type == "enchant" || f.type == "rune" ? kRune : kMod } };
            if (Line("##line", spans, center, property ? width : inner, f.enabled, !f.id.empty())) Toggle(f, !f.enabled);
            if (f.id.empty()) PluginUi::Tip(I18n::Tr("stat_not_searchable"));
            else if (f.roll >= 0) PluginUi::Tip(I18n::TrF("stat_roll", { { "percent", std::to_string(f.roll) + "%" } }).c_str());
            const float bottom = ImGui::GetItemRectMax().y;
            if (!property) DrawNotes(f, left, width, top);
            if (!f.id.empty()) m_rows.push_back({ i, top, bottom });
            ImGui::PopID();
        }
        if (minor > 0) {
            const std::string text = m_showMinor ? std::string(I18n::Tr("hide_minor"))
                                                 : I18n::TrF("show_minor", { { "count", std::to_string(minor) } });
            if (Line("##minor", { { text, kDim } }, center, width, false, true)) m_showMinor = !m_showMinor;
        }

        if (m_item.rarity != Rarity::Currency) {
            Rule();
            if (m_item.corrupted) Centered(I18n::Tr("item_corrupted"), kBad);
            else if (Line("##corrupted", { { I18n::Tr("item_not_corrupted"), kMod } }, center, width, m_options.excludeCorrupted, true)) {
                m_options.excludeCorrupted = !m_options.excludeCorrupted;
                m_changed = true;
            }
            if (!m_item.corrupted) PluginUi::Tip(I18n::Tr("item_not_corrupted_tip"));
            if (m_item.mirrored) Centered(I18n::Tr("item_mirrored"), kDim);
        }
        DrawNeeded(center);
        DrawProfiles();
        EndCard();
    }

    // Tier (or roll) at the left edge, what kind of modifier it is at the right edge.
    static void DrawNotes(const Filter& f, float left, float width, float top) {
        using namespace Widgets;
        constexpr float kSmall = 0.85f;
        const float y = top + ImGui::GetFontSize() * (1.0f - kSmall) * 0.6f;
        if (f.affix || f.tier > 0)
            Draw(ImVec2(left, y), f.affix == 'P' ? kPrefix : f.affix == 'S' ? kSuffix : kDim,
                 std::string(1, f.affix ? f.affix : 'T') + (f.tier > 0 ? std::to_string(f.tier) : ""), kSmall);
        else if (f.roll >= 0)
            Draw(ImVec2(left, y), kRoll, std::to_string(f.roll) + "%", kSmall);
        const std::string_view type = TypeText(f.type);
        if (!type.empty()) Draw(ImVec2(left + width - Measure(type, kSmall).x, y), kFaint, type, kSmall);
    }

    // "- at least 3 of 5 mods +"
    void DrawNeeded(float center) {
        const int enabled = EnabledStats(m_filters);
        if (enabled < 2) return;
        m_options.statsNeeded = std::clamp(m_options.statsNeeded, 1, enabled);
        const std::string text = I18n::TrF("stats_needed", { { "needed", std::to_string(m_options.statsNeeded) },
                                                             { "total", std::to_string(enabled) } });
        const float em = ImGui::GetFontSize(), size = em * 1.3f, width = Widgets::Measure(text).x;
        const float top = ImGui::GetCursorScreenPos().y + 2.0f;
        const auto step = [&](const char* label, float x, int by) {
            const int next = m_options.statsNeeded + by;
            ImGui::SetCursorScreenPos(ImVec2(x, top));
            ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(0.0f, 0.0f));
            ImGui::BeginDisabled(next < 1 || next > enabled);
            if (ImGui::Button(label, ImVec2(size, size))) { m_options.statsNeeded = next; m_changed = true; }
            ImGui::EndDisabled();
            ImGui::PopStyleVar();
        };
        step("-", center - width * 0.5f - size - em * 0.6f, -1);
        Widgets::Draw(ImVec2(center - width * 0.5f, top + (size - em) * 0.5f), Widgets::kText, text);
        step("+", center + width * 0.5f + em * 0.6f, 1);
        PluginUi::Tip(I18n::Tr("stats_needed_tip"));
    }

    void DrawProfiles() {
        static constexpr struct { Profile profile; const char* label; const char* tip; } kProfiles[] = {
            { Profile::Base, I18n::Key("profile_base"), I18n::Key("profile_base_tip") },
            { Profile::Quick, I18n::Key("profile_quick"), I18n::Key("profile_quick_tip") },
            { Profile::Exact, I18n::Key("profile_exact"), I18n::Key("profile_exact_tip") },
            { Profile::Broad, I18n::Key("profile_broad"), I18n::Key("profile_broad_tip") },
        };
        std::vector<std::pair<size_t, std::string>> shown;
        float total = 0.0f;
        const float gap = ImGui::GetFontSize() * 0.9f;
        for (size_t i = 0; i < std::size(kProfiles); ++i) {
            if (!HasProfile(m_item, kProfiles[i].profile)) continue;
            const int percent = ProfilePercent(m_item, kProfiles[i].profile, m_settings.percentBelow);
            shown.emplace_back(i, std::string(I18n::Tr(kProfiles[i].label)) + (percent ? " (-" + std::to_string(percent) + "%)" : ""));
            total += Widgets::RadioWidth(shown.back().second.c_str()) + (shown.size() > 1 ? gap : 0.0f);
        }
        if (shown.size() < 2) return;
        ImGui::Dummy(ImVec2(0.0f, 1.0f));
        const float start = ImGui::GetCursorPosX(), width = ImGui::GetContentRegionAvail().x;
        const size_t perLine = total <= width ? shown.size() : 2;
        for (size_t i = 0; i < shown.size(); ++i) {
            const auto& entry = kProfiles[shown[i].first];
            if (perLine == shown.size()) {
                if (i) ImGui::SameLine(0.0f, gap);
                else ImGui::SetCursorPosX(start + (width - total) * 0.5f);
            } else {
                if (i % perLine) ImGui::SameLine();
                ImGui::SetCursorPosX(start + width * (i % perLine ? 0.54f : 0.08f));
            }
            ImGui::PushID(static_cast<int>(i));
            if (Widgets::Radio("##profile", shown[i].second.c_str(), m_profile == entry.profile)) {
                m_profile = entry.profile;
                ApplyProfile(m_item, m_profile, m_settings.percentBelow, m_filters, m_options);
                m_changed = true;
                if (m_settings.searchAtOnce) Search();
            }
            PluginUi::Tip(I18n::Tr(entry.tip));
            ImGui::PopID();
        }
    }

    void Toggle(Filter& f, bool on) {
        f.enabled = on;
        m_changed = true;
        if (f.kind != Filter::Kind::Stat) return;
        const bool all = m_profile == Profile::Exact || m_item.rarity == Rarity::Unique;
        m_options.statsNeeded = all ? EnabledStats(m_filters) : DefaultStatsNeeded(m_filters);
    }

    // The least and the most searched for, beside the item's lines.
    void DrawBounds() {
        m_bounds = {};
        std::erase_if(m_rows, [&](const Row& r) {
            return !m_filters[r.filter].hasValue || r.top < m_window.low.y || r.bottom > m_window.high.y;
        });
        if (!m_open || m_problem || m_rows.empty()) return;
        const float em = ImGui::GetFontSize(), width = em * kBoundsWidth, pad = em * 0.4f;
        const float x = m_window.high.x + width <= ImGui::GetIO().DisplaySize.x ? m_window.high.x + 2.0f : m_window.low.x - width - 2.0f;
        const float top = m_rows.front().top - pad;
        ImGui::SetNextWindowPos(ImVec2(x, top));
        ImGui::SetNextWindowSize(ImVec2(width, m_rows.back().bottom + pad - top));
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(4.0f, 0.0f));
        ImGui::Begin("###priceCheckBounds", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar |
                         ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing);
        m_bounds = WindowArea();
        const float box = (width - pad * 3.0f) * 0.5f;
        for (const Row& r : m_rows) {
            Filter& f = m_filters[r.filter];
            ImGui::PushID(static_cast<int>(r.filter));
            const float y = r.top + (r.bottom - r.top - em) * 0.5f;
            ImGui::SetCursorScreenPos(ImVec2(x + pad, y));
            bool changed = Bound("##min", f.minimum, I18n::Tr("limit_min"), f, box);
            ImGui::SetCursorScreenPos(ImVec2(x + pad * 2.0f + box, y));
            changed |= Bound("##max", f.maximum, I18n::Tr("limit_max"), f, box);
            if (changed && !f.enabled) Toggle(f, true);
            m_changed |= changed;
            ImGui::PopID();
        }
        ImGui::End();
        ImGui::PopStyleVar();
    }

    // Dragged, not typed: typed keys would also reach the game. An empty box starts at the item's value.
    static bool Bound(const char* id, std::optional<double>& bound, const char* empty, const Filter& f, float width) {
        float value = static_cast<float>(bound.value_or(f.value));
        const float speed = (std::max)(f.decimals ? 0.01f : 0.2f, static_cast<float>(std::fabs(f.value)) * 0.005f);
        ImGui::SetNextItemWidth(width);
        ImGui::PushStyleColor(ImGuiCol_Text, !bound ? Widgets::kFaint : f.enabled ? Widgets::kText : Widgets::kDim);
        bool changed = ImGui::DragFloat(id, &value, speed, 0.0f, 0.0f, !bound ? empty : f.decimals ? "%.2f" : "%.0f", ImGuiSliderFlags_NoInput);
        ImGui::PopStyleColor();
        if (changed) bound = f.decimals ? std::round(value * 100.0f) / 100.0 : std::round(value);
        if (bound && ImGui::IsItemClicked(ImGuiMouseButton_Right)) { bound.reset(); changed = true; }
        PluginUi::Tip(I18n::Tr("limit_tip"));
        return changed;
    }

    // ---- Prices ------------------------------------------------------------------------------

    // The price known by name, and the median of the cheapest listings: a single bait price does
    // not move that one.
    void DrawValue(const SearchState& state) {
        using namespace Widgets;
        const bool named = HasListedPrice() || m_item.rarity == Rarity::Unique || m_item.rarity == Rarity::Gem;
        if (named && !m_hostPriceRead && ctx()->Prices.GetStatus().loaded) {
            m_hostPriceRead = true;
            m_hostPrice = ctx()->Prices.LookupPrice(m_item.rarity == Rarity::Unique && m_item.identified ? m_item.name : m_item.base);
        }
        std::vector<double> prices;
        if (state.status == SearchStatus::Done)
            for (const Listing& l : state.listings)
                if (const double unit = ChaosValue(l.currency); unit > 0.0) prices.push_back(l.amount * unit);
        std::sort(prices.begin(), prices.end());
        const bool estimated = !prices.empty() && !PriceText(prices.front()).empty();
        if (!named && !estimated) return;

        BeginCard("##value");
        if (named) {
            if (!m_hostPriceRead) Centered(I18n::Tr("host_price_loading"), kDim);
            else if (!m_hostPrice.found) Centered(I18n::Tr("host_price_none"), kDim);
            else {
                Centered(PriceText(static_cast<double>(m_hostPrice.chaos) * m_item.stack), kText, 1.45f);
                Centered(m_item.stack > 1 ? I18n::TrF("host_price_stack", { { "count", Num("%.0f", m_item.stack) },
                                                                             { "price", PriceText(m_hostPrice.chaos) } })
                                          : std::string("poe2scout"), kDim, 0.9f);
            }
        }
        if (estimated) {
            if (named) Rule();
            const size_t half = prices.size() / 2;
            const double median = prices.size() % 2 ? prices[half] : (prices[half - 1] + prices[half]) / 2.0;
            Centered(I18n::Tr("estimate"), kDim, 0.9f);
            Centered("~ " + PriceText(median), kText, 1.45f);
            Centered(I18n::TrF("estimate_source", { { "count", Num("%.0f", static_cast<double>(prices.size())) },
                                                    { "low", PriceText(prices.front()) }, { "high", PriceText(prices.back()) } }), kDim, 0.9f);
        }
        EndCard();
    }

    void DrawResults(const SearchState& state) {
        const float em = ImGui::GetFontSize();
        const auto left = std::chrono::ceil<std::chrono::seconds>(state.retryAt - std::chrono::steady_clock::now()).count();
        const bool searching = state.status == SearchStatus::Searching;

        // "10/4764   Results from pathofexile.com/trade2   [Search]"
        const float width = ImGui::GetContentRegionAvail().x, start = ImGui::GetCursorPosX();
        const char* button = I18n::Tr("search");
        const float buttonWidth = Widgets::Measure(button).x + em * 1.4f;
        ImGui::AlignTextToFramePadding();
        // The site stops counting at 10000.
        const std::string count = state.status != SearchStatus::Done ? std::string("-") :
            std::to_string(state.listings.size()) + "/" + std::to_string(state.total) + (state.total >= 10000 ? "+" : "");
        ImGui::TextDisabled("%s", searching ? "..." : count.c_str());
        const char* link = I18n::Tr("open_in_browser");
        const ImVec2 linkSize = Widgets::Measure(link);
        ImGui::SameLine();
        ImGui::SetCursorPosX((std::max)(ImGui::GetCursorPosX(), start + (width - linkSize.x) * 0.5f));
        const ImVec2 at = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##link", ImVec2(linkSize.x, ImGui::GetFrameHeight()))) OpenInBrowser(state);
        const ImU32 linkColor = ImGui::IsItemHovered() ? Widgets::kText : Widgets::kDim;
        const float textY = at.y + ImGui::GetStyle().FramePadding.y;
        Widgets::Draw(ImVec2(at.x, textY), linkColor, link);
        ImGui::GetWindowDrawList()->AddLine(ImVec2(at.x, textY + em), ImVec2(at.x + linkSize.x, textY + em), linkColor);
        ImGui::SameLine();
        ImGui::SetCursorPosX(start + width - buttonWidth);
        const bool wanted = m_changed || state.status == SearchStatus::Idle;   // the results are not of this search
        ImGui::BeginDisabled(searching || left > 0);
        if (wanted) ImGui::PushStyleColor(ImGuiCol_Button, IM_COL32(104, 82, 42, 255));
        if (ImGui::Button(I18n::TrId("search"), ImVec2(buttonWidth, 0.0f))) Search();
        if (wanted) ImGui::PopStyleColor();
        ImGui::EndDisabled();

        const float combo = (width - ImGui::GetStyle().ItemSpacing.x * 2.0f) / 3.0f;
        ImGui::SetNextItemWidth(combo);
        bool changed = KeyCombo("##currency", m_currency, kCurrencyKeys);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(combo);
        changed |= KeyCombo("##status", m_status, kStatusKeys);
        ImGui::SameLine();
        ImGui::SetNextItemWidth(combo);
        changed |= KeyCombo("##time", m_time, kTimeKeys);
        if (changed) {
            m_changed = true;
            if (state.status != SearchStatus::Idle && left <= 0) Search();
        }

        if (state.status == SearchStatus::Failed) DrawError(state, left);
        if (state.status != SearchStatus::Done) return;
        if (state.listings.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            Show(I18n::Tr("no_results"));
            ImGui::PopTextWrapPos();
            return;
        }
        DrawListings(state);
    }

    static void DrawError(const SearchState& state, long long left) {
        const char* text = "";
        switch (state.error) {
        case SearchError::Network:     text = I18n::Tr("error_network"); break;
        case SearchError::RateLimited: text = I18n::Tr("error_rate_limited"); break;
        case SearchError::Blocked:     text = I18n::Tr("error_blocked"); break;
        case SearchError::Login:       text = I18n::Tr("error_login"); break;
        case SearchError::Rejected:    text = I18n::Tr("error_rejected"); break;
        default:                       text = I18n::Tr("error_server"); break;
        }
        ImGui::PushTextWrapPos(0.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, Widgets::kWarn);
        Show(text);
        if (left > 0) Show(I18n::TrF("retry_in", { { "seconds", std::to_string(left) } }));
        ImGui::PopStyleColor();
        if (!state.detail.empty()) ImGui::TextDisabled("%s", state.detail.c_str());
        ImGui::PopTextWrapPos();
    }

    void DrawListings(const SearchState& state) {
        const float em = ImGui::GetFontSize();
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f, 4.0f));
        if (ImGui::BeginTable("##listings", 5, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) {
            ImGui::TableSetupColumn("price", ImGuiTableColumnFlags_WidthFixed, em * 8.2f);
            ImGui::TableSetupColumn("ilvl", ImGuiTableColumnFlags_WidthFixed, em * 2.0f);
            ImGui::TableSetupColumn("quality", ImGuiTableColumnFlags_WidthFixed, em * 2.0f);
            ImGui::TableSetupColumn("seller", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("listed", ImGuiTableColumnFlags_WidthFixed, em * 3.6f);
            const auto right = [](const std::string& text, ImU32 color) {
                ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - Widgets::Measure(text).x));
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color), "%s", text.c_str());
            };
            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
            ImGui::TableNextColumn(); right(I18n::Tr("column_price"), Widgets::kText);
            ImGui::TableNextColumn(); right(I18n::Tr("column_item_level"), Widgets::kText);
            ImGui::TableNextColumn(); right(I18n::Tr("column_quality"), Widgets::kText);
            ImGui::TableNextColumn(); Show(I18n::Tr("column_seller"));
            ImGui::TableNextColumn(); right(I18n::Tr("column_listed"), Widgets::kText);
            for (const Listing& l : state.listings) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const bool main = l.currency == "divine" || l.currency == "exalted";
                std::string price = (l.stack > 1 ? std::to_string(l.stack) + " \xC3\x97 " : "") + Short(l.amount) + " " +
                                    (l.currency == "divine" ? "div" : l.currency == "exalted" ? "ex" : l.currency);
                const std::string same = main ? std::string() : PriceText(l.amount * ChaosValue(l.currency));
                if (!same.empty() && ChaosValue(l.currency) > 0.0) {
                    ImGui::TextDisabled("%s", same.c_str());
                    ImGui::SameLine();
                }
                right(price, l.currency == "divine" ? IM_COL32(240, 212, 140, 255) : Widgets::kText);
                ImGui::TableNextColumn(); right(l.itemLevel > 0 ? std::to_string(l.itemLevel) : "", Widgets::kDim);
                ImGui::TableNextColumn(); right(std::to_string(l.quality) + "%", Widgets::kDim);
                ImGui::TableNextColumn();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(l.instant || l.online ? Widgets::kText : Widgets::kDim), "%s", l.account.c_str());
                if (ImGui::IsItemHovered())
                    ImGui::SetTooltip("%s\n%s%s%s", l.account.c_str(),
                                      l.instant ? I18n::Tr("listing_instant") : l.online ? I18n::Tr("listing_online") : I18n::Tr("listing_offline"),
                                      l.corrupted ? "\n" : "", l.corrupted ? I18n::Tr("item_corrupted") : "");
                ImGui::TableNextColumn(); right(Age(l.indexed), Widgets::kDim);
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
    }

    static constexpr float kBoundsWidth = 8.4f;   // in font heights

    Settings m_settings;
    bool m_settingsLoaded = false;
    std::unique_ptr<TradeService> m_service;
    std::unique_ptr<ItemCopier> m_copier;

    struct Row { size_t filter; float top, bottom; };

    bool m_open = false;
    bool m_place = false;                  // put the window beside the cursor on the next frame
    bool m_mouseWasDown = false;
    bool m_showMinor = false;
    Area m_window{}, m_bounds{};           // the two windows on the last frame
    std::vector<Row> m_rows;               // the item's lines on this frame, for the bounds beside them
    const char* m_problem = nullptr;       // text key: why there is no item to show

    Item m_item;
    std::vector<Filter> m_filters;
    SearchOptions m_options;
    Profile m_profile = Profile::Quick;
    int m_status = 0, m_currency = 0, m_time = 0;   // indexes of kStatusIds, kCurrencyIds, kTimeIds
    bool m_changed = false;                // since the last search
    bool m_hostPriceRead = false;
    PluginSDK::PriceResult m_hostPrice;
    std::map<std::string, double> m_codeChaos;
};

extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new PriceCheckPlugin(); }

extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* plugin) { delete plugin; }

PSDK_PLUGIN_INFO(
    "PriceCheck",
    "Price Check",
    "1.1.0",
    "cleo-dev",
    "Press Alt+E over an item to see its price and the cheapest trade listings without leaving the game.")
