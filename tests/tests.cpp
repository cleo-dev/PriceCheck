// Console tests of everything that needs neither the game nor the host.
//   tests.exe <repo>          parser, filters, queries, limiter, clipboard texts of tests/items
//   tests.exe <repo> --data   only whether new tables are good enough to be handed out
//   tests.exe <repo> --live   also searches the real trade site for a few items
#include "../Plugins/PriceCheck/lib/nlohmann/json.hpp"
#include "../Plugins/PriceCheck/src/DataStore.h"
#include "../Plugins/PriceCheck/src/Files.h"
#include "../Plugins/PriceCheck/src/Images.h"
#include "../Plugins/PriceCheck/src/ItemParser.h"
#include "../Plugins/PriceCheck/src/RateLimiter.h"
#include "../Plugins/PriceCheck/src/TradeQuery.h"
#define private public
#include "../Plugins/PriceCheck/src/TradeService.h"
#undef private
#include "../Plugins/PriceCheck/src/Trends.h"

#include <d3d11.h>

#include <cmath>
#include <algorithm>
#include <clocale>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <regex>
#include <set>
#include <thread>

using nlohmann::json;

static int g_failed = 0;
#define CHECK(condition) \
    do { if (!(condition)) { ++g_failed; std::printf("FAILED line %d: %s\n", __LINE__, #condition); } } while (0)

static bool Near(double a, double b) { return std::fabs(a - b) < 0.001; }

static std::filesystem::path g_repo;
static GameData g_data;

static std::string ReadItem(const std::string& name) {
    std::ifstream file(g_repo / "tests" / "items" / (name + ".txt"), std::ios::binary);
    return { std::istreambuf_iterator<char>(file), {} };
}

static Item Parse(const std::string& name) {
    Item item;
    if (!ParseItem(ReadItem(name), g_data, item)) { ++g_failed; std::printf("FAILED: %s was not parsed\n", name.c_str()); }
    return item;
}

static const ParsedStat* Find(const Item& item, const std::string& tradeId) {
    for (const ParsedStat& s : item.stats) if (s.tradeId == tradeId) return &s;
    return nullptr;
}

static void TestEverySampleMatches() {
    for (const auto& entry : std::filesystem::directory_iterator(g_repo / "tests" / "items")) {
        const std::string name = entry.path().stem().string();
        const Item item = Parse(name);
        // Renamed in the game since Exiled Exchange 2 wrote these two samples.
        const bool renamed = name == "MetaSkillGem" || name == "TwoLineOneImplicitItem";
        if (item.known == renamed) { ++g_failed; std::printf("FAILED: %s: known = %d, base '%s'\n", name.c_str(), item.known, item.base.c_str()); }
        for (const ParsedStat& s : item.stats)
            if (!s.stat) std::printf("  note: %s: no stat for [%s] %s\n", name.c_str(), s.type.c_str(), s.text.c_str());
    }
}

#include "language_tests.h"

// Text the game never writes must be left aside, not end the program.
static void TestOddTexts() {
    const std::string head = "Item Class: Rings\nRarity: Rare\nHate Turn\nRuby Ring\n--------\nItem Level: 99999999999999999999\n--------\n{ Prefix Modifier \"X\" (Tier: 1) }\n";
    for (const char* line : { "# to Strength", "+5(#) to Strength", "+#% to Fire Resistance and 5(1-9) #", "(", "{", "<a>{", "+(-)5(-) to" }) {
        Item item;
        CHECK(ParseItem(head + line + "\n+30(20-30) to maximum Life\n", g_data, item));
        CHECK(*line == '(' ? item.stats.empty() : !item.stats.empty() && item.stats.back().text == "+30 to maximum Life");   // "(": a reminder
        BuildFilters(item);
    }
    CHECK(ToNumber("+1.5") == 1.5 && ToNumber("-2") == -2.0 && !ToNumber("-") && !ToNumber(""));
}

static void TestParser() {
    const Item bow = Parse("RareItem");
    CHECK(bow.rarity == Rarity::Rare && bow.name == "Oblivion Strike" && bow.base == "Rider Bow" && bow.category == "Bow");
    CHECK(Near(bow.physicalDamage, 48.5) && Near(bow.elementalDamage, 86.0) && Near(bow.attacksPerSecond, 1.2));
    CHECK(bow.itemLevel == 80 && bow.stats.size() == 5);
    CHECK(bow.stats[0].hasValue && Near(bow.stats[0].value, 43.5) && bow.stats[0].tier == 4 && bow.stats[0].stat->local);

    const Item maul = Parse("MagicItem");
    CHECK(maul.base == "Temple Maul" && maul.category == "Two Hand Mace" && maul.stats.size() == 2);

    const Item crown = Parse("NormalItem");
    CHECK(crown.rarity == Rarity::Normal && crown.base == "Divine Crown" && crown.armour == 174 && crown.quality == 9);

    const Item crossbow = Parse("HighDamageRareItem");
    CHECK(Near(crossbow.physicalDamage, 728.5) && crossbow.sockets == 2 && crossbow.quality == 29);

    const Item ring = Parse("RareWithImplicit");
    CHECK(Find(ring, "explicit.stat_4080418644") && Near(Find(ring, "explicit.stat_4080418644")->value, 12));   // Strength
    CHECK(Find(ring, "explicit.stat_4220027924") && Near(Find(ring, "explicit.stat_4220027924")->value, 15));   // cold
    CHECK(!ring.stats.empty() && ring.stats[0].type == "implicit");

    const Item amulet = Parse("NewExplicitTypeDefinitions");
    const ParsedStat* cold = Find(amulet, "explicit.stat_4220027924");
    CHECK(cold && cold->type == "fractured" && cold->tier == 2);

    const Item armour = Parse("ArmourHighValueRareItem");   // "reduced" is a negative roll of "increased"
    bool reduced = false;
    for (const ParsedStat& s : armour.stats) reduced |= s.hasValue && Near(s.value, -48);
    CHECK(reduced && armour.armour == 3075);

    CHECK(bow.stats[0].affix == 'P');
    const Item spark = Parse("UniqueItem");   // 56(50-70), 40, +26(20-30), +5, 40
    CHECK(spark.stats[0].roll == 30 && spark.stats[1].roll == -1 && spark.stats[2].roll == 60 && spark.stats[0].affix == 0);

    const Item gem = Parse("UncutSkillGem");
    CHECK(gem.rarity == Rarity::Currency && gem.base == "Uncut Skill Gem (Level 19)" && !gem.tradeTag.empty());
    const Item meta = Parse("MetaSkillGem");
    CHECK(meta.rarity == Rarity::Gem && meta.gemLevel == 14);
    CHECK(!Parse("UnidentifiedBase").identified && Parse("Map8Mod").corrupted);

    Item none;
    CHECK(!ParseItem("just some text", g_data, none) && !ParseItem("", g_data, none) && !ParseItem("Item Class: Rings", g_data, none));
    Item warned;
    CHECK(ParseItem("Item Class: Rings\r\nRarity: Rare\r\nYou cannot use this item. Its stats will be ignored\r\n--------\r\n"
                    "Rune Loop\r\nPrismatic Ring\r\n--------\r\nItem Level: 79\r\n", g_data, warned));
    CHECK(warned.base == "Prismatic Ring" && warned.name == "Rune Loop" && warned.itemLevel == 79);
    Item stack;
    CHECK(ParseItem("Item Class: Stackable Currency\r\nRarity: Currency\r\nDivine Orb\r\n--------\r\nStack Size: 1,234/20\r\n", g_data, stack));
    CHECK(stack.stack == 1234 && stack.tradeTag == "divine");
}

static void TestQuery() {
    CHECK(Near(WorseBy(100, 10, false, false), 90) && Near(WorseBy(-48, 10, false, false), -53));
    CHECK(Near(WorseBy(2.0, 10, false, true), 1.8) && Near(WorseBy(10, 10, true, false), 11));
    CHECK(Near(WorseBy(1, 10, false, false), 1) && Near(WorseBy(2, 10, false, false), 2) && Near(WorseBy(7, 10, false, false), 6) &&
          Near(WorseBy(3, 20, false, false), 2));
    CHECK(Near(WorseBy(5, 10, false, false), 4) && Near(WorseBy(5, 10, true, false), 6) && Near(WorseBy(5, 0, true, false), 5));

    const auto search = [](const Item& item, Profile profile, std::vector<Filter>& filters, SearchOptions& options) {
        filters = BuildFilters(item);
        ApplyProfile(item, profile, 10, filters, options);
        return json::parse(BuildQuery(item, filters, options))["query"];
    };
    std::vector<Filter> filters;
    SearchOptions options;

    const Item ring = Parse("RareWithImplicit");
    json q = search(ring, Profile::Quick, filters, options);
    CHECK(DefaultProfile(ring) == Profile::Broad && ProfilePercent(Profile::Quick, 10) == 0 && ProfilePercent(Profile::Broad, 10) == 10);
    CHECK(q["stats"][0]["filters"][2]["value"]["min"] == 143);
    CHECK(EnabledStats(filters) == 5 && options.statsNeeded == 3 && !options.useBase && options.excludeCorrupted);
    CHECK(q["stats"][0]["type"] == "count" && q["stats"][0]["value"]["min"] == 3 && q["stats"][0]["filters"].size() == 5);
    CHECK(q["filters"]["type_filters"]["filters"]["category"]["option"] == "accessory.ring" && !q.contains("type"));
    CHECK(q["filters"]["type_filters"]["filters"]["rarity"]["option"] == "nonunique" && !q["filters"]["trade_filters"]["filters"].contains("price"));
    CHECK(q["filters"]["trade_filters"]["filters"]["collapse"]["option"] == "true");

    q = search(ring, Profile::Exact, filters, options);
    CHECK(q["type"] == "Prismatic Ring" && q["stats"][0]["type"] == "and" && q["stats"][0]["filters"].size() == 6);
    CHECK(q["stats"][0]["filters"][0]["value"]["min"] == 8);
    q = search(ring, Profile::Broad, filters, options);
    CHECK(q["stats"][0]["value"]["min"] == 3 && q["stats"][0]["filters"][2]["value"]["min"] == 129);   // 143 - 10%
    CHECK(q["stats"][0]["filters"][0]["id"] == "pseudo.pseudo_total_elemental_resistance" && q["stats"][0]["filters"][0]["value"]["min"] == 35);   // 3 x 8 + 15, less 10%

    options.currency = "exalted";
    options.listedWithin = "1week";
    q = search(ring, Profile::Base, filters, options);
    CHECK(q["type"] == "Prismatic Ring" && q["stats"][0]["filters"].empty());
    CHECK(q["filters"]["type_filters"]["filters"]["ilvl"]["min"] == 79 && q["filters"]["type_filters"]["filters"]["rarity"]["option"] == "rare");
    CHECK(q["filters"]["trade_filters"]["filters"]["price"]["option"] == "exalted" &&
          q["filters"]["trade_filters"]["filters"]["indexed"]["option"] == "1week");
    options = SearchOptions();

    const Item bow = Parse("FracturedItem");   // damage is searched as DPS, not as its local modifiers
    q = search(bow, Profile::Quick, filters, options);
    CHECK(q["filters"]["equipment_filters"]["filters"]["pdps"]["min"].get<double>() > 500);
    for (const Filter& f : filters)
        if (f.text.find("increased Physical Damage") != std::string::npos) CHECK(!f.enabled && f.minor);

    const Item unique = Parse("UniqueItem");
    q = search(unique, Profile::Quick, filters, options);
    CHECK(q["name"] == "The Eternal Spark" && q["type"] == "Crystal Focus" && q["stats"][0]["filters"].empty());
    q = search(unique, Profile::Broad, filters, options);   // the two modifiers that have a range
    CHECK(q["stats"][0]["type"] == "and" && q["stats"][0]["filters"].size() == 2);
    CHECK(!HasProfile(unique, Profile::Base) && DefaultProfile(unique) == Profile::Quick);

    const Item crown = Parse("NormalItem");
    CHECK(DefaultProfile(crown) == Profile::Base && !HasProfile(crown, Profile::Exact) && HasProfile(crown, Profile::Broad));
    q = search(crown, Profile::Base, filters, options);
    CHECK(q["filters"]["type_filters"]["filters"]["rarity"]["option"] == "normal" && !q["filters"].contains("equipment_filters"));

    const Item wand = Parse("WandRareItem");   // "reduced Attribute Requirements": lower is better
    q = search(wand, Profile::Quick, filters, options);
    bool upper = false;
    ApplyProfile(wand, Profile::Broad, 10, filters, options);
    for (const Filter& f : filters) upper |= f.lowIsBest && f.maximum == -18.0 && !f.minimum;
    CHECK(upper);
}

static const Filter* FindFilter(const std::vector<Filter>& filters, const std::string& id) {
    for (const Filter& f : filters) if (f.id == id) return &f;
    return nullptr;
}

static Item ParseText(const std::string& text) {
    Item item;
    CHECK(ParseItem(text, g_data, item));
    return item;
}

static void TestTotals() {
    const Item ring = ParseText("Item Class: Rings\nRarity: Rare\nRune Loop\nPrismatic Ring\n--------\nItem Level: 79\n--------\n"
        "{ Implicit Modifier }\n+10(7-10)% to all Elemental Resistances (implicit)\n--------\n"
        "{ Prefix Modifier \"A\" (Tier: 1) }\n+80(70-84) to maximum Life\n{ Suffix Modifier \"B\" (Tier: 1) }\n+30(28-32) to Strength\n"
        "{ Suffix Modifier \"C\" (Tier: 1) }\n+40(36-40)% to Fire Resistance\n");
    std::vector<Filter> filters = BuildFilters(ring);
    const Filter* resistance = FindFilter(filters, "pseudo.pseudo_total_elemental_resistance");
    const Filter* life = FindFilter(filters, "pseudo.pseudo_total_life");
    const Filter* attributes = FindFilter(filters, "pseudo.pseudo_total_attributes");
    CHECK(resistance && Near(resistance->value, 70) && resistance->usual);
    CHECK(life && Near(life->value, 140) && attributes && Near(attributes->value, 30));
    CHECK(!FindFilter(filters, "pseudo.pseudo_total_mana"));
    CHECK(FindFilter(filters, "explicit.stat_3372524247") && !FindFilter(filters, "explicit.stat_3372524247")->usual);
    const Filter* prefixes = FindFilter(filters, "pseudo.pseudo_number_of_empty_prefix_mods");
    const Filter* suffixes = FindFilter(filters, "pseudo.pseudo_number_of_empty_suffix_mods");
    CHECK(prefixes && Near(prefixes->value, 2) && !prefixes->usual && suffixes && Near(suffixes->value, 1));
    SearchOptions options;
    ApplyProfile(ring, Profile::Exact, 10, filters, options);   // the lines themselves, not their sums
    for (const Filter& f : filters) CHECK(f.enabled == (f.kind == Filter::Kind::Stat && f.type != "pseudo"));

    // The site counts damage and defences at 20% quality.
    CHECK(Near(AtFullQuality(183, 0), 219.6) && Near(AtFullQuality(120, 20), 120) && Near(AtFullQuality(110, 10), 120) && Near(AtFullQuality(500, 29), 500));
    const Item crown = Parse("NormalItem");   // armour 174 at 9%
    const std::vector<Filter> crownFilters = BuildFilters(crown);
    CHECK(FindFilter(crownFilters, "equipment_filters.ar")->value == 192 && FindFilter(crownFilters, "equipment_filters.ar")->shown == 174);

    const Item map = Parse("RareMap");
    CHECK(map.revives == 2 && map.dropRarity == 52 && map.packSize == 9 && map.monsterRarity == 23 && map.waystoneChance == 95);
    filters = BuildFilters(map);
    ApplyProfile(map, Profile::Broad, 10, filters, options);
    const json q = json::parse(BuildQuery(map, filters, options))["query"];
    CHECK(q["type"] == "Waystone (Tier 14)" && q["filters"]["map_filters"]["filters"]["map_iir"]["min"] == 47 && q["stats"][0]["filters"].empty());
    const std::vector<Filter> noRevives = BuildFilters(Parse("RareMapFakeAllProps"));
    CHECK(FindFilter(noRevives, "map_filters.map_revives") && FindFilter(noRevives, "map_filters.map_revives")->value == 0);
    const std::vector<Filter> tablet = BuildFilters(Parse("TwoLineOneImplicitItem"));
    CHECK(FindFilter(tablet, "pseudo.pseudo_number_of_uses_remaining") && FindFilter(tablet, "pseudo.pseudo_number_of_uses_remaining")->value == 17);

    const Item bow = Parse("FracturedItem");
    CHECK(bow.fractured && bow.requiredLevel == 78);
    filters = BuildFilters(bow);
    ApplyProfile(bow, Profile::Base, 10, filters, options);
    CHECK(json::parse(BuildQuery(bow, filters, options))["query"]["filters"]["misc_filters"]["filters"]["fractured_item"]["option"] == "true");

    // An unidentified unique is searched by its base until it is told apart.
    const Item belt = ParseText("Item Class: Belts\nRarity: Unique\nHeavy Belt\n--------\nItem Level: 80\n--------\nUnidentified\n");
    const std::vector<std::string> uniques = g_data.UniquesOf("Heavy Belt");
    CHECK(!belt.identified && uniques.size() > 1);
    options = SearchOptions();
    json u = json::parse(BuildQuery(belt, {}, options))["query"];
    CHECK(u["type"] == "Heavy Belt" && !u.contains("name") && u["filters"]["misc_filters"]["filters"]["identified"]["option"] == "false");
    options.uniqueName = "Headhunter";
    u = json::parse(BuildQuery(belt, {}, options))["query"];
    CHECK(u["name"] == "Headhunter" && u["type"] == "Heavy Belt" && !u["filters"].contains("misc_filters"));
}

// What a game patch, a damaged file or a refused search must not break.
static void TestRepair() {
    const Item future = ParseText("Item Class: Rings\nRarity: Rare\nNew Loop\nUnheard Ring\n--------\nItem Level: 79\n");
    CHECK(!future.known && future.category == "Ring" && CanSearchCategory(future));

    std::string entries;
    for (int i = 0; i < 1000; ++i) entries += R"({"id":"explicit.stat_)" + std::to_string(i) + R"(","text":"filler )" + std::to_string(i) + R"("},)";
    const auto official = [&](const std::string& more) { return R"({"result":[{"id":"explicit","entries":[)" + entries + more + "]}]}"; };
    GameData data;
    data.Load(g_repo / "Plugins" / "PriceCheck" / "data");
    bool refused = false;
    try { data.MergeOfficialStats(R"({"result":[]})"); } catch (const std::exception&) { refused = true; }
    CHECK(refused && data.SiteKnows("explicit.stat_3299347043"));
    data.MergeOfficialStats(official(R"x({"id":"explicit.stat_3372524247","text":"+#% to Fire Resistance"},
        {"id":"explicit.stat_new","text":"+#% to Moon Resistance"},{"id":"rune.stat_9","text":"# to Accuracy Rating (Local)"})x"));
    Item item;
    CHECK(ParseItem("Item Class: Rings\nRarity: Rare\nNew Loop\nGold Ring\n--------\n{ Suffix Modifier \"X\" (Tier: 1) }\n+12(10-15)% to Moon Resistance\n"
                    "{ Suffix Modifier \"Y\" (Tier: 1) }\n+12(10-15)% to Fire Resistance\n{ Prefix Modifier \"Z\" (Tier: 1) }\n+80(70-84) to maximum Life\n", data, item));
    CHECK(item.stats.size() == 3 && item.stats[0].tradeId == "explicit.stat_new" && Near(item.stats[0].value, 12));
    CHECK(!item.stats[1].tradeId.empty() && item.stats[2].tradeId.empty());   // life is not on this made-up list

    std::string query = R"({"query":{"stats":[{"type":"count","filters":[{"id":"a"},{"id":"b"}],"value":{"min":2}}]}})";
    CHECK(RepairQuery(query, "Unknown stat provided: a", "") && json::parse(query)["query"]["stats"][0]["filters"].size() == 1 &&
          json::parse(query)["query"]["stats"][0]["value"]["min"] == 1);
    CHECK(!RepairQuery(query, "Unknown stat provided: c", "") && !RepairQuery(query, "Query is too complex", "x"));
    CHECK(RepairQuery(query, "Unknown item base type", "fallback") && query == "fallback" && !RepairQuery(query, "Unknown item base type", "fallback"));

    CHECK(Sha256("abc") == "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    CHECK(ImagePath("https://web.poecdn.com/gen/image/A/b.png") == "/gen/image/A/b.png" && ImagePath("https://evil.example/gen/image/A.png").empty());

    // A cache with the tables that versions up to 1.5.1 downloaded, and a damaged official list.
    const std::filesystem::path bundled = g_repo / "Plugins" / "PriceCheck" / "data", cache = g_repo / "x64" / "tests" / "cache";
    std::filesystem::remove_all(cache);
    for (const char* name : { "stats.json", "items.json", "icons.json" }) WriteFileSafely(cache / "tables" / name, "{\"half\": ");
    WriteFileSafely(cache / "tables" / "manifest.json", R"({"format":1,"date":"2999-01-01","files":{"stats.json":"0","items.json":"0","icons.json":"0"}})");
    WriteFileSafely(cache / "official" / "stats.json", "<html>");
    {
        DataStore store(bundled, cache, false);
        for (int i = 0; i < 500 && !store.Data(); ++i) Sleep(10);
        CHECK(store.Data() && store.Data()->FindItem('I', "Divine Orb") && store.Status().problem.empty() && store.Status().date < "2999");
    }
    CHECK(!std::filesystem::exists(cache / "tables") && !std::filesystem::exists(cache / "official" / "stats.json"));

    // A language beside English, asked for later or from the start.
    for (const std::string start : { "en", "ru" }) {
        DataStore store(bundled, cache, false, start);
        const auto wait = [&](const std::string& language) {
            for (int i = 0; i < 500 && !(store.Data() && store.Status().language == language); ++i) Sleep(10);
            return store.Data()->Language();
        };
        CHECK(wait(start) == start && store.Status().date > "2026" && store.Status().date < "2999");
        store.SetLanguage("ko");
        CHECK(wait("ko") == "ko" && store.Status().problem.empty());
        store.SetLanguage("xx");
        CHECK(wait("xx") == "en" && !store.Status().problem.empty());
    }
    std::filesystem::remove_all(cache);
}

// Before the data workflow publishes tables: not every sample, whose items a patch can rename.
static void TestTables() {
    CHECK(g_data.FindItem('I', "Divine Orb") && g_data.FindByTradeTag("exalted") && g_data.FindItem('U', "Headhunter"));
    CHECK(g_data.FindIcon('I', "Divine Orb") && g_data.FindIcon('U', "Headhunter"));
    int lines = 0, searchable = 0;
    for (const auto& entry : std::filesystem::directory_iterator(g_repo / "tests" / "items"))
        for (const ParsedStat& s : Parse(entry.path().stem().string()).stats) { ++lines; searchable += !s.tradeId.empty(); }
    std::printf("tables: %d of %d sample modifiers found\n", searchable, lines);
    CHECK(searchable * 10 >= lines * 8);
    // The other languages: each file loads and has nearly all of the English modifiers.
    const std::filesystem::path folder = g_repo / "Plugins" / "PriceCheck" / "data";
    const size_t stats = json::parse(std::ifstream(folder / "stats.json", std::ios::binary)).size();
    for (const std::string code : kGameLanguages) {
        if (code == "en") continue;
        GameData data;
        data.Load(folder);
        data.LoadLanguage(folder / "lang" / (code + ".json"));
        const size_t translated = json::parse(std::ifstream(folder / "lang" / (code + ".json"), std::ios::binary)).at("stats").size();
        CHECK(data.Language() == code && translated * 100 >= stats * 95);
    }
}

static void TestLimiter() {
    using namespace std::chrono_literals;
    const auto t = RateLimiter::Clock::now();
    RateLimiter limiter({ { 5, 10 }, { 30, 300 } });
    for (int i = 0; i < 3; ++i) { CHECK(limiter.Wait(t) == 0s); limiter.Sent(t); }   // more in service_tests.cpp
    CHECK(limiter.Wait(t) == 10s && limiter.Wait(t + 10s) == 0s);

    RateLimiter restarted({ { 5, 10 } });   // the site remembers what this program does not
    restarted.Update("5:10:60,30:300:1800", "1:10:0,29:300:0", t);
    CHECK(restarted.Wait(t) > 200s && restarted.Wait(t + 300s) == 0s);
    RateLimiter longWindow({ { 5, 10 } });  // old requests must not fill the short window
    longWindow.Update("5:10:60,600:21600:3600", "1:10:0,50:21600:0", t);
    CHECK(longWindow.Wait(t) == 0s);
    RateLimiter punished({ { 5, 10 } });
    punished.Update("5:10:60", "6:10:60", t);
    CHECK(punished.Wait(t) == 60s);
}

static void TestAnswers() {
    std::vector<Listing> listings;
    CHECK(ParseListings(R"({"result":[null,{"listing":{"indexed":"2026-12-20T16:17:31Z","fee":100,"price":{"amount":1.5,
        "currency":"divine"},"account":{"name":"A#1","online":{"league":"X"}}},"item":{"ilvl":80,"corrupted":true,
        "properties":[{"name":"[Bow]","values":[]},{"name":"[Quality]","values":[["+16%",1]]}]}},
        {"listing":{"price":null},"item":{}}]})", listings));
    CHECK(listings.size() == 1 && Near(listings[0].amount, 1.5) && listings[0].instant && listings[0].online && listings[0].corrupted && listings[0].quality == 16);
    CHECK(!ParseListings("<html>", listings));
    listings.clear();
    CHECK(ParseListings(R"({"result":[{"listing":{"price":{"amount":"odd"}},"item":{}},{"listing":{"price":{"amount":2,"currency":"exalted"}},
        "item":{"name":"N","baseType":"Gold Ring","rarity":"Rare","properties":[{"name":"[Fire|Fire] Damage","values":[["1-2",0]]}],
        "explicitMods":[{"description":"+5% to [Resistances|Fire Resistance]","mods":[{"tier":"S3"}]}],"runeMods":["old [form]"]}}]})", listings));
    CHECK(listings.size() == 1 && listings[0].properties[0] == "Fire Damage: 1-2" && listings[0].mods.size() == 2 &&
          listings[0].mods[0].text == "old form" && listings[0].mods[1].text == "+5% to Fire Resistance" && listings[0].mods[1].tier == "S3");
    listings.clear();
    CHECK(ParseOffers(R"({"id":"x","result":{"1":{"listing":{"account":{"name":"A"},"offers":[
        {"exchange":{"currency":"exalted","amount":280},"item":{"amount":2,"stock":7}}]}},"2":{}}})", listings));
    CHECK(listings.size() == 1 && Near(listings[0].amount, 140) && listings[0].stack == 7);
    std::vector<TrendEntry> trends;
    TrendRates rates;
    CHECK(ParseTrends(R"({"core":{"primary":"divine","rates":{"exalted":300,"chaos":28}},"items":[{"id":"alch","name":"Orb of Alchemy"}],
        "lines":[{"id":"alch","primaryValue":0.004,"sparkline":{"totalChange":-26,"data":[2,null,-26]}}]})", trends, rates));
    CHECK(trends.size() == 1 && trends[0].tag == "alch" && trends[0].trend.points.size() == 2 && Near(rates.exaltedPerDivine, 300));
    trends.clear();   // an odd line does not hide the others
    CHECK(ParseTrends(R"({"core":{"primary":"divine","rates":{}},"items":[{"id":"a","name":null},{"id":"b","name":"B"}],
        "lines":[{"id":"a","primaryValue":1,"listingCount":null},{"id":"b","primaryValue":2},7]})", trends, rates));
    CHECK(trends.size() == 1 && trends[0].name == "B");
    CHECK(!ParseTrends(R"({"core":{"primary":"divine","rates":{}},"lines":[{"id":"a","primaryValue":1,"listingCount":null}]})", trends, rates));
    CHECK(!ParseTrends("<html>", trends, rates));
    CHECK(ParseLeagues(R"({"result":[{"id":"A","realm":"poe2"},{"id":"B","realm":"pc"},{"realm":"poe2"}]})") == std::vector<std::string>{ "A" } &&
          ParseLeagues("<html>").empty());
    CHECK(UrlEncode("Rise of X's") == "Rise%20of%20X%27s");
}

static void TestSite() {
    // A link's end as the site itself packs a query: gzip in Base64 for URLs.
    CHECK(LinkId(R"({"query":{"type":"Gold Ring"},"sort":{"price":"asc"}})") == "H4sIAAAAAAAA_wEUAOv_eyJ0eXBlIjoiR29sZCBSaW5nIn2qBLkYFAAAAA");
    const json q = json::parse(SellerQuery(R"({"query":{"type":"A","filters":{"trade_filters":{"filters":{"collapse":{"option":"true"},"price":{"option":"divine"}}}}}})", "Se\"ller#1"));
    const json& trade = q["query"]["filters"]["trade_filters"]["filters"];
    CHECK(trade["account"]["input"] == "Se\"ller#1" && !trade.contains("collapse") && trade["price"]["option"] == "divine" && q["query"]["type"] == "A");
    CHECK(json::parse(SellerQuery(R"({"query":{}})", "B"))["query"]["filters"]["trade_filters"]["filters"]["account"]["input"] == "B");

    const std::vector<std::string> leagues = ParseLeagues(R"({"economyLeagues":[{"name":"HC New","hardcore":true,"indexed":true},{"name":"Standard"},
        {"name":"New","hardcore":false,"indexed":true},{"name":"HC Early Access"},{"name":null,"hardcore":null},{"name":"Hardcore","indexed":null},7]})");
    CHECK((leagues == std::vector<std::string>{ "New", "HC New", "Standard", "Hardcore" }));
    CHECK(ParseLeagues(R"({"error":{"code":8,"message":"Unauthorized"}})").empty());

    {   // A saved list serves at once, without a request.
        const std::filesystem::path folder = g_repo / "x64" / "tests" / "leagues";
        WriteFileSafely(folder / "leagues.json", R"({"economyLeagues":[{"name":"Saved","indexed":true}]})");
        TradeService service(folder);
        for (int i = 0; i < 100 && service.Leagues().empty(); ++i) Sleep(10);
        CHECK(service.Leagues() == std::vector<std::string>{ "Saved" });
        CHECK(!service.m_leaguesLoading && !service.m_leaguesFresh);
    }

    // A magic item is told by its class: its words can name a currency.
    const auto magic = [](const char* itemClass, const char* name) {
        Item i;
        CHECK(ParseItem(std::string("Item Class: ") + itemClass + "\r\nRarity: Magic\r\n" + name + "\r\n--------\r\nItem Level: 80\r\n", g_data, i));
        return i;
    };
    CHECK(magic("Rings", "Sanguine Iron Ring").base == "Iron Ring" && magic("Rings", "Sanguine Iron Ring").tradeTag.empty());
    CHECK(magic("Rings", "Sanguine Iron Newring of X").category == "Ring" && !magic("Rings", "Sanguine Iron Newring of X").known);
    CHECK(magic("Life Flasks", "Seething Ultimate Life Flask").known && magic("Charms", "Sanguine Ruby Charm of X").known);
    CHECK(g_data.UniquesOf("Broadsword").empty() || g_data.UniquesOf("Broadsword").front() != "INCOMPLETE");

    std::vector<Listing> listings;   // a quality without its value is no reason to stop
    CHECK(ParseListings(R"({"result":[{"id":"a","listing":{"price":{"amount":2,"currency":"divine"}},"item":{"baseType":"Gold Ring","properties":[
        {"name":"[Quality]"},{"name":"Quality","values":[]},{"name":"[Quality]","values":[["+16%",1]]}]}}]})", listings));
    CHECK(listings.size() == 1 && listings[0].quality == 16 && listings[0].amount == 2.0);

    const Item gem = Parse("MetaSkillGem");
    std::vector<Filter> filters = BuildFilters(gem);
    const auto sockets = std::find_if(filters.begin(), filters.end(), [](const Filter& f) { return f.id == "misc_filters.gem_sockets"; });
    CHECK(gem.sockets == 4 && sockets != filters.end() && sockets->usual && sockets->value == 4.0);
    SearchOptions options;
    ApplyProfile(gem, Profile::Quick, 10, filters, options);
    CHECK(json::parse(BuildQuery(gem, filters, options))["query"]["filters"]["misc_filters"]["filters"]["gem_sockets"]["min"] == 4);

    CHECK(LooksLikeItem("\xE7\x89\xA9\xE5\x93\x81\r\n--------\r\nx") && !LooksLikeItem("a word"));   // an item in Chinese
}

// Everything but the searches: the site's lists, week of the prices, pictures.
static void TestLiveData(const std::string& league) {
    const auto wait = [](const auto& done) { for (int i = 0; i < 400 && !done(); ++i) Sleep(100); return done(); };
    const std::filesystem::path cache = g_repo / "x64" / "tests" / "live";
    std::filesystem::remove_all(cache);
    DataStore store(g_repo / "Plugins" / "PriceCheck" / "data", cache, true);
    wait([&] { const DataStatus s = store.Status(); return !s.working && (s.checked || !s.problem.empty()); });
    const DataStatus status = store.Status();
    std::printf("  live: tables of %s, problem: '%s'\n", status.date.c_str(), status.problem.c_str());
    CHECK(status.problem.empty() && status.date > "2026" && std::filesystem::exists(cache / "official" / "stats.json") && !std::filesystem::exists(cache / "tables"));
    CHECK(store.Data()->SiteKnows("pseudo.pseudo_total_life") && !store.Data()->SiteKnows("explicit.stat_1"));
    CHECK(!store.Data()->CurrencyImage("divine").empty() && store.Data()->CurrencyGroup("divine") == "Currency");

    Trends trends;
    CHECK(wait([&] { return trends.Get(league, "Currency", "chaos", "", "").status != Trend::Status::Loading; }));
    const Trend chaos = trends.Get(league, "Currency", "chaos", "", "");
    std::printf("  live: chaos %.4f div, %+.1f in a week, %zu points\n", chaos.divines, chaos.change, chaos.points.size());
    CHECK(chaos.status == Trend::Status::Found && trends.Rates(league).chaosPerDivine > 0.0);

    ID3D11Device* device = nullptr;
    CHECK(SUCCEEDED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)));
    {
        Images images(cache / "images");
        const std::string ring = g_data.FindIcon('I', "Prismatic Ring")->path, orb = store.Data()->CurrencyImage("divine");
        CHECK(wait([&] { return images.Get(ring, 60, 60, device) && images.Get(orb, 20, 20, device); }));
        const Picture* picture = images.Get(ring, 60, 60, device);
        CHECK(picture && picture->texture && picture->width <= 60 && picture->height <= 60);
    }
    if (device) device->Release();
}

static void TestLive(bool searches) {
    TradeService service(g_repo / "x64" / "tests" / "service");   // kept, so that runs in a row spare the site
    service.RefreshLeagues();
    for (int i = 0; i < 200 && !service.m_leaguesFresh; ++i) Sleep(100);
    CHECK(service.m_leaguesFresh);
    const std::vector<std::string> leagues = service.Leagues();
    CHECK(!leagues.empty());
    if (leagues.empty()) return;
    if (!searches) return TestLiveData(leagues.front());
    std::thread other(TestLiveData, leagues.front());
    for (const char* name : { "MetaSkillGem", "RareMap", "RareWithImplicit" }) {   // few: the site counts them
        Item item = Parse(name);
        if (item.rarity == Rarity::Gem) item.base = item.name = "Cast on Critical";   // the sample's gem left the game
        std::vector<Filter> filters = BuildFilters(item);
        SearchOptions options;
        options.status = "any";
        ApplyProfile(item, DefaultProfile(item), 10, filters, options);
        service.Search("a league that ended", BuildQuery(item, filters, options));
        SearchState state;
        do { Sleep(50); state = service.State(); } while (state.status == SearchStatus::Searching);
        std::printf("  live: %-18s %s: %d found, %zu listed %s\n", name,
                    state.status == SearchStatus::Done ? "ok" : "FAILED", state.total, state.listings.size(), state.detail.c_str());
        if (!state.listings.empty())
            std::printf("        cheapest: %g %s\n", state.listings[0].amount, state.listings[0].currency.c_str());
        CHECK(state.status == SearchStatus::Done);
        Sleep(3500);   // the plugin sends 3 searches in 10 s
    }
    const auto finish = [&] {
        SearchState state;
        do { Sleep(50); state = service.State(); } while (state.status == SearchStatus::Searching || state.loadingMore);
        return state;
    };
    service.More();
    SearchState state = finish();
    std::printf("  live: more: %zu listed\n", state.listings.size());
    CHECK(state.listings.size() > 10 && !state.listings[0].mods.empty() && !state.listings[0].icon.empty());
    Sleep(3500);
    service.Search("", R"({"query":{"status":{"option":"any"},"type":"Unheard Ring","stats":[{"type":"and","filters":[{"id":"explicit.stat_1"}]}]}})",
                   R"({"query":{"status":{"option":"any"},"type":"Gold Ring","stats":[{"type":"and","filters":[{"id":"explicit.stat_1"}]}]}})");
    state = finish();
    std::printf("  live: repaired search: %d repairs, %d found %s\n", state.repairs, state.total, state.detail.c_str());
    CHECK(state.status == SearchStatus::Done && state.repairs == 2 && state.total > 0);
    service.Exchange("", "chaos");
    state = finish();
    std::printf("  live: exchange: %zu offers %s\n", state.listings.size(), state.detail.c_str());
    CHECK(state.status == SearchStatus::Done && !state.listings.empty());
    other.join();
}

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: tests <repo> [--verbose | --data | --live | --live-data | --translated <folder>]"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_repo = argv[1];
    g_verbose = argc > 2 && std::string(argv[2]) == "--verbose";
    try {
        g_data.Load(g_repo / "Plugins" / "PriceCheck" / "data");
        if (argc > 2 && std::string(argv[2]) == "--data") {
            TestTables();
            std::puts(g_failed ? "FAILED" : "all passed");
            return g_failed ? 1 : 0;
        }
        if (argc > 3 && std::string(argv[2]) == "--translated") { WriteTranslated(argv[3]); return 0; }
        TestTables();
        TestEverySampleMatches();
        TestLanguages();
        TestParser();
        TestOddTexts();
        TestQuery();
        TestTotals();
        // The host program can set a locale with a decimal comma.
        CHECK(std::setlocale(LC_ALL, "pt-BR") && *std::localeconv()->decimal_point == ',');
        TestParser();
        TestQuery();
        TestTotals();
        TestAnswers();
        std::setlocale(LC_ALL, "C");
        TestRepair();
        TestLimiter();
        TestAnswers();
        TestSite();
        if (argc > 2 && std::string(argv[2]).starts_with("--live")) TestLive(std::string(argv[2]) == "--live");
    } catch (const std::exception& e) {
        ++g_failed;
        std::printf("FAILED: %s\n", e.what());
    }
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
