// Turns the text the game copies with Ctrl+Alt+C, in English or in the language loaded, into an Item.
#pragma once

#include "GameData.h"

#include <string>
#include <vector>

enum class Rarity { None, Normal, Magic, Rare, Unique, Currency, Gem };

struct ParsedStat {
    std::string text;                 // the line as copied, without roll ranges and tags
    std::string english;              // what it says in English; "" when the line is not in the stat table
    std::string type;                 // "explicit", "implicit", "fractured", "rune", ...
    char affix = 0;                   // 'P' prefix, 'S' suffix, 0 = neither or not stated
    int  tier = 0;                    // 0 = not stated
    int  roll = -1;                   // 0 worst to 100 best within the modifier's range; -1 = no range
    const StatInfo* stat = nullptr;   // nullptr: the line is not in the stat table
    std::string tradeId;
    bool   hasValue = false;
    double value = 0.0;               // signed for the stat ("30% reduced" of "increased" = -30)
    bool   decimals = false;
};

struct Item {
    Rarity rarity = Rarity::None;
    std::string name;                 // "Oblivion Strike"; the base for an item without own name
    std::string base;                 // "Rider Bow"; both in English where the tables know them
    std::string language = "en";      // of the text
    std::string shownName, shownBase; // as the text has them
    std::vector<std::string> otherBases;   // in English: what the same translated name can stand for too
    std::string category;             // GameData category; "" when neither base nor item class tells it
    std::string tradeTag;
    bool known = false;               // name or base was found in the item table
    bool knownBase = false;

    int  itemLevel = 0;
    int  quality = 0;
    int  gemLevel = 0;
    int  requiredLevel = 0;
    int  sockets = 0;
    int  stack = 1;
    bool corrupted = false;
    bool mirrored = false;
    bool fractured = false;
    bool twiceCorrupted = false;
    bool sanctified = false;
    bool identified = true;

    double physicalDamage = 0.0;      // average per hit
    double elementalDamage = 0.0;
    double chaosDamage = 0.0;
    double attacksPerSecond = 0.0;
    double critChance = 0.0;
    double reloadTime = 0.0;
    int armour = 0, evasion = 0, energyShield = 0, ward = 0, block = 0, spirit = 0;

    // Of a waystone, in percent but for the revives; -1 = not stated.
    int revives = -1, packSize = -1, dropRarity = -1, monsterRarity = -1, monsterEffect = -1, waystoneChance = -1;

    std::vector<ParsedStat> stats;
    int prefixes = 0, suffixes = 0;   // modifiers, not lines

    double PhysicalDps() const { return physicalDamage * attacksPerSecond; }
    double ElementalDps() const { return elementalDamage * attacksPerSecond; }
    double TotalDps() const { return (physicalDamage + elementalDamage + chaosDamage) * attacksPerSecond; }
};

// Whether a clipboard text is an item copied from the game.
bool LooksLikeItem(const std::string& text);

// False when the text is not an item, or is in a language `data` has not loaded. `base` settles
// which one a translated name stands for: one of Item::otherBases.
bool ParseItem(const std::string& text, const GameData& data, Item& item, const std::string& base = "");
