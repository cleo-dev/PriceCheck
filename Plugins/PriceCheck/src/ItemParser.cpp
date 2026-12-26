#include "ItemParser.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <string_view>

namespace {

using Lines = std::vector<std::string>;

constexpr std::string_view kEmDash = "\xE2\x80\x94";
constexpr std::string_view kWideColon = "\xEF\xBC\x9A", kWideOpen = "\xEF\xBC\x88", kWideClose = "\xEF\xBC\x89";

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

// The text after "<label>:", when the line starts with it, in capitals or not. French puts a space
// before the colon, Japanese can use a wide one.
bool After(const std::string& line, std::string_view label, std::string& rest) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; };
    if (line.size() < label.size() || !std::equal(label.begin(), label.end(), line.begin(), [&](char a, char b) { return lower(a) == lower(b); })) return false;
    size_t at = line.find_first_not_of(' ', label.size());
    if (at == std::string::npos) return false;
    if (line[at] == ':') ++at;
    else if (line.compare(at, kWideColon.size(), kWideColon) == 0) at += kWideColon.size();
    else return false;
    rest = Trim(std::string_view(line).substr(at));
    return true;
}

// The first number of a text: "+1,043 (augmented)" -> 1043. A separator before three digits groups
// thousands, before fewer it is the decimal point, whichever of them the language uses.
double FirstNumber(std::string_view s) {
    size_t i = 0;
    while (i < s.size() && !IsDigit(s[i])) ++i;
    std::string digits;
    while (i < s.size()) {
        if (IsDigit(s[i])) { digits += s[i++]; continue; }
        size_t after = 0;
        while (i + 1 + after < s.size() && IsDigit(s[i + 1 + after])) ++after;
        const bool space = s[i] == ' ';
        if (after == 0 || (s[i] != '.' && s[i] != ',' && !space) || (space && after != 3)) break;
        if (after != 3) digits += '.';
        ++i;
    }
    return ToNumber(digits).value_or(0.0);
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

std::vector<Lines> SplitSections(std::string text, bool translated) {
    EraseAll(text, "\xE2\x80\x8B");   // zero-width spaces stand for gem icons
    std::vector<Lines> sections(1);
    for (size_t start = 0; start <= text.size();) {
        const size_t end = (std::min)(text.find('\n', start), text.size());
        std::string line = Trim(std::string_view(text).substr(start, end - start));
        if (translated) line = Trim(CleanLine(std::move(line)));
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
        // Between two percentages it is no sign: "3%-7%".
        if (line[i] == '+' || (line[i] == '-' && (i == 0 || line[i - 1] != '%'))) ++digit;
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
        n.value = ToNumber(n.text).value_or(0.0);
        n.decimals = n.text.find('.') != std::string::npos;
        out += '#';

        if (end < line.size() && line[end] == '(') {
            const size_t close = line.find(')', end);
            if (close != std::string::npos) {
                const std::string range = line.substr(end + 1, close - end - 1);
                if (range.find_first_not_of("0123456789.+-") == std::string::npos) {
                    n.decimals = n.decimals || range.find('.') != std::string::npos;
                    if (const size_t dash = range.find('-', 1); dash != std::string::npos) {
                        const double a = ToNumber(range).value_or(0.0), b = ToNumber(std::string_view(range).substr(dash + 1)).value_or(0.0);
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
            // A translation can drop what tells a weapon's own modifier from a general one.
            const bool fits = item.language != "en" && m.stat->local && IsWeapon(item.category);
            if (!general || (fits && !general->stat->local)) general = &m;
        } else if (!condition.empty() && ConditionHolds(condition, item)) {
            return &m;
        }
    }
    return usable == 1 ? only : general;
}

bool MatchStat(std::string line, const std::string& type, const GameData& data, const Item& item, ParsedStat& out) {
    if (line.find('#') != std::string::npos) return false;   // below it stands for a number; the game writes none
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
        const std::vector<StatMatch>* matches = data.FindStat(text, item.language);
        const StatMatch* match = matches ? ChooseStat(*matches, type, item) : nullptr;
        if (!match) continue;

        out.stat = match->stat;
        out.english = match->stat->ref;
        for (size_t at = out.english.find('#'), n = 0; at != std::string::npos && n < values.size(); at = out.english.find('#', at), ++n)
            out.english.replace(at, 1, values[n].text);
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

// "1,5%" -> "1.5%"
std::string DecimalPoints(std::string line) {
    for (size_t i = 1; i + 1 < line.size(); ++i) {
        if (line[i] != ',' || !IsDigit(line[i - 1]) || !IsDigit(line[i + 1])) continue;
        size_t after = 0;
        while (i + 1 + after < line.size() && IsDigit(line[i + 1 + after])) ++after;
        if (after < 3) line[i] = '.';
    }
    return line;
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
        if (line.starts_with("(") || line.starts_with(kWideOpen)) reminder = true;
        const bool drop = reminder;
        if (line.ends_with(")") || line.ends_with(kWideClose)) reminder = false;
        return drop;
    });

    const auto scalable = [&](std::string line) {
        return StripSuffix(line, data.WordsOf(item.language).unscalable) ? Trim(line) : line;
    };
    for (size_t start = 0; start < lines.size();) {
        ParsedStat stat;
        stat.type = type;
        stat.affix = affix;
        stat.tier = tier;
        std::string joined;
        size_t used = 0;
        for (size_t end = start; end < lines.size() && !used; ++end) {   // one stat can span lines
            joined += (end == start ? "" : "\n") + lines[end];
            const std::string line = scalable(joined);
            if (MatchStat(line, type, data, item, stat) ||
                (item.language != "en" && MatchStat(DecimalPoints(line), type, data, item, stat))) {
                stat.text = DisplayText(line);
                used = end - start + 1;
            }
        }
        if (!used) {
            stat.text = DisplayText(scalable(lines[start]));
            used = 1;
        }
        item.stats.push_back(std::move(stat));
        start += used;
    }
}

// Removes the " (rune)" kind of tag from every line; returns the modifier type it names, or "".
// The game writes these in English in every language.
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
// { Mod. de sufijo "de hielo" fracturado (Grado: 2) — Elementales, Hielo }
std::string ParseModHeader(const std::string& line, const Words& words, char& affix, int& tier) {
    std::string kind = line.substr(1, line.size() - 2);
    kind.resize((std::min)(kind.find(kEmDash), kind.size()));
    // The name goes first: it can hold any word.
    for (const auto& [open, close] : { std::pair<std::string_view, std::string_view>{ "\"", "\"" }, { "\xC2\xAB", "\xC2\xBB" } }) {
        const size_t from = kind.find(open);
        const size_t to = from == std::string::npos ? from : kind.find(close, from + open.size());
        if (to != std::string::npos) kind.erase(from, to + close.size() - from);
    }
    tier = 0;
    if (const size_t open = kind.find('('); open != std::string::npos) {
        std::string value;
        if (After(kind.substr(open + 1), words.tier, value)) tier = std::atoi(value.c_str());
        kind.resize(open);
    }
    const auto has = [&](const std::string& word) { return kind.find(word) != std::string::npos; };
    affix = has(words.prefix) ? 'P' : has(words.suffix) ? 'S' : '\0';
    if (has(words.fractured)) return "fractured";
    if (has(words.desecrated)) return "desecrated";
    if (has(words.crafted)) return "crafted";
    if (has(words.implicit)) return "implicit";
    if (has(words.corruption) || has(words.enhancement)) return "enchant";
    return "explicit";
}

bool IsModHeader(const std::string& line) { return line.starts_with("{") && line.ends_with("}"); }

bool ParseModSection(const Lines& section, const GameData& data, Item& item) {
    const std::string plain = item.category == "Relic" ? "sanctum" : "explicit";
    const Words& words = data.WordsOf(item.language);
    if (std::any_of(section.begin(), section.end(), IsModHeader)) {
        for (size_t i = 0; i < section.size();) {
            char affix = 0;
            int tier = 0;
            std::string type = plain;
            if (IsModHeader(section[i])) {
                type = ParseModHeader(section[i++], words, affix, tier);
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
    if (std::string skill; After(section.front(), words.grantsSkill, skill)) {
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

void ParseProperty(const std::string& line, const Words& w, Item& item) {
    std::string v;
    const auto whole = [&] { return static_cast<int>((std::min)(FirstNumber(v), 1e9)); };
    if (After(line, w.itemLevel, v)) item.itemLevel = whole();
    else if (line.starts_with(w.quality)) { v = line; item.quality = whole(); }    // "Quality (Cold Modifiers): +20%"
    else if (After(line, w.stackSize, v)) item.stack = (std::max)(1, whole());
    else if (After(line, w.physicalDamage, v)) item.physicalDamage = AverageDamage(v);
    else if (After(line, w.elementalDamage, v) || After(line, w.fireDamage, v) || After(line, w.coldDamage, v) ||
             After(line, w.lightningDamage, v))
        item.elementalDamage += AverageDamage(v);
    else if (After(line, w.chaosDamage, v)) item.chaosDamage = AverageDamage(v);
    else if (After(line, w.critChance, v)) item.critChance = FirstNumber(v);
    else if (After(line, w.reloadTime, v)) item.reloadTime = FirstNumber(v);
    else if (After(line, w.attackSpeed, v)) item.attacksPerSecond = FirstNumber(v);
    else if (After(line, w.armour, v)) item.armour = whole();
    else if (After(line, w.evasion, v)) item.evasion = whole();
    else if (After(line, w.energyShield, v)) item.energyShield = whole();
    else if (After(line, w.ward, v)) item.ward = whole();
    else if (After(line, w.block, v)) item.block = whole();
    else if (After(line, w.spirit, v)) item.spirit = whole();
    else if (After(line, w.sockets, v)) item.sockets = static_cast<int>(std::count(v.begin(), v.end(), item.rarity == Rarity::Gem ? 'G' : 'S'));
    else if (After(line, w.gemLevel, v) && item.rarity == Rarity::Gem) item.gemLevel = whole();
    else if (After(line, w.required, v)) { if (v.starts_with(w.level)) item.requiredLevel = whole(); }
    else if (After(line, w.revives, v)) item.revives = whole();
    else if (After(line, w.packSize, v)) item.packSize = whole();
    else if (After(line, w.dropRarity, v)) item.dropRarity = whole();
    else if (After(line, w.monsterRarity, v)) item.monsterRarity = whole();
    else if (After(line, w.monsterEffect, v)) item.monsterEffect = whole();
    else if (After(line, w.waystoneChance, v)) item.waystoneChance = whole();
    else if (line == w.corrupted || line == w.unmodifiable) item.corrupted = true;
    else if (line == w.twiceCorrupted) item.corrupted = item.twiceCorrupted = true;
    else if (line == w.sanctified) item.sanctified = true;
    else if (line == w.fracturedItem) item.fractured = true;
    else if (line == w.mirrored) item.mirrored = true;
    else if (line == w.unidentified || line.starts_with(w.unidentified + " (")) item.identified = false;
}

// The items a name of the text stands for.
std::vector<const ItemInfo*> FindNamed(const GameData& data, const Item& item, char ns, const std::string& name) {
    if (item.language != "en") return data.FindTranslated(ns, name);
    const ItemInfo* info = data.FindItem(ns, name);
    return info ? std::vector<const ItemInfo*>{ info } : std::vector<const ItemInfo*>();
}

// The base inside a magic item's name: the longest run of its words that names a base of the item's
// category ("Sanguine Iron Ring" is a ring, not the currency Sanguine Iron). Japanese and Thai put
// no spaces between words, so any run of letters can be one there.
std::string MagicBase(const std::string& name, const std::string& category, const GameData& data, const Item& item) {
    const bool letters = item.language == "ja" || item.language == "th";
    std::vector<size_t> starts{ 0 };
    for (size_t i = 1; i < name.size(); ++i)
        if (letters ? (name[i] & 0xC0) != 0x80 : name[i - 1] == ' ') starts.push_back(i);
    std::string best;
    for (size_t first = 0; first < starts.size(); ++first) {
        for (size_t next = first + 1; next <= starts.size(); ++next) {
            const size_t end = next == starts.size() ? name.size() : starts[next] - (letters ? 0 : 1);
            const std::string part = name.substr(starts[first], end - starts[first]);
            if (part.size() <= best.size()) continue;
            for (const ItemInfo* info : FindNamed(data, item, 'I', part))
                if (category.empty() ? !info->category.empty() && info->category != "Currency" : info->category == category) best = part;
        }
    }
    return best;
}

// Sets the names of the text to their English ones, and what the tables know of the item.
void Identify(const GameData& data, const std::string& itemClass, const std::string& choice, Item& item) {
    const char ns = item.rarity == Rarity::Gem ? 'G' : 'I';
    const std::string category = CategoryOfClass(item.language == "en" ? itemClass : data.EnglishClass(itemClass));
    if (FindNamed(data, item, ns, item.base).empty()) {
        // The first that leaves a known name, or the first that fits.
        std::string plain;
        for (const auto& [before, after] : data.WordsOf(item.language).qualities) {
            if (item.base.size() <= before.size() + after.size() || !item.base.starts_with(before) || !item.base.ends_with(after)) continue;
            const std::string rest = Trim(std::string_view(item.base).substr(before.size(), item.base.size() - before.size() - after.size()));
            const bool known = !FindNamed(data, item, ns, rest).empty();
            if (plain.empty() || known) plain = rest;
            if (known) break;
        }
        if (!plain.empty()) item.base = plain;
    }
    std::vector<const ItemInfo*> bases = FindNamed(data, item, ns, item.base);
    if (bases.empty() && item.rarity == Rarity::Magic) {
        if (const std::string base = MagicBase(item.base, category, data, item); !base.empty()) item.base = base;
        bases = FindNamed(data, item, ns, item.base);
    }
    item.shownBase = item.base;
    item.shownName = item.name.empty() ? item.base : item.name;

    // Of several bases with this name, the one of the item's class, of this unique, or the one chosen.
    const auto keep = [&](const auto& fits) {
        if (bases.size() > 1 && std::any_of(bases.begin(), bases.end(), fits)) std::erase_if(bases, [&](const ItemInfo* b) { return !fits(b); });
    };
    keep([&](const ItemInfo* b) { return b->category == category; });
    if (item.rarity == Rarity::Unique && !item.name.empty()) {
        const std::vector<const ItemInfo*> uniques = FindNamed(data, item, 'U', item.name);
        const auto ofBase = [&](const ItemInfo* u) {
            return std::any_of(bases.begin(), bases.end(), [&](const ItemInfo* b) { return b->name == u->uniqueBase; });
        };
        if (const auto it = std::find_if(uniques.begin(), uniques.end(), ofBase); it != uniques.end()) {
            item.name = (*it)->name;
            keep([&](const ItemInfo* b) { return b->name == (*it)->uniqueBase; });
            item.known = true;
        } else if (!uniques.empty()) {
            item.name = uniques.front()->name;
            item.known = true;
        }
    }
    const ItemInfo* base = bases.empty() ? nullptr : bases.front();
    for (const ItemInfo* b : bases)
        if (b->name == choice) base = b;
    for (const ItemInfo* b : bases)
        if (b != base && b->name != base->name) item.otherBases.push_back(b->name);
    if (base) {
        item.base = base->name;
        item.category = base->category;
        item.tradeTag = base->tradeTag;
        item.known = true;
        item.knownBase = ns == 'I';
    }
    if (item.category.empty() && ns == 'I') item.category = category;   // a base newer than the tables
    if (item.name.empty() || ns == 'G') item.name = item.base;
}

}  // namespace

// In a language the plugin does not know, by the lines between its parts.
bool LooksLikeItem(const std::string& text) { return !LanguageOf(text).empty() || text.find("\n--------") != std::string::npos; }

bool ParseItem(const std::string& text, const GameData& data, Item& item, const std::string& base) {
    item = Item();
    item.language = LanguageOf(text);
    if (item.language.empty() || (item.language != "en" && item.language != data.Language())) return false;
    const Words& words = data.WordsOf(item.language);
    std::vector<Lines> sections = SplitSections(text, item.language != "en");
    if (sections.empty()) return false;

    // An item the character cannot use puts its warning, and a separator, before the name.
    if (sections.size() > 1 && sections[0].back().starts_with(words.cannotUse)) {
        sections[0].pop_back();
        sections[0].insert(sections[0].end(), sections[1].begin(), sections[1].end());
        sections.erase(sections.begin() + 1);
    }

    Lines names;
    std::string itemClass;
    for (const std::string& line : sections[0]) {
        std::string rarity;
        if (After(line, words.itemClass, itemClass)) continue;
        // The Thai game writes this one in English.
        if (!After(line, words.rarity, rarity) && !After(line, "Rarity", rarity)) { names.push_back(line); continue; }
        for (const Words& w : { std::cref(words), std::cref(data.WordsOf("en")) }) {
            if (item.rarity != Rarity::None) break;
            if (rarity == w.normal || rarity == w.quest) item.rarity = Rarity::Normal;
            else if (rarity == w.magic) item.rarity = Rarity::Magic;
            else if (rarity == w.rare) item.rarity = Rarity::Rare;
            else if (rarity == w.unique) item.rarity = Rarity::Unique;
            else if (rarity == w.currency) item.rarity = Rarity::Currency;
            else if (rarity == w.gem) item.rarity = Rarity::Gem;
        }
    }
    if (names.empty() || item.rarity == Rarity::None) return false;
    if (names.size() > 1) item.name = names[0];
    item.base = names.back();
    Identify(data, itemClass, base, item);

    for (size_t i = 1; i < sections.size(); ++i) {
        const bool carriesMods = item.rarity != Rarity::Currency && item.rarity != Rarity::Gem;
        if (carriesMods && ParseModSection(sections[i], data, item)) continue;
        for (const std::string& line : sections[i]) ParseProperty(line, words, item);
    }
    return true;
}
