// The filters offered for an item and the trade site query they make.
#pragma once

#include "ItemParser.h"

#include <string>
#include <vector>

struct Filter {
    enum class Kind { Stat, Property };
    Kind kind = Kind::Stat;
    std::string id;          // a trade stat id, or "group.filter" of a property ("equipment_filters.dps")
    std::string text;        // a stat's line; a property's text key
    std::string type;        // modifier type of a stat
    int    tier = 0;
    bool   enabled = false;
    bool   hasValue = false;
    double value = 0.0;      // what the item has
    double limit = 0.0;      // the bound searched for: a minimum, or a maximum when upperBound
    bool   upperBound = false;
    bool   decimals = false;
    bool   inverted = false;
};

struct SearchOptions {
    std::string status = "securable";   // securable, available, online, any
    bool useBase = true;                // this base only; otherwise every base of the category
    bool excludeCorrupted = false;
    int  statsNeeded = 0;               // how many of the enabled stats a listing must have; 0 = all
};

// The bound `percent` worse than a value, rounded the way the trade site shows rolls.
double WorseBy(double value, double percent, bool upperBound, bool decimals);

std::vector<Filter> BuildFilters(const Item& item, double percentBelow);
SearchOptions DefaultOptions(const Item& item, const std::vector<Filter>& filters, const std::string& status);
bool CanSearchCategory(const Item& item);
int  EnabledStats(const std::vector<Filter>& filters);

std::string BuildQuery(const Item& item, const std::vector<Filter>& filters, const SearchOptions& options);
