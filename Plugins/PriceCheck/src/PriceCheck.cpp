// Price Check: a hotkey (Alt+E) prices the item under the cursor, in a window over the game.
//
// ItemCopier copies the item's text, DataStore keeps the item tables, TradeService searches the
// trade site, Trends and Images bring the rest, each on its own thread, and this file draws.
// Nothing here waits.

#include "../../../sdk/plugin_sdk/PluginSDK.h"
#include "lang_en.generated.h"
#include "../../../sdk/imgui/imgui.h"
#include "../../../sdk/imgui/IconsFontAwesome6.h"
#include "../../../sdk/plugin_sdk/PluginUi.h"

#include "../lib/nlohmann/json.hpp"

#include "DataStore.h"
#include "Files.h"
#include "GameData.h"
#include "Images.h"
#include "ItemCopier.h"
#include "ItemParser.h"
#include "Session.h"
#include "TradeQuery.h"
#include "TradeService.h"
#include "Trends.h"
#include "Widgets.h"

#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstdio>
#include <ctime>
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

// The ready-made searches, in the order of their buttons.
constexpr struct { Profile profile; const char* id; const char* label; const char* tip; } kProfiles[] = {
    { Profile::Broad, "broad", I18n::Key("profile_broad"), I18n::Key("profile_broad_tip") },
    { Profile::Base, "base", I18n::Key("profile_base"), I18n::Key("profile_base_tip") },
    { Profile::Quick, "quick", I18n::Key("profile_quick"), I18n::Key("profile_quick_tip") },
    { Profile::Exact, "exact", I18n::Key("profile_exact"), I18n::Key("profile_exact_tip") },
};

// What a kind of item opens with.
struct Template { Profile profile; int margin; };
enum { kUnique, kRare, kMagic, kNormal, kKinds };
constexpr const char* kKindIds[kKinds] = { "unique", "rare", "magic", "normal" };
constexpr Rarity kKindRarities[kKinds] = { Rarity::Unique, Rarity::Rare, Rarity::Magic, Rarity::Normal };
constexpr Template kTemplates[kKinds] = { { Profile::Quick, 10 }, { Profile::Broad, 10 }, { Profile::Broad, 10 }, { Profile::Base, 10 } };

constexpr const char* kPlaceIds[] = { "center", "cursor", "fixed" };
constexpr const char* kPlaceKeys[] = { I18n::Key("place_center"), I18n::Key("place_cursor"), I18n::Key("place_fixed") };
enum { kCenter, kCursor, kFixed };

// "2 h"
std::string Age(std::time_t since) {
    const double minutes = (std::max)(0.0, std::difftime(std::time(nullptr), since) / 60.0);
    if (minutes < 60.0) return I18n::TrF("age_minutes", { { "count", Num("%.0f", minutes) } });
    if (minutes < 60.0 * 24.0) return I18n::TrF("age_hours", { { "count", Num("%.0f", minutes / 60.0) } });
    return I18n::TrF("age_days", { { "count", Num("%.0f", minutes / 60.0 / 24.0) } });
}

// "2026-12-20T16:17:31Z" -> "2 h"
std::string Age(const std::string& indexed) {
    std::tm t{};
    if (std::sscanf(indexed.c_str(), "%d-%d-%dT%d:%d:%d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min,
                    &t.tm_sec) != 6)
        return {};
    t.tm_year -= 1900;
    t.tm_mon -= 1;
    return Age(_mkgmtime(&t));
}

const char* TypeText(const std::string& type) {
    if (type == "pseudo") return I18n::Tr("type_pseudo");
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
        I18n::Key("prop_gem_level"), I18n::Key("prop_quality"), I18n::Key("prop_item_level"),
        I18n::Key("prop_reload"), I18n::Key("prop_required_level"), I18n::Key("prop_map_rarity"), I18n::Key("prop_map_pack"),
        I18n::Key("prop_map_monster_rarity"), I18n::Key("prop_map_monster_effect"), I18n::Key("prop_map_chance"),
        I18n::Key("prop_map_revives"), I18n::Key("state_fractured"), I18n::Key("state_sanctified"),
        I18n::Key("state_twice_corrupted"), I18n::Key("state_mirrored") };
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
    std::array<Template, kKinds> templates = std::to_array(kTemplates);
    int  place = kCenter;              // of the window: index of kPlaceIds
    int  x = 100, y = 100;             // of its corner, when fixed
    bool locked = false;               // the mouse cannot drag it
    bool travel = false;               // a click on a listing goes to the seller, with the player's login
    bool searchAtOnce = true;
    bool showMinor = false;            // the hidden mods from the start
    float opacity = 0.95f;
    bool pictures = true;
    bool updates = true;               // of the item data
    std::string gameLanguage = "en";   // of the last item that was not in English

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
        m_session = LoadSession(SessionPath());
        const std::filesystem::path cache = DirectoryPath() / "cache";
        m_store = std::make_unique<DataStore>(DirectoryPath() / "data", cache, PluginSDK_GetInfo()->version, m_settings.updates,
                                              m_settings.gameLanguage);
        m_service = std::make_unique<TradeService>(cache);
        m_trends = std::make_unique<Trends>();
        m_images = std::make_unique<Images>(cache / "images");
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

        m_store->CheckIfDue();
        if (const auto copied = m_copier->TakeCopy()) Open(*copied);
        else if (m_open && m_waitingText && TablesReady(*m_waitingText)) Open(std::string(*m_waitingText));   // the tables are there now
        const bool escape = m_copier->TakeClose();
        if (escape && m_edit) m_edit.reset();
        else if (escape) Close();
        else if (m_open && ClickedOutside()) m_open = false;   // the click itself says who gets the keyboard
        const TravelState travel = m_service->Travelling();
        if (travel.status == TravelState::Status::Done) {   // the seller's shop is what matters now
            if (m_travelling) Close();
            m_service->ForgetTravel();
        }
        if (m_open && m_naming) NameUnique();
        if (m_open) DrawWindow();
        else m_edit.reset();
        if (m_open && !m_otherBase.empty()) Open(std::string(m_text), std::string(m_otherBase));
        m_otherBase.clear();
        m_copier->SetTyping(m_edit.has_value());
        m_copier->SetCloseKey(m_open);
        ctx()->Overlay.SetWantsOverlayInput(m_open && !m_copier->KeysHeld());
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
            const char* opacity = I18n::Tr("settings_opacity");
            const LabelColumn col({ league, status, currency, opacity });
            col.Row(league);
            changed |= LeagueCombo();
            Tip(I18n::Tr("settings_league_tip"));
            col.Row(status);
            changed |= KeyCombo("##status", m_settings.status, kStatusKeys);
            col.Row(currency);
            changed |= KeyCombo("##currency", m_settings.currency, kCurrencyKeys);
            changed |= SliderFloatRow(col, opacity, "##opacity", &m_settings.opacity, 0.5f, 1.0f, "%.2f");
        }
        changed |= Check(I18n::Tr("settings_pictures"), "pictures", &m_settings.pictures, I18n::Tr("settings_pictures_tip"));
        changed |= Check(I18n::Tr("settings_search_at_once"), "searchAtOnce", &m_settings.searchAtOnce,
                         I18n::Tr("settings_search_at_once_tip"));
        changed |= Check(I18n::Tr("settings_show_minor"), "showMinor", &m_settings.showMinor, I18n::Tr("settings_show_minor_tip"));
        EndCard();

        ImGui::Spacing();
        BeginCard("##templates");
        Heading(ICON_FA_LIST_CHECK, I18n::Tr("settings_templates"), I18n::Tr("settings_templates_help"));
        changed |= TemplateRows();
        EndCard();

        ImGui::Spacing();
        BeginCard("##place");
        Heading(ICON_FA_UP_DOWN_LEFT_RIGHT, I18n::Tr("settings_place"));
        changed |= PlaceRows();
        EndCard();

        ImGui::Spacing();
        BeginCard("##travel");
        Heading(ICON_FA_HOUSE, I18n::Tr("settings_travel"), I18n::Tr("settings_travel_help"));
        changed |= Check(I18n::Tr("settings_travel_on"), "travel", &m_settings.travel);
        TravelRows();
        EndCard();

        ImGui::Spacing();
        BeginCard("##updates");
        Heading(ICON_FA_ROTATE, I18n::Tr("settings_updates"));
        if (Check(I18n::Tr("settings_updates_on"), "updates", &m_settings.updates, I18n::Tr("settings_updates_on_tip"))) {
            changed = true;
            if (m_store) m_store->SetUpdates(m_settings.updates);
        }
        if (m_store) DrawUpdates();
        EndCard();
        if (changed || hotkeyChanged) SaveSettings();
    }

    void SaveSettings() override {
        if (!m_settingsLoaded) return;
        json templates;
        for (int i = 0; i < kKinds; ++i) {
            const auto it = std::find_if(std::begin(kProfiles), std::end(kProfiles), [&](const auto& p) { return p.profile == m_settings.templates[i].profile; });
            templates[kKindIds[i]] = { { "search", it->id }, { "margin", m_settings.templates[i].margin } };
        }
        WriteFileSafely(SettingsPath(), json{ { "key", m_settings.key }, { "alt", m_settings.alt }, { "ctrl", m_settings.ctrl },
                      { "shift", m_settings.shift }, { "league", m_settings.league },
                      { "status", kStatusIds[m_settings.status] },
                      { "currency", kCurrencyIds[m_settings.currency] }, { "templates", templates },
                      { "place", kPlaceIds[m_settings.place] }, { "x", m_settings.x }, { "y", m_settings.y }, { "locked", m_settings.locked }, { "travel", m_settings.travel },
                      { "searchAtOnce", m_settings.searchAtOnce }, { "showHiddenMods", m_settings.showMinor }, { "opacity", m_settings.opacity },
                      { "pictures", m_settings.pictures }, { "updates", m_settings.updates },
                      { "gameLanguage", m_settings.gameLanguage } }.dump(2));
    }

private:
    void BindImGui() const {
        if (ctx()->ImGuiContext) ImGui::SetCurrentContext(static_cast<ImGuiContext*>(ctx()->ImGuiContext));
    }

    void Stop() {
        m_copier.reset();
        m_images.reset();
        m_trends.reset();
        m_service.reset();
        m_item = Item();        // points into the tables
        m_data.reset();
        m_store.reset();
        m_open = false;
    }

    void ApplyHotkey() { if (m_copier) m_copier->SetHotkey(m_settings.key, m_settings.Modifiers()); }

    std::filesystem::path SettingsPath() const { return DirectoryPath() / "config" / "settings.json"; }

    std::filesystem::path SessionPath() const { return DirectoryPath() / "config" / "session.bin"; }

    // A damaged file is set aside; of a file with a wrong value the others are kept.
    void LoadSettings() {
        Settings s;
        m_settingsLoaded = true;
        const auto text = ReadFile(SettingsPath());
        const json j = text ? json::parse(*text, nullptr, false) : json::object();
        if (!j.is_object()) {
            std::error_code error;
            std::filesystem::path aside = SettingsPath();
            aside += L".damaged";
            std::filesystem::rename(SettingsPath(), aside, error);
            ctx()->Log.Warn("PriceCheck: settings.json was damaged; the defaults are in use");
            m_settings = s;
            return;
        }
        const auto get = [&](const char* name, auto& value) {
            try {
                if (j.contains(name)) value = j[name].get<std::decay_t<decltype(value)>>();
            } catch (const json::exception&) {}
        };
        std::string status, currency, place;
        int margin = -1;   // one for all, before 1.3
        json templates;
        get("key", s.key);
        get("alt", s.alt);
        get("ctrl", s.ctrl);
        get("shift", s.shift);
        get("league", s.league);
        get("percentBelow", margin);
        get("templates", templates);
        get("place", place);
        get("x", s.x);
        get("y", s.y);
        get("locked", s.locked);
        get("travel", s.travel);
        get("searchAtOnce", s.searchAtOnce);
        get("showHiddenMods", s.showMinor);
        get("opacity", s.opacity);
        get("pictures", s.pictures);
        get("updates", s.updates);
        get("gameLanguage", s.gameLanguage);
        if (std::find(std::begin(kGameLanguages), std::end(kGameLanguages), s.gameLanguage) == std::end(kGameLanguages)) s.gameLanguage = "en";
        get("status", status);
        get("currency", currency);
        if (s.key < 0 || s.key > 255) s.key = Settings().key;
        for (int i = 0; i < kKinds; ++i) {
            Template& t = s.templates[i];
            if (margin >= 0) t.margin = margin;
            try {
                const json saved = templates.is_object() ? templates.value(kKindIds[i], json::object()) : json::object();
                t.margin = saved.value("margin", t.margin);
                for (const auto& p : kProfiles)
                    if (saved.value("search", "") == p.id && (i != kUnique || p.profile != Profile::Base)) t.profile = p.profile;
            } catch (const json::exception&) {}
            t.margin = std::clamp(t.margin, 0, 50);
        }
        for (int i = 0; i < IM_ARRAYSIZE(kPlaceIds); ++i)
            if (place == kPlaceIds[i]) s.place = i;
        s.x = std::clamp(s.x, 0, 20000);
        s.y = std::clamp(s.y, 0, 20000);
        s.opacity = s.opacity >= 0.5f && s.opacity <= 1.0f ? s.opacity : Settings().opacity;
        for (int i = 0; i < IM_ARRAYSIZE(kStatusIds); ++i)
            if (status == kStatusIds[i]) s.status = i;
        for (int i = 0; i < IM_ARRAYSIZE(kCurrencyIds); ++i)
            if (currency == kCurrencyIds[i]) s.currency = i;
        m_settings = s;
    }

    void DrawUpdates() {
        using namespace PluginUi;
        const DataStatus status = m_store->Status();
        if (!status.date.empty()) Hint(I18n::TrF("updates_in_use", { { "date", status.date.substr(0, 10) } }).c_str());
        if (status.working) Hint(I18n::Tr("updates_working"));
        else if (status.checked) Hint(I18n::TrF("updates_checked", { { "age", Age(status.checked) } }).c_str());
        else Hint(I18n::Tr("updates_never"));
        if (!status.problem.empty())
            Hint((m_store->Data() ? I18n::TrF("updates_problem", { { "detail", status.problem } })
                                  : I18n::TrF("error_data", { { "detail", status.problem } })).c_str());
        ImGui::BeginDisabled(status.working);
        if (ImGui::Button(I18n::TrId("updates_repair"))) {
            m_store->Repair();
            if (m_images) m_images->Retry();
        }
        ImGui::EndDisabled();
        Tip(I18n::Tr("updates_repair_tip"));
        if (!status.newVersion.empty()) {
            Hint(I18n::TrF("updates_new_version", { { "version", status.newVersion } }).c_str());
            if (ImGui::Button(I18n::TrId("updates_open")))
                ShellExecuteW(nullptr, L"open", L"https://github.com/cleo-dev/PriceCheck/releases/latest", nullptr, nullptr, SW_SHOWNORMAL);
        }
    }

    // "Rare    [Broad v]  [-10%]"
    bool TemplateRows() {
        const char* labels[kKinds];
        for (int i = 0; i < kKinds; ++i) labels[i] = RarityText(kKindRarities[i]);
        const PluginUi::LabelColumn col({ labels[0], labels[1], labels[2], labels[3] });
        const float em = ImGui::GetFontSize();
        bool changed = false;
        for (int i = 0; i < kKinds; ++i) {
            Template& t = m_settings.templates[i];
            ImGui::PushID(i);
            col.RowNoWidth(labels[i]);
            std::vector<const char*> names;
            std::vector<Profile> profiles;
            int index = 0;
            for (const auto& p : kProfiles) {
                if (i == kUnique && p.profile == Profile::Base) continue;
                if (p.profile == t.profile) index = static_cast<int>(names.size());
                names.push_back(I18n::Tr(p.label));
                profiles.push_back(p.profile);
            }
            ImGui::SetNextItemWidth(em * 9.0f);
            if (PluginUi::Combo("##search", index, names.data(), static_cast<int>(names.size()))) {
                t.profile = profiles[index];
                changed = true;
            }
            PluginUi::Tip(I18n::Tr("settings_template_tip"));
            ImGui::SameLine();
            ImGui::SetNextItemWidth(em * 7.0f);
            changed |= ImGui::SliderInt("##margin", &t.margin, 0, 50, "-%d%%", ImGuiSliderFlags_AlwaysClamp);
            PluginUi::Tip(I18n::Tr("settings_margin_tip"));
            ImGui::PopID();
        }
        if (ImGui::Button(I18n::TrId("settings_templates_reset"))) {
            m_settings.templates = std::to_array(kTemplates);
            changed = true;
        }
        return changed;
    }

    bool PlaceRows() {
        const char* place = I18n::Tr("settings_place_where");
        const char* corner = I18n::Tr("settings_place_corner");
        const PluginUi::LabelColumn col({ place, corner });
        col.Row(place);
        bool changed = KeyCombo("##place", m_settings.place, kPlaceKeys);
        ImGui::BeginDisabled(m_settings.place != kFixed);
        col.Row(corner);
        int xy[] = { m_settings.x, m_settings.y };
        if (ImGui::InputInt2("##xy", xy)) {
            m_settings.x = std::clamp(xy[0], 0, 20000);
            m_settings.y = std::clamp(xy[1], 0, 20000);
            changed = true;
        }
        PluginUi::Tip(I18n::Tr("settings_place_corner_tip"));
        ImGui::EndDisabled();
        const bool known = m_window.high.x > m_window.low.x;   // it was open once
        ImGui::BeginDisabled(!known);
        if (ImGui::Button(I18n::TrId("settings_place_use"))) {
            m_settings.place = kFixed;
            m_settings.x = (std::max)(0, static_cast<int>(m_window.low.x));
            m_settings.y = (std::max)(0, static_cast<int>(m_window.low.y));
            changed = true;
        }
        ImGui::EndDisabled();
        PluginUi::Tip(I18n::Tr("settings_place_use_tip"));
        changed |= PluginUi::Check(I18n::Tr("settings_place_lock"), "locked", &m_settings.locked, I18n::Tr("settings_place_lock_tip"));
        return changed;
    }

    // The player's login to the trade site: typed here, never shown again.
    void TravelRows() {
        using namespace PluginUi;
        Hint(I18n::Tr("settings_travel_warning"));
        ImGui::BeginDisabled(!m_settings.travel);
        if (m_session.empty()) {
            ImGui::SetNextItemWidth(ImGui::GetFontSize() * 15.0f);
            InputString("##session", "POESESSID", m_sessionTyped, ImGuiInputTextFlags_Password);
            Tip(I18n::Tr("settings_session_tip"));
            ImGui::SameLine();
            ImGui::BeginDisabled(m_sessionTyped.empty());
            if (ImGui::Button(I18n::TrId("settings_session_save"))) {
                m_session = CleanSession(m_sessionTyped);
                m_sessionProblem = m_session.empty() ? I18n::Key("settings_session_wrong") : nullptr;
                if (!m_session.empty() && !SaveSession(SessionPath(), m_session)) m_sessionProblem = I18n::Key("settings_session_unsaved");
                m_sessionTyped.assign(m_sessionTyped.size(), ' ');
                m_sessionTyped.clear();
            }
            ImGui::EndDisabled();
        }
        ImGui::EndDisabled();
        if (!m_session.empty()) {
            Hint(I18n::Tr("settings_session_saved"));
            if (ImGui::Button(I18n::TrId("settings_session_delete"))) {
                m_session.clear();
                m_sessionProblem = SaveSession(SessionPath(), {}) ? nullptr : I18n::Key("settings_session_undeleted");
            }
        }
        if (m_sessionProblem) Hint(I18n::Tr(m_sessionProblem));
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

    // Whether the tables can be asked about an item: they are loaded, with the language of its text.
    bool TablesReady(const std::string& text) const {
        const auto data = m_store->Data();
        const std::string language = LanguageOf(text);
        return data && (language.empty() || language == "en" || language == data->Language() || language == m_store->Status().language);
    }

    // `base`: which one of Item::otherBases the item is.
    void Open(const std::string& text, const std::string& base = "") {
        m_service->Reset();
        m_problem = nullptr;
        m_filters.clear();
        m_item = Item();
        m_hostPriceRead = false;
        m_hostPrice = {};
        m_codeChaos.clear();
        m_place = !m_waitingText && base.empty();
        m_edit.reset();
        m_travelling = false;
        m_service->ForgetTravel();
        m_profiles.clear();
        m_open = true;
        m_waitingText.reset();
        m_uniques.clear();
        m_naming = m_recognised = false;
        m_offers = kPage;
        m_listingIcon.clear();
        m_repairSeen = false;

        m_data = m_store->Data();   // kept while the item is shown: it points into it
        if (text.empty()) { m_problem = I18n::Key("problem_no_item"); return; }
        const std::string language = LanguageOf(text);
        if (!language.empty() && language != "en" && language != m_settings.gameLanguage) {
            m_settings.gameLanguage = language;
            SaveSettings();
        }
        if (!language.empty() && language != "en") m_store->SetLanguage(language);
        if (!TablesReady(text)) {
            m_problem = I18n::Key("problem_no_data");
            m_waitingText = text;
            return;
        }
        if (!language.empty() && language != "en" && language != m_data->Language()) { m_problem = I18n::Key("problem_language"); return; }
        bool parsed = false;
        try { parsed = ParseItem(text, *m_data, m_item, base); } catch (const std::exception&) {}
        if (!parsed) { m_problem = I18n::Key("problem_not_understood"); return; }
        m_text = text;
        m_translated = m_item.language != "en" && CanDraw(text);
        if (!m_translated) {
            for (ParsedStat& s : m_item.stats)
                if (m_item.language != "en" && !s.english.empty()) s.text = s.english;
            m_item.shownName = CanDraw(m_item.name) ? m_item.name : m_item.base;
            m_item.shownBase = m_item.base;
        }
        if (m_item.rarity == Rarity::Unique && !m_item.identified) m_uniques = m_data->UniquesOf(m_item.base);

        m_filters = BuildFilters(m_item);
        if (m_translated) TranslateTotals(m_item, *m_data, m_filters);
        m_options = SearchOptions();
        for (const auto& p : kProfiles)
            if (HasProfile(m_item, p.profile)) m_profiles.push_back(p.profile);
        m_profile = DefaultProfile(m_item);
        m_margin = Settings().templates[kRare].margin;
        for (int i = 0; i < kKinds; ++i) {
            if (m_item.rarity != kKindRarities[i]) continue;
            const Template& t = m_settings.templates[i];
            m_margin = t.margin;
            if (HasProfile(m_item, t.profile)) m_profile = t.profile;
        }
        ApplyProfile(m_item, m_profile, m_margin, m_filters, m_options);
        m_status = m_settings.status;
        m_currency = m_settings.currency;
        m_time = 0;
        m_changed = false;
        m_showMinor = m_settings.showMinor;
        if (!m_uniques.empty()) {   // the search waits for the name
            m_naming = true;
            m_namingSince = GetTickCount64();
            ctx()->Inventory.Scan(-1);
            return;
        }
        // What the host prices by name needs no search.
        if (m_settings.searchAtOnce && !HasListedPrice()) Search();
    }

    // Whether the program's font has the letters of a text. The game can be in Korean with the
    // program in Portuguese; without its letters the item is shown in English.
    static bool CanDraw(const std::string& text) {
        std::wstring wide(text.size(), L'\0');
        wide.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
        ImFont* font = ImGui::GetFont();
        return !font || std::all_of(wide.begin(), wide.end(), [&](wchar_t c) { return c < 0x80 || c == 0x200B || c == 0x3164 || font->IsGlyphInFont(c); });
    }

    void Close() {
        m_open = false;
        m_copier->ReturnToGame();
    }

    // An unidentified unique has no name in its text, but the host tells it by its art. The item is
    // looked for under the cursor of the press, in the reading asked for by Open(), which takes a
    // few frames. Without it the window asks the player.
    void NameUnique() {
        const ULONGLONG waited = GetTickCount64() - m_namingSince;
        if (waited < 80) return;
        std::string name = UniqueAt(m_copier->PressedAt());
        if (name.empty() && waited < 500) return;
        m_naming = false;
        m_recognised = !name.empty();
        m_options.uniqueName = std::move(name);
        m_hostPriceRead = false;
        if (m_settings.searchAtOnce) Search();
    }

    // The name of the item at a place of the desktop, if it is the one copied; "" otherwise.
    std::string UniqueAt(POINT at) const {
        if (const HWND game = ctx()->Game.GetGameWindow()) ScreenToClient(game, &at);
        const float x = static_cast<float>(at.x), y = static_cast<float>(at.y);
        for (const PluginSDK::Inventory& inventory : ctx()->Inventory.GetAll()) {
            for (const PluginSDK::InventoryItem& i : inventory.Items) {
                const float cell = inventory.Grid.CellSize;
                if (!i.ScreenValid && !inventory.Grid.Valid) continue;   // not on the screen
                const float left = i.ScreenValid ? i.ScreenX : inventory.Grid.GridScreenX + static_cast<float>(i.SlotX) * cell;
                const float top = i.ScreenValid ? i.ScreenY : inventory.Grid.GridScreenY + static_cast<float>(i.SlotY) * cell;
                const float width = i.ScreenValid ? i.ScreenW : static_cast<float>(i.Width) * cell;
                const float height = i.ScreenValid ? i.ScreenH : static_cast<float>(i.Height) * cell;
                if (x < left || y < top || x >= left + width || y >= top + height) continue;
                // The host names things in the game's language.
                const bool sameBase = i.BaseTypeName == m_item.base || i.BaseTypeName == m_data->Translated('I', m_item.base);
                if (i.IsIdentified || !sameBase || i.ItemLevel != m_item.itemLevel || i.IsCorrupted != m_item.corrupted) continue;
                for (const std::string& unique : m_uniques)
                    if (i.UniqueName == unique || i.UniqueName == m_data->Translated('U', unique)) return unique;
            }
        }
        return {};
    }

    bool HasListedPrice() const {
        return m_item.rarity == Rarity::Currency || !m_item.tradeTag.empty();
    }

    // A currency is not listed item by item: its sellers offer amounts.
    bool HasOffers() const { return !m_item.tradeTag.empty(); }

    // The name a unique is priced by; "" for an unidentified one not told apart.
    std::string UniqueName() const {
        return m_item.rarity != Rarity::Unique ? "" : m_item.identified ? m_item.name : m_options.uniqueName;
    }

    std::string Query(bool anyBase = false) const {
        SearchOptions options = m_options;
        if (anyBase) options.useBase = false;
        options.status = kStatusIds[m_status];
        options.currency = kCurrencyIds[m_currency];
        options.listedWithin = kTimeIds[m_time];
        return BuildQuery(m_item, m_filters, options);
    }

    void Search() {
        m_changed = false;
        if (HasOffers()) m_service->Exchange(m_settings.league, m_item.tradeTag);
        else m_service->Search(m_settings.league, Query(), Query(true));
    }

    std::string League(const SearchState& state) const {
        if (!state.league.empty()) return state.league;
        if (!m_settings.league.empty()) return m_settings.league;
        const auto leagues = m_service->Leagues();
        return leagues.empty() ? std::string() : leagues.front();
    }

    void OpenInBrowser(const SearchState& state) const {
        std::string league = League(state);
        if (league.empty()) league = "Standard";
        const bool same = !state.queryId.empty() && !m_changed;
        std::string url = std::string("https://www.pathofexile.com/trade2/") + (HasOffers() ? "exchange" : "search") + "/poe2/" + UrlEncode(league);
        if (same) url += "/" + UrlEncode(state.queryId);
        else if (!HasOffers()) url += "?q=" + UrlEncode(Query());
        OpenUrl(url);
    }

    static void OpenUrl(const std::string& url) {
        ShellExecuteW(nullptr, L"open", std::wstring(url.begin(), url.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }

    bool CanTravel(const Listing& l) const { return m_settings.travel && !m_session.empty() && l.instant && !l.id.empty(); }

    // A click on a listing: to the seller's hideout, or to the listing on the site.
    void GoTo(const Listing& l, const SearchState& state) {
        if (state.exchange || state.query.empty()) return OpenInBrowser(state);
        if (!CanTravel(l)) return OpenUrl("https://www.pathofexile.com/trade2/search/poe2/" + UrlEncode(state.league) + "?q=" + UrlEncode(SellerQuery(state.query, l.account)));
        const TravelState last = m_service->Travelling();
        m_travelling = true;
        m_service->Travel(state, l, m_session, last.problem == TravelState::Problem::InDemand && last.id == l.id);
    }

    // The host's rates, or poe.ninja's while the host has none.
    PluginSDK::PriceRates Rates() {
        PluginSDK::PriceRates rates = ctx()->Prices.GetRates();
        if (rates.divineInChaos > 0.0f && rates.exaltedInChaos > 0.0f) return rates;
        const TrendRates other = m_trends->Rates(League(m_state));
        if (other.chaosPerDivine > 0.0 && other.exaltedPerDivine > 0.0) {
            rates.divineInChaos = static_cast<float>(other.chaosPerDivine);
            rates.exaltedInChaos = static_cast<float>(other.chaosPerDivine / other.exaltedPerDivine);
        }
        return rates;
    }

    // The chaos value of one unit of a trade currency code; 0 when nothing prices it.
    double ChaosValue(const std::string& code) {
        const PluginSDK::PriceRates rates = Rates();
        if (code == "chaos") return 1.0;
        if (code == "divine") return rates.divineInChaos;
        if (code == "exalted") return rates.exaltedInChaos;
        if (const auto it = m_codeChaos.find(code); it != m_codeChaos.end()) return it->second;
        double chaos = 0.0;
        if (const ItemInfo* info = m_data ? m_data->FindByTradeTag(code) : nullptr)
            if (const auto price = ctx()->Prices.LookupPrice(info->name); price.found) chaos = price.chaos;
        if (chaos <= 0.0) {
            const Trend trend = m_trends->Get(League(m_state), "Currency", code, "", "");
            if (trend.status == Trend::Status::Loading) return 0.0;   // asked again on the next frame
            if (trend.status == Trend::Status::Found) chaos = trend.divines * rates.divineInChaos;
        }
        if (ctx()->Prices.GetStatus().loaded) m_codeChaos[code] = chaos;
        return chaos;
    }

    // "3.2 div" from one divine up, "45 ex" below; "" without rates.
    std::string PriceText(double chaos) {
        const PluginSDK::PriceRates rates = Rates();
        if (rates.divineInChaos > 0.0f && chaos >= rates.divineInChaos) return Short(chaos / rates.divineInChaos) + " div";
        if (rates.exaltedInChaos > 0.0f) return Short(chaos / rates.exaltedInChaos) + " ex";
        return {};
    }

    Trend ItemTrend() {
        const std::string league = League(m_state), unique = UniqueName();
        if (!unique.empty()) return m_trends->Get(league, UniqueKind(m_item.category), "", unique, m_item.base);
        const std::string group = m_data->CurrencyGroup(m_item.tradeTag);
        if (HasOffers()) return m_trends->Get(league, group.empty() ? "Currency" : CurrencyKind(group), m_item.tradeTag, "", "");
        Trend none;
        none.status = Trend::Status::None;
        return none;
    }

    // ---- Pictures ----------------------------------------------------------------------------

    const Picture* GetPicture(const std::string& url, float width, float height) const {
        if (!m_settings.pictures || url.empty()) return nullptr;
        return m_images->Get(url, static_cast<int>(width), static_cast<int>(height), static_cast<ID3D11Device*>(ctx()->D3DDevice));
    }

    static void DrawPicture(const Picture& picture, ImVec2 center) {
        const ImVec2 low(std::floor(center.x - picture.width * 0.5f), std::floor(center.y - picture.height * 0.5f));
        ImGui::GetWindowDrawList()->AddImage(picture.texture, low, ImVec2(low.x + picture.width, low.y + picture.height));
    }

    // The item's picture with its top at `top`, in a column `width` wide around `centerX`; returns
    // its height. The tables tell its place before it is loaded, so nothing jumps.
    float DrawItemPicture(float centerX, float top, float width) const {
        if (!m_settings.pictures || !ctx()->D3DDevice) return 0.0f;
        const float em = ImGui::GetFontSize();
        const std::string unique = UniqueName();
        const char ns = !unique.empty() ? 'U' : m_item.rarity == Rarity::Gem ? 'G' : 'I';
        const ItemIcon* icon = m_data->FindIcon(ns, !unique.empty() ? unique : m_item.base);
        std::string url = icon ? icon->path : m_data->CurrencyImage(m_item.tradeTag);
        // The listings carry the picture of today: for what the tables lack or have wrong.
        const bool fromListing = !m_listingIcon.empty() && (url.empty() || m_images->Failed(url));
        if (fromListing) url = m_listingIcon;
        if (url.empty() || m_images->Failed(url)) return 0.0f;
        const float wide = icon ? static_cast<float>((std::max)(1, icon->width)) : 1.0f, high = icon ? static_cast<float>((std::max)(1, icon->height)) : 1.0f;
        const float cell = (std::min)({ em * 3.0f, width / wide, em * 7.2f / high });
        const float boxWidth = fromListing && !icon ? width : cell * wide, boxHeight = fromListing && !icon ? em * 5.0f : cell * high;
        if (const Picture* picture = GetPicture(url, boxWidth, boxHeight)) DrawPicture(*picture, ImVec2(centerX, top + boxHeight * 0.5f));
        return boxHeight;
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
        const bool atCursor = m_place && m_settings.place == kCursor;
        if (m_place) {
            m_place = false;
            m_holding = !atCursor;
            m_settled = 0;
        }
        if (atCursor) {
            // Beside the cursor, on the side with more room, so the item stays visible.
            const ImVec2 mouse = ImGui::GetIO().MousePos;
            const float all = width + em * kBoundsWidth;
            const float x = mouse.x > screen.x * 0.5f ? mouse.x - all - em * 3.0f : mouse.x + em * 3.0f;
            ImGui::SetNextWindowPos(ImVec2(std::clamp(x, 0.0f, (std::max)(0.0f, screen.x - all)),
                                           std::clamp(mouse.y - em * 8.0f, 0.0f, screen.y * 0.5f)));
        }
        // Held in the middle, or at its coordinates, while it grows with the first results. Then it
        // stays, so that nothing moves under the cursor, or where it is dragged to.
        if (m_holding) {
            const bool searching = m_naming || m_state.status == SearchStatus::Searching;
            const bool used = m_edit || ((ImGui::IsMouseClicked(0) || ImGui::IsMouseClicked(1)) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AnyWindow));
            const float height = m_window.high.y - m_window.low.y;
            if (used || (!searching && ++m_settled > 10)) m_holding = false;
            else if (m_settings.place == kFixed)
                ImGui::SetNextWindowPos(ImVec2(std::clamp(static_cast<float>(m_settings.x), 0.0f, (std::max)(0.0f, screen.x - width)),
                                               std::clamp(static_cast<float>(m_settings.y), 0.0f, (std::max)(0.0f, screen.y - height))));
            else ImGui::SetNextWindowPos(ImVec2(screen.x * 0.5f, screen.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        }
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0.0f), ImVec2(width, screen.y * 0.98f));
        m_service->Refresh(m_state, m_stateSeen);
        const SearchState& state = m_state;
        if (m_listingIcon.empty() && !m_problem)
            for (const Listing& l : state.listings)
                if (m_listingIcon.empty() && !l.icon.empty() && (m_item.rarity == Rarity::Unique ? l.name == UniqueName() : l.base == m_item.base))
                    m_listingIcon = l.icon;
        if (state.repairs > 0 && !m_repairSeen) {
            m_repairSeen = true;
            m_store->CheckSoon();   // the tables are behind the site
        }
        m_rows.clear();
        ImGui::Begin("###priceCheck", nullptr,
                     ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoSavedSettings |
                         (m_settings.locked ? ImGuiWindowFlags_NoMove : ImGuiWindowFlags_None));
        DrawTitle(state);
        if (m_problem) {
            ImGui::PushTextWrapPos(0.0f);
            Show(I18n::Tr(m_problem));
            if (const DataStatus data = m_store->Status(); !m_data && !data.problem.empty()) Show(I18n::TrF("error_data", { { "detail", data.problem } }));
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
        const std::string league = League(state);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float width = ImGui::GetContentRegionAvail().x;
        Widgets::Centered(std::string(I18n::Tr("window_title")) + (league.empty() ? "" : " (" + league + ")"), Widgets::kDim);
        const ImVec2 next = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(pos.x + width - ImGui::GetFontSize(), pos.y));
        if (Widgets::CloseButton()) Close();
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
        const std::string base = m_item.shownBase != m_item.shownName ? m_item.shownBase : std::string();
        if (Plate(m_item.shownName, base, ImGui::GetColorU32(RarityColor(m_item.rarity)), m_options.useBase, anyBase)) {
            m_options.useBase = !m_options.useBase;
            m_changed = true;
        }
        if (anyBase) PluginUi::Tip(I18n::Tr("only_base_tip"));
        if (!m_item.known) Centered(I18n::Tr("item_unknown"), kWarn, 0.9f);

        // Beside the properties; in the middle for what has none.
        const bool plain = m_item.rarity == Rarity::Currency || m_item.rarity == Rarity::Gem;
        const float pictureTop = ImGui::GetCursorScreenPos().y + 2.0f;
        const float picture = DrawItemPicture(plain ? center : left + em * 3.1f, pictureTop, em * 6.0f);
        const auto passPicture = [&] {
            const ImVec2 at = ImGui::GetCursorScreenPos();
            if (picture > 0.0f && at.y < pictureTop + picture) ImGui::Dummy(ImVec2(1.0f, pictureTop + picture - at.y));
        };
        if (plain) passPicture();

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
        int group = 0;   // 0 properties, 1 what the base brings, 2 totals, 3 the modifiers
        for (size_t i = 0; i < m_filters.size(); ++i) {
            Filter& f = m_filters[i];
            if (f.kind == Filter::Kind::Flag) continue;   // below
            if (f.minor) ++minor;
            if (f.minor && !m_showMinor && !f.enabled) continue;
            const bool property = f.kind == Filter::Kind::Property;
            const int now = property ? 0 : f.type == "implicit" || f.type == "enchant" || f.type == "rune" || f.type == "skill" ? 1 : f.type == "pseudo" ? 2 : 3;
            if (now != group) {
                if (group == 0) passPicture();
                Rule();
                group = now;
            }
            ImGui::PushID(static_cast<int>(i));
            const float top = ImGui::GetCursorScreenPos().y;
            const bool scaled = property && std::fabs(f.value - f.shown) >= 0.5;
            std::vector<Span> spans;
            if (property) {
                spans = { { std::string(PropertyText(f.text)) + ": ", kDim }, { Short(f.shown), kText } };
                if (scaled) spans.push_back({ " (Q20: " + Num("%.0f", f.value) + ")", kDim });
            } else {
                spans = { { f.text, f.id.empty() ? kFaint : f.type == "pseudo" ? kTotal : f.type == "enchant" || f.type == "rune" ? kRune : kMod } };
            }
            if (Line("##line", spans, center, property ? width : inner, f.enabled, !f.id.empty())) Toggle(f, !f.enabled);
            if (f.id.empty()) PluginUi::Tip(I18n::Tr("stat_not_searchable"));
            else if (scaled) PluginUi::Tip(I18n::Tr("at_quality_tip"));
            else if (f.roll >= 0) PluginUi::Tip(I18n::TrF("stat_roll", { { "percent", std::to_string(f.roll) + "%" } }).c_str());
            const float bottom = ImGui::GetItemRectMax().y;
            if (!property) DrawNotes(f, left, width, top);
            if (!f.id.empty()) m_rows.push_back({ i, top, bottom });
            ImGui::PopID();
        }
        if (group == 0) passPicture();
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
            for (Filter& f : m_filters) {
                if (f.kind != Filter::Kind::Flag) continue;
                if (Line(f.id.c_str(), { { PropertyText(f.text), kTotal } }, center, width, f.enabled, true)) Toggle(f, !f.enabled);
                PluginUi::Tip(I18n::Tr("state_tip"));
            }
        }
        DrawOtherBases(center, width);
        DrawUniques(center, width);
        DrawNeeded(center);
        DrawProfiles();
        EndCard();
    }

    // The game can write two bases, or two gems, with the same words: the player says which it is.
    void DrawOtherBases(float center, float width) {
        using namespace Widgets;
        if (m_item.otherBases.empty()) return;
        Rule();
        Centered(I18n::Tr("which_base"), kDim, 0.9f);
        std::vector<std::string> bases = m_item.otherBases;
        bases.push_back(m_item.base);
        std::sort(bases.begin(), bases.end());
        std::string chosen;
        for (const std::string& name : bases)
            if (Line(name.c_str(), { { name, kText } }, center, width, name == m_item.base, true) && name != m_item.base) chosen = name;
        m_otherBase = chosen;
    }

    // An unidentified unique: the ones of its base, with their prices. When it was not recognised
    // their pictures too, to compare with the item in the game.
    void DrawUniques(float center, float width) {
        using namespace Widgets;
        if (m_uniques.empty()) return;
        Rule();
        Centered(I18n::Tr(m_recognised ? I18n::Key("unique_recognised") : I18n::Key("which_unique")), kDim, 0.9f);
        const float em = ImGui::GetFontSize(), box = em * 2.1f;
        const bool pictures = m_settings.pictures && ctx()->D3DDevice && !m_naming && !m_recognised;
        for (const std::string& name : m_uniques) {
            const ImVec2 row = ImGui::GetCursorScreenPos();
            if (pictures) {
                if (const ItemIcon* icon = m_data->FindIcon('U', name))
                    if (const Picture* picture = GetPicture(icon->path, box, box)) DrawPicture(*picture, ImVec2(center - em * 8.0f, row.y + box * 0.5f));
                ImGui::SetCursorScreenPos(ImVec2(row.x, row.y + (box - em) * 0.5f));
            }
            std::vector<Span> spans{ { m_translated ? m_data->Translated('U', name) : name, ImGui::GetColorU32(RarityColor(Rarity::Unique)) } };
            const auto price = ctx()->Prices.LookupPrice(name);
            const std::string text = price.found ? PriceText(price.chaos) : std::string();
            if (!text.empty()) spans.push_back({ "  " + text, kText });
            if (Line(name.c_str(), spans, center, width, m_options.uniqueName == name, true)) {
                m_options.uniqueName = m_options.uniqueName == name ? "" : name;
                m_naming = false;
                m_hostPriceRead = false;
                m_listingIcon.clear();
                m_changed = true;
                if (m_settings.searchAtOnce) Search();
            }
            PluginUi::Tip(I18n::Tr("which_unique_tip"));
            if (pictures) {
                ImGui::SetCursorScreenPos(row);
                ImGui::Dummy(ImVec2(1.0f, box));
            }
        }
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
        const std::string_view type = f.id.starts_with("pseudo.pseudo_number_of_") ? "" : TypeText(f.type);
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
        std::vector<std::pair<size_t, std::string>> shown;
        float total = 0.0f;
        const float gap = ImGui::GetFontSize() * 0.9f;
        for (size_t i = 0; i < std::size(kProfiles); ++i) {
            if (std::find(m_profiles.begin(), m_profiles.end(), kProfiles[i].profile) == m_profiles.end()) continue;
            const int percent = ProfilePercent(kProfiles[i].profile, m_margin);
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
                ApplyProfile(m_item, m_profile, m_margin, m_filters, m_options);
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
        TypeKeys();
        m_editDrawn = false;
        for (const Row& r : m_rows) {
            Filter& f = m_filters[r.filter];
            ImGui::PushID(static_cast<int>(r.filter));
            const float y = r.top + (r.bottom - r.top - em) * 0.5f;
            ImGui::SetCursorScreenPos(ImVec2(x + pad, y));
            bool changed = Bound("##min", { r.filter, false }, I18n::Tr("limit_min"), box);
            ImGui::SetCursorScreenPos(ImVec2(x + pad * 2.0f + box, y));
            changed |= Bound("##max", { r.filter, true }, I18n::Tr("limit_max"), box);
            if (changed) Changed(f);
            ImGui::PopID();
        }
        if (!m_editDrawn) m_edit.reset();   // its line is gone
        ImGui::End();
        ImGui::PopStyleVar();
    }

    void Changed(Filter& f) {
        m_changed = true;
        if (!f.enabled) Toggle(f, true);
    }

    // ---- Typing into a box. The keys come from ItemCopier, which keeps them from the game.

    struct Box { size_t filter; bool upper; bool operator==(const Box&) const = default; };
    struct Edit { Box box; std::string text; bool selected; };   // selected: the first key replaces the text

    std::optional<double>& Limit(Box box) { return box.upper ? m_filters[box.filter].maximum : m_filters[box.filter].minimum; }

    void StartEdit(Box box) {
        const std::optional<double>& limit = Limit(box);
        m_edit = Edit{ box, limit ? Short(*limit) : std::string(), true };
    }

    // Takes over what was typed; an empty box is no limit.
    void EndEdit() {
        if (!m_edit) return;
        const Edit edit = *m_edit;
        m_edit.reset();
        if (edit.selected) return;   // nothing typed
        std::optional<double> value;
        char* end = nullptr;
        const double typed = std::strtod(edit.text.c_str(), &end);
        if (end != edit.text.c_str()) value = typed;
        std::optional<double>& limit = Limit(edit.box);
        if (limit == value) return;
        limit = value;
        Changed(m_filters[edit.box.filter]);
    }

    void TypeKeys() {
        for (const int key : m_copier->TakeKeys()) {
            if (!m_edit) return;
            std::string& text = m_edit->text;
            char c = 0;
            if (key >= '0' && key <= '9') c = static_cast<char>(key);
            else if (key >= VK_NUMPAD0 && key <= VK_NUMPAD9) c = static_cast<char>('0' + key - VK_NUMPAD0);
            else if (key == VK_OEM_MINUS || key == VK_SUBTRACT) c = '-';
            else if (key == VK_OEM_PERIOD || key == VK_OEM_COMMA || key == VK_DECIMAL || key == 0xC2) c = '.';

            if (key == VK_RETURN) {
                EndEdit();
                if (m_changed && m_state.status != SearchStatus::Searching && m_state.retryAt <= std::chrono::steady_clock::now()) Search();
            } else if (key == VK_TAB) {
                NextBox();
            } else {
                if (m_edit->selected || key == VK_DELETE) text.clear();
                m_edit->selected = false;
                if (key == VK_BACK && !text.empty()) text.pop_back();
                const bool fits = c == '-' ? text.empty() : c == '.' ? m_filters[m_edit->box.filter].decimals && text.find('.') == std::string::npos : c != 0;
                if (fits && text.size() < 7) text += c;
            }
        }
    }

    // From the least to the most, then to the next line.
    void NextBox() {
        Box box = m_edit->box;
        EndEdit();
        if (!box.upper) return StartEdit({ box.filter, true });
        const auto it = std::find_if(m_rows.begin(), m_rows.end(), [&](const Row& r) { return r.filter == box.filter; });
        if (it != m_rows.end() && it + 1 != m_rows.end()) StartEdit({ (it + 1)->filter, false });
    }

    // Clicked to type, or dragged. An empty box starts at the item's value.
    bool Bound(const char* id, Box box, const char* empty, float width) {
        const Filter& f = m_filters[box.filter];
        std::optional<double>& bound = Limit(box);
        if (m_edit && m_edit->box == box) {
            m_editDrawn = true;
            DrawEdit(id, width);
            return false;
        }
        float value = static_cast<float>(bound.value_or(f.value));
        const float speed = (std::max)(f.decimals ? 0.01f : 0.2f, static_cast<float>(std::fabs(f.value)) * 0.005f);
        ImGui::SetNextItemWidth(width);
        ImGui::PushStyleColor(ImGuiCol_Text, !bound ? Widgets::kFaint : f.enabled ? Widgets::kText : Widgets::kDim);
        bool changed = ImGui::DragFloat(id, &value, speed, 0.0f, 0.0f, !bound ? empty : f.decimals ? "%.2f" : "%.0f", ImGuiSliderFlags_NoInput);
        ImGui::PopStyleColor();
        if (ImGui::IsItemDeactivated() && !ImGui::IsItemDeactivatedAfterEdit() && ImGui::IsItemHovered()) {
            StartEdit(box);
            m_editDrawn = true;   // from the next frame on
        }
        if (changed) bound = f.decimals ? std::round(value * 100.0f) / 100.0 : std::round(value);
        if (bound && ImGui::IsItemClicked(ImGuiMouseButton_Right)) { bound.reset(); changed = true; }
        PluginUi::Tip(I18n::Tr("limit_tip"));
        return changed;
    }

    void DrawEdit(const char* id, float width) {
        const float em = ImGui::GetFontSize();
        const ImVec2 low = ImGui::GetCursorScreenPos(), high(low.x + width, low.y + ImGui::GetFrameHeight());
        ImGui::InvisibleButton(id, ImVec2(width, high.y - low.y));
        const bool hovered = ImGui::IsItemHovered();
        PluginUi::Tip(I18n::Tr("limit_typing_tip"));
        const std::string text = m_edit->text;
        const float textWidth = Widgets::Measure(text).x;
        const ImVec2 at(low.x + (width - textWidth) * 0.5f, low.y);
        ImDrawList* draw = ImGui::GetWindowDrawList();
        draw->AddRectFilled(low, high, IM_COL32(10, 9, 8, 255), 3.0f);
        draw->AddRect(low, high, Widgets::kGold, 3.0f);
        if (m_edit->selected && !text.empty()) draw->AddRectFilled(ImVec2(at.x - 1.0f, at.y + 1.0f), ImVec2(at.x + textWidth + 1.0f, at.y + em - 1.0f), IM_COL32(70, 92, 140, 255));
        Widgets::Draw(at, Widgets::kText, text);
        if (std::fmod(ImGui::GetTime(), 1.0) < 0.6) {
            const float x = std::floor(at.x + textWidth) + 1.0f;
            draw->AddLine(ImVec2(x, low.y + 2.0f), ImVec2(x, high.y - 2.0f), Widgets::kText);
        }
        if (ImGui::IsMouseClicked(ImGuiMouseButton_Right) && hovered) {   // clears, as in the other boxes
            m_edit->text.clear();
            m_edit->selected = false;
            EndEdit();
        } else if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) && !hovered) {
            EndEdit();
        }
    }

    // ---- Prices ------------------------------------------------------------------------------

    // The price known by name with its week, and the median of the cheapest listings: a single bait
    // price does not move that one.
    void DrawValue(const SearchState& state) {
        using namespace Widgets;
        const bool named = HasListedPrice() || m_item.rarity == Rarity::Unique || m_item.rarity == Rarity::Gem;
        const bool hostLoaded = ctx()->Prices.GetStatus().loaded;
        if (named && !m_hostPriceRead && hostLoaded) {
            m_hostPriceRead = true;
            const std::string unique = UniqueName();
            m_hostPrice = ctx()->Prices.LookupPrice(!unique.empty() ? unique : m_item.base);
        }
        const Trend trend = named ? ItemTrend() : Trend();
        const double trendChaos = trend.status == Trend::Status::Found ? trend.divines * Rates().divineInChaos : 0.0;

        std::vector<double> prices;
        if (state.status == SearchStatus::Done)
            for (const Listing& l : state.listings)
                if (const double unit = ChaosValue(l.currency); unit > 0.0) prices.push_back(l.amount * unit);
        std::sort(prices.begin(), prices.end());
        if (prices.size() > kPage) prices.resize(kPage);
        const bool estimated = !prices.empty() && !PriceText(prices.front()).empty();
        if (!named && !estimated) return;

        BeginCard("##value");
        if (named) {
            const bool host = m_hostPriceRead && m_hostPrice.found;
            const double chaos = host ? static_cast<double>(m_hostPrice.chaos) : trendChaos;   // one source stands in for the other
            const char* source = host ? "poe2scout" : "poe.ninja";
            if (chaos > 0.0) {
                Centered(PriceText(chaos * m_item.stack), kText, 1.45f);
                std::string note = m_item.stack > 1 ? Num("%.0f", m_item.stack) + " \xC3\x97 " + PriceText(chaos) + " (" + source + ")" : std::string(source);
                if (host && trendChaos > 0.0) note += "   poe.ninja: " + PriceText(trendChaos);
                Centered(note, kDim, 0.9f);
            } else {
                Centered(I18n::Tr(hostLoaded ? I18n::Key("host_price_none") : I18n::Key("host_price_loading")), kDim);
            }
            if (trend.points.size() > 1) {
                const std::string change = (trend.change >= 0.0 ? "+" : "") + Num("%.1f", trend.change) + "%";
                const std::string text = I18n::TrF("trend_week", { { "change", change } });
                const float em = ImGui::GetFontSize(), chart = em * 5.0f, gap = em * 0.6f, textWidth = Measure(text, 0.9f).x;
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                const float x = pos.x + (ImGui::GetContentRegionAvail().x - chart - gap - textWidth) * 0.5f;
                const ImU32 color = trend.change >= 0.0 ? kGood : kBad;
                ImGui::SetCursorScreenPos(ImVec2(x, pos.y));
                Sparkline(trend.points, chart, em * 1.3f, color);
                Draw(ImVec2(x + chart + gap, pos.y + em * 0.2f), color, text, 0.9f);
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
        const bool searching = state.status == SearchStatus::Searching || (m_naming && m_settings.searchAtOnce);

        // "10/4764   Results from pathofexile.com/trade2   [Search]"
        const float width = ImGui::GetContentRegionAvail().x, start = ImGui::GetCursorPosX();
        const bool offers = HasOffers();
        const char* button = I18n::Tr(offers ? I18n::Key("show_offers") : I18n::Key("search"));
        const float buttonWidth = Widgets::Measure(button).x + em * 1.4f;
        ImGui::AlignTextToFramePadding();
        // The site stops counting at 10000.
        const std::string count = state.status != SearchStatus::Done ? std::string("-") :
            std::to_string(offers ? (std::min)(state.listings.size(), m_offers) : state.listings.size()) + "/" + std::to_string(state.total) + (state.total >= 10000 ? "+" : "");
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
        if (ImGui::Button((std::string(button) + "###search").c_str(), ImVec2(buttonWidth, 0.0f))) Search();
        if (wanted) ImGui::PopStyleColor();
        ImGui::EndDisabled();

        if (!offers) DrawSaleFilters(state, width, left);
        if (state.repairs > 0) {
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextDisabled("%s", I18n::Tr("searched_repaired"));
            ImGui::PopTextWrapPos();
        }
        if (state.status == SearchStatus::Failed) DrawError(state, left);
        if (state.status != SearchStatus::Done) return;
        if (state.listings.empty()) {
            ImGui::PushTextWrapPos(0.0f);
            Show(I18n::Tr(offers ? I18n::Key("no_offers") : I18n::Key("no_results")));
            ImGui::PopTextWrapPos();
            return;
        }
        DrawTravel();
        DrawListings(state);
        const bool more = offers ? m_offers < state.listings.size() : state.HasMore();
        if (!more) return;
        ImGui::BeginDisabled(state.loadingMore);
        if (ImGui::Button(state.loadingMore ? "...###more" : I18n::TrId("show_more"), ImVec2(width, 0.0f))) {
            if (offers) m_offers += kPage;
            else m_service->More();
        }
        ImGui::EndDisabled();
    }

    void DrawSaleFilters(const SearchState& state, float width, long long left) {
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

    static void Right(const std::string& text, ImU32 color) {
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (std::max)(0.0f, ImGui::GetContentRegionAvail().x - Widgets::Measure(text).x));
        ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(color), "%s", text.c_str());
    }

    // "0.25 ex      1 regal (picture)"
    void DrawPrice(const Listing& l, bool offer) {
        const float em = ImGui::GetFontSize();
        const bool main = l.currency == "divine" || l.currency == "exalted";
        const std::string price = (l.stack > 1 && !offer ? std::to_string(l.stack) + " \xC3\x97 " : "") + Short(l.amount) + " " +
                                  (l.currency == "divine" ? "div" : l.currency == "exalted" ? "ex" : l.currency);
        const double unit = main ? 0.0 : ChaosValue(l.currency);
        if (unit > 0.0) {
            if (const std::string same = PriceText(l.amount * unit); !same.empty()) {
                ImGui::TextDisabled("%s", same.c_str());
                ImGui::SameLine();
            }
        }
        const Picture* picture = GetPicture(m_data->CurrencyImage(l.currency), em * 1.2f, em * 1.2f);
        const ImVec2 pos = ImGui::GetCursorScreenPos();
        const float right = pos.x + ImGui::GetContentRegionAvail().x;
        const float room = m_settings.pictures ? em * 1.4f : 0.0f;
        Widgets::Draw(ImVec2((std::max)(pos.x, right - room - Widgets::Measure(price).x), pos.y),
                      l.currency == "divine" ? IM_COL32(240, 212, 140, 255) : Widgets::kText, price);
        if (picture) DrawPicture(*picture, ImVec2(right - em * 0.6f, pos.y + em * 0.5f));
        ImGui::Dummy(ImVec2(1.0f, em));
    }

    void DrawListings(const SearchState& state) {
        const float em = ImGui::GetFontSize();
        const bool offers = state.exchange;
        std::vector<const Listing*> rows;
        for (const Listing& l : state.listings) rows.push_back(&l);
        if (offers) {   // two currencies: the site sorts each by itself
            std::map<std::string, double> units;
            for (const Listing* l : rows)
                if (!units.contains(l->currency)) units[l->currency] = ChaosValue(l->currency);
            std::stable_sort(rows.begin(), rows.end(), [&](const Listing* a, const Listing* b) {
                return a->amount * units[a->currency] < b->amount * units[b->currency];
            });
            rows.resize((std::min)(rows.size(), m_offers));
        }
        ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(6.0f, 4.0f));
        const bool scroll = rows.size() > kPage;
        const float height = scroll ? (em + 8.0f) * static_cast<float>(kPage + 1) : 0.0f;
        const ImGuiTableFlags flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | (scroll ? ImGuiTableFlags_ScrollY : 0);
        const Listing* hovered = nullptr;
        if (ImGui::BeginTable("##listings", offers ? 4 : 5, flags, ImVec2(0.0f, height))) {
            ImGui::TableSetupScrollFreeze(0, 1);
            ImGui::TableSetupColumn("price", ImGuiTableColumnFlags_WidthFixed, em * 9.4f);
            ImGui::TableSetupColumn("first", ImGuiTableColumnFlags_WidthFixed, em * (offers ? 3.4f : 2.0f));
            if (!offers) ImGui::TableSetupColumn("quality", ImGuiTableColumnFlags_WidthFixed, em * 2.0f);
            ImGui::TableSetupColumn("seller", ImGuiTableColumnFlags_WidthStretch);
            ImGui::TableSetupColumn("listed", ImGuiTableColumnFlags_WidthFixed, em * 3.6f);
            ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
            ImGui::TableNextColumn(); Right(I18n::Tr("column_price"), Widgets::kText);
            ImGui::TableNextColumn(); Right(I18n::Tr(offers ? I18n::Key("column_stock") : I18n::Key("column_item_level")), Widgets::kText);
            if (!offers) { ImGui::TableNextColumn(); Right(I18n::Tr("column_quality"), Widgets::kText); }
            ImGui::TableNextColumn(); Show(I18n::Tr("column_seller"));
            ImGui::TableNextColumn(); Right(I18n::Tr("column_listed"), Widgets::kText);
            for (const Listing* row : rows) {
                const Listing& l = *row;
                ImGui::PushID(row);
                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                const ImVec2 start = ImGui::GetCursorPos();
                ImGui::PushStyleColor(ImGuiCol_HeaderHovered, IM_COL32(58, 51, 40, 160));
                ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 8.0f));   // it reaches half of that further: no gap between rows
                const bool clicked = ImGui::Selectable("##row", false, ImGuiSelectableFlags_SpanAllColumns, ImVec2(0.0f, em));
                ImGui::PopStyleVar();
                ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) { hovered = row; ImGui::SetMouseCursor(ImGuiMouseCursor_Hand); }
                if (clicked) GoTo(l, state);
                ImGui::SetCursorPos(start);
                DrawPrice(l, offers);
                ImGui::TableNextColumn();
                Right(offers ? std::to_string(l.stack) : l.itemLevel > 0 ? std::to_string(l.itemLevel) : "", Widgets::kDim);
                if (!offers) { ImGui::TableNextColumn(); Right(std::to_string(l.quality) + "%", Widgets::kDim); }
                ImGui::TableNextColumn();
                ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(l.instant || l.online ? Widgets::kText : Widgets::kDim), "%s", l.account.c_str());
                ImGui::TableNextColumn(); Right(Age(l.indexed), Widgets::kDim);
                ImGui::PopID();
            }
            ImGui::EndTable();
        }
        ImGui::PopStyleVar();
        if (hovered) DrawListing(*hovered, offers);
    }

    static std::string TravelText(const TravelState& t) {
        using Problem = TravelState::Problem;
        const char* text = I18n::Tr("travel_working");
        switch (t.problem) {
        case Problem::None:     break;
        case Problem::Session:  text = I18n::Tr("travel_session"); break;
        case Problem::Gone:     text = I18n::Tr("travel_gone"); break;
        case Problem::NotInGame: text = I18n::Tr("travel_not_in_game"); break;
        case Problem::InDemand: text = I18n::Tr("travel_in_demand"); break;
        case Problem::League:   text = I18n::Tr("travel_league"); break;
        case Problem::Limited:  text = I18n::Tr("travel_limited"); break;
        case Problem::Blocked:  text = I18n::Tr("travel_blocked"); break;
        case Problem::NoAnswer: text = I18n::Tr("travel_no_answer"); break;
        case Problem::Refused:  text = I18n::Tr("travel_refused"); break;
        }
        return t.wait > 0 ? std::string(text) + " " + I18n::TrF("retry_in", { { "seconds", std::to_string(t.wait) } }) : std::string(text);
    }

    void DrawTravel() const {
        using Problem = TravelState::Problem;
        const TravelState t = m_service->Travelling();
        if (t.status == TravelState::Status::Idle || t.status == TravelState::Status::Done) return;
        ImGui::PushTextWrapPos(0.0f);
        ImGui::PushStyleColor(ImGuiCol_Text, t.problem == Problem::None ? Widgets::kGood : Widgets::kWarn);
        Show(TravelText(t));
        ImGui::PopStyleColor();
        if (t.problem == Problem::Refused && !t.detail.empty()) ImGui::TextDisabled("%s", t.detail.c_str());
        ImGui::PopTextWrapPos();
    }

    // The listed item itself, beside the cursor.
    void DrawListing(const Listing& l, bool offer) const {
        using namespace Widgets;
        const float em = ImGui::GetFontSize();
        ImGui::BeginTooltip();
        const auto line = [&](const std::string& text, ImU32 color) {
            ImGui::PushTextWrapPos(em * 24.0f);
            ImGui::PushStyleColor(ImGuiCol_Text, color);
            Show(text);
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
        };
        if (const Picture* picture = GetPicture(l.icon, em * 5.0f, em * 7.0f)) {
            const ImVec2 pos = ImGui::GetCursorScreenPos();
            DrawPicture(*picture, ImVec2(pos.x + em * 2.5f, pos.y + picture->height * 0.5f));
            ImGui::Dummy(ImVec2(em * 5.0f, picture->height));
            ImGui::SameLine(0.0f, em * 0.8f);
        }
        ImGui::BeginGroup();
        const Rarity rarity = l.rarity == "Unique" ? Rarity::Unique : l.rarity == "Rare" ? Rarity::Rare : l.rarity == "Magic" ? Rarity::Magic : Rarity::Normal;
        if (!l.name.empty()) line(l.name, ImGui::GetColorU32(RarityColor(rarity)));
        if (!l.base.empty()) line(l.base, ImGui::GetColorU32(RarityColor(rarity)));
        for (const std::string& property : l.properties) line(property, kDim);
        for (const ListedMod& mod : l.mods) {
            const std::string type = TypeText(mod.type);
            line((mod.tier.empty() ? "" : mod.tier + "  ") + mod.text + (type.empty() ? "" : "  (" + type + ")"),
                 mod.type == "rune" || mod.type == "enchant" ? kRune : kMod);
        }
        if (l.corrupted) line(I18n::Tr("item_corrupted"), kBad);
        line(l.account + " - " + (l.instant ? I18n::Tr("listing_instant") : l.online ? I18n::Tr("listing_online") : I18n::Tr("listing_offline")), kFaint);
        if (const TravelState t = m_service->Travelling(); !l.id.empty() && t.id == l.id && t.status != TravelState::Status::Idle)
            line(TravelText(t), t.problem == TravelState::Problem::None ? kGood : kWarn);
        else line(I18n::Tr(offer ? I18n::Key("click_exchange") : CanTravel(l) ? I18n::Key("click_travel") : I18n::Key("click_site")), kGold);
        ImGui::EndGroup();
        ImGui::EndTooltip();
    }

    static constexpr float kBoundsWidth = 8.4f;   // in font heights
    static constexpr size_t kPage = 10;           // rows of a table without scrolling

    Settings m_settings;
    bool m_settingsLoaded = false;
    std::unique_ptr<DataStore> m_store;
    std::unique_ptr<TradeService> m_service;
    std::unique_ptr<Trends> m_trends;
    std::unique_ptr<Images> m_images;
    std::unique_ptr<ItemCopier> m_copier;

    struct Row { size_t filter; float top, bottom; };

    bool m_open = false;
    bool m_place = false;                  // the window goes to its place on the next frame
    bool m_holding = false;                // and is held there
    int  m_settled = 0;                    // frames since the results came
    std::string m_session;                 // the login for the travel; empty without one
    std::string m_sessionTyped;
    const char* m_sessionProblem = nullptr;
    bool m_travelling = false;             // to the seller of a listing on the screen
    std::optional<Edit> m_edit;            // the box typed into
    bool m_editDrawn = false;
    bool m_mouseWasDown = false;
    bool m_showMinor = false;
    Area m_window{}, m_bounds{};           // the two windows on the last frame
    std::vector<Row> m_rows;               // the item's lines on this frame, for the bounds beside them
    const char* m_problem = nullptr;       // text key: why there is no item to show

    std::optional<std::string> m_waitingText;   // copied before the tables were loaded

    std::shared_ptr<const GameData> m_data;     // what m_item points into
    Item m_item;
    std::string m_text;                    // what m_item was read from
    bool m_translated = false;             // it is shown in the game's language, which is not English
    std::string m_otherBase;               // clicked on this frame, of m_item.otherBases
    std::vector<std::string> m_uniques;    // what an unidentified unique can be
    bool m_naming = false;                 // the host is asked which one it is
    bool m_recognised = false;             // and knew
    ULONGLONG m_namingSince = 0;
    SearchState m_state;                   // the service's, as of the last frame
    unsigned m_stateSeen = 0;
    std::string m_listingIcon;             // the item's picture in the listings
    size_t m_offers = kPage;               // how many offers of a currency are shown
    bool m_repairSeen = false;
    std::vector<Filter> m_filters;
    SearchOptions m_options;
    std::vector<Profile> m_profiles;       // those the item has
    Profile m_profile = Profile::Quick;
    int m_margin = 10;                     // percent, of the item's template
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
    "1.5.0",
    "cleo-dev",
    "Press Alt+E over an item to see its price and the cheapest trade listings without leaving the game.")
