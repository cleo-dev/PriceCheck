// The stat and item tables of data/*.json (tools/build_data.py), indexed for the parser.
// Immutable once loaded, so any thread may read a loaded instance.
#pragma once

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

struct StatInfo {
    std::string ref;                            // "#% increased Movement Speed"
    std::map<std::string, std::string> ids;     // modifier type -> trade stat id
    int  better = 1;                            // 1 higher, -1 lower, 0 neither
    bool decimals = false;
    bool option = false;                        // the value is an option of the id ("id|value")
    bool inverted = false;                      // the trade site states the opposite sign
    bool local = false;                         // changes the item's own damage / defences
    std::string condition;                      // category, WEAPON, ARMOUR, rarity or item name
    std::map<std::string, std::string> conditionByType;
};

struct StatMatch {
    const StatInfo* stat = nullptr;
    std::optional<double> constant;             // the value a text without a number stands for
    bool negate = false;                        // "reduced" for an "increased" stat
};

struct ItemInfo {
    char ns = 'I';                              // I item, G gem, U unique
    std::string name;
    std::string category;                       // "Ring", "Two Hand Mace", ...; empty for a unique
    std::string tradeTag;                       // "divine"; empty when not exchangeable
    std::string uniqueBase;
};

class GameData {
public:
    // Throws std::exception with a readable text when a file is missing or malformed.
    void Load(const std::filesystem::path& folder);

    const std::vector<StatMatch>* FindStat(const std::string& text) const;
    const ItemInfo* FindItem(char ns, const std::string& name) const;
    const ItemInfo* FindByTradeTag(const std::string& tag) const;

private:
    std::vector<StatInfo> m_stats;
    std::vector<ItemInfo> m_items;
    std::unordered_map<std::string, std::vector<StatMatch>> m_statByText;
    std::unordered_map<std::string, size_t> m_itemByName;   // ns + name
    std::unordered_map<std::string, size_t> m_itemByTag;
};

bool IsWeapon(std::string_view category);
bool IsArmour(std::string_view category);
// The trade site's category id ("weapon.bow"), or "" when the category has none.
std::string TradeCategory(const std::string& category);
