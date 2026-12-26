// What the game writes around an item's numbers, in one of its languages.
#pragma once

#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// The names of data/lang/<code>.json (tools/build_data.py) and their English texts.
#define PRICECHECK_WORDS(X)                                                                              \
    X(itemClass, "Item Class")           X(rarity, "Rarity")                                             \
    X(itemLevel, "Item Level")           X(gemLevel, "Level")                                            \
    X(stackSize, "Stack Size")           X(sockets, "Sockets")                                           \
    X(quality, "Quality")                X(physicalDamage, "Physical Damage")                            \
    X(elementalDamage, "Elemental Damage") X(fireDamage, "Fire Damage")                                  \
    X(coldDamage, "Cold Damage")         X(lightningDamage, "Lightning Damage")                          \
    X(chaosDamage, "Chaos Damage")       X(critChance, "Critical Hit Chance")                            \
    X(attackSpeed, "Attacks per Second") X(reloadTime, "Reload Time")                                    \
    X(armour, "Armour")                  X(evasion, "Evasion Rating")                                    \
    X(energyShield, "Energy Shield")     X(ward, "Runic Ward")                                           \
    X(block, "Block chance")             X(spirit, "Spirit")                                             \
    X(required, "Requires")              X(level, "Level")                                               \
    X(grantsSkill, "Grants Skill")       X(revives, "Revives Available")                                 \
    X(packSize, "Pack Size")             X(dropRarity, "Item Rarity")                                    \
    X(monsterRarity, "Monster Rarity")   X(monsterEffect, "Monster Effectiveness")                       \
    X(waystoneChance, "Waystone Drop Chance")                                                            \
    X(normal, "Normal") X(quest, "Quest") X(magic, "Magic") X(rare, "Rare") X(unique, "Unique")          \
    X(currency, "Currency") X(gem, "Gem")                                                                \
    X(corrupted, "Corrupted")            X(twiceCorrupted, "Twice Corrupted")                            \
    X(unmodifiable, "Unmodifiable")      X(mirrored, "Mirrored")                                         \
    X(sanctified, "Sanctified")          X(fracturedItem, "Fractured Item")                              \
    X(unidentified, "Unidentified")      X(cannotUse, "You cannot use this item")                        \
    X(unscalable, "\xE2\x80\x94 Unscalable Value")                                                       \
    X(prefix, "Prefix") X(suffix, "Suffix") X(implicit, "Implicit") X(enhancement, "Enhancement")        \
    X(corruption, "Corruption Enhancement") X(crafted, "Crafted") X(fractured, "Fractured")              \
    X(desecrated, "Desecrated")          X(tier, "Tier")

struct Words {
    std::string code = "en";            // as in lang/: "pt_BR"
#define X(name, english) std::string name = english;
    PRICECHECK_WORDS(X)
#undef X
    // What can stand before and after the name of a superior or exceptional base.
    std::vector<std::pair<std::string, std::string>> qualities{ { "Superior ", "" }, { "Exceptional ", "" } };

    // Throws when one is missing.
    void Set(const std::string& languageCode, const std::map<std::string, std::string>& texts);
};

// The language of a text copied from the game, by its first line: "en", "pt_BR", ...; "" when it is
// no item. The languages of kGameLanguages.
std::string LanguageOf(const std::string& text);

extern const char* const kGameLanguages[9];   // English first

// "+1.5" -> 1.5, by the start of the text; nothing when no number stands there. With a decimal point
// whatever the locale: the host program can set one that has a comma.
std::optional<double> ToNumber(std::string_view text);

// A line as the tables have it: plain spaces, no filler, no "<size:37>{...}" markup.
std::string CleanLine(std::string line);
