// The stat and item tables of data/*.json (tools/build_data.py), indexed for the parser.
// Immutable once loaded, so any thread may read a loaded instance.
#pragma once

#include "Words.h"

#include <deque>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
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

struct ItemIcon {
    std::string path;                           // on the game's image server
    int width = 1, height = 1;                  // in inventory cells
};

class GameData {
public:
    // Throws std::exception with a readable text when a file is missing or malformed. Only the
    // pictures may be missing.
    void Load(const std::filesystem::path& folder);

    // Adds what the game writes in another language, from a data/lang/<code>.json. One at a time;
    // English always works. Throws like Load, and changes nothing then. Before the merges below.
    void LoadLanguage(const std::filesystem::path& file);
    const std::string& Language() const { return m_words.code; }     // "en" without one
    const Words& WordsOf(const std::string& language) const;         // the English ones for any other

    // Adds what the trade site's own lists have and the tables lack: modifiers, items and
    // currencies of a patch the tables do not know yet. Each throws when its text is not that list,
    // and changes nothing then.
    void MergeOfficialStats(const std::string& json);
    void MergeOfficialItems(const std::string& json);
    void MergeOfficialCurrencies(const std::string& json);

    // False for a stat id the trade site no longer has: it refuses a whole search for one.
    bool SiteKnows(const std::string& tradeId) const { return m_officialIds.empty() || m_officialIds.contains(tradeId); }

    // `text` in English or, unless `language` is "en", as the loaded language writes it.
    const std::vector<StatMatch>* FindStat(const std::string& text, const std::string& language = "en") const;
    const ItemInfo* FindItem(char ns, const std::string& name) const;            // by its English name
    // The items a translated name stands for: two bases can have the same one. A name the game does
    // not translate is found too.
    std::vector<const ItemInfo*> FindTranslated(char ns, const std::string& name) const;
    std::string Translated(char ns, const std::string& name) const;              // the English name when there is none
    std::string TranslatedStat(const std::string& tradeId) const;                // "+#% total ..."; "" when there is none
    std::string EnglishClass(const std::string& itemClass) const;                // itself when unknown
    const ItemInfo* FindByTradeTag(const std::string& tag) const;
    const ItemIcon* FindIcon(char ns, const std::string& name) const;
    std::string CurrencyImage(const std::string& tag) const;    // "" when unknown
    std::string CurrencyGroup(const std::string& tag) const;    // the site's group: "Runes"
    std::vector<std::string> UniquesOf(const std::string& base) const;

private:
    void AddItem(ItemInfo info);

    std::deque<StatInfo> m_stats;               // its elements stay in place when it grows
    std::vector<ItemInfo> m_items;
    std::unordered_map<std::string, std::vector<StatMatch>> m_statByText;
    std::unordered_map<std::string, size_t> m_itemByName;   // ns + name
    std::unordered_map<std::string, size_t> m_itemByTag;
    std::unordered_map<std::string, ItemIcon> m_icons;      // ns + name
    struct Currency { std::string image, group; };
    std::unordered_map<std::string, Currency> m_currencies; // by trade tag
    std::unordered_set<std::string> m_officialIds;

    // The loaded language.
    Words m_words;
    std::unordered_map<std::string, std::vector<StatMatch>> m_statByTranslation;
    std::unordered_map<std::string, std::vector<std::string>> m_itemByTranslation;   // ns + name -> English names
    std::unordered_map<std::string, std::string> m_translations;    // ns + English name -> name
    std::unordered_map<std::string, std::string> m_statTexts;       // trade id of a total -> text
    std::map<std::string, std::string> m_classes;
};

bool IsWeapon(std::string_view category);
bool IsArmour(std::string_view category);
// The category of a "Item Class:" line, for a base the tables do not have; "" for other classes.
std::string CategoryOfClass(const std::string& itemClass);
// The trade site's category id ("weapon.bow"), or "" when the category has none.
std::string TradeCategory(const std::string& category);
