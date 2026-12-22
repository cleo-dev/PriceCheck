#include "TradeQuery.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cmath>

using nlohmann::json;

double WorseBy(double value, double percent, bool upperBound, bool decimals) {
    const double size = std::fabs(value);
    const double scale = !decimals || size >= 10.0 ? 1.0 : size < 2.3 ? 100.0 : 10.0;
    const double moved = value + size * percent / 100.0 * (upperBound ? 1.0 : -1.0);
    // To the nearest step, a half to the worse side: "+1 Projectile" must not become "at least 0".
    constexpr double kHalf = 0.5 - 1e-9;
    return (upperBound ? std::floor(moved * scale + 1.0 - kHalf) : std::ceil(moved * scale - 1.0 + kHalf)) / scale;
}

std::vector<Filter> BuildFilters(const Item& item, double percentBelow) {
    std::vector<Filter> filters;
    const bool unique = item.rarity == Rarity::Unique;
    const auto property = [&](const char* id, const char* key, double value, bool enabled, bool decimals = false) {
        if (value <= 0.0) return;
        Filter f;
        f.kind = Filter::Kind::Property;
        f.id = id;
        f.text = key;
        f.enabled = enabled && !unique;
        f.hasValue = true;
        f.value = value;
        f.decimals = decimals;
        f.limit = WorseBy(value, percentBelow, false, decimals);
        filters.push_back(std::move(f));
    };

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
    const auto exact = [&](const char* id, const char* key, int value, bool enabled) {
        property(id, key, value, enabled);
        if (value > 0) filters.back().limit = value;
    };
    exact("equipment_filters.rune_sockets", "prop_sockets", item.sockets, false);
    exact("misc_filters.gem_level", "prop_gem_level", item.gemLevel, true);
    exact("type_filters.quality", "prop_quality", item.quality, false);
    exact("type_filters.ilvl", "prop_item_level", item.itemLevel, false);

    const bool hasDamageOrDefence = item.TotalDps() > 0.0 || item.armour + item.evasion + item.energyShield + item.ward > 0;
    for (const ParsedStat& s : item.stats) {
        Filter f;
        f.id = s.tradeId;
        f.text = s.text;
        f.type = s.type;
        f.tier = s.tier;
        f.hasValue = s.hasValue;
        f.value = s.value;
        f.decimals = s.decimals;
        if (s.stat) {
            f.inverted = s.stat->inverted;
            f.upperBound = s.stat->better < 0;
            f.limit = WorseBy(s.value, percentBelow, f.upperBound, f.decimals);
            const bool rolled = s.type != "implicit" && s.type != "enchant" && s.type != "rune" && s.type != "skill";
            // A local modifier is already counted in the damage or defence filter.
            f.enabled = rolled && !unique && !(s.stat->local && hasDamageOrDefence);
        }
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

SearchOptions DefaultOptions(const Item& item, const std::vector<Filter>& filters, const std::string& status) {
    SearchOptions o;
    o.status = status;
    o.useBase = !CanSearchCategory(item) || item.category == "Jewel";
    o.excludeCorrupted = !item.corrupted;
    // Hardly any other item has all six modifiers of a rare: ask for most of them.
    const int enabled = EnabledStats(filters);
    o.statsNeeded = enabled > 3 ? enabled - 2 : enabled;
    return o;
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
        set("type_filters", "rarity", "option", "nonunique");
    if (!item.identified) set("misc_filters", "identified", "option", "false");
    if (options.excludeCorrupted) set("misc_filters", "corrupted", "option", "false");

    json stats = json::array();
    for (const Filter& f : filters) {
        if (!f.enabled || f.id.empty()) continue;
        // A stat the site states with the opposite sign has its bound mirrored.
        const bool maximum = f.upperBound != f.inverted;
        const double limit = f.inverted ? -f.limit : f.limit;
        if (f.kind == Filter::Kind::Property) {
            const size_t dot = f.id.find('.');
            set(f.id.substr(0, dot), f.id.substr(dot + 1), maximum ? "max" : "min", limit);
        } else {
            json entry{ { "id", f.id } };
            if (f.hasValue) entry["value"][maximum ? "max" : "min"] = limit;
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
