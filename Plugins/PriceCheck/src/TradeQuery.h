// The filters offered for an item and the trade site query they make.
#pragma once

#include "ItemParser.h"

#include <optional>
#include <string>
#include <vector>

struct Filter {
    enum class Kind { Stat, Property };
    Kind kind = Kind::Stat;
    std::string id;          // a trade stat id, or "group.filter" of a property ("equipment_filters.dps")
    std::string text;        // a stat's line; a property's text key
    std::string type;        // modifier type of a stat
    char   affix = 0;        // see ParsedStat
    int    tier = 0;
    int    roll = -1;
    bool   usual = false;    // part of the Quick profile's choice
    bool   minor = false;    // shown on demand only: not searchable, or counted in another filter
    bool   enabled = false;
    bool   hasValue = false;
    double value = 0.0;      // what the item has
    std::optional<double> minimum, maximum;   // the bounds searched for
    bool   lowIsBest = false;
    bool   decimals = false;
    bool   inverted = false;
};

struct SearchOptions {
    std::string status = "securable";   // securable, available, online, any
    std::string currency;               // the price's currency: "exalted", "exalted_divine", ...; empty = any
    std::string listedWithin;           // "1day", "1week", ...; empty = any time
    bool useBase = true;                // this base only; otherwise every base of the category
    bool exactRarity = false;           // magic / rare only; otherwise every rarity but unique
    bool excludeCorrupted = false;
    int  statsNeeded = 0;               // how many of the enabled stats a listing must have; 0 = all
};

// The bound `percent` worse than a value, rounded the way the trade site shows rolls.
double WorseBy(double value, double percent, bool upperBound, bool decimals);

// Ready-made searches. For a unique, whose modifiers are the same on every copy, Quick searches
// the name only and Broad its rolls.
enum class Profile {
    Quick,   // the modifiers that matter, a little below the item's values; most of them needed
    Exact,   // everything at the item's own values
    Broad,   // like Quick, further below and half of the modifiers needed
    Base,    // an item to craft on: base, item level, sockets and rarity
};

std::vector<Filter> BuildFilters(const Item& item);                 // nothing enabled yet
bool    HasProfile(const Item& item, Profile profile);
Profile DefaultProfile(const Item& item);
int     ProfilePercent(const Item& item, Profile profile, int percentBelow);   // how far below it searches
void    ApplyProfile(const Item& item, Profile profile, int percentBelow, std::vector<Filter>& filters,
                     SearchOptions& options);                       // keeps status, currency and time

bool CanSearchCategory(const Item& item);
int  DefaultStatsNeeded(const std::vector<Filter>& filters);
int  EnabledStats(const std::vector<Filter>& filters);

std::string BuildQuery(const Item& item, const std::vector<Filter>& filters, const SearchOptions& options);
