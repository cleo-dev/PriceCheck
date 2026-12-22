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

#include <shellapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <map>
#include <memory>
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
            const char* margin = I18n::Tr("settings_margin");
            const char* opacity = I18n::Tr("settings_opacity");
            const LabelColumn col({ league, status, margin, opacity });
            col.Row(league);
            changed |= LeagueCombo();
            Tip(I18n::Tr("settings_league_tip"));
            col.Row(status);
            changed |= StatusCombo("##status", m_settings.status);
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
                      { "status", kStatusIds[m_settings.status] }, { "percentBelow", m_settings.percentBelow },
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

    static bool StatusCombo(const char* id, int& status) {
        const char* names[IM_ARRAYSIZE(kStatusKeys)];
        for (int i = 0; i < IM_ARRAYSIZE(kStatusKeys); ++i) names[i] = I18n::Tr(kStatusKeys[i]);
        return PluginUi::Combo(id, status, names, IM_ARRAYSIZE(names));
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

        m_filters = BuildFilters(m_item, m_settings.percentBelow);
        m_options = DefaultOptions(m_item, m_filters, kStatusIds[m_settings.status]);
        m_status = m_settings.status;
        // What the host prices by name needs no search.
        if (m_settings.searchAtOnce && !HasListedPrice()) Search();
    }

    bool HasListedPrice() const {
        return m_item.rarity == Rarity::Currency || !m_item.tradeTag.empty();
    }

    void Search() {
        m_options.status = kStatusIds[m_status];
        m_service->Search(m_settings.league, BuildQuery(m_item, m_filters, m_options));
    }

    void OpenInBrowser(const SearchState& state) const {
        std::string league = !state.league.empty() ? state.league : m_settings.league;
        if (league.empty()) {
            const auto leagues = m_service->Leagues();
            league = leagues.empty() ? "Standard" : leagues.front();
        }
        std::string url = "https://www.pathofexile.com/trade2/search/poe2/" + UrlEncode(league);
        url += state.queryId.empty() ? "?q=" + UrlEncode(BuildQuery(m_item, m_filters, m_options))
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

    bool ClickedOutside() {
        const bool down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
        const bool clicked = down && !m_mouseWasDown;
        m_mouseWasDown = down;
        if (!clicked || m_place || ImGui::IsPopupOpen(nullptr, ImGuiPopupFlags_AnyPopup)) return false;
        const ImVec2 mouse = ImGui::GetIO().MousePos;
        return mouse.x < m_min.x || mouse.y < m_min.y || mouse.x >= m_max.x || mouse.y >= m_max.y;
    }

    void DrawWindow() {
        const ImVec2 screen = ImGui::GetIO().DisplaySize;
        const float em = ImGui::GetFontSize();
        const float width = (std::min)(em * 34.0f, screen.x);
        if (m_place) {
            // Beside the cursor, on the side with more room, so the item stays visible.
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float x = mouse.x > screen.x * 0.5f ? mouse.x - width - em * 3.0f : mouse.x + em * 3.0f;
            ImGui::SetNextWindowPos(ImVec2(std::clamp(x, 0.0f, (std::max)(0.0f, screen.x - width)),
                                           std::clamp(mouse.y - em * 8.0f, 0.0f, screen.y * 0.5f)));
            m_place = false;
        }
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, screen.y * 0.95f));
        ImGui::SetNextWindowBgAlpha(m_settings.opacity);
        const std::string title = std::string(I18n::Tr("window_title")) + "###priceCheck";
        if (ImGui::Begin(title.c_str(), &m_open,
                         ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings)) {
            if (m_problem) {
                ImGui::PushTextWrapPos(0.0f);
                Show(I18n::Tr(m_problem));
                if (!m_service->DataError().empty()) Show(I18n::TrF("error_data", { { "detail", m_service->DataError() } }));
                ImGui::PopTextWrapPos();
            } else {
                const SearchState state = m_service->State();
                DrawHeader();
                DrawEstimate(state);
                ImGui::Separator();
                DrawFilters();
                DrawActions(state);
                DrawResults(state);
            }
        }
        // Results make the window taller: keep it on the screen.
        const ImVec2 pos = ImGui::GetWindowPos(), size = ImGui::GetWindowSize();
        if (pos.y > 0.0f && pos.y + size.y > screen.y) ImGui::SetWindowPos(ImVec2(pos.x, (std::max)(0.0f, screen.y - size.y)));
        m_min = pos;
        m_max = ImVec2(pos.x + size.x, pos.y + size.y);
        ImGui::End();
    }

    void DrawHeader() {
        ImGui::PushStyleColor(ImGuiCol_Text, RarityColor(m_item.rarity));
        Show(m_item.name);
        if (m_item.base != m_item.name) Show(m_item.base);
        ImGui::PopStyleColor();
        if (!m_item.known) ImGui::TextDisabled("%s", I18n::Tr("item_unknown"));

        if (!HasListedPrice() && m_item.rarity != Rarity::Unique && m_item.rarity != Rarity::Gem) return;
        if (!m_hostPriceRead && ctx()->Prices.GetStatus().loaded) {
            m_hostPriceRead = true;
            const bool named = m_item.rarity == Rarity::Unique && m_item.identified;
            m_hostPrice = ctx()->Prices.LookupPrice(named ? m_item.name : m_item.base);
        }
        if (!m_hostPriceRead) {
            ImGui::TextDisabled("%s", I18n::Tr("host_price_loading"));
        } else if (!m_hostPrice.found) {
            ImGui::TextDisabled("%s", I18n::Tr("host_price_none"));
        } else {
            Show(I18n::TrF("host_price", { { "price", PriceText(m_hostPrice.chaos) } }));
            if (m_item.stack > 1) {
                ImGui::SameLine();
                ImGui::TextDisabled("%s", I18n::TrF("host_price_stack",
                    { { "count", Num("%.0f", m_item.stack) },
                      { "price", PriceText(static_cast<double>(m_hostPrice.chaos) * m_item.stack) } }).c_str());
            }
        }
    }

    // The median of the cheapest listings: a single bait price does not move it.
    void DrawEstimate(const SearchState& state) {
        if (state.status != SearchStatus::Done || state.listings.empty()) return;
        std::vector<double> prices;
        for (const Listing& l : state.listings)
            if (const double unit = ChaosValue(l.currency); unit > 0.0) prices.push_back(l.amount * unit);
        if (prices.empty()) return;
        std::sort(prices.begin(), prices.end());
        const size_t half = prices.size() / 2;
        const double median = prices.size() % 2 ? prices[half] : (prices[half - 1] + prices[half]) / 2.0;
        const std::string price = PriceText(median);
        if (price.empty()) return;
        ImGui::TextColored(ImVec4(0.45f, 0.90f, 0.45f, 1.0f), "%s", I18n::TrF("estimate", { { "price", price } }).c_str());
        ImGui::SameLine();
        ImGui::TextDisabled("%s", I18n::TrF("estimate_source", { { "count", Num("%.0f", static_cast<double>(prices.size())) } }).c_str());
    }

    void DrawFilters() {
        const float em = ImGui::GetFontSize();
        if (!m_filters.empty() && ImGui::BeginTable("##filters", 3, ImGuiTableFlags_SizingFixedFit)) {
            ImGui::TableSetupColumn("##on");
            ImGui::TableSetupColumn("##text", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("##limit", ImGuiTableColumnFlags_WidthFixed, em * 6.0f);
            for (size_t i = 0; i < m_filters.size(); ++i) {
                Filter& f = m_filters[i];
                ImGui::PushID(static_cast<int>(i));
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::BeginDisabled(f.id.empty());
                if (ImGui::Checkbox("##on", &f.enabled) && f.kind == Filter::Kind::Stat)
                    m_options.statsNeeded = DefaultOptions(m_item, m_filters, m_options.status).statsNeeded;
                ImGui::EndDisabled();
                ImGui::TableNextColumn();
                ImGui::PushTextWrapPos(0.0f);
                if (f.kind == Filter::Kind::Property) {
                    Show(std::string(PropertyText(f.text)) + ": " + Short(f.value));
                } else {
                    if (f.id.empty()) ImGui::TextDisabled("%s", f.text.c_str());
                    else Show(f.text);
                    std::string note = TypeText(f.type);
                    if (f.tier > 0) note += (note.empty() ? "T" : " T") + std::to_string(f.tier);
                    if (f.id.empty()) note = I18n::Tr("stat_not_searchable");
                    if (!note.empty()) { ImGui::SameLine(); ImGui::TextDisabled("%s", note.c_str()); }
                }
                ImGui::PopTextWrapPos();
                ImGui::TableNextColumn();
                if (f.hasValue && !f.id.empty()) {
                    // Dragged, not typed: typed keys would also reach the game.
                    float limit = static_cast<float>(f.limit);
                    const std::string format = std::string(f.upperBound ? I18n::Tr("limit_max") : I18n::Tr("limit_min")) +
                                               (f.decimals ? " %.2f" : " %.0f");
                    ImGui::BeginDisabled(!f.enabled);
                    ImGui::SetNextItemWidth(-FLT_MIN);
                    const float speed = (std::max)(f.decimals ? 0.01f : 0.2f, static_cast<float>(std::fabs(f.value)) * 0.005f);
                    if (ImGui::DragFloat("##limit", &limit, speed, 0.0f, 0.0f, format.c_str(), ImGuiSliderFlags_NoInput))
                        f.limit = f.decimals ? std::round(limit * 100.0f) / 100.0 : std::round(limit);
                    ImGui::EndDisabled();
                }
                ImGui::PopID();
            }
            ImGui::EndTable();
        }

        const int enabled = EnabledStats(m_filters);
        if (enabled > 1) {
            int needed = std::clamp(m_options.statsNeeded, 1, enabled);
            ImGui::SetNextItemWidth(em * 10.0f);
            const std::string format = I18n::TrF("stats_needed", { { "needed", std::to_string(needed) }, { "total", std::to_string(enabled) } });
            if (ImGui::SliderInt("##needed", &needed, 1, enabled, format.c_str(), ImGuiSliderFlags_NoInput))
                m_options.statsNeeded = needed;
            PluginUi::Tip(I18n::Tr("stats_needed_tip"));
        }
        if (CanSearchCategory(m_item)) {
            const std::string label = I18n::TrF("only_base", { { "base", m_item.base } });
            PluginUi::Check(label.c_str(), "onlyBase", &m_options.useBase, I18n::Tr("only_base_tip"));
        }
        if (m_item.rarity != Rarity::Currency)
            PluginUi::Check(I18n::Tr("exclude_corrupted"), "excludeCorrupted", &m_options.excludeCorrupted);
    }

    void DrawActions(const SearchState& state) {
        const float em = ImGui::GetFontSize();
        ImGui::SetNextItemWidth(em * 13.0f);
        StatusCombo("##listed", m_status);
        ImGui::SameLine();

        const auto left = std::chrono::ceil<std::chrono::seconds>(state.retryAt - std::chrono::steady_clock::now()).count();
        ImGui::BeginDisabled(state.status == SearchStatus::Searching || left > 0);
        if (ImGui::Button(I18n::TrId("search"))) Search();
        ImGui::EndDisabled();
        ImGui::SameLine();
        if (ImGui::Button(I18n::TrId("open_in_browser"))) OpenInBrowser(state);

        if (state.status == SearchStatus::Searching) ImGui::TextDisabled("%s", I18n::Tr("searching"));
        if (state.status != SearchStatus::Failed) return;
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
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.60f, 0.35f, 1.0f));
        Show(text);
        if (left > 0) Show(I18n::TrF("retry_in", { { "seconds", std::to_string(left) } }));
        ImGui::PopStyleColor();
        if (!state.detail.empty()) ImGui::TextDisabled("%s", state.detail.c_str());
        ImGui::PopTextWrapPos();
    }

    void DrawResults(const SearchState& state) {
        if (state.status != SearchStatus::Done) return;
        ImGui::Separator();
        if (state.listings.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            Show(I18n::Tr("no_results"));
            ImGui::PopTextWrapPos();
            return;
        }
        // The site stops counting at 10000.
        Show(I18n::TrF("results", { { "count", std::to_string(state.total) + (state.total >= 10000 ? "+" : "") },
                                    { "league", state.league } }));
        if (!ImGui::BeginTable("##listings", 4, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingFixedFit)) return;
        ImGui::TableSetupColumn(I18n::TrId("column_price"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn(I18n::TrId("column_item_level"));
        ImGui::TableSetupColumn(I18n::TrId("column_listed"));
        ImGui::TableSetupColumn(I18n::TrId("column_seller"), ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableHeadersRow();
        for (const Listing& l : state.listings) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            Show(Short(l.amount) + " " + l.currency);
            if (l.currency != "divine" && l.currency != "exalted") {
                const std::string same = PriceText(l.amount * ChaosValue(l.currency));
                if (ChaosValue(l.currency) > 0.0 && !same.empty()) { ImGui::SameLine(); ImGui::TextDisabled("(%s)", same.c_str()); }
            }
            if (l.stack > 1) { ImGui::SameLine(); ImGui::TextDisabled("x%d", l.stack); }
            ImGui::TableNextColumn();
            if (l.itemLevel > 0) Show(std::to_string(l.itemLevel));
            ImGui::TableNextColumn();
            Show(Age(l.indexed));
            ImGui::TableNextColumn();
            Show(l.account);
            const char* note = l.instant ? I18n::Tr("listing_instant") : l.online ? I18n::Tr("listing_online") : I18n::Tr("listing_offline");
            ImGui::SameLine();
            ImGui::TextDisabled("%s", note);
        }
        ImGui::EndTable();
    }

    Settings m_settings;
    bool m_settingsLoaded = false;
    std::unique_ptr<TradeService> m_service;
    std::unique_ptr<ItemCopier> m_copier;

    bool m_open = false;
    bool m_place = false;                  // put the window beside the cursor on the next frame
    bool m_mouseWasDown = false;
    ImVec2 m_min, m_max;                   // the window on the last frame
    const char* m_problem = nullptr;       // text key: why there is no item to show

    Item m_item;
    std::vector<Filter> m_filters;
    SearchOptions m_options;
    int m_status = 0;                      // index of kStatusIds, for this item
    bool m_hostPriceRead = false;
    PluginSDK::PriceResult m_hostPrice;
    std::map<std::string, double> m_codeChaos;
};

extern "C" PLUGIN_API PluginSDK::Plugin* CreatePlugin() { return new PriceCheckPlugin(); }

extern "C" PLUGIN_API void DestroyPlugin(PluginSDK::Plugin* plugin) { delete plugin; }

PSDK_PLUGIN_INFO(
    "PriceCheck",
    "Price Check",
    "1.0.1",
    "cleo-dev",
    "Press Alt+E over an item to see its price and the cheapest trade listings without leaving the game.")
