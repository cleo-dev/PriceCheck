#include "ItemParser.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <string_view>

namespace {

using Lines = std::vector<std::string>;

constexpr std::string_view kEmDash = "\xE2\x80\x94";
constexpr std::string_view kUnscalable = " \xE2\x80\x94 Unscalable Value";

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

std::string Trim(std::string_view s) {
    const size_t first = s.find_first_not_of(" \t\r");
    if (first == std::string_view::npos) return {};
    return std::string(s.substr(first, s.find_last_not_of(" \t\r") - first + 1));
}

void EraseAll(std::string& s, std::string_view what) {
    for (size_t at = s.find(what); at != std::string::npos; at = s.find(what, at)) s.erase(at, what.size());
}

bool StripSuffix(std::string& s, std::string_view suffix) {
    if (!s.ends_with(suffix)) return false;
    s.resize(s.size() - suffix.size());
    return true;
}

// The text after `prefix`, when the line starts with it.
bool After(const std::string& line, std::string_view prefix, std::string& rest) {
    if (!line.starts_with(prefix)) return false;
    rest = line.substr(prefix.size());
    return true;
}

// The first number of a text, with thousands separators: "+1,043 (augmented)" -> 1043.
double FirstNumber(std::string_view s) {
    std::string digits;
    for (const char c : s) {
        if (IsDigit(c) || (c == '.' && !digits.empty())) digits += c;
        else if (c != ',' && !digits.empty()) break;
    }
    return digits.empty() ? 0.0 : std::strtod(digits.c_str(), nullptr);
}

// "27-36 (fire), 9-13 (cold)" -> the sum of the averages.
double AverageDamage(std::string_view s) {
    double sum = 0.0;
    while (!s.empty()) {
        const size_t comma = s.find(", ");
        const std::string_view part = s.substr(0, comma);
        const size_t dash = part.find('-');
        const double low = FirstNumber(part.substr(0, dash));
        sum += dash == std::string_view::npos ? low : (low + FirstNumber(part.substr(dash + 1))) / 2.0;
        s = comma == std::string_view::npos ? std::string_view() : s.substr(comma + 2);
    }
    return sum;
}

std::vector<Lines> SplitSections(std::string text) {
    EraseAll(text, "\xE2\x80\x8B");   // zero-width spaces stand for gem icons
    std::vector<Lines> sections(1);
    for (size_t start = 0; start <= text.size();) {
        const size_t end = (std::min)(text.find('\n', start), text.size());
        std::string line = Trim(std::string_view(text).substr(start, end - start));
        if (line == "--------") sections.emplace_back();
        else if (!line.empty()) sections.back().push_back(std::move(line));
        start = end + 1;
    }
    std::erase_if(sections, [](const Lines& s) { return s.empty(); });
    return sections;
}

// ---- Stat lines ------------------------------------------------------------------------------

struct Number {
    double value = 0.0;
    std::string text;       // "+8"
    bool decimals = false;
    double roll = -1.0;     // 0 to 1 from the low to the high end of "(5-8)"; -1 = no range
};

// Replaces every rolled number ("+8(5-8)") by '#'. A range that is not numeric, such as the names
// of a random keystone, stays in the text.
std::string ReplaceNumbers(const std::string& line, std::vector<Number>& numbers) {
    std::string out;
    size_t i = 0;
    while (i < line.size()) {
        size_t digit = i;
        if (line[i] == '+' || line[i] == '-') ++digit;
        const bool startsHere = digit < line.size() && IsDigit(line[digit]) &&
                                (i == 0 || (!IsDigit(line[i - 1]) && line[i - 1] != ')'));
        if (!startsHere) { out += line[i++]; continue; }

        size_t end = digit;
        while (end < line.size() && IsDigit(line[end])) ++end;
        if (end + 1 < line.size() && line[end] == '.' && IsDigit(line[end + 1])) {
            ++end;
            while (end < line.size() && IsDigit(line[end])) ++end;
        }
        Number n;
        n.text = line.substr(i, end - i);
        n.value = std::strtod(n.text.c_str(), nullptr);
        n.decimals = n.text.find('.') != std::string::npos;
        out += '#';

        if (end < line.size() && line[end] == '(') {
            const size_t close = line.find(')', end);
            if (close != std::string::npos) {
                const std::string range = line.substr(end + 1, close - end - 1);
                if (range.find_first_not_of("0123456789.+-") == std::string::npos) {
                    n.decimals = n.decimals || range.find('.') != std::string::npos;
                    if (const size_t dash = range.find('-', 1); dash != std::string::npos) {
                        const double a = std::strtod(range.c_str(), nullptr);
                        const double b = std::strtod(range.c_str() + dash + 1, nullptr);
                        if (a != b) n.roll = std::clamp((n.value - (std::min)(a, b)) / std::fabs(b - a), 0.0, 1.0);
                    }
                    end = close + 1;
                }
            }
        }
        numbers.push_back(std::move(n));
        i = end;
    }
    return out;
}

bool ConditionHolds(const std::string& condition, const Item& item) {
    if (condition == "WEAPON") return IsWeapon(item.category);
    if (condition == "ARMOUR") return IsArmour(item.category);
    if (condition == "Unique") return item.rarity == Rarity::Unique;
    if (condition == "Rare") return item.rarity == Rarity::Rare;
    if (condition == "Magic") return item.rarity == Rarity::Magic;
    return condition == item.category || condition == item.name;
}

// The trade id of a stat for a modifier type. The trade site's explicit ids also match fractured,
// desecrated and crafted modifiers, so they find more comparable items than the ids of those types.
std::string TradeId(const StatInfo& stat, const std::string& type) {
    auto it = stat.ids.end();
    if (type == "fractured" || type == "desecrated" || type == "crafted") it = stat.ids.find("explicit");
    if (it == stat.ids.end()) it = stat.ids.find(type);
    return it == stat.ids.end() ? std::string() : it->second;
}

// Several stats can share one text (local and global "increased Evasion Rating"): the one whose
// condition fits the item wins, then one without a condition.
const StatMatch* ChooseStat(const std::vector<StatMatch>& matches, const std::string& type, const Item& item) {
    const StatMatch* only = nullptr;
    const StatMatch* general = nullptr;
    int usable = 0;
    for (const StatMatch& m : matches) {
        if (TradeId(*m.stat, type).empty()) continue;
        ++usable;
        only = &m;
        std::string condition = m.stat->condition;
        if (const auto byType = m.stat->conditionByType.find(type); byType != m.stat->conditionByType.end())
            condition = byType->second;
        if (condition.empty() && m.stat->conditionByType.empty()) {
            if (!general) general = &m;
        } else if (!condition.empty() && ConditionHolds(condition, item)) {
            return &m;
        }
    }
    return usable == 1 ? only : general;
}

bool MatchStat(std::string line, const std::string& type, const GameData& data, const Item& item, ParsedStat& out) {
    EraseAll(line, "(...)");
    EraseAll(line, "()");
    std::vector<Number> numbers;
    const std::string pattern = ReplaceNumbers(line, numbers);
    if (numbers.size() > 6) return false;

    // Some numbers belong to the text ("Has 1 Charm Slot"): try each choice of numbers to keep,
    // the most literal first.
    std::vector<unsigned> masks(size_t{ 1 } << numbers.size());
    for (unsigned m = 0; m < masks.size(); ++m) masks[m] = m;
    std::stable_sort(masks.begin(), masks.end(),
                     [](unsigned a, unsigned b) { return std::popcount(a) > std::popcount(b); });

    for (const unsigned keep : masks) {
        std::string text;
        std::vector<Number> values;
        size_t index = 0;
        for (const char c : pattern) {
            if (c != '#') { text += c; continue; }
            if (keep & (1u << index)) text += numbers[index].text;
            else { text += '#'; values.push_back(numbers[index]); }
            ++index;
        }
        const std::vector<StatMatch>* matches = data.FindStat(text);
        const StatMatch* match = matches ? ChooseStat(*matches, type, item) : nullptr;
        if (!match) continue;

        out.stat = match->stat;
        out.tradeId = TradeId(*match->stat, type);
        out.decimals = match->stat->decimals;
        if (match->stat->option && match->constant) {
            out.tradeId += "|" + std::to_string(static_cast<int>(*match->constant));
        } else if (!values.empty()) {
            // "Adds 5 to 82": the trade site compares the average.
            double sum = 0.0;
            for (const Number& n : values) { sum += n.value; out.decimals = out.decimals || n.decimals; }
            const size_t averaged = values.size() == 2 || values.size() == 4 ? values.size() : 1;
            out.value = averaged == 1 ? values.front().value : sum / static_cast<double>(averaged);
            if (averaged > 1) out.decimals = true;
            if (match->negate) out.value = -out.value;
            out.hasValue = true;

            double rolls = 0.0;
            int ranged = 0;
            for (const Number& n : values)
                if (n.roll >= 0.0) { rolls += n.roll; ++ranged; }
            if (ranged > 0) {
                const bool lowIsBest = match->negate != (match->stat->better < 0);
                const double roll = rolls / ranged;
                out.roll = static_cast<int>(std::lround((lowIsBest ? 1.0 - roll : roll) * 100.0));
            }
        } else if (match->constant) {
            out.value = *match->constant;
            out.hasValue = true;
        }
        if (!data.SiteKnows(out.tradeId)) out.tradeId.clear();   // one such id and the site refuses the search
        return true;
    }
    return false;
}

// "+8(5-8) to Strength" -> "+8 to Strength"
std::string DisplayText(const std::string& line) {
    std::string out;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '(' && i > 0 && line[i - 1] != ' ' && line[i - 1] != '\n') {
            const size_t close = line.find(')', i);
            if (close != std::string::npos) { i = close; continue; }
        }
        out += line[i] == '\n' ? ' ' : line[i];
    }
    return out;
}

void ParseStatLines(Lines lines, const std::string& type, char affix, int tier, const GameData& data, Item& item) {
    // Reminder texts stand in parentheses, over one or more lines.
    bool reminder = false;
    std::erase_if(lines, [&](const std::string& line) {
        if (line.starts_with("(")) reminder = true;
        const bool drop = reminder;
        if (line.ends_with(")")) reminder = false;
        return drop;
    });

    for (size_t start = 0; start < lines.size();) {
        ParsedStat stat;
        stat.type = type;
        stat.affix = affix;
        stat.tier = tier;
        std::string joined;
        size_t used = 0;
        for (size_t end = start; end < lines.size() && !used; ++end) {   // one stat can span lines
            joined += (end == start ? "" : "\n") + lines[end];
            std::string line = joined;
            StripSuffix(line, kUnscalable);
            if (MatchStat(line, type, data, item, stat)) {
                stat.text = DisplayText(line);
                used = end - start + 1;
            }
        }
        if (!used) {
            std::string line = lines[start];
            StripSuffix(line, kUnscalable);
            stat.text = DisplayText(line);
            used = 1;
        }
        item.stats.push_back(std::move(stat));
        start += used;
    }
}

// Removes the " (rune)" kind of tag from every line; returns the modifier type it names, or "".
std::string StripTypeTags(Lines& lines) {
    static constexpr std::pair<std::string_view, const char*> kTags[] = {
        { " (enchant)", "enchant" },     { " (implicit)", "implicit" }, { " (fractured)", "fractured" },
        { " (crafted)", "crafted" },     { " (rune)", "rune" },         { " (added rune)", "rune" },
        { " (desecrated)", "desecrated" },
    };
    std::string type;
    for (std::string& line : lines)
        for (const auto& [tag, name] : kTags)
            if (StripSuffix(line, tag)) type = name;
    return type;
}

// { Fractured Suffix Modifier "of the Ice" (Tier: 2) — Elemental, Cold }
std::string ParseModHeader(const std::string& line, char& affix, int& tier) {
    std::string head = line.substr(1, line.size() - 2);
    head = Trim(std::string_view(head).substr(0, head.find(kEmDash)));
    tier = 0;
    if (const size_t at = head.find("(Tier: "); at != std::string::npos) tier = std::atoi(head.c_str() + at + 7);
    const std::string kind = Trim(std::string_view(head).substr(0, (std::min)(head.find('"'), head.find('('))));
    affix = kind.find("Prefix") != std::string::npos ? 'P' : kind.find("Suffix") != std::string::npos ? 'S' : '\0';
    if (kind.starts_with("Fractured")) return "fractured";
    if (kind.starts_with("Desecrated")) return "desecrated";
    if (kind.starts_with("Crafted")) return "crafted";
    if (kind == "Implicit Modifier") return "implicit";
    if (kind == "Corruption Enhancement" || kind == "Enhancement") return "enchant";
    return "explicit";
}

bool IsModHeader(const std::string& line) { return line.starts_with("{") && line.ends_with("}"); }

bool ParseModSection(const Lines& section, const GameData& data, Item& item) {
    const std::string plain = item.category == "Relic" ? "sanctum" : "explicit";
    if (std::any_of(section.begin(), section.end(), IsModHeader)) {
        for (size_t i = 0; i < section.size();) {
            char affix = 0;
            int tier = 0;
            std::string type = plain;
            if (IsModHeader(section[i])) {
                type = ParseModHeader(section[i++], affix, tier);
                item.prefixes += affix == 'P';
                item.suffixes += affix == 'S';
                if (type == "explicit") type = plain;
            }
            Lines lines;
            while (i < section.size() && !IsModHeader(section[i])) lines.push_back(section[i++]);
            const std::string tagged = StripTypeTags(lines);
            if (type == plain && !tagged.empty()) type = tagged;
            ParseStatLines(std::move(lines), type, affix, tier, data, item);
        }
        return true;
    }
    if (section.front().starts_with("Grants Skill: ")) {
        ParseStatLines(section, "skill", 0, 0, data, item);
        return true;
    }
    Lines lines = section;
    const std::string type = StripTypeTags(lines);
    if (type.empty()) return false;
    ParseStatLines(std::move(lines), type, 0, 0, data, item);
    return true;
}

// ---- Properties ------------------------------------------------------------------------------

void ParseProperty(const std::string& line, Item& item) {
    std::string v;
    if (After(line, "Item Level: ", v)) item.itemLevel = static_cast<int>(FirstNumber(v));
    else if (After(line, "Quality", v)) item.quality = static_cast<int>(FirstNumber(v));
    else if (After(line, "Stack Size: ", v)) item.stack = (std::max)(1, static_cast<int>(FirstNumber(v)));
    else if (After(line, "Physical Damage: ", v)) item.physicalDamage = AverageDamage(v);
    else if (After(line, "Elemental Damage: ", v) || After(line, "Fire Damage: ", v) ||
             After(line, "Cold Damage: ", v) || After(line, "Lightning Damage: ", v))
        item.elementalDamage += AverageDamage(v);
    else if (After(line, "Chaos Damage: ", v)) item.chaosDamage = AverageDamage(v);
    else if (After(line, "Critical Hit Chance: ", v)) item.critChance = FirstNumber(v);
    else if (After(line, "Reload Time: ", v)) item.reloadTime = FirstNumber(v);
    else if (After(line, "Attacks per Second: ", v)) item.attacksPerSecond = FirstNumber(v);
    else if (After(line, "Armour: ", v)) item.armour = static_cast<int>(FirstNumber(v));
    else if (After(line, "Evasion Rating: ", v)) item.evasion = static_cast<int>(FirstNumber(v));
    else if (After(line, "Energy Shield: ", v)) item.energyShield = static_cast<int>(FirstNumber(v));
    else if (After(line, "Runic Ward: ", v)) item.ward = static_cast<int>(FirstNumber(v));
    else if (After(line, "Block chance: ", v)) item.block = static_cast<int>(FirstNumber(v));
    else if (After(line, "Spirit: ", v)) item.spirit = static_cast<int>(FirstNumber(v));
    else if (After(line, "Sockets: ", v)) item.sockets = static_cast<int>(std::count(v.begin(), v.end(), 'S'));
    else if (After(line, "Level: ", v) && item.rarity == Rarity::Gem) item.gemLevel = static_cast<int>(FirstNumber(v));
    else if (After(line, "Requires: Level ", v)) item.requiredLevel = static_cast<int>(FirstNumber(v));
    else if (After(line, "Revives Available: ", v)) item.revives = static_cast<int>(FirstNumber(v));
    else if (After(line, "Pack Size: ", v)) item.packSize = static_cast<int>(FirstNumber(v));
    else if (After(line, "Item Rarity: ", v)) item.dropRarity = static_cast<int>(FirstNumber(v));
    else if (After(line, "Monster Rarity: ", v)) item.monsterRarity = static_cast<int>(FirstNumber(v));
    else if (After(line, "Monster Effectiveness: ", v)) item.monsterEffect = static_cast<int>(FirstNumber(v));
    else if (After(line, "Waystone Drop Chance: ", v)) item.waystoneChance = static_cast<int>(FirstNumber(v));
    else if (line == "Corrupted" || line == "Unmodifiable") item.corrupted = true;
    else if (line == "Twice Corrupted") item.corrupted = item.twiceCorrupted = true;
    else if (line == "Sanctified") item.sanctified = true;
    else if (line == "Fractured Item") item.fractured = true;
    else if (line == "Mirrored") item.mirrored = true;
    else if (line == "Unidentified" || line.starts_with("Unidentified (")) item.identified = false;
}

// The base inside a magic item's name: the longest run of its words that names a base.
std::string MagicBase(const std::string& name, const GameData& data) {
    std::vector<size_t> starts{ 0 };
    for (size_t i = 0; i < name.size(); ++i)
        if (name[i] == ' ') starts.push_back(i + 1);
    std::string best;
    for (size_t first = 0; first < starts.size(); ++first) {
        for (size_t next = first + 1; next <= starts.size(); ++next) {
            const size_t end = next == starts.size() ? name.size() : starts[next] - 1;
            const std::string part = name.substr(starts[first], end - starts[first]);
            if (part.size() <= best.size()) continue;
            const ItemInfo* info = data.FindItem('I', part);
            if (info && !info->category.empty()) best = part;
        }
    }
    return best;
}

void Identify(const GameData& data, const std::string& itemClass, Item& item) {
    for (const std::string_view prefix : { "Superior ", "Exceptional " })
        if (item.base.starts_with(prefix)) item.base.erase(0, prefix.size());

    if (item.rarity == Rarity::Gem) {
        if (const ItemInfo* gem = data.FindItem('G', item.base)) {
            item.category = gem->category;
            item.tradeTag = gem->tradeTag;
            item.known = true;
        }
        item.name = item.base;
        return;
    }
    if (item.rarity == Rarity::Magic && !data.FindItem('I', item.base))
        if (const std::string base = MagicBase(item.base, data); !base.empty()) item.base = base;

    const ItemInfo* base = data.FindItem('I', item.base);
    if (base) {
        item.category = base->category;
        item.tradeTag = base->tradeTag;
    }
    if (item.category.empty()) item.category = CategoryOfClass(itemClass);   // a base newer than the tables
    item.known = item.knownBase = base != nullptr;
    if (item.rarity == Rarity::Unique && data.FindItem('U', item.name)) item.known = true;
    if (item.name.empty()) item.name = item.base;
}

}  // namespace

bool LooksLikeItem(const std::string& text) {
    return text.starts_with("Item Class: ") || text.starts_with("Rarity: ");
}

bool ParseItem(const std::string& text, const GameData& data, Item& item) {
    item = Item();
    if (!LooksLikeItem(text)) return false;
    std::vector<Lines> sections = SplitSections(text);
    if (sections.empty()) return false;

    // An item the character cannot use puts its warning, and a separator, before the name.
    if (sections.size() > 1 && sections[0].back().starts_with("You cannot use this item")) {
        sections[0].pop_back();
        sections[0].insert(sections[0].end(), sections[1].begin(), sections[1].end());
        sections.erase(sections.begin() + 1);
    }

    Lines names;
    std::string itemClass;
    for (const std::string& line : sections[0]) {
        std::string rarity;
        if (After(line, "Item Class: ", itemClass)) continue;
        if (!After(line, "Rarity: ", rarity)) { names.push_back(line); continue; }
        if (rarity == "Normal" || rarity == "Quest") item.rarity = Rarity::Normal;
        else if (rarity == "Magic") item.rarity = Rarity::Magic;
        else if (rarity == "Rare") item.rarity = Rarity::Rare;
        else if (rarity == "Unique") item.rarity = Rarity::Unique;
        else if (rarity == "Currency") item.rarity = Rarity::Currency;
        else if (rarity == "Gem") item.rarity = Rarity::Gem;
    }
    if (names.empty() || item.rarity == Rarity::None) return false;
    if (names.size() > 1) item.name = names[0];
    item.base = names.back();
    Identify(data, itemClass, item);

    for (size_t i = 1; i < sections.size(); ++i) {
        const bool carriesMods = item.rarity != Rarity::Currency && item.rarity != Rarity::Gem;
        if (carriesMods && ParseModSection(sections[i], data, item)) continue;
        for (const std::string& line : sections[i]) ParseProperty(line, item);
    }
    return true;
}
