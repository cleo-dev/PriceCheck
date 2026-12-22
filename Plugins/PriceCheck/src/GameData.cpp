#include "GameData.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>

using nlohmann::json;

namespace {

json ReadJson(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("missing " + path.filename().string());
    return json::parse(file);
}

}  // namespace

void GameData::Load(const std::filesystem::path& folder) {
    const json stats = ReadJson(folder / "stats.json");
    const json items = ReadJson(folder / "items.json");

    for (const json& s : stats) {
        StatInfo& info = m_stats.emplace_back();
        info.ref = s.at("r").get<std::string>();
        info.ids = s.at("t").get<std::map<std::string, std::string>>();
        info.better = s.at("b").get<int>();
        info.decimals = s.contains("d");
        info.option = s.contains("o");
        info.inverted = s.contains("i");
        info.local = s.contains("l");
        if (const auto c = s.find("c"); c != s.end()) {
            if (c->is_string()) info.condition = c->get<std::string>();
            else info.conditionByType = c->get<std::map<std::string, std::string>>();
        }
        for (const json& m : s.at("m")) {
            StatMatch match;
            match.stat = &info;
            if (!m.at(1).is_null()) match.constant = m.at(1).get<double>();
            match.negate = m.at(2).get<int>() != 0;
            m_statByText[m.at(0).get<std::string>()].push_back(match);
        }
    }

    for (const json& i : items) {
        ItemInfo info;
        info.ns = i.at(0).get<std::string>().at(0);
        info.name = i.at(1).get<std::string>();
        info.category = i.at(2).get<std::string>();
        info.tradeTag = i.at(3).get<std::string>();
        info.uniqueBase = i.at(4).get<std::string>();
        AddItem(std::move(info));
    }

    try {
        const json icons = ReadJson(folder / "icons.json");
        for (const auto& [name, icon] : icons.items())
            m_icons[name] = { icon.at(0).get<std::string>(), icon.at(1).get<int>(), icon.at(2).get<int>() };
    } catch (const std::exception&) {
        m_icons.clear();   // the listings bring the pictures too
    }
}

void GameData::AddItem(ItemInfo info) {
    const size_t index = m_items.size();
    m_itemByName.emplace(info.ns + info.name, index);
    if (!info.tradeTag.empty()) m_itemByTag.emplace(info.tradeTag, index);
    m_items.push_back(std::move(info));
}

void GameData::MergeOfficialStats(const std::string& text) {
    struct Entry { std::string id, text; };
    std::vector<Entry> entries;
    const json answer = json::parse(text);
    for (const json& group : answer.at("result"))
        for (const json& e : group.at("entries")) entries.push_back({ e.at("id").get<std::string>(), e.at("text").get<std::string>() });
    if (entries.size() < 1000) throw std::runtime_error("the stat list is incomplete");

    std::unordered_set<std::string> ours;
    for (const StatInfo& s : m_stats)
        for (const auto& [type, id] : s.ids) ours.insert(id.substr(0, id.find('|')));
    m_officialIds.clear();
    for (Entry& e : entries) {
        const std::string plain = e.id.substr(0, e.id.find('|'));
        m_officialIds.insert(e.id);
        m_officialIds.insert(plain);
        const std::string type = e.id.substr(0, e.id.find('.'));
        if (ours.contains(plain) || type == "pseudo") continue;

        // The site writes "+#% to Fire Resistance (Local)" for the tables' "#% to Fire Resistance".
        constexpr std::string_view kLocal = " (Local)";
        const bool local = e.text.ends_with(kLocal);
        if (local) e.text.resize(e.text.size() - kLocal.size());
        for (size_t at = e.text.find("+#"); at != std::string::npos; at = e.text.find("+#", at)) e.text.erase(at, 1);
        std::vector<StatMatch>& matches = m_statByText[e.text];
        if (matches.size() == 1 && matches[0].stat->local == local && !matches[0].stat->option && e.id == plain) {
            for (StatInfo& s : m_stats)   // a known text, now also on another kind of modifier
                if (&s == matches[0].stat) s.ids.emplace(type, e.id);
            continue;
        }
        StatInfo& info = m_stats.emplace_back();
        info.ref = e.text;
        info.ids[type] = e.id;
        info.local = local;
        StatMatch match;
        match.stat = &info;
        matches.push_back(match);
    }
}

void GameData::MergeOfficialItems(const std::string& text) {
    std::vector<ItemInfo> found;
    size_t count = 0;
    const json answer = json::parse(text);
    for (const json& group : answer.at("result")) {
        const char ns = group.at("id") == "gem" ? 'G' : 'I';
        for (const json& e : group.at("entries")) {
            ++count;
            ItemInfo info;
            info.ns = ns;
            info.name = e.at("type").get<std::string>();
            found.push_back(info);
            if (!e.contains("name")) continue;
            info.ns = 'U';
            info.uniqueBase = info.name;
            info.name = e["name"].get<std::string>();
            found.push_back(info);
        }
    }
    if (count < 1000) throw std::runtime_error("the item list is incomplete");
    for (ItemInfo& info : found)
        if (!m_itemByName.contains(info.ns + info.name)) AddItem(std::move(info));
}

void GameData::MergeOfficialCurrencies(const std::string& text) {
    std::vector<ItemInfo> found;
    std::unordered_map<std::string, Currency> currencies;
    const json answer = json::parse(text);
    for (const json& group : answer.at("result")) {
        for (const json& e : group.at("entries")) {
            const std::string tag = e.at("id").get<std::string>();
            const auto image = e.find("image");
            currencies[tag] = { image != e.end() && image->is_string() ? image->get<std::string>() : "", group.at("id").get<std::string>() };
            ItemInfo info;
            info.name = e.at("text").get<std::string>();
            info.tradeTag = tag;
            found.push_back(std::move(info));
        }
    }
    if (currencies.size() < 100) throw std::runtime_error("the currency list is incomplete");
    m_currencies = std::move(currencies);
    for (ItemInfo& info : found)
        if (!m_itemByName.contains('I' + info.name) && !m_itemByName.contains('G' + info.name) && !m_itemByTag.contains(info.tradeTag))
            AddItem(std::move(info));
}

const std::vector<StatMatch>* GameData::FindStat(const std::string& text) const {
    const auto it = m_statByText.find(text);
    return it == m_statByText.end() ? nullptr : &it->second;
}

const ItemInfo* GameData::FindItem(char ns, const std::string& name) const {
    const auto it = m_itemByName.find(ns + name);
    return it == m_itemByName.end() ? nullptr : &m_items[it->second];
}

const ItemInfo* GameData::FindByTradeTag(const std::string& tag) const {
    const auto it = m_itemByTag.find(tag);
    return it == m_itemByTag.end() ? nullptr : &m_items[it->second];
}

const ItemIcon* GameData::FindIcon(char ns, const std::string& name) const {
    const auto it = m_icons.find(ns + name);
    return it == m_icons.end() ? nullptr : &it->second;
}

std::string GameData::CurrencyImage(const std::string& tag) const {
    const auto it = m_currencies.find(tag);
    return it == m_currencies.end() ? std::string() : it->second.image;
}

std::string GameData::CurrencyGroup(const std::string& tag) const {
    const auto it = m_currencies.find(tag);
    return it == m_currencies.end() ? std::string() : it->second.group;
}

std::vector<std::string> GameData::UniquesOf(const std::string& base) const {
    std::vector<std::string> names;
    for (const ItemInfo& i : m_items)
        if (i.ns == 'U' && i.uniqueBase == base && std::find(names.begin(), names.end(), i.name) == names.end()) names.push_back(i.name);
    std::sort(names.begin(), names.end());
    return names;
}

std::string CategoryOfClass(const std::string& itemClass) {
    static const std::unordered_map<std::string, std::string> table = {
        { "Amulets", "Amulet" }, { "Belts", "Belt" }, { "Rings", "Ring" }, { "Body Armours", "Body Armour" },
        { "Boots", "Boots" }, { "Gloves", "Gloves" }, { "Helmets", "Helmet" }, { "Quivers", "Quiver" },
        { "Shields", "Shield" }, { "Targes", "Targe" }, { "Foci", "Focus" }, { "Bucklers", "Buckler" }, { "Bows", "Bow" }, { "Claws", "Claw" },
        { "Daggers", "Dagger" }, { "One Hand Axes", "One Hand Axe" }, { "One Hand Maces", "One Hand Mace" },
        { "One Hand Swords", "One Hand Sword" }, { "Sceptres", "Sceptre" }, { "Staves", "Staff" }, { "Traps", "TrapTool" },
        { "Two Hand Axes", "Two Hand Axe" }, { "Two Hand Maces", "Two Hand Mace" }, { "Two Hand Swords", "Two Hand Sword" },
        { "Wands", "Wand" }, { "Quarterstaves", "Warstaff" }, { "Crossbows", "Crossbow" }, { "Spears", "Spear" },
        { "Flails", "Flail" }, { "Talismans", "Talisman" }, { "Jewels", "Jewel" }, { "Waystones", "Map" }, { "Tablet", "TowerAugment" },
    };
    const auto it = table.find(itemClass);
    return it == table.end() ? std::string() : it->second;
}

// The trade site's category of each item category that carries modifiers.
static const std::unordered_map<std::string, std::string>& CategoryTable() {
    static const std::unordered_map<std::string, std::string> table = {
        { "Amulet", "accessory.amulet" },        { "Belt", "accessory.belt" },
        { "Ring", "accessory.ring" },            { "Body Armour", "armour.chest" },
        { "Boots", "armour.boots" },             { "Gloves", "armour.gloves" },
        { "Helmet", "armour.helmet" },           { "Quiver", "armour.quiver" },
        { "Shield", "armour.towershield" },      { "Targe", "armour.targe" },
        { "CrestShield", "armour.crestshield" }, { "Focus", "armour.focus" },
        { "Buckler", "armour.buckler" },         { "Bow", "weapon.bow" },
        { "Claw", "weapon.claw" },               { "Dagger", "weapon.dagger" },
        { "One Hand Axe", "weapon.oneaxe" },     { "One Hand Mace", "weapon.onemace" },
        { "One Hand Sword", "weapon.onesword" }, { "Sceptre", "weapon.sceptre" },
        { "Staff", "weapon.staff" },             { "TrapTool", "weapon.trap" },
        { "Two Hand Axe", "weapon.twoaxe" },     { "Two Hand Mace", "weapon.twomace" },
        { "Two Hand Sword", "weapon.twosword" }, { "Wand", "weapon.wand" },
        { "Warstaff", "weapon.warstaff" },       { "Crossbow", "weapon.crossbow" },
        { "Spear", "weapon.spear" },             { "Flail", "weapon.flail" },
        { "Talisman", "weapon.talisman" },       { "Jewel", "jewel" },
    };
    return table;
}

std::string TradeCategory(const std::string& category) {
    const auto it = CategoryTable().find(category);
    return it == CategoryTable().end() ? std::string() : it->second;
}

bool IsWeapon(std::string_view category) {
    return TradeCategory(std::string(category)).starts_with("weapon.");
}

bool IsArmour(std::string_view category) {
    return category != "Quiver" && TradeCategory(std::string(category)).starts_with("armour.");
}
