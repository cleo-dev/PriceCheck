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

    // m_statByText points into m_stats: it must not grow after this.
    m_stats.reserve(stats.size());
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

    m_items.reserve(items.size());
    for (const json& i : items) {
        ItemInfo info;
        info.ns = i.at(0).get<std::string>().at(0);
        info.name = i.at(1).get<std::string>();
        info.category = i.at(2).get<std::string>();
        info.tradeTag = i.at(3).get<std::string>();
        info.uniqueBase = i.at(4).get<std::string>();
        const size_t index = m_items.size();
        m_itemByName.emplace(info.ns + info.name, index);
        if (!info.tradeTag.empty()) m_itemByTag.emplace(info.tradeTag, index);
        m_items.push_back(std::move(info));
    }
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
