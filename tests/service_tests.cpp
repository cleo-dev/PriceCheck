// Tests the limiter and the search service against a pretended trade site that counts like the real
// one, without the network:  tests\run.cmd runs it with the others.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>
#include "../Plugins/PriceCheck/lib/nlohmann/json.hpp"
#include "../Plugins/PriceCheck/src/HttpClient.h"   // before the next line: its private function is defined here
#define private public
#include "../Plugins/PriceCheck/src/TradeService.h"
#undef private
#include "../Plugins/PriceCheck/src/Files.h"

using namespace std::chrono_literals;
using nlohmann::json;
using Clock = RateLimiter::Clock;

static int g_failed = 0;
#define CHECK(x) do { if (!(x)) { ++g_failed; std::printf("FAILED line %d: %s\n", __LINE__, #x); } } while (0)

// ---- The site's own counting ----------------------------------------------------------------------

struct Policy {
    struct Rule { int max, seconds, penalty; };
    std::vector<Rule> rules;
    std::deque<Clock::time_point> sent;
    Clock::time_point blockedUntil{};
    int refused = 0;

    int Count(int seconds, Clock::time_point now) const {
        return static_cast<int>(std::count_if(sent.begin(), sent.end(), [&](auto t) { return t <= now && t + std::chrono::seconds(seconds) > now; }));
    }
    bool Take(Clock::time_point now) {   // false: 429
        if (blockedUntil > now) { ++refused; return false; }
        sent.push_back(now);
        while (sent.front() + 21600s <= now) sent.pop_front();
        for (const Rule& r : rules)
            if (Count(r.seconds, now) > r.max) blockedUntil = (std::max)(blockedUntil, now + std::chrono::seconds(r.penalty));
        if (blockedUntil > now) { ++refused; return false; }
        return true;
    }
    std::string Limits() const {
        std::string out;
        for (const Rule& r : rules) out += (out.empty() ? "" : ",") + std::to_string(r.max) + ":" + std::to_string(r.seconds) + ":" + std::to_string(r.penalty);
        return out;
    }
    std::string State(Clock::time_point now) const {
        std::string out;
        const auto left = blockedUntil > now ? std::chrono::ceil<std::chrono::seconds>(blockedUntil - now).count() : 0;
        for (const Rule& r : rules) out += (out.empty() ? "" : ",") + std::to_string(Count(r.seconds, now)) + ":" + std::to_string(r.seconds) + ":" + std::to_string(left);
        return out;
    }
};
static const std::vector<Policy::Rule> kSearch{ { 5, 10, 60 }, { 15, 60, 300 }, { 30, 300, 1800 }, { 600, 21600, 3600 } };
static const std::vector<Policy::Rule> kFetch{ { 12, 4, 10 }, { 16, 12, 300 }, { 50, 300, 300 }, { 1000, 21600, 1800 } };
static const std::vector<Policy::Rule> kExchange{ { 5, 15, 60 }, { 10, 90, 300 }, { 30, 300, 1800 } };

static std::vector<RateLimiter::Rule> Start(const std::vector<Policy::Rule>& rules) {
    std::vector<RateLimiter::Rule> out;
    for (const auto& r : rules) out.push_back({ r.max, r.seconds });
    return out;
}
static bool Ask(RateLimiter& limiter, Policy& site, Clock::time_point t) {
    limiter.Sent(t);
    const bool good = site.Take(t);
    limiter.Update(site.Limits(), site.State(t), t);
    return good;
}
static std::vector<Clock::time_point> Times(const RateLimiter& l) { return { l.History().begin(), l.History().end() }; }

// ---- The limiter ----------------------------------------------------------------------------------

static void TestExamples() {
    const auto t = Clock::now();
    const auto minutes = [](auto wait) { return static_cast<double>(wait.count()) / 60.0; };

    // 299 searches in 5.5 h and a restart: the oldest leave the window soon.
    {
        Policy site{ kSearch };
        std::vector<Clock::time_point> sent;
        for (int i = 0; i < 299; ++i) sent.push_back(t - 19800s + std::chrono::milliseconds(static_cast<long long>(19800000.0 * i / 299)));
        site.sent.assign(sent.begin(), sent.end());
        RateLimiter remembers(Start(kSearch)), forgets(Start(kSearch));
        remembers.Restore(sent, {});
        CHECK(remembers.Wait(t) == 0s && Ask(remembers, site, t));
        std::printf("  299 in 5.5 h and a restart: %.0f min\n", minutes(remembers.Wait(t + 60s)));
        CHECK(remembers.Wait(t + 60s) > 0s && remembers.Wait(t + 60s) <= 31min && !remembers.Refused(t + 60s));   // until the first of them is 6 h old
        // Without what was saved they are somebody's: half of the site's limit, far from its end.
        CHECK(Ask(forgets, site, t + 60s) && forgets.Wait(t + 120s) == 0s);
    }
    // Another program used most of the limit of the listings.
    {
        RateLimiter limiter(Start(kFetch));
        limiter.Sent(t);
        limiter.Update("12:4:10,16:12:300,50:300:300,1000:21600:1800", "1:4:0,1:12:0,5:300:0,600:21600:0", t);
        CHECK(limiter.Wait(t + 1s) == 0s);
        limiter.Update("12:4:10,16:12:300,50:300:300,1000:21600:1800", "1:4:0,1:12:0,5:300:0,850:21600:0", t);
        CHECK(limiter.Wait(t) == 12min && limiter.Wait(t + 12min) == 0s);
        limiter.Update("12:4:10,16:12:300,50:300:300,1000:21600:1800", "1:4:0,1:12:0,5:300:0,960:21600:0", t);
        CHECK(limiter.Wait(t) == 30min);
        limiter.Update("12:4:10,16:12:300,50:300:300,1000:21600:1800", "1:4:0,1:12:0,5:300:0,1000:21600:0", t);
        CHECK(limiter.Wait(t) == 60min);
        // An answer that never came does not open the door to another at once.
        limiter.Sent(t + 60min);
        CHECK(limiter.Wait(t + 60min) == 60min);
        limiter.Update("12:4:10,16:12:300,50:300:300,1000:21600:1800", "1:4:0,1:12:0,1:300:0,700:21600:0", t + 61min);
        CHECK(limiter.Wait(t + 61min) == 0s);
    }
    // The plugin's own half: exactly 300, and what it waits for is a real time.
    {
        RateLimiter limiter(Start(kSearch));
        std::vector<Clock::time_point> sent(300);
        for (int i = 0; i < 300; ++i) sent[static_cast<size_t>(i)] = t - 3h + std::chrono::seconds(30 * i);
        limiter.Restore(sent, {});
        CHECK(limiter.Wait(t) == 3h && limiter.Wait(t + 3h) == 0s);
    }
    // In a row: 60% at first, 30% at the end of the half.
    {
        const auto inARow = [&](int spent, Clock::duration gap) {
            RateLimiter limiter(Start(kSearch));
            std::vector<Clock::time_point> sent;
            for (int i = 0; i < spent; ++i) sent.push_back(t - 5h + std::chrono::seconds(i));
            limiter.Restore(sent, {});
            int count = 0;
            for (auto at = t; at < t + 300s; at += gap)
                while (limiter.Wait(at) == 0s) { limiter.Sent(at); ++count; }
            return count;
        };
        CHECK(inARow(0, 300s) == 3 && inARow(140, 300s) == 3 && inARow(230, 300s) == 2 && inARow(295, 300s) == 1 && inARow(300, 300s) == 0);
        std::printf("  in 5 min: %d fresh, %d at 150, %d at 225, %d at 280\n", inARow(0, 1s), inARow(150, 1s), inARow(225, 1s), inARow(280, 1s));
        CHECK(inARow(0, 1s) == 18 && inARow(225, 1s) < 18 && inARow(280, 1s) < inARow(225, 1s) && inARow(280, 1s) >= 8);
    }
    // The site's word: a penalty, and a 429 without headers.
    {
        RateLimiter limiter(Start(kSearch));
        limiter.Update("5:10:60,15:60:300", "6:10:60,6:60:0", t);
        CHECK(limiter.Refused(t) && limiter.Wait(t) == 60s && !limiter.Refused(t + 60s));
        RateLimiter other(Start(kSearch));
        other.Block(90s, t);
        other.Update("", "", t);
        CHECK(other.Wait(t) == 90s && other.Wait(t + 90s) == 0s);
        RateLimiter odd(Start(kSearch));
        odd.Update("x,5:10,0:0:0,-1:5:5", "junk,,,", t);
        CHECK(odd.Wait(t) == 0s);
    }
    // Two rules at once, by account and by address, of the same window.
    {
        RateLimiter limiter(Start(kSearch));
        limiter.Update("10:10:60,5:10:60", "1:10:0,4:10:0", t);
        CHECK(limiter.Wait(t) > 0s && limiter.Wait(t) <= 10s && limiter.Wait(t + 10s) == 0s);
    }
    // Others keep a short limit full: it never takes longer than the window.
    {
        RateLimiter limiter(Start(kSearch));
        limiter.Update("5:10:60,15:60:300,30:300:1800,600:21600:3600", "0:10:0,0:60:0,28:300:0,28:21600:0", t);
        CHECK(limiter.Wait(t) == 240s && limiter.Wait(t + 240s) == 0s);
    }
}

// Days of use at a pretended address with other programs, restarts, a clock of its own.
struct Load { const char* name; double othersPerHour; double plugin; bool burst; bool remembers; };

static void Simulate(const Load& load, const std::vector<Policy::Rule>& rules, unsigned seed) {
    std::mt19937 random(seed);
    const auto chance = [&](double p) { return std::uniform_real_distribution<>(0.0, 1.0)(random) < p; };
    Policy site{ rules };
    RateLimiter limiter(Start(rules));
    const auto start = Clock::now();
    const int half = rules.back().seconds >= 3600 ? rules.back().max / 2 : 1 << 30;
    int own = 0, held = 0, caused = 0, longest = 0;
    std::deque<Clock::time_point> mine;
    Clock::duration worst{};
    for (int second = 0; second < 2 * 86400; ++second) {
        const auto now = start + std::chrono::seconds(second);
        // The other program keeps to 85% of every limit, as a careful one would, and stops when blocked.
        const bool otherActive = !load.burst || second / 3600 % 8 < 2;
        if (otherActive && chance(load.othersPerHour / 3600.0) && site.blockedUntil <= now) {
            bool room = true;
            for (const auto& r : rules) room &= site.Count(r.seconds, now) < r.max * 85 / 100;
            if (room) site.Take(now);
        }
        if (second % 7200 == 7199) {   // a restart
            const auto times = Times(limiter);
            const auto blocked = limiter.BlockedUntil();
            limiter = RateLimiter(Start(rules));
            if (load.remembers) limiter.Restore(times, blocked);
        }
        if (!chance(load.plugin / 3600.0)) continue;
        while (!mine.empty() && mine.front() + 6h <= now) mine.pop_front();
        const auto wait = limiter.Wait(now);
        if (wait > 0s) {
            ++held;
            // A wait of hours only for the plugin's own half, by the real times.
            const bool ownHalf = static_cast<int>(mine.size()) >= half;
            if (!ownHalf && !limiter.Refused(now)) worst = (std::max)(worst, Clock::duration(wait));
            if (ownHalf) longest = (std::max)(longest, static_cast<int>(wait.count() / 60));
            continue;
        }
        const bool was = site.blockedUntil > now;
        mine.push_back(now);
        ++own;
        if (load.remembers) CHECK(static_cast<int>(mine.size()) <= half);
        if (!Ask(limiter, site, now) && !was) ++caused;
    }
    std::printf("  %-34s %5d sent, %5d held, worst wait not of its own half %3lld min, of it %3d min, blocks caused %d\n", load.name, own, held,
                static_cast<long long>(std::chrono::duration_cast<std::chrono::minutes>(worst).count()), longest, caused);
    CHECK(caused == 0);
    CHECK(worst <= 60min);
    CHECK(own > 0);
}

static void TestDays() {
    const Load loads[] = {
        { "alone, 20 an hour", 0, 20, false, true },        { "alone, as fast as it goes", 0, 3600, false, true },
        { "beside 60 an hour", 60, 30, false, true },       { "beside a busy program", 110, 60, false, true },
        { "beside bursts", 400, 60, true, true },           { "bursts, as fast as it goes", 400, 3600, true, true },
        { "forgetful, beside 60 an hour", 60, 40, false, false },
    };
    for (unsigned i = 0; const Load& load : loads) { Simulate(load, kSearch, ++i); }
    Simulate({ "listings beside a busy program", 170, 60, false, true }, kFetch, 77);
    Simulate({ "offers, as fast as it goes", 60, 3600, false, true }, kExchange, 78);
}

// ---- The service ----------------------------------------------------------------------------------

struct Sent { std::string host, method, path; Clock::time_point at; };
static std::mutex g_mutex;
static std::vector<Sent> g_requests;
static std::function<HttpResponse(const Sent&)> g_site;   // called under the lock

HttpClient::HttpClient(const wchar_t* host, HANDLE stop) : m_stop(stop), m_session(new std::wstring(host)) {}
HttpClient::~HttpClient() { delete static_cast<std::wstring*>(m_session); }
HttpResponse HttpClient::Request(const wchar_t* method, const std::wstring& path, const std::string&) {
    const auto narrow = [](const std::wstring& w) { std::string out; for (const wchar_t c : w) out += static_cast<char>(c); return out; };
    const std::lock_guard lock(g_mutex);
    const Sent sent{ narrow(*static_cast<std::wstring*>(m_session)), narrow(method), narrow(path), Clock::now() };
    g_requests.push_back(sent);
    return g_site(sent);
}

static HttpResponse Answer(int status, const std::string& body, std::map<std::string, std::string> headers = {}) {
    HttpResponse r;
    r.ok = status != 0;
    r.status = status;
    r.body = body;
    r.headers = std::move(headers);
    return r;
}
static const char* const kLeagues = R"({"economyLeagues":[{"name":"New","indexed":true},{"name":"Standard"}]})";
static const char* const kListing = R"({"result":[{"id":"a","listing":{"price":{"amount":2,"currency":"exalted"},"account":{"name":"A"}},"item":{"baseType":"Gold Ring"}}]})";
static std::string Found(int ids) {
    json result = json::array();
    for (int i = 0; i < ids; ++i) result.push_back("id" + std::to_string(i));
    return json{ { "id", "query" }, { "total", ids }, { "result", result } }.dump();
}
static bool Is(const Sent& s, const char* part) { return s.path.find(part) != std::string::npos; }
// A site in order; `change` may answer first.
static void Site(std::function<std::optional<HttpResponse>(const Sent&)> change = {}) {
    const std::lock_guard lock(g_mutex);
    g_requests.clear();
    g_site = [change = std::move(change)](const Sent& s) {
        if (change) if (auto r = change(s)) return *r;
        if (s.host == "poe.ninja") return Answer(200, kLeagues);
        if (Is(s, "/search/")) return Answer(200, Found(25));
        if (Is(s, "/fetch/")) return Answer(200, kListing);
        return Answer(200, R"({"id":"x","result":{"1":{"listing":{"account":{"name":"A"},"offers":[{"exchange":{"currency":"exalted","amount":2},"item":{"amount":1,"stock":7}}]}}}})");
    };
}
static int Count(const char* part) {
    const std::lock_guard lock(g_mutex);
    return static_cast<int>(std::count_if(g_requests.begin(), g_requests.end(), [&](const Sent& s) { return Is(s, part); }));
}
static SearchState Finish(TradeService& service, int seconds = 20) {
    SearchState state;
    for (int i = 0; i < seconds * 100; ++i) {
        state = service.State();
        if (state.status != SearchStatus::Searching && !state.loadingMore) break;
        Sleep(10);
    }
    CHECK(state.status != SearchStatus::Searching);
    return state;
}
static long long Left(const SearchState& s) { return std::chrono::ceil<std::chrono::seconds>(s.retryAt - Clock::now()).count(); }

static std::filesystem::path g_folder;
static std::filesystem::path Folder(const char* name) {
    const auto folder = g_folder / name;
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    return folder;
}
static long long Now() { return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count(); }
// `count` requests, the last one `ago` seconds old, one every `every` seconds.
static json History(int count, int ago, int every) {
    json sent = json::array();
    for (int i = count - 1; i >= 0; --i) sent.push_back(Now() - ago - static_cast<long long>(i) * every);
    return { { "sent", sent }, { "blocked", 0 } };
}
static void Remember(const std::filesystem::path& folder, const json& limits) { WriteFileSafely(folder / "limits.json", limits.dump()); }

static void TestService() {
    {   // Turned off at any moment of a search: it ends at once and nothing is touched afterwards.
        std::mt19937 random(7);
        const auto folder = Folder("off");
        for (int i = 0; i < 60; ++i) {
            Site();
            std::error_code ignored;
            std::filesystem::remove(folder / "limits.json", ignored);
            auto service = std::make_unique<TradeService>(folder);
            service->Search("", "{\"n\":" + std::to_string(i) + "}");
            std::this_thread::sleep_for(std::chrono::milliseconds(random() % 40));
            if (i % 3 == 0) service->More();
            if (i % 3 == 1) service->Exchange("", "chaos");
            if (i % 5 == 0) service->Reset();
            const auto since = Clock::now();
            service.reset();
            CHECK(Clock::now() - since < 2s);
        }
    }
    {   // As it should go: one search, one page, the same again from the cache, more, offers.
        const auto folder = Folder("plain");
        Site();
        TradeService service(folder);
        service.Search("", "{}");
        SearchState s = Finish(service);
        CHECK(s.status == SearchStatus::Done && s.league == "New" && s.listings.size() == 1 && s.HasMore() && Count("/search/") == 1 && Count("/fetch/") == 1);
        service.Search("", "{}");
        CHECK(Finish(service).status == SearchStatus::Done && Count("/search/") == 1);
        service.More();
        s = Finish(service);
        CHECK(s.status == SearchStatus::Done && s.error == SearchError::None && s.listings.size() == 2 && Count("/fetch/") == 2 && Count("/search/") == 1);
        service.Exchange("", "chaos");
        s = Finish(service);
        CHECK(s.status == SearchStatus::Done && s.exchange && s.listings.size() == 1 && Count("/exchange/") == 1);
        const json saved = json::parse(*ReadFile(folder / "limits.json"));
        CHECK(saved["search"]["sent"].size() == 1 && saved["fetch"]["sent"].size() == 2 && saved["exchange"]["sent"].size() == 1 && saved["paused"] == 0);
    }
    {   // The listings' limit is gone: no search is spent, and it says the plugin holds back.
        const auto folder = Folder("fetch");
        Remember(folder, { { "fetch", History(500, 600, 20) } });
        Site();
        TradeService service(folder);
        service.Search("", "{}");
        const SearchState s = Finish(service);
        CHECK(s.status == SearchStatus::Failed && s.error == SearchError::Held && Count("/search/") == 0 && Count("/fetch/") == 0);
        CHECK(Left(s) > 3600 && Left(s) < 4 * 3600);
        service.Exchange("", "chaos");   // has a limit of its own
        CHECK(Finish(service).status == SearchStatus::Done);
    }
    {   // Others filled the listings' limit: one look every 12 minutes, after a search that went well.
        const auto folder = Folder("others");
        Site([](const Sent& s) -> std::optional<HttpResponse> {
            if (!Is(s, "/fetch/")) return std::nullopt;
            return Answer(200, kListing, { { "x-rate-limit-rules", "Ip" }, { "x-rate-limit-ip", "12:4:10,16:12:300,50:300:300,1000:21600:1800" },
                                           { "x-rate-limit-ip-state", "1:4:0,1:12:0,1:300:0,900:21600:0" } });
        });
        TradeService service(folder);
        service.Search("", "{}");
        CHECK(Finish(service).status == SearchStatus::Done);
        service.Search("", "{\"other\":1}");
        const SearchState s = Finish(service);
        CHECK(s.error == SearchError::Held && Left(s) > 11 * 60 && Left(s) <= 12 * 60 && Count("/search/") == 1);
        service.Search("", "{}");   // the cache costs nothing
        CHECK(Finish(service).status == SearchStatus::Done && Count("/search/") == 1);
    }
    {   // A restart: 299 of its own are remembered, the 300th goes, the next waits for the oldest.
        const auto folder = Folder("restart");
        Remember(folder, { { "search", History(299, 400, 65) } });
        Site();
        TradeService service(folder);
        service.Search("", "{}");
        CHECK(Finish(service).status == SearchStatus::Done);
        service.Search("", "{\"other\":1}");
        const SearchState s = Finish(service);
        CHECK(s.error == SearchError::Held && Left(s) > 60 && Left(s) < 35 * 60 && Count("/search/") == 1);
    }
    {   // A 403: nothing of any kind for 5 minutes, also after a restart.
        const auto folder = Folder("forbidden");
        Site([](const Sent& s) -> std::optional<HttpResponse> { return Is(s, "/search/") ? std::optional(Answer(403, "<html>")) : std::nullopt; });
        {
            TradeService service(folder);
            service.Search("", "{}");
            SearchState s = Finish(service);
            CHECK(s.error == SearchError::Blocked && Left(s) > 290 && Left(s) <= 300 && Count("/search/") == 1);
            service.Search("", "{\"other\":1}");
            s = Finish(service);
            CHECK(s.error == SearchError::Blocked && Left(s) > 280 && Count("/search/") == 1);
            service.Exchange("", "chaos");
            CHECK(Finish(service).error == SearchError::Blocked && Count("/exchange/") == 0);
        }
        TradeService again(folder);
        again.Search("", "{}");
        const SearchState s = Finish(again);
        CHECK(s.error == SearchError::Blocked && Left(s) > 250 && Left(s) <= 301 && Count("/search/") == 1);
        again.m_worker.Post([&] { again.m_pausedUntil = {}; });   // the 5 minutes are over
        Site();
        again.Search("", "{}");
        CHECK(Finish(again).status == SearchStatus::Done);
    }
    {   // A 403 to the listings pauses the searches too, and "show more" keeps what is shown.
        Site([n = 0](const Sent& s) mutable -> std::optional<HttpResponse> { return Is(s, "/fetch/") && ++n > 1 ? std::optional(Answer(403, "")) : std::nullopt; });
        TradeService service(Folder("forbidden_more"));
        service.Search("", "{}");
        Finish(service);
        service.More();
        SearchState s = Finish(service);
        CHECK(s.status == SearchStatus::Done && s.error == SearchError::Blocked && s.listings.size() == 1 && Left(s) > 290 && s.HasMore());
        service.Search("", "{\"other\":1}");
        CHECK(Finish(service).error == SearchError::Blocked && Count("/search/") == 1);
    }
    {   // A 429: the site's own time, kept through a restart. It is the site's limit, not the plugin's.
        const auto folder = Folder("limited");
        Site([](const Sent& s) -> std::optional<HttpResponse> {
            if (!Is(s, "/search/")) return std::nullopt;
            return Answer(429, "", { { "retry-after", "1800" }, { "x-rate-limit-rules", "Ip" }, { "x-rate-limit-ip", "5:10:60,15:60:300,30:300:1800" },
                                     { "x-rate-limit-ip-state", "1:10:0,1:60:0,31:300:1800" } });
        });
        {
            TradeService service(folder);
            service.Search("", "{}");
            const SearchState s = Finish(service);
            CHECK(s.error == SearchError::RateLimited && Left(s) > 1790 && Left(s) <= 1800 && Count("/search/") == 1);
        }
        TradeService again(folder);
        again.Search("", "{}");
        const SearchState s = Finish(again);
        CHECK(s.error == SearchError::RateLimited && Left(s) > 1780 && Left(s) <= 1801 && Count("/search/") == 1);
    }
    {   // No connection: once more, then the word of it. The same for an error of the site.
        for (const int status : { 0, 503 }) {
            Site([=](const Sent& s) -> std::optional<HttpResponse> { return Is(s, "/search/") ? std::optional(Answer(status, "")) : std::nullopt; });
            TradeService service(Folder("network"));
            service.Search("", "{}");
            const SearchState s = Finish(service);
            CHECK(s.error == (status ? SearchError::Server : SearchError::Network) && Count("/search/") == 2 && Count("/fetch/") == 0 && Left(s) <= 0);
        }
    }
    {   // Three searches in a row are free; a repair then waits its turn instead of failing.
        Site();
        TradeService service(Folder("repair"));
        for (const char* query : { "{\"a\":1}", "{\"a\":2}" }) {
            service.Search("", query);
            CHECK(Finish(service).status == SearchStatus::Done);
        }
        Site([n = 0](const Sent& s) mutable -> std::optional<HttpResponse> {
            if (!Is(s, "/search/") || ++n > 1) return std::nullopt;
            return Answer(400, R"({"error":{"code":2,"message":"Unknown item base type"}})");
        });
        const auto from = Clock::now();
        service.Search("", R"({"query":{"type":"X"}})", R"({"query":{"type":"Y"}})");
        const SearchState s = Finish(service);
        const auto took = std::chrono::duration_cast<std::chrono::seconds>(Clock::now() - from).count();
        std::printf("  a repair after three searches took %lld s\n", static_cast<long long>(took));
        CHECK(s.status == SearchStatus::Done && s.repairs == 1 && Count("/search/") == 2 && took >= 6 && took <= 11);
        // The next one is a new search: it fails at once and says how long, or goes when that is little.
        service.Search("", "{\"a\":3}");
        CHECK(Finish(service).status != SearchStatus::Searching);
    }
    {   // A search that was replaced while it waited is not sent.
        const auto folder = Folder("replaced");
        Remember(folder, { { "search", { { "sent", { Now() - 8, Now() - 8, Now() - 8 } }, { "blocked", 0 } } } });
        Site();
        TradeService service(folder);
        service.Search("", "{\"a\":1}");
        Sleep(200);
        service.Search("", "{\"a\":2}");
        CHECK(Finish(service).status == SearchStatus::Done && Count("/search/") == 1);
        service.Search("", "{\"a\":3}");
        service.Reset();
        Sleep(200);
        CHECK(service.State().status == SearchStatus::Idle);
    }
    {   // The window closed in the middle of a search, and the same item again: one search.
        Site();
        TradeService service(Folder("closed"));
        std::unique_lock hold(g_mutex);   // the site takes its time
        service.Search("New", "{}");
        Sleep(100);
        service.Reset();
        hold.unlock();
        for (int i = 0; i < 200 && Count("/fetch/") == 0; ++i) Sleep(10);
        service.Search("New", "{}");
        CHECK(Finish(service).status == SearchStatus::Done && Count("/search/") == 1 && Count("/fetch/") == 1);
    }
    {   // The saved list names a league that ended: searched once more in the new one.
        const auto folder = Folder("league");
        WriteFileSafely(folder / "leagues.json", R"({"economyLeagues":[{"name":"Old","indexed":true}]})");
        Site([](const Sent& s) -> std::optional<HttpResponse> { return Is(s, "/Old") ? std::optional(Answer(400, R"({"error":{"code":2,"message":"League not found"}})")) : std::nullopt; });
        TradeService service(folder);
        for (int i = 0; i < 100 && service.Leagues().empty(); ++i) Sleep(5);
        service.Search("", "{}");
        const SearchState s = Finish(service);
        CHECK(s.status == SearchStatus::Done && s.league == "New" && Count("/search/") <= 2);
    }
    {   // No list and no answer from poe.ninja: no search, and whose fault it is. A wished league goes.
        Site([](const Sent& s) -> std::optional<HttpResponse> { return s.host == "poe.ninja" ? std::optional(Answer(0, "")) : std::nullopt; });
        TradeService service(Folder("no_league"));
        service.Search("", "{}");
        CHECK(Finish(service).error == SearchError::Leagues && Count("/search/") == 0);
        service.Search("Mine", "{}");
        CHECK(Finish(service).status == SearchStatus::Done && Count("/search/poe2/Mine") == 1);
    }
    // Files that are damaged, of another shape, or of another time.
    for (const std::string& text : { std::string("{"), std::string("[]"), std::string(R"({"search":7,"fetch":{"sent":"x","blocked":null},"exchange":{"sent":[null,"a",1.5]},"paused":"x"})"),
                                     json{ { "search", { { "sent", { Now() + 9999, 5, -5, Now() - 30000 } }, { "blocked", Now() + 999999 } } }, { "paused", Now() + 999999 } }.dump() }) {
        const auto folder = Folder("damaged");
        WriteFileSafely(folder / "limits.json", text);
        Site();
        TradeService service(folder);
        service.Search("", "{}");
        CHECK(Finish(service).status == SearchStatus::Done);
    }
    {   // Switched off in the middle of a wait: at once.
        const auto folder = Folder("stop");
        Remember(folder, { { "search", { { "sent", { Now() - 7, Now() - 7, Now() - 7 } }, { "blocked", 0 } } } });
        Site();
        auto service = std::make_unique<TradeService>(folder);
        service->Search("", "{}");
        Sleep(150);
        const auto from = Clock::now();
        service.reset();
        CHECK(Clock::now() - from < 1s && Count("/search/") == 0);
    }
}

// The whole service in front of a site that counts, clicked without mercy: never a 429.
static void TestClicks() {
    auto search = std::make_shared<Policy>(Policy{ kSearch }), fetch = std::make_shared<Policy>(Policy{ kFetch });
    Site([=](const Sent& s) -> std::optional<HttpResponse> {
        Policy* policy = Is(s, "/search/") ? search.get() : Is(s, "/fetch/") ? fetch.get() : nullptr;
        if (!policy) return std::nullopt;
        const bool good = policy->Take(s.at);
        std::map<std::string, std::string> headers{ { "x-rate-limit-rules", "Ip" }, { "x-rate-limit-ip", policy->Limits() }, { "x-rate-limit-ip-state", policy->State(s.at) } };
        if (!good) return Answer(429, "", headers);
        return Answer(200, policy == search.get() ? Found(100) : kListing, headers);
    });
    TradeService service(Folder("clicks"));
    int done = 0, held = 0, other = 0;
    for (const auto until = Clock::now() + 25s; Clock::now() < until;) {
        service.Search("", "{\"n\":" + std::to_string(done + held + other) + "}");
        const SearchState s = Finish(service);
        if (s.status == SearchStatus::Done) { ++done; service.More(); Finish(service); }
        else if (s.error == SearchError::Held) ++held;
        else ++other;
        Sleep(20);
    }
    std::printf("  clicking for 25 s: %d searches done, %d held, %d refused by the site\n", done, held, search->refused + fetch->refused);
    CHECK(done >= 6 && done <= 9 && held > 0 && other == 0 && search->refused + fetch->refused == 0);
}

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: service_tests <repo> [--limits | --service | --clicks]"); return 2; }
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_folder = std::filesystem::path(argv[1]) / "x64" / "tests" / "service_cases";
    const std::string only = argc > 2 ? argv[2] : "";
    try {
        std::thread days;
        if (only.empty() || only == "--limits") { TestExamples(); days = std::thread(TestDays); }
        if (only.empty() || only == "--service") TestService();
        if (only.empty() || only == "--clicks") TestClicks();
        if (days.joinable()) days.join();
    } catch (const std::exception& e) {
        ++g_failed;
        std::printf("FAILED: %s\n", e.what());
    }
    std::printf(g_failed ? "service: %d FAILED\n" : "service: all passed\n", g_failed);
    return g_failed ? 1 : 0;
}
