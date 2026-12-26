#include "TradeQuery.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <unordered_map>
#include <utility>

using nlohmann::json;

double WorseBy(double value, double percent, bool upperBound, bool decimals) {
    const double size = std::fabs(value);
    const double scale = !decimals || size >= 10.0 ? 1.0 : size < 2.3 ? 100.0 : 10.0;
    const double moved = value + size * percent / 100.0 * (upperBound ? 1.0 : -1.0);
    // To the nearest step, a half to the worse side: "+1 Projectile" must not become "at least 0".
    constexpr double kHalf = 0.5 - 1e-9;
    return (upperBound ? std::floor(moved * scale + 1.0 - kHalf) : std::ceil(moved * scale - 1.0 + kHalf)) / scale;
}

double AtFullQuality(double value, int quality) {
    return quality >= 20 ? value : value * 1.2 / (1.0 + quality / 100.0);
}

namespace {

// What one line adds to the site's totals.
struct Part { int elemental = 0, chaos = 0, attributes = 0, strength = 0, intelligence = 0, life = 0, mana = 0, shield = 0; };

const Part* PartOf(const ParsedStat& s) {
    static const std::unordered_map<std::string, Part> table = {
        { "#% to Fire Resistance", { .elemental = 1 } },
        { "#% to Cold Resistance", { .elemental = 1 } },
        { "#% to Lightning Resistance", { .elemental = 1 } },
        { "#% to all Elemental Resistances", { .elemental = 3 } },
        { "#% to Fire and Cold Resistances", { .elemental = 2 } },
        { "#% to Fire and Lightning Resistances", { .elemental = 2 } },
        { "#% to Cold and Lightning Resistances", { .elemental = 2 } },
        { "#% to Fire and Chaos Resistances", { .elemental = 1, .chaos = 1 } },
        { "#% to Cold and Chaos Resistances", { .elemental = 1, .chaos = 1 } },
        { "#% to Lightning and Chaos Resistances", { .elemental = 1, .chaos = 1 } },
        { "#% to Chaos Resistance", { .chaos = 1 } },
        { "# to Strength", { .attributes = 1, .strength = 1 } },
        { "# to Dexterity", { .attributes = 1 } },
        { "# to Intelligence", { .attributes = 1, .intelligence = 1 } },
        { "# to Strength and Dexterity", { .attributes = 2, .strength = 1 } },
        { "# to Strength and Intelligence", { .attributes = 2, .strength = 1, .intelligence = 1 } },
        { "# to Dexterity and Intelligence", { .attributes = 2, .intelligence = 1 } },
        { "# to all Attributes", { .attributes = 3, .strength = 1, .intelligence = 1 } },
        { "# to maximum Life", { .life = 1 } },
        { "# to maximum Mana", { .mana = 1 } },
        { "# to maximum Energy Shield", { .shield = 1 } },
    };
    if (!s.stat || !s.hasValue || s.stat->local || s.tradeId.empty()) return nullptr;
    const auto it = table.find(s.stat->ref);
    return it == table.end() ? nullptr : &it->second;
}

// "+120% total Elemental Resistance": buyers look at sums, not at which line gives what. The lines
// a total counts are no part of the usual searches then.
std::vector<Filter> Totals(const Item& item, std::vector<Filter>& lines) {
    double elemental = 0, chaos = 0, attributes = 0, life = 0, mana = 0, shield = 0;
    int chaosLines = 0;
    bool hasLife = false, hasMana = false;
    std::vector<const Part*> parts;
    for (const ParsedStat& s : item.stats) {
        const Part* p = PartOf(s);
        parts.push_back(p);
        if (!p) continue;
        elemental += p->elemental * s.value;
        chaos += p->chaos * s.value;
        chaosLines += p->chaos;
        attributes += p->attributes * s.value;
        life += (p->life + 2 * p->strength) * s.value;          // a point of an attribute gives 2
        mana += (p->mana + 2 * p->intelligence) * s.value;
        shield += p->shield * s.value;
        hasLife = hasLife || p->life;
        hasMana = hasMana || p->mana;
    }
    std::vector<Filter> totals;
    const auto add = [&](bool wanted, const char* id, double value, const char* before, const char* after) {
        if (!wanted || value <= 0.0) return false;
        Filter f;
        f.id = std::string("pseudo.pseudo_total_") + id;
        f.text = before + std::to_string(static_cast<int>(std::lround(value))) + after;
        f.type = "pseudo";
        f.usual = f.hasValue = true;
        f.value = f.shown = value;
        totals.push_back(std::move(f));
        return true;
    };
    const bool totalLife = add(hasLife, "life", life, "+", " total maximum Life");
    const bool totalMana = add(hasMana, "mana", mana, "+", " total maximum Mana");
    const bool totalShield = add(true, "energy_shield", shield, "+", " total maximum Energy Shield");
    const bool totalElemental = add(true, "elemental_resistance", elemental, "+", "% total Elemental Resistance");
    const bool totalChaos = add(chaosLines > 1, "chaos_resistance", chaos, "+", "% total to Chaos Resistance");
    const bool totalAttributes = add(true, "attributes", attributes, "+", " total to Attributes");
    for (size_t i = 0; i < parts.size(); ++i) {
        const Part* p = parts[i];
        if (!p) continue;
        const bool chaosCounted = !p->chaos || totalChaos;
        if ((p->elemental && totalElemental && chaosCounted) || (p->chaos && !p->elemental && totalChaos) || (p->attributes && totalAttributes) ||
            (p->life && totalLife) || (p->mana && totalMana) || (p->shield && totalShield))
            lines[i].usual = false;
    }
    return totals;
}

}  // namespace

std::vector<Filter> BuildFilters(const Item& item) {
    std::vector<Filter> filters;
    const bool unique = item.rarity == Rarity::Unique;
    const bool waystone = item.category == "Map";
    const auto property = [&](const char* id, const char* key, double value, bool usual, bool decimals = false, double shown = 0.0,
                              bool zero = false) {
        if (value < 0.0 || (value == 0.0 && !zero)) return;
        Filter f;
        f.kind = Filter::Kind::Property;
        f.id = id;
        f.text = key;
        f.usual = usual && !unique;
        f.hasValue = true;
        f.value = value;
        f.shown = shown > 0.0 ? shown : value;
        f.decimals = decimals;
        filters.push_back(std::move(f));
    };
    const auto withQuality = [&](const char* id, const char* key, double value, bool usual) {
        property(id, key, std::round(AtFullQuality(value, item.quality)), usual, false, value);
    };

    property("type_filters.ilvl", "prop_item_level", item.itemLevel, false);
    if (item.rarity == Rarity::Gem) property("misc_filters.gem_sockets", "prop_gem_sockets", item.sockets, true);
    else property("equipment_filters.rune_sockets", "prop_sockets", item.sockets, false);
    property("misc_filters.gem_level", "prop_gem_level", item.gemLevel, true);
    property("type_filters.quality", "prop_quality", item.quality, false);
    // A weapon is priced by its damage, whatever modifiers make it.
    const bool physical = item.TotalDps() > 0.0 && item.PhysicalDps() >= item.TotalDps() * 0.8;
    const double physicalDps = AtFullQuality(item.PhysicalDps(), item.quality);
    property("equipment_filters.dps", "prop_dps", item.TotalDps() - item.PhysicalDps() + physicalDps, !physical, false, item.TotalDps());
    property("equipment_filters.pdps", "prop_pdps", physicalDps, physical, false, item.PhysicalDps());
    property("equipment_filters.edps", "prop_edps", item.ElementalDps(), false);
    property("equipment_filters.crit", "prop_crit", item.critChance, false, true);
    property("equipment_filters.aps", "prop_aps", item.attacksPerSecond, false, true);
    property("equipment_filters.reload_time", "prop_reload", item.reloadTime, false, true);
    if (!filters.empty() && filters.back().id == "equipment_filters.reload_time") filters.back().lowIsBest = true;
    withQuality("equipment_filters.ar", "prop_armour", item.armour, true);
    withQuality("equipment_filters.ev", "prop_evasion", item.evasion, true);
    withQuality("equipment_filters.es", "prop_energy_shield", item.energyShield, true);
    property("equipment_filters.ward", "prop_ward", item.ward, true);
    property("equipment_filters.block", "prop_block", item.block, false);
    property("equipment_filters.spirit", "prop_spirit", item.spirit, true);
    // Hardly any waystone matches in every number: these two are what most are bought for.
    property("map_filters.map_iir", "prop_map_rarity", item.dropRarity, true);
    property("map_filters.map_packsize", "prop_map_pack", item.packSize, true);
    property("map_filters.map_rare_monsters", "prop_map_monster_rarity", item.monsterRarity, false);
    property("map_filters.map_magic_monsters", "prop_map_monster_effect", item.monsterEffect, false);
    property("map_filters.map_bonus", "prop_map_chance", item.waystoneChance, false);
    property("map_filters.map_revives", "prop_map_revives", item.revives, false, false, 0.0, true);
    if (item.rarity >= Rarity::Normal && item.rarity <= Rarity::Unique) {
        property("req_filters.lvl", "prop_required_level", item.requiredLevel, false);
        if (!filters.empty() && filters.back().id == "req_filters.lvl") filters.back().minor = filters.back().lowIsBest = true;
    }

    const bool hasDamageOrDefence = item.TotalDps() > 0.0 || item.armour + item.evasion + item.energyShield + item.ward > 0;
    std::vector<Filter> lines;
    double uses = 0.0;
    for (const ParsedStat& s : item.stats) {
        Filter f;
        f.id = s.tradeId;
        f.text = s.text;
        f.type = s.type;
        f.affix = s.affix;
        f.tier = s.tier;
        f.roll = s.roll;
        f.hasValue = s.hasValue;
        f.value = f.shown = s.value;
        f.decimals = s.decimals;
        if (s.stat) {
            f.inverted = s.stat->inverted;
            f.lowIsBest = s.stat->better < 0;
            const bool rolled = s.type != "implicit" && s.type != "enchant" && s.type != "rune" && s.type != "skill";
            // A local modifier is already counted in the damage or defence filter.
            const bool counted = s.stat->local && hasDamageOrDefence;
            // A waystone is bought for what it gives; its modifiers are what makes it dangerous.
            f.usual = rolled && !unique && !counted && !waystone;
            if (s.stat->ref.ends_with("# use remaining") || s.stat->ref.ends_with("# uses remaining")) uses += s.value;
            f.minor = !unique && (counted || s.type == "rune");
        }
        f.minor = f.minor || f.id.empty();
        lines.push_back(std::move(f));
    }

    std::vector<Filter> totals;
    if (!unique && item.category != "Jewel" && !waystone) totals = Totals(item, lines);
    const auto count = [&](const char* id, double value, const std::string& text, bool usual) {
        Filter f;
        f.id = std::string("pseudo.pseudo_number_of_") + id;
        f.text = text;
        f.type = "pseudo";
        f.hasValue = true;
        f.usual = usual;
        f.value = f.shown = value;
        totals.push_back(std::move(f));
    };
    if (uses > 0.0) count("uses_remaining", uses, std::to_string(static_cast<int>(uses)) + " uses remaining (total)", true);
    // Room for more modifiers is worth something only while the item can be changed.
    if (item.rarity == Rarity::Rare && item.identified && !item.corrupted && !item.mirrored && !item.sanctified && !waystone &&
        item.prefixes + item.suffixes > 0 && !TradeCategory(item.category).empty()) {
        const int room = item.category == "Jewel" ? 2 : 3;
        if (item.prefixes < room) count("empty_prefix_mods", room - item.prefixes, std::to_string(room - item.prefixes) + " Empty Prefix Modifiers", false);
        if (item.suffixes < room) count("empty_suffix_mods", room - item.suffixes, std::to_string(room - item.suffixes) + " Empty Suffix Modifiers", false);
    }

    // The totals stand between what the base brings and the modifiers.
    const auto rolled = std::find_if(lines.begin(), lines.end(), [](const Filter& f) {
        return f.type != "implicit" && f.type != "enchant" && f.type != "rune" && f.type != "skill";
    });
    filters.insert(filters.end(), lines.begin(), rolled);
    filters.insert(filters.end(), totals.begin(), totals.end());
    filters.insert(filters.end(), rolled, lines.end());

    const auto flag = [&](bool has, const char* id, const char* key, bool usual) {
        if (!has) return;
        Filter f;
        f.kind = Filter::Kind::Flag;
        f.id = std::string("misc_filters.") + id;
        f.text = key;
        f.usual = usual;
        filters.push_back(std::move(f));
    };
    flag(item.fractured, "fractured_item", "state_fractured", false);
    flag(item.sanctified, "sanctified", "state_sanctified", true);
    flag(item.twiceCorrupted, "twice_corrupted", "state_twice_corrupted", true);
    flag(item.mirrored, "mirrored", "state_mirrored", true);
    return filters;
}

void TranslateTotals(const Item& item, const GameData& data, std::vector<Filter>& filters) {
    if (item.language == "en") return;
    for (Filter& f : filters) {
        if (f.type != "pseudo") continue;
        std::string text = data.TranslatedStat(f.id);
        const size_t at = text.find('#');
        if (at == std::string::npos) continue;
        f.text = text.replace(at, 1, std::to_string(static_cast<int>(std::lround(f.shown))));
    }
}

int EnabledStats(const std::vector<Filter>& filters) {
    return static_cast<int>(std::count_if(filters.begin(), filters.end(), [](const Filter& f) {
        return f.enabled && f.kind == Filter::Kind::Stat && !f.id.empty();
    }));
}

bool CanSearchCategory(const Item& item) {
    return item.rarity == Rarity::Rare && item.identified && !TradeCategory(item.category).empty();
}

// Hardly any other item has all six modifiers of a rare: ask for most of them.
int DefaultStatsNeeded(const std::vector<Filter>& filters) {
    const int enabled = EnabledStats(filters);
    return enabled > 3 ? enabled - 2 : enabled;
}

// Partly met, these are worth nothing: a gem level or a socket less is another item.
static bool IsWhole(const Filter& f) {
    return f.id == "type_filters.ilvl" || f.id == "type_filters.quality" || f.id == "misc_filters.gem_level" || f.id == "misc_filters.gem_sockets" ||
           f.id == "equipment_filters.rune_sockets" || f.id == "map_filters.map_revives" || f.id == "req_filters.lvl" ||
           f.id.starts_with("pseudo.pseudo_number_of_");
}

bool HasProfile(const Item& item, Profile profile) {
    if (item.rarity == Rarity::Currency || !item.identified) return profile == Profile::Quick;
    if (profile == Profile::Quick) return true;
    if (profile == Profile::Base) {
        const std::string category = TradeCategory(item.category);
        const bool craftable = category.starts_with("weapon.") || category.starts_with("armour.") ||
                               category.starts_with("accessory.");
        return craftable && item.rarity <= Rarity::Rare && !item.corrupted && !item.mirrored;
    }
    if (std::any_of(item.stats.begin(), item.stats.end(), [](const ParsedStat& s) { return !s.tradeId.empty(); })) return true;
    if (profile != Profile::Broad) return false;
    const std::vector<Filter> filters = BuildFilters(item);   // damage or defences alone
    return std::any_of(filters.begin(), filters.end(), [](const Filter& f) { return f.usual && f.hasValue && !IsWhole(f); });
}

// In this game an item never goes back to normal, so a normal item is bought to craft on.
Profile DefaultProfile(const Item& item) {
    if (item.rarity == Rarity::Normal && HasProfile(item, Profile::Base)) return Profile::Base;
    return item.rarity != Rarity::Unique && HasProfile(item, Profile::Broad) ? Profile::Broad : Profile::Quick;
}

int ProfilePercent(Profile profile, int percentBelow) { return profile == Profile::Broad ? percentBelow : 0; }

void ApplyProfile(const Item& item, Profile profile, int percentBelow, std::vector<Filter>& filters, SearchOptions& options) {
    const int percent = ProfilePercent(profile, percentBelow);
    for (Filter& f : filters) {
        const bool level = f.id == "type_filters.ilvl";
        const bool whole = IsWhole(f);
        f.minimum.reset();
        f.maximum.reset();
        if (f.hasValue) (f.lowIsBest ? f.maximum : f.minimum) = whole ? f.value : WorseBy(f.value, percent, f.lowIsBest, f.decimals);
        switch (profile) {
        case Profile::Quick: f.enabled = f.usual; break;
        case Profile::Exact:
            f.enabled = f.kind == Filter::Kind::Stat ? f.type != "rune" && f.type != "skill" && f.type != "pseudo" : f.usual;
            break;
        case Profile::Broad: f.enabled = f.usual || (item.rarity == Rarity::Unique && f.roll >= 0); break;
        case Profile::Base:
            f.enabled = level || f.id == "equipment_filters.rune_sockets" || (f.id == "type_filters.quality" && f.value > 20) ||
                        f.id == "misc_filters.fractured_item";
            // A higher level gives no further modifiers.
            if (level) f.minimum = (std::min)(f.value, item.category == "Wand" || item.category == "Staff" ? 81.0 : 82.0);
            break;
        }
        f.enabled = f.enabled && !f.id.empty();
    }
    options.useBase = profile == Profile::Exact || profile == Profile::Base || !CanSearchCategory(item) || item.category == "Jewel";
    // The text of a magic item does not tell its base apart when the tables do not know it.
    if (!item.knownBase && item.rarity == Rarity::Magic && !TradeCategory(item.category).empty()) options.useBase = false;
    options.exactRarity = profile == Profile::Base;
    options.excludeCorrupted = !item.corrupted;
    const int enabled = EnabledStats(filters);
    const bool some = item.rarity != Rarity::Unique && (profile == Profile::Quick || profile == Profile::Broad);
    options.statsNeeded = some ? DefaultStatsNeeded(filters) : enabled;
}

std::string BuildQuery(const Item& item, const std::vector<Filter>& filters, const SearchOptions& options) {
    json query;
    json groups = json::object();
    const auto set = [&](const std::string& group, const std::string& filter, const char* field, const json& value) {
        groups[group]["filters"][filter][field] = value;
    };

    query["status"]["option"] = options.status;
    const std::string category = TradeCategory(item.category);
    if (item.rarity == Rarity::Unique && item.identified) {
        query["name"] = item.name;
        if (item.name != item.base) query["type"] = item.base;
    } else if (item.rarity == Rarity::Unique && !options.uniqueName.empty()) {
        query["name"] = options.uniqueName;
        query["type"] = item.base;
    } else if (options.useBase || category.empty()) {
        query["type"] = item.base;
    } else {
        set("type_filters", "category", "option", category);
    }

    if (item.rarity == Rarity::Unique) set("type_filters", "rarity", "option", "unique");
    else if (item.rarity == Rarity::Normal) set("type_filters", "rarity", "option", "normal");
    else if (item.rarity == Rarity::Magic || item.rarity == Rarity::Rare)
        set("type_filters", "rarity", "option", !options.exactRarity ? "nonunique" : item.rarity == Rarity::Magic ? "magic" : "rare");
    if (!item.identified && options.uniqueName.empty()) set("misc_filters", "identified", "option", "false");
    if (options.excludeCorrupted) set("misc_filters", "corrupted", "option", "false");
    set("trade_filters", "collapse", "option", "true");   // one listing for each seller
    if (!options.currency.empty()) set("trade_filters", "price", "option", options.currency);
    if (!options.listedWithin.empty()) set("trade_filters", "indexed", "option", options.listedWithin);

    json stats = json::array();
    for (const Filter& f : filters) {
        if (!f.enabled || f.id.empty()) continue;
        if (f.kind == Filter::Kind::Flag) {
            set("misc_filters", f.id.substr(f.id.find('.') + 1), "option", "true");
            continue;
        }
        // A stat the site states with the opposite sign has its bounds mirrored.
        std::optional<double> minimum = f.minimum, maximum = f.maximum;
        if (f.inverted) {
            std::swap(minimum, maximum);
            if (minimum) minimum = -*minimum;
            if (maximum) maximum = -*maximum;
        }
        if (f.kind == Filter::Kind::Property) {
            const size_t dot = f.id.find('.');
            if (minimum) set(f.id.substr(0, dot), f.id.substr(dot + 1), "min", *minimum);
            if (maximum) set(f.id.substr(0, dot), f.id.substr(dot + 1), "max", *maximum);
        } else {
            json entry{ { "id", f.id } };
            if (minimum) entry["value"]["min"] = *minimum;
            if (maximum) entry["value"]["max"] = *maximum;
            stats.push_back(std::move(entry));
        }
    }
    const int count = static_cast<int>(stats.size());
    const int needed = options.statsNeeded <= 0 ? count : (std::min)(options.statsNeeded, count);
    json group{ { "type", "and" }, { "filters", stats } };
    if (needed < count) {
        group["type"] = "count";
        group["value"]["min"] = needed;
    }
    query["stats"] = json::array({ group });
    if (!groups.empty()) query["filters"] = groups;
    return json{ { "query", query }, { "sort", { { "price", "asc" } } } }.dump(-1, ' ', false, json::error_handler_t::replace);
}
