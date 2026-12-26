// Part of tests.cpp: the samples of tests/items as the game writes them in its other languages must
// give the same search as in English. The translations come from the tables themselves, so this
// tests the parser and that the tables are whole, not the game's own wording.
#pragma once

static bool g_verbose = false;   // --verbose: also the translated samples that differ

using Texts = std::map<std::string, std::string>;

static std::string Replace(std::string s, const std::string& from, const std::string& to) {
    for (size_t at = s.find(from); at != std::string::npos; at = s.find(from, at + to.size())) s.replace(at, from.size(), to);
    return s;
}

class Translator {
public:
    Translator(const std::filesystem::path& folder, const std::string& code, const GameData& data) : m_words(data.WordsOf(code)), m_data(data) {
        const json english = Read(folder / "stats.json"), other = Read(folder / "lang" / (code + ".json"));
        std::map<std::pair<std::string, std::string>, json> rows;
        for (const json& s : other.at("stats")) rows[{ s[0], s[1] }] = s[2];
        for (const json& s : english) {
            std::string lowest = "~";
            for (const auto& [type, id] : s["t"].items()) lowest = (std::min)(lowest, id.get<std::string>());
            const auto row = rows.find({ s["r"], lowest });
            if (row == rows.end()) continue;
            for (const json& m : s["m"])
                for (const json& t : row->second)
                    if (m[1] == t[1] && m[2] == t[2] && Count(m[0]) == Count(t[0])) {
                        stats.push_back({ m[0], t[0], s["t"].get<Texts>(), s.contains("c") });
                        break;
                    }
        }
        for (const auto& [name, eng] : other.at("classes").items()) m_classes.emplace(eng.get<std::string>(), name);
    }

    struct Stat { std::string english, text; Texts ids; bool conditional = false; };   // only on some items
    std::vector<Stat> stats;

    // Of an item copied from an English client; `parsed` is what the parser made of it.
    std::string operator()(const std::string& text, const Item& parsed) const {
        std::vector<std::string> lines;
        for (size_t start = 0; start < text.size();) {
            const size_t end = (std::min)(text.find('\n', start), text.size());
            lines.push_back(Replace(text.substr(start, end - start), "\r", ""));
            start = end + 1;
        }
        std::string out;
        for (size_t i = 0; i < lines.size();) {
            size_t used = 1;
            out += Line(lines, i, parsed, used) + "\r\n";
            i += used;
        }
        return out;
    }

private:
    static json Read(const std::filesystem::path& path) { std::ifstream f(path, std::ios::binary); return json::parse(f); }
    static size_t Count(const json& s) { const std::string t = s; return static_cast<size_t>(std::count(t.begin(), t.end(), '#')); }

    std::string Line(const std::vector<std::string>& lines, size_t i, const Item& parsed, size_t& used) const {
        static const Words english;
        const std::string& line = lines[i];
        if (line.starts_with("Item Class: ")) {
            const auto it = m_classes.find(line.substr(12));
            return m_words.itemClass + ": " + (it == m_classes.end() ? line.substr(12) : it->second);
        }
        const char ns = parsed.rarity == Rarity::Gem ? 'G' : 'I';
        const std::string base = m_data.Translated(ns, parsed.base);
        if (parsed.rarity == Rarity::Unique && line == parsed.name && parsed.name != parsed.base) return m_data.Translated('U', line);
        if (line.starts_with("Superior ")) {
            const auto& [before, after] = m_words.qualities.front();
            return before + Replace(line.substr(9), parsed.base, base) + after;
        }
        if (i < 5 && line.find(parsed.base) != std::string::npos) return Replace(line, parsed.base, base);
        if (line.starts_with("{")) {
            std::string head = Replace(line, "Corruption Enhancement", m_words.corruption);
            for (const auto& [from, to] : { std::pair(english.fractured, m_words.fractured), std::pair(english.desecrated, m_words.desecrated),
                                            std::pair(english.crafted, m_words.crafted), std::pair(std::string("Prefix Modifier"), m_words.prefix),
                                            std::pair(std::string("Suffix Modifier"), m_words.suffix), std::pair(std::string("Implicit Modifier"), m_words.implicit),
                                            std::pair(std::string("(Tier"), "(" + m_words.tier) })
                if (const size_t at = head.find(from); at != std::string::npos) head.replace(at, from.size(), to);
            return head;
        }
        std::string whole = line;
        for (size_t n = 1; n <= 3; ++n) {   // a stat of several lines; the longest first would take two stats for one
            if (const std::string stat = StatLine(whole, parsed); !stat.empty()) { used = n; return stat; }
            if (i + n >= lines.size()) break;
            whole += "\n" + lines[i + n];
        }
        const std::string colon = m_words.code == "fr" ? " : " : ": ";
        if (line.starts_with("Requires: Level ")) return m_words.required + colon + m_words.level + line.substr(15);
#define X(name, eng)                                                                             \
        if (line.starts_with(english.name + ": ")) return Translate(line.substr(english.name.size() + 2), english.name, m_words.name + colon); \
        if (line == english.name || (&m_words.name == &m_words.unidentified && line.starts_with(english.name + " (")))                         \
            return m_words.name + line.substr(english.name.size());
        PRICECHECK_WORDS(X)
#undef X
        return line;
    }

    std::string Translate(const std::string& value, const std::string& label, const std::string& local) const {
        if (label != "Rarity") return local + value;
#define X(name, eng) if (value == eng) return local + m_words.name;
        PRICECHECK_WORDS(X)
#undef X
        return local + value;
    }

    // "+8(5-8) to Strength (rune)" in the other language, "" when no stat has this text.
    std::string StatLine(std::string line, const Item& parsed) const {
        line = Replace(Replace(line, "(...)", ""), "()", "");
        std::string tail;
        for (const char* tag : { " (rune)", " (enchant)", " (implicit)", " (fractured)", " (crafted)", " (desecrated)" })
            if (line.ends_with(tag)) {
                line.resize(line.size() - std::strlen(tag));
                line = Replace(line, std::string(tag) + "\n", "\n");
                tail = tag;
            }
        static const std::string kFixed = " \xE2\x80\x94 Unscalable Value";
        if (line.ends_with(kFixed)) { line.resize(line.size() - kFixed.size()); tail = " " + m_words.unscalable + tail; }
        static const std::regex number(R"([+-]?\d+(\.\d+)?(\([-+0-9.]+\))?)");
        std::vector<std::string> numbers;
        for (std::sregex_iterator it(line.begin(), line.end(), number), end; it != end; ++it) numbers.push_back(it->str());
        if (numbers.size() > 5) return {};
        for (unsigned keep = 0; keep < 1u << numbers.size(); ++keep) {
            std::string pattern;
            std::vector<std::string> values;
            size_t at = 0, n = 0;
            for (std::sregex_iterator it(line.begin(), line.end(), number), end; it != end; ++it, ++n) {
                pattern += line.substr(at, it->position() - at);
                if (keep & (1u << n)) pattern += it->str();
                else { pattern += '#'; values.push_back(it->str()); }
                at = static_cast<size_t>(it->position() + it->length());
            }
            pattern += line.substr(at);
            // Several stats can have this text: the one the parser took is meant.
            const auto taken = [&](const Stat& s) {
                return std::any_of(parsed.stats.begin(), parsed.stats.end(), [&](const ParsedStat& p) { return p.stat && p.stat->ids == s.ids; });
            };
            for (const Stat& s : stats) {
                if (Replace(s.english, "+#", "#") != pattern || !taken(s)) continue;
                std::string out;
                size_t v = 0;
                const std::string text = Replace(s.text, "+#", "#");
                for (const char c : text) { if (c == '#') out += values[v++]; else out += c; }
                return Replace(out, "\n", tail + "\r\n") + tail;
            }
        }
        return {};
    }

    const Words& m_words;
    const GameData& m_data;
    Texts m_classes;
};

static std::string FullQuery(const Item& item) {
    std::vector<Filter> filters = BuildFilters(item);
    SearchOptions options;
    ApplyProfile(item, Profile::Exact, 0, filters, options);
    for (Filter& f : filters) f.enabled = !f.id.empty();
    options.useBase = true;
    options.statsNeeded = 0;
    return json::parse(BuildQuery(item, filters, options)).dump(1);
}

// Which way a text says its number goes: 1 up, -1 down, 0 neither or both.
static int Direction(const std::string& code, std::string text) {
    struct Words { std::vector<std::string> up, down; };
    static const std::map<std::string, Words> words{
        { "en", { { " increased ", " more ", " faster" }, { " reduced ", " less ", " slower" } } },
        { "pt_BR", { { "aumentad", "% mais" }, { "reduzid", "% menos" } } },
        { "ru", { { "увелич", "больше", "быстрее" }, { "уменьш", "меньше", "медленнее", "снижен" } } },
        { "es", { { "aumentad", "% más" }, { "reducid", "% menos" } } },
        { "ko", { { "증가", "증폭" }, { "감소", "감폭" } } },
        { "de", { { "erhöht", "% mehr", "schneller" }, { "verringert", "% weniger", "langsamer" } } },
        { "fr", { { "augmentation", "% plus rapide" }, { "réduction" } } },
        { "ja", { { "増加", "上昇" }, { "減少", "低下" } } },
        { "th", { { "เพิ่ม" }, { "ลด" } } },
    };
    for (char& c : text) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    for (const char* slower : { "mais devagar", "más despacio", "más lent", "plus lent" })   // not a "more"
        if (const size_t at = text.find(slower); at != std::string::npos) text.replace(at, std::strlen(slower), " slower ");
    const auto has = [&](const std::vector<std::string>& of) { return std::any_of(of.begin(), of.end(), [&](const std::string& w) { return text.find(w) != std::string::npos; }); };
    const bool up = has(words.at(code).up), down = text.find(" slower ") != std::string::npos || has(words.at(code).down);
    return static_cast<int>(up) - static_cast<int>(down);
}

// Every text of every language goes the way the English ones go: "increased" up, "reduced" negated.
static void TestSigns() {
    const std::filesystem::path folder = g_repo / "Plugins" / "PriceCheck" / "data";
    const auto read = [](const std::filesystem::path& path) { std::ifstream f(path, std::ios::binary); return json::parse(f); };
    // The game's Thai says "reduced" of the bonus.
    const std::set<std::string> mistranslated{ "ลดประสิทธิภาพการสำรองพลังวิญญาณของ สกิล #%" };
    std::map<std::string, int> plain;   // where the number of a stat goes when it is not negated
    int texts = 0;
    const auto check = [&](const std::string& code, const std::string& key, const json& matchers) {
        for (const json& t : matchers) {
            const std::string text = t[0].get<std::string>();
            if (text.find('#') == std::string::npos || !t[1].is_null()) continue;
            const int says = Direction(code, text), expected = plain[key] * (t[2] == 0 ? 1 : -1);
            if (!says || !expected) continue;
            ++texts;
            if ((says == expected) == mistranslated.contains(text)) { ++g_failed; std::printf("%s: wrong sign: %s\n", code.c_str(), text.c_str()); }
        }
    };
    for (const json& s : read(folder / "stats.json")) {
        std::string lowest = "~";
        for (const auto& [type, id] : s["t"].items()) lowest = (std::min)(lowest, id.get<std::string>());
        const std::string key = s["r"].get<std::string>() + lowest;
        int votes = 0;
        for (const json& t : s["m"])
            if (t[1].is_null()) votes += Direction("en", t[0]) * (t[2] == 0 ? 1 : -1);
        plain[key] = (votes > 0) - (votes < 0);
        check("en", key, s["m"]);
    }
    CHECK(texts > 1500);
    for (const auto& file : std::filesystem::directory_iterator(folder / "lang")) {
        const int before = texts;
        const json table = read(file.path());
        for (const json& s : table.at("stats")) check(file.path().stem().string(), s[0].get<std::string>() + s[1].get<std::string>(), s[2]);
        CHECK(texts - before > 1200);
    }
    std::printf("signs: %d texts\n", texts);
}

// Each English text with a plain number, and whether the language has such a text for it.
static std::vector<std::pair<std::string, bool>> SignsOf(const std::filesystem::path& folder, const std::string& code) {
    const auto read = [](const std::filesystem::path& path) { std::ifstream f(path, std::ios::binary); return json::parse(f); };
    const auto plain = [](const json& texts, int negated) {
        return std::any_of(texts.begin(), texts.end(), [&](const json& t) { return t[0].get<std::string>().find('#') != std::string::npos && t[1].is_null() && t[2] == negated; });
    };
    std::map<std::string, bool> english;
    for (const json& s : read(folder / "stats.json")) {
        std::string lowest = "~";
        for (const auto& [type, id] : s["t"].items()) lowest = (std::min)(lowest, id.get<std::string>());
        english[s["r"].get<std::string>() + lowest] = plain(s["m"], 0);
    }
    std::vector<std::pair<std::string, bool>> out;
    const json table = read(folder / "lang" / (code + ".json"));
    for (const json& s : table.at("stats"))
        if (english[s[0].get<std::string>() + s[1].get<std::string>()]) out.emplace_back(s[0], plain(s[2], 0) || !plain(s[2], 1));
    return out;
}

static void TestLanguage(const std::string& code) {
    const std::filesystem::path folder = g_repo / "Plugins" / "PriceCheck" / "data";
    GameData data;
    data.Load(folder);
    data.LoadLanguage(folder / "lang" / (code + ".json"));
    CHECK(data.Language() == code);
    const Translator translate(folder, code, data);

    int differences = 0;
    for (const auto& entry : std::filesystem::directory_iterator(g_repo / "tests" / "items")) {
        const std::string name = entry.path().stem().string(), text = ReadItem(name);
        Item english, item;
        if (!ParseItem(text, data, english)) { ++g_failed; continue; }     // English still works beside it
        const std::string translated = translate(text, english);
        bool same = LanguageOf(translated) == code && ParseItem(translated, data, item);
        if (same && item.base != english.base && std::count(item.otherBases.begin(), item.otherBases.end(), english.base))
            same = ParseItem(translated, data, item, english.base);
        same = same && item.known == english.known && item.identified == english.identified && item.name == english.name &&
               item.prefixes == english.prefixes && item.suffixes == english.suffixes && item.stack == english.stack;
        const std::string a = FullQuery(english), b = same ? FullQuery(item) : "";
        if (same && a == b) continue;
        ++differences;
        std::printf("%s: %s differs%s\n", code.c_str(), name.c_str(), same ? "" : " (item)");
        if (g_verbose) std::printf("%s\n", translated.c_str());
        for (size_t i = 0; i < (std::max)(english.stats.size(), item.stats.size()); ++i) {
            const ParsedStat none, &e = i < english.stats.size() ? english.stats[i] : none, &t = i < item.stats.size() ? item.stats[i] : none;
            if (e.tradeId != t.tradeId || !Near(e.value, t.value) || e.type != t.type)
                std::printf("  %s %s %g [%s] | %s %s %g [%s]\n", e.type.c_str(), e.tradeId.c_str(), e.value, e.text.c_str(), t.type.c_str(), t.tradeId.c_str(), t.value, t.text.c_str());
        }
    }
    g_failed += differences;

    // Two items of one name: the class tells them apart, or the player does. A magic item's name has
    // its modifiers' names around the base.
    const auto parse = [&](const std::string& of, const Words& w, const std::string& base, const std::string& choice = "", const std::string& name = "Oblivion Song") {
        Item i;
        std::string itemClass = of;
        for (const json rows = json::parse(std::ifstream(folder / "lang" / (code + ".json"), std::ios::binary)).at("classes"); const auto& [local, eng] : rows.items())
            if (eng == of) itemClass = local;
        const std::string text = w.itemClass + ": " + itemClass + "\r\n" + w.rarity + ": " + (name.empty() ? w.magic : name == "Oblivion Song" ? w.rare : w.unique) +
                                 "\r\n" + (name.empty() ? "" : name + "\r\n") + base + "\r\n--------\r\n" + w.itemLevel + ": 80\r\n";
        CHECK(ParseItem(text, data, i, choice));
        return i;
    };
    const Words& w = data.WordsOf(code);
    if (code == "pt_BR") {
        const Item either = parse("Gloves", w, "Luvas Vaal");
        CHECK(either.known && either.otherBases.size() == 1 && either.shownBase == "Luvas Vaal");
        CHECK(either.base != either.otherBases[0] && parse("Gloves", w, "Luvas Vaal", either.otherBases[0]).base == either.otherBases[0]);
    }
    if (code == "de") {
        CHECK(parse("Two Hand Maces", w, "Schmiedehammer").otherBases.size() + parse("One Hand Maces", w, "Schmiedehammer").otherBases.size() == 0);
        CHECK(parse("Two Hand Maces", w, "Schmiedehammer").base != parse("One Hand Maces", w, "Schmiedehammer").base);
    }
    {
        const std::string local = data.Translated('I', "Sapphire Ring");
        const Item magic = parse("Rings", w, "Xyz " + local + " Zyx", "", "");
        CHECK(magic.base == "Sapphire Ring" && magic.otherBases.empty());
    }

    // As the game itself writes them, which the tables' source does not always have.
    if (code == "pt_BR") CHECK(parse("Rings", w, data.Translated('I', "Sapphire Ring") + " de Qualidade Superior").base == "Sapphire Ring");
    if (code == "pt_BR") CHECK(parse("Rings", w, data.Translated('I', "Sapphire Ring") + " Superior").base == "Sapphire Ring");
    if (code == "fr") {
        Item i;
        CHECK(ParseItem(w.itemClass + " : Arcs\r\n" + w.rarity + " : Rare\r\nX\r\nY\r\n--------\r\nD\xC3\xA9g\xC3\xA2ts de Chaos : 10-20\r\n--------\r\n", data, i) && i.chaosDamage == 15.0);
    }
    // Where English has the plain text ("increased") the translation has one too.
    const auto signs = SignsOf(folder, code);
    CHECK(signs.size() > 1000);
    for (const auto& [english, texts] : signs)
        if (!texts) { ++g_failed; std::printf("%s: only the negated text of: %s\n", code.c_str(), english.c_str()); }

    // Every text of the tables, each with a number, is found as the stat it belongs to or as one the
    // game writes with the same words.
    int wrong = 0, other = 0;
    for (const Translator::Stat& s : translate.stats) {
        // A text only runes or base types have is written with its kind.
        if (s.conditional) continue;
        std::string tag;
        if (!s.ids.contains("explicit"))
            for (const char* type : { "implicit", "enchant", "rune" })
                if (tag.empty() && s.ids.contains(type)) tag = std::string(" (") + type + ")";
        if (tag.empty() && !s.ids.contains("explicit")) continue;
        const std::string line = Replace(Replace(s.text, "#", "7"), "\n", tag + "\r\n") + tag;
        const std::string text = data.WordsOf(code).itemClass + ": x\r\n" + data.WordsOf(code).rarity + ": " + data.WordsOf(code).rare +
                                 "\r\nx\r\nx\r\n--------\r\n" + (tag.empty() ? "{ x }\r\n" : "") + line + "\r\n";
        Item item;
        if (!ParseItem(text, data, item) || item.stats.empty() || !item.stats[0].stat) { if (++wrong <= 3) std::printf("%s: not found: %s\n", code.c_str(), s.text.c_str()); continue; }
        other += item.stats[0].stat->ids != s.ids;
    }
    std::printf("%s: %zu texts, %d not found, %d taken for another stat of the same words\n", code.c_str(), translate.stats.size(), wrong, other);
    if (wrong > 5 || other > 150) ++g_failed;
}

static void TestLanguages() {
    TestSigns();
    for (const char* code : kGameLanguages)
        if (std::string(code) != "en") TestLanguage(code);
    CHECK(LanguageOf("Item Class: Bows\r\n") == "en" && LanguageOf("Rareté : Rare\n") == "fr" && LanguageOf("アイテムクラス：指輪") == "ja");
    CHECK(LanguageOf("Item Classic") == "" && LanguageOf("") == "" && LanguageOf("Rareza") == "");
    CHECK(CleanLine("a\xC2\xA0<size:37>{b} c") == "a b c");
}

// Every sample in every language: <folder>/<language>/<sample>.txt, for the preview.
static void WriteTranslated(const std::filesystem::path& to) {
    const std::filesystem::path folder = g_repo / "Plugins" / "PriceCheck" / "data";
    for (const std::string code : kGameLanguages) {
        std::filesystem::create_directories(to / code);
        GameData data;
        data.Load(folder);
        if (code != "en") data.LoadLanguage(folder / "lang" / (code + ".json"));
        const auto translate = code == "en" ? nullptr : std::make_unique<Translator>(folder, code, data);
        for (const auto& entry : std::filesystem::directory_iterator(g_repo / "tests" / "items")) {
            const std::string text = ReadItem(entry.path().stem().string());
            Item item;
            if (!ParseItem(text, data, item)) continue;
            std::ofstream(to / code / entry.path().filename(), std::ios::binary) << (translate ? (*translate)(text, item) : text);
        }
    }
}
