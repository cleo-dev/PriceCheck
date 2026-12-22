#include "TradeQuery.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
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

std::vector<Filter> BuildFilters(const Item& item) {
    std::vector<Filter> filters;
    const bool unique = item.rarity == Rarity::Unique;
    const auto property = [&](const char* id, const char* key, double value, bool usual, bool decimals = false) {
        if (value <= 0.0) return;
        Filter f;
        f.kind = Filter::Kind::Property;
        f.id = id;
        f.text = key;
        f.usual = usual && !unique;
        f.hasValue = true;
        f.value = value;
        f.decimals = decimals;
        filters.push_back(std::move(f));
    };

    property("type_filters.ilvl", "prop_item_level", item.itemLevel, false);
    property("equipment_filters.rune_sockets", "prop_sockets", item.sockets, false);
    property("misc_filters.gem_level", "prop_gem_level", item.gemLevel, true);
    property("type_filters.quality", "prop_quality", item.quality, false);
    // A weapon is priced by its damage, whatever modifiers make it.
    const bool physical = item.TotalDps() > 0.0 && item.PhysicalDps() >= item.TotalDps() * 0.8;
    property("equipment_filters.dps", "prop_dps", item.TotalDps(), !physical);
    property("equipment_filters.pdps", "prop_pdps", item.PhysicalDps(), physical);
    property("equipment_filters.edps", "prop_edps", item.ElementalDps(), false);
    property("equipment_filters.crit", "prop_crit", item.critChance, false, true);
    property("equipment_filters.aps", "prop_aps", item.attacksPerSecond, false, true);
    property("equipment_filters.ar", "prop_armour", item.armour, true);
    property("equipment_filters.ev", "prop_evasion", item.evasion, true);
    property("equipment_filters.es", "prop_energy_shield", item.energyShield, true);
    property("equipment_filters.ward", "prop_ward", item.ward, true);
    property("equipment_filters.block", "prop_block", item.block, false);
    property("equipment_filters.spirit", "prop_spirit", item.spirit, true);

    const bool hasDamageOrDefence = item.TotalDps() > 0.0 || item.armour + item.evasion + item.energyShield + item.ward > 0;
    for (const ParsedStat& s : item.stats) {
        Filter f;
        f.id = s.tradeId;
        f.text = s.text;
        f.type = s.type;
        f.affix = s.affix;
        f.tier = s.tier;
        f.roll = s.roll;
        f.hasValue = s.hasValue;
        f.value = s.value;
        f.decimals = s.decimals;
        if (s.stat) {
            f.inverted = s.stat->inverted;
            f.lowIsBest = s.stat->better < 0;
            const bool rolled = s.type != "implicit" && s.type != "enchant" && s.type != "rune" && s.type != "skill";
            // A local modifier is already counted in the damage or defence filter.
            const bool counted = s.stat->local && hasDamageOrDefence;
            f.usual = rolled && !unique && !counted;
            f.minor = !unique && (counted || s.type == "rune");
        }
        f.minor = f.minor || f.id.empty();
        filters.push_back(std::move(f));
    }
    return filters;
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

bool HasProfile(const Item& item, Profile profile) {
    if (item.rarity == Rarity::Currency || !item.identified) return profile == Profile::Quick;
    if (profile == Profile::Quick) return true;
    if (profile == Profile::Base) {
        const std::string category = TradeCategory(item.category);
        const bool craftable = category.starts_with("weapon.") || category.starts_with("armour.") ||
                               category.starts_with("accessory.");
        return craftable && item.rarity <= Rarity::Rare && !item.corrupted && !item.mirrored;
    }
    return std::any_of(item.stats.begin(), item.stats.end(), [](const ParsedStat& s) { return !s.tradeId.empty(); });
}

// In this game an item never goes back to normal, so a normal item is bought to craft on.
Profile DefaultProfile(const Item& item) {
    return item.rarity == Rarity::Normal && HasProfile(item, Profile::Base) ? Profile::Base : Profile::Quick;
}

int ProfilePercent(const Item& item, Profile profile, int percentBelow) {
    const bool unique = item.rarity == Rarity::Unique;
    if (profile == Profile::Quick) return unique ? 0 : percentBelow;
    if (profile == Profile::Broad) return unique ? percentBelow : percentBelow * 2;
    return 0;
}

void ApplyProfile(const Item& item, Profile profile, int percentBelow, std::vector<Filter>& filters, SearchOptions& options) {
    const int percent = ProfilePercent(item, profile, percentBelow);
    for (Filter& f : filters) {
        const bool level = f.id == "type_filters.ilvl";
        // Partly met, these are worth nothing: a gem level or a socket less is another item.
        const bool whole = level || f.id == "type_filters.quality" || f.id == "misc_filters.gem_level" ||
                           f.id == "equipment_filters.rune_sockets";
        f.minimum.reset();
        f.maximum.reset();
        if (f.hasValue) (f.lowIsBest ? f.maximum : f.minimum) = whole ? f.value : WorseBy(f.value, percent, f.lowIsBest, f.decimals);
        switch (profile) {
        case Profile::Quick: f.enabled = f.usual; break;
        case Profile::Exact:
            f.enabled = f.usual || (f.kind == Filter::Kind::Stat && f.type != "rune" && f.type != "skill");
            break;
        case Profile::Broad: f.enabled = f.usual || (item.rarity == Rarity::Unique && f.roll >= 0); break;
        case Profile::Base:
            f.enabled = level || f.id == "equipment_filters.rune_sockets" || (f.id == "type_filters.quality" && f.value > 20);
            // A higher level gives no further modifiers.
            if (level) f.minimum = (std::min)(f.value, item.category == "Wand" || item.category == "Staff" ? 81.0 : 82.0);
            break;
        }
        f.enabled = f.enabled && !f.id.empty();
    }
    options.useBase = profile == Profile::Exact || profile == Profile::Base || !CanSearchCategory(item) || item.category == "Jewel";
    options.exactRarity = profile == Profile::Base;
    options.excludeCorrupted = !item.corrupted;
    const int enabled = EnabledStats(filters);
    const bool some = item.rarity != Rarity::Unique && (profile == Profile::Quick || profile == Profile::Broad);
    options.statsNeeded = !some ? enabled : profile == Profile::Quick ? DefaultStatsNeeded(filters) : (enabled + 1) / 2;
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
    } else if (options.useBase || category.empty()) {
        query["type"] = item.base;
    } else {
        set("type_filters", "category", "option", category);
    }

    if (item.rarity == Rarity::Unique) set("type_filters", "rarity", "option", "unique");
    else if (item.rarity == Rarity::Normal) set("type_filters", "rarity", "option", "normal");
    else if (item.rarity == Rarity::Magic || item.rarity == Rarity::Rare)
        set("type_filters", "rarity", "option", !options.exactRarity ? "nonunique" : item.rarity == Rarity::Magic ? "magic" : "rare");
    if (!item.identified) set("misc_filters", "identified", "option", "false");
    if (options.excludeCorrupted) set("misc_filters", "corrupted", "option", "false");
    if (!options.currency.empty()) set("trade_filters", "price", "option", options.currency);
    if (!options.listedWithin.empty()) set("trade_filters", "indexed", "option", options.listedWithin);

    json stats = json::array();
    for (const Filter& f : filters) {
        if (!f.enabled || f.id.empty()) continue;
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
    return json{ { "query", query }, { "sort", { { "price", "asc" } } } }.dump();
}
