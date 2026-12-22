// Console tests of everything that needs neither the game nor the host.
//   tests.exe <repo>          parser, filters, queries, limiter, clipboard texts of tests/items
//   tests.exe <repo> --live   also searches the real trade site for a few items
#include "../Plugins/PriceCheck/lib/nlohmann/json.hpp"
#include "../Plugins/PriceCheck/src/ItemParser.h"
#include "../Plugins/PriceCheck/src/RateLimiter.h"
#include "../Plugins/PriceCheck/src/TradeQuery.h"
#include "../Plugins/PriceCheck/src/TradeService.h"

#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>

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
    CHECK(DefaultProfile(ring) == Profile::Quick);
    CHECK(EnabledStats(filters) == 5 && options.statsNeeded == 3 && !options.useBase && options.excludeCorrupted);
    CHECK(q["stats"][0]["type"] == "count" && q["stats"][0]["value"]["min"] == 3 && q["stats"][0]["filters"].size() == 5);
    CHECK(q["filters"]["type_filters"]["filters"]["category"]["option"] == "accessory.ring" && !q.contains("type"));
    CHECK(q["filters"]["type_filters"]["filters"]["rarity"]["option"] == "nonunique" && !q["filters"].contains("trade_filters"));

    q = search(ring, Profile::Exact, filters, options);
    CHECK(q["type"] == "Prismatic Ring" && q["stats"][0]["type"] == "and" && q["stats"][0]["filters"].size() == 6);
    CHECK(q["stats"][0]["filters"][0]["value"]["min"] == 8);
    q = search(ring, Profile::Broad, filters, options);
    CHECK(q["stats"][0]["value"]["min"] == 3 && q["stats"][0]["filters"][0]["value"]["min"] == 114);   // 143 - 20%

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
    CHECK(!HasProfile(unique, Profile::Base));

    const Item crown = Parse("NormalItem");
    CHECK(DefaultProfile(crown) == Profile::Base && !HasProfile(crown, Profile::Exact));
    q = search(crown, Profile::Base, filters, options);
    CHECK(q["filters"]["type_filters"]["filters"]["rarity"]["option"] == "normal" && !q["filters"].contains("equipment_filters"));

    const Item wand = Parse("WandRareItem");   // "reduced Attribute Requirements": lower is better
    q = search(wand, Profile::Quick, filters, options);
    bool upper = false;
    for (const Filter& f : filters) upper |= f.lowIsBest && f.maximum == -18.0 && !f.minimum;
    CHECK(upper);
}

static void TestLimiter() {
    using namespace std::chrono_literals;
    const auto t = RateLimiter::Clock::now();
    RateLimiter limiter({ { 5, 10 }, { 30, 300 } });
    for (int i = 0; i < 4; ++i) { CHECK(limiter.Wait(t) == 0s); limiter.Sent(t); }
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
    CHECK(UrlEncode("Rise of X's") == "Rise%20of%20X%27s");
}

static void TestLive() {
    TradeService service(g_repo / "Plugins" / "PriceCheck" / "data");
    for (const char* name : { "RareWithImplicit", "FracturedItem", "UniqueItem", "MagicItem", "RareMap", "WandRareItem" }) {
        const Item item = Parse(name);
        std::vector<Filter> filters = BuildFilters(item);
        SearchOptions options;
        options.status = "any";
        ApplyProfile(item, DefaultProfile(item), 10, filters, options);
        service.Search("", BuildQuery(item, filters, options));
        SearchState state;
        do { Sleep(50); state = service.State(); } while (state.status == SearchStatus::Searching);
        std::printf("  live: %-18s %s: %d found, %zu listed %s\n", name,
                    state.status == SearchStatus::Done ? "ok" : "FAILED", state.total, state.listings.size(), state.detail.c_str());
        if (!state.listings.empty())
            std::printf("        cheapest: %g %s\n", state.listings[0].amount, state.listings[0].currency.c_str());
        CHECK(state.status == SearchStatus::Done);
        Sleep(2600);   // under the site's 5 searches in 10 s
    }
}

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: tests <repo> [--live]"); return 2; }
    g_repo = argv[1];
    g_data.Load(g_repo / "Plugins" / "PriceCheck" / "data");
    TestEverySampleMatches();
    TestParser();
    TestQuery();
    TestLimiter();
    TestAnswers();
    if (argc > 2 && std::string(argv[2]) == "--live") TestLive();
    std::printf(g_failed ? "%d FAILED\n" : "all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
