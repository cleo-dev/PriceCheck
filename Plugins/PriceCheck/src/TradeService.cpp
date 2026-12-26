#include "TradeService.h"

#include "Files.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <optional>

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr wchar_t kHost[] = L"pathofexile2.com";
constexpr auto kCacheTime = std::chrono::minutes(5);
constexpr auto kLeagueTime = std::chrono::hours(3);
constexpr size_t kListings = 10;    // the most ids one fetch takes
constexpr auto kPause = std::chrono::minutes(5);            // after a 403
constexpr int kPatience = 3, kMorePatience = 10;            // seconds; the longer one when a search was already spent

std::wstring Widen(const std::string& ascii) { return std::wstring(ascii.begin(), ascii.end()); }

const std::string& Header(const HttpResponse& r, const std::string& name) {
    static const std::string none;
    const auto it = r.headers.find(name);
    return it == r.headers.end() ? none : it->second;
}

void UpdateLimits(RateLimiter& limiter, const HttpResponse& r) {
    std::string limits, state;
    const std::string& rules = Header(r, "x-rate-limit-rules");   // "Ip" or "Account,Ip"
    for (size_t at = 0; at < rules.size();) {
        const size_t comma = (std::min)(rules.find(',', at), rules.size());
        std::string rule = rules.substr(at, comma - at);
        for (char& c : rule)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        limits += (limits.empty() ? "" : ",") + Header(r, "x-rate-limit-" + rule);
        state += (state.empty() ? "" : ",") + Header(r, "x-rate-limit-" + rule + "-state");
        at = comma + 1;
    }
    limiter.Update(limits, state, Clock::now());
    if (r.status == 429)
        limiter.Block(std::chrono::seconds((std::max)(10, std::atoi(Header(r, "retry-after").c_str()))), Clock::now());
}

// The error of an answer that is not a result; None for a good one.
SearchError Classify(const HttpResponse& r, std::string& detail) {
    if (!r.ok) return SearchError::Network;
    if (r.status == 200) return SearchError::None;
    detail = "HTTP " + std::to_string(r.status);
    const json body = json::parse(r.body, nullptr, false);
    if (body.is_object() && body.contains("error") && body["error"].is_object())
        detail = body["error"].value("message", detail);
    switch (r.status) {
    case 429: return SearchError::RateLimited;
    case 401: return SearchError::Login;
    case 403: return SearchError::Blocked;
    case 400: return SearchError::Rejected;
    default:  return SearchError::Server;
    }
}

// "+12% to [Resistances|Fire Resistance]" -> "+12% to Fire Resistance"
std::string PlainText(const std::string& text) {
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        const size_t close = text[i] == '[' ? text.find(']', i) : std::string::npos;
        if (close == std::string::npos) { out += text[i] == '\n' ? ' ' : text[i]; continue; }
        const std::string inside = text.substr(i + 1, close - i - 1);
        const size_t bar = inside.find('|');
        out += bar == std::string::npos ? inside : inside.substr(bar + 1);
        i = close;
    }
    return out;
}

// "Elemental Damage: 5-9, 3-4", or the name alone. Some names hold the places of their values: "{0}".
std::string PropertyLine(const json& property) {
    std::string name = PlainText(property.value("name", ""));
    std::string values;
    size_t index = 0;
    for (const json& value : property.value("values", json::array())) {
        const std::string text = PlainText(value.at(0).get<std::string>());
        const std::string place = "{" + std::to_string(index++) + "}";
        if (const size_t at = name.find(place); at != std::string::npos) name.replace(at, place.size(), text);
        else values += (values.empty() ? "" : ", ") + text;
    }
    return values.empty() ? name : name + ": " + values;
}

Listing ParseListing(const json& entry) {
    static constexpr std::pair<const char*, const char*> kMods[] = {
        { "enchantMods", "enchant" }, { "runeMods", "rune" }, { "implicitMods", "implicit" }, { "fracturedMods", "fractured" },
        { "explicitMods", "" }, { "craftedMods", "crafted" }, { "desecratedMods", "desecrated" }, { "mutatedMods", "" },
    };
    const json& listing = entry.at("listing");
    const json& item = entry.at("item");
    const json& price = listing.at("price");
    Listing l;
    l.id = entry.value("id", "");
    l.amount = price.at("amount").get<double>();
    l.currency = price.at("currency").get<std::string>();
    l.indexed = listing.value("indexed", "");
    l.instant = listing.contains("fee");
    const json account = listing.value("account", json::object());
    l.account = account.value("name", "");
    l.online = account.contains("online") && account["online"].is_object();
    l.name = item.value("name", "");
    l.base = item.value("baseType", item.value("typeLine", ""));
    l.rarity = item.value("rarity", "");
    l.icon = item.value("icon", "");
    l.itemLevel = item.value("ilvl", 0);
    l.stack = item.value("stackSize", 1);
    l.corrupted = item.value("corrupted", false);
    for (const json& property : item.value("properties", json::array())) {   // "[Quality]": "+16%"
        const std::string line = PropertyLine(property);
        const json values = property.value("values", json::array());
        if (line.starts_with("Quality") && !values.empty()) l.quality = std::atoi(values.at(0).at(0).get<std::string>().c_str());
        if (!line.empty()) l.properties.push_back(line);
    }
    for (const auto& [key, type] : kMods) {
        for (const json& mod : item.value(key, json::array())) {
            ListedMod m;
            m.type = type;
            m.text = PlainText(mod.is_string() ? mod.get<std::string>() : mod.at("description").get<std::string>());
            if (mod.is_object())
                for (const json& part : mod.value("mods", json::array()))
                    if (const std::string tier = part.value("tier", ""); !tier.empty()) m.tier += (m.tier.empty() ? "" : "+") + tier;
            l.mods.push_back(std::move(m));
        }
    }
    return l;
}

}  // namespace

std::string UrlEncode(const std::string& text) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    std::string out;
    for (const char c : text) {
        const auto b = static_cast<unsigned char>(c);
        const bool plain = (b >= 'a' && b <= 'z') || (b >= 'A' && b <= 'Z') || (b >= '0' && b <= '9') ||
                           b == '-' || b == '_' || b == '.' || b == '~';
        if (plain) out += c;
        else { out += '%'; out += kHex[b >> 4]; out += kHex[b & 15]; }
    }
    return out;
}

bool ParseListings(const std::string& body, std::vector<Listing>& listings) {
    const json answer = json::parse(body, nullptr, false);
    if (!answer.is_object() || !answer.contains("result") || !answer["result"].is_array()) return false;
    size_t good = 0, bad = 0;
    for (const json& entry : answer["result"]) {
        if (!entry.is_object()) continue;    // sold since the search
        try {
            if (!entry.at("listing").contains("price") || !entry["listing"]["price"].is_object()) continue;
            listings.push_back(ParseListing(entry));
            ++good;
        } catch (const json::exception&) {
            ++bad;                           // one odd listing must not hide the others
        }
    }
    return good > 0 || bad == 0;
}

bool ParseOffers(const std::string& body, std::vector<Listing>& listings) {
    const json answer = json::parse(body, nullptr, false);
    if (!answer.is_object() || !answer.contains("result") || !(answer["result"].is_object() || answer["result"].empty())) return false;
    for (const auto& [id, entry] : answer["result"].items()) {
        try {
            const json& listing = entry.at("listing");
            for (const json& offer : listing.at("offers")) {
                const double pay = offer.at("exchange").at("amount").get<double>(), get = offer.at("item").at("amount").get<double>();
                if (pay <= 0.0 || get <= 0.0) continue;
                Listing l;
                l.amount = pay / get;
                l.currency = offer["exchange"].at("currency").get<std::string>();
                l.stack = offer["item"].value("stock", 1);
                l.indexed = listing.value("indexed", "");
                l.account = listing.at("account").value("name", "");
                l.online = true;             // only those are asked for
                listings.push_back(std::move(l));
            }
        } catch (const json::exception&) {}
    }
    return true;
}

bool RepairQuery(std::string& query, const std::string& message, const std::string& fallback) {
    // "Unknown stat provided: explicit.stat_1"
    constexpr std::string_view kStat = "Unknown stat provided: ";
    if (message.starts_with(kStat)) {
        const std::string id = message.substr(kStat.size());
        json q = json::parse(query);
        bool removed = false;
        for (json& group : q["query"]["stats"]) {
            json kept = json::array();
            for (const json& f : group["filters"])
                if (f.value("id", "") == id) removed = true;
                else kept.push_back(f);
            group["filters"] = kept;
            if (group.contains("value") && group["value"].contains("min") && group["value"]["min"].get<int>() > static_cast<int>(kept.size()))
                group["value"]["min"] = kept.size();
        }
        if (removed) query = q.dump();
        return removed;
    }
    if (message.starts_with("Unknown item") && !fallback.empty() && fallback != query) {
        query = fallback;
        return true;
    }
    return false;
}

std::vector<std::string> ParseLeagues(const std::string& body) {
    // A field can be missing, null or of another type.
    const auto text = [](const json& of, const char* key) { const auto it = of.find(key); return it != of.end() && it->is_string() ? it->get<std::string>() : std::string(); };
    const auto flag = [](const json& of, const char* key) { const auto it = of.find(key); return it != of.end() && it->is_boolean() && it->get<bool>(); };
    std::vector<std::string> leagues;
    const json answer = json::parse(body, nullptr, false);
    if (answer.is_object() && answer.contains("economyLeagues") && answer["economyLeagues"].is_array()) {
        for (const json& league : answer["economyLeagues"]) {
            if (!league.is_object()) continue;
            const std::string name = text(league, "name");
            // The trade site has no early access leagues.
            if (name.empty() || name.ends_with("Early Access") || flag(league, "isPrivate")) continue;
            // The current softcore league is the one poe.ninja follows.
            if (flag(league, "indexed") && !flag(league, "hardcore")) leagues.insert(leagues.begin(), name);
            else leagues.push_back(name);
        }
        return leagues;
    }
    if (!answer.is_object() || !answer.contains("result") || !answer["result"].is_array()) return leagues;
    for (const json& league : answer["result"])
        if (league.is_object() && text(league, "realm") == "poe2")
            if (const std::string id = text(league, "id"); !id.empty()) leagues.push_back(id);
    return leagues;
}

std::string SellerQuery(const std::string& query, const std::string& account) {
    json q = json::parse(query);
    json& filters = q["query"]["filters"]["trade_filters"]["filters"];
    filters["account"]["input"] = account;
    filters.erase("collapse");   // it hides all but one of a seller's
    return q.dump();
}

// The site packs the query with gzip and Base64 for URLs. This leaves out the compression, which gzip
// allows: a header, stored blocks, the checksum and the length.
std::string LinkId(const std::string& query) {
    const std::string text = json::parse(query).at("query").dump();
    std::string packed("\x1f\x8b\x08\0\0\0\0\0\0\xff", 10);
    const auto number = [&](uint32_t n, int bytes) { for (int i = 0; i < bytes; ++i) packed += static_cast<char>(n >> (8 * i) & 255); };
    for (size_t at = 0; at < text.size(); at += 65535) {
        const size_t size = (std::min)(text.size() - at, size_t{ 65535 });
        number(at + size == text.size(), 1);
        number(static_cast<uint32_t>(size), 2);
        number(static_cast<uint32_t>(~size), 2);
        packed.append(text, at, size);
    }
    uint32_t crc = ~0u;
    for (const char c : text) {
        crc ^= static_cast<unsigned char>(c);
        for (int bit = 0; bit < 8; ++bit) crc = crc >> 1 ^ (crc & 1 ? 0xEDB88320u : 0u);
    }
    number(~crc, 4);
    number(static_cast<uint32_t>(text.size()), 4);

    static constexpr char kLetters[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
    std::string out;
    uint32_t bits = 0;
    int count = 0;
    for (const char c : packed) {
        bits = bits << 8 | static_cast<unsigned char>(c);
        for (count += 8; count >= 6; count -= 6) out += kLetters[bits >> (count - 6) & 63];
    }
    if (count > 0) out += kLetters[bits << (6 - count) & 63];
    return out;
}

TradeService::TradeService(const std::filesystem::path& cache) : m_leagueFile(cache / "leagues.json"), m_limitFile(cache / "limits.json") {
    m_worker.Post([this] {
        LoadLimits();
        if (const auto saved = ReadFile(m_leagueFile)) {
            std::vector<std::string> leagues = ParseLeagues(*saved);
            std::lock_guard lock(m_mutex);
            if (!m_leaguesFresh) m_leagues = std::move(leagues);
        }
    });
}

std::vector<std::string> TradeService::Leagues() const {
    std::lock_guard lock(m_mutex);
    return m_leagues;
}

SearchState TradeService::State() const {
    std::lock_guard lock(m_mutex);
    return m_state;
}

void TradeService::Refresh(SearchState& state, unsigned& seen) const {
    std::lock_guard lock(m_mutex);
    if (seen == m_version) return;
    seen = m_version;
    state = m_state;
}

unsigned TradeService::Begin() {
    std::lock_guard lock(m_mutex);
    m_state = SearchState();
    m_state.status = SearchStatus::Searching;
    ++m_version;
    return ++m_generation;
}

void TradeService::Search(const std::string& league, const std::string& query, const std::string& fallback) {
    const unsigned generation = Begin();
    Post(generation, [=, this](HttpClient& http) { RunSearch(http, league, query, fallback, generation); });
}

void TradeService::Exchange(const std::string& league, const std::string& tag) {
    const unsigned generation = Begin();
    Post(generation, [=, this](HttpClient& http) { RunExchange(http, league, tag, generation); });
}

void TradeService::More() {
    SearchState state;
    unsigned generation = 0;
    {
        std::lock_guard lock(m_mutex);
        if (!m_state.HasMore() || m_state.loadingMore) return;
        m_state.loadingMore = true;
        ++m_version;
        state = m_state;
        generation = m_generation;
    }
    Post(generation, [=, this](HttpClient& http) mutable {
        state.error = SearchError::None;
        const bool good = Fetch(http, state, generation);
        state.loadingMore = false;
        state.status = SearchStatus::Done;   // the listings on the screen stay, with the error under them
        Publish(state, generation);
        if (good) m_cache[state.key] = { state, Clock::now() + kCacheTime };
    });
}

void TradeService::Reset() {
    std::lock_guard lock(m_mutex);
    ++m_generation;
    ++m_version;
    m_state = SearchState();
}

void TradeService::Publish(const SearchState& state, unsigned generation) {
    std::lock_guard lock(m_mutex);
    if (generation != m_generation) return;
    m_state = state;
    ++m_version;
}

void TradeService::Post(unsigned generation, std::function<void(HttpClient&)> job) {
    m_worker.Post([this, generation, job = std::move(job)] {
        {
            std::lock_guard lock(m_mutex);
            if (generation != m_generation) return;   // replaced before it started
        }
        HttpClient http(kHost, m_worker.Stop());
        try {
            job(http);
        } catch (const std::exception& e) {
            SearchState failed;
            failed.status = SearchStatus::Failed;
            failed.error = SearchError::Server;
            failed.detail = e.what();
            Publish(failed, generation);
        }
    });
}

// {"search":{"sent":[1798300000,...],"blocked":0},...,"paused":0}: seconds of the computer's clock.
void TradeService::LoadLimits() {
    const auto text = ReadFile(m_limitFile);
    const json saved = text ? json::parse(*text, nullptr, false) : json();
    if (!saved.is_object()) return;
    const auto now = Clock::now();
    const long long clock = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    // Nothing for a time that cannot be: the clock was changed.
    const auto until = [&](const json& of, const char* key) {
        const auto it = of.find(key);
        const long long left = it != of.end() && it->is_number_integer() ? it->get<long long>() - clock : 0;
        return left > 0 && left <= 6 * 3600 ? now + std::chrono::seconds(left) : Clock::time_point{};
    };
    for (const auto& [key, limiter] : { std::pair("search", &m_searchLimit), std::pair("fetch", &m_fetchLimit), std::pair("exchange", &m_exchangeLimit) }) {
        const auto of = saved.find(key);
        if (of == saved.end() || !of->is_object()) continue;
        std::vector<Clock::time_point> sent;
        if (const auto times = of->find("sent"); times != of->end() && times->is_array())
            for (const json& t : *times)
                if (t.is_number_integer())
                    if (const long long ago = clock - t.get<long long>(); ago >= 0 && ago < 6 * 3600 && sent.size() < 2000) sent.push_back(now - std::chrono::seconds(ago));
        limiter->Restore(std::move(sent), until(*of, "blocked"));
    }
    m_pausedUntil = until(saved, "paused");
}

void TradeService::SaveLimits() const {
    const auto now = Clock::now();
    const long long clock = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
    const auto at = [&](Clock::time_point t) { return clock + std::chrono::ceil<std::chrono::seconds>(t - now).count(); };
    json saved{ { "paused", m_pausedUntil > now ? at(m_pausedUntil) : 0 } };
    for (const auto& [key, limiter] : { std::pair("search", &m_searchLimit), std::pair("fetch", &m_fetchLimit), std::pair("exchange", &m_exchangeLimit) }) {
        json sent = json::array();
        for (const auto t : limiter->History()) sent.push_back(at(t));
        saved[key] = { { "sent", std::move(sent) }, { "blocked", limiter->Refused(now) ? at(limiter->BlockedUntil()) : 0 } };
    }
    WriteFileSafely(m_limitFile, saved.dump());
}

void TradeService::RefreshLeagues() {
    {
        std::lock_guard lock(m_mutex);
        if (m_leaguesLoading || Clock::now() < m_leaguesUntil) return;
        m_leaguesLoading = true;
    }
    m_leagueWorker.Post([this] { LoadLeagues(); });
}

// The trade site gives its list to those with a login only; poe.ninja has the same leagues.
void TradeService::LoadLeagues() {
    const HttpResponse r = HttpClient(L"poe.ninja", m_leagueWorker.Stop()).Get(L"/poe2/api/data/index-state");
    std::vector<std::string> leagues;
    if (r.ok && r.status == 200) leagues = ParseLeagues(r.body);
    if (!leagues.empty()) WriteFileSafely(m_leagueFile, r.body);
    std::lock_guard lock(m_mutex);
    m_leaguesLoading = false;
    if (leagues.empty()) {   // the known ones stay
        m_leaguesUntil = Clock::now() + std::chrono::seconds(std::clamp(std::atoi(Header(r, "retry-after").c_str()), 20, 3600));
        return;
    }
    m_leaguesUntil = Clock::now() + kLeagueTime;
    m_leaguesFresh = true;
    m_leagues = std::move(leagues);
}

bool TradeService::WaitForLeagues() {
    RefreshLeagues();
    while (true) {
        {
            std::lock_guard lock(m_mutex);
            if (!m_leaguesLoading) return true;
        }
        if (!m_worker.Sleep(20)) return false;
    }
}

// The league to search: the wanted one while it exists, otherwise the current softcore league. A
// known list, if only the saved one, serves at once; "" when there is neither a list nor a wish.
std::string TradeService::ResolveLeague(const std::string& wanted) {
    if (Leagues().empty() && wanted.empty()) WaitForLeagues();
    else RefreshLeagues();
    const std::vector<std::string> leagues = Leagues();
    if (leagues.empty()) return wanted;
    const bool exists = std::find(leagues.begin(), leagues.end(), wanted) != leagues.end();
    return exists ? wanted : leagues.front();
}

void TradeService::FailLeagues(SearchState& state, unsigned generation) {
    {
        std::lock_guard lock(m_mutex);
        state.retryAt = m_leaguesUntil;
    }
    Fail(state, SearchError::Leagues, generation);
}

void TradeService::Fail(SearchState& state, SearchError error, unsigned generation) {
    state.status = SearchStatus::Failed;
    state.error = error;
    Publish(state, generation);
}

bool TradeService::Current(unsigned generation) const {
    std::lock_guard lock(m_mutex);
    return generation == m_generation;
}

// Whether a request can go within `patience` seconds; otherwise fails with the time to come back.
bool TradeService::MayAsk(const RateLimiter& limiter, int patience, SearchState& state, unsigned generation) {
    const auto now = Clock::now();
    const auto wait = limiter.Wait(now);
    if (m_pausedUntil <= now && wait.count() <= patience) return true;
    state.retryAt = (std::max)(now + wait, m_pausedUntil);
    Fail(state, m_pausedUntil > now ? SearchError::Blocked : limiter.Refused(now) ? SearchError::RateLimited : SearchError::Held, generation);
    return false;
}

// Sends within `patience` seconds or fails: a check that waits minutes is of no use. A site that does
// not answer, or answers with an error of its own, is asked once more. Nothing when it failed or
// another search took its place while it waited.
std::optional<HttpResponse> TradeService::Ask(HttpClient& http, RateLimiter& limiter, const std::wstring& path, const std::string* body,
                                              int patience, SearchState& state, unsigned generation) {
    for (int attempt = 0;; ++attempt) {
        if (!MayAsk(limiter, patience, state, generation)) return std::nullopt;
        for (const auto until = Clock::now() + limiter.Wait(Clock::now()); Clock::now() < until;)
            if (!Current(generation) || !m_worker.Sleep(100)) return std::nullopt;
        limiter.Sent(Clock::now());
        HttpResponse r = body ? http.Post(path, *body) : http.Get(path);
        if (r.ok) UpdateLimits(limiter, r);
        if (r.status == 403)
            m_pausedUntil = Clock::now() + std::clamp(std::chrono::seconds(std::atoi(Header(r, "retry-after").c_str())), std::chrono::seconds(kPause), std::chrono::seconds(3600));
        SaveLimits();
        if ((!r.ok || r.status >= 500) && attempt == 0 && m_worker.Sleep(1200)) continue;
        return r;
    }
}

bool TradeService::Good(RateLimiter& limiter, const HttpResponse& r, SearchState& state, unsigned generation) {
    state.detail.clear();
    const SearchError error = Classify(r, state.detail);
    if (error == SearchError::None) return true;
    const auto now = Clock::now();
    state.retryAt = (std::max)(now + limiter.Wait(now), m_pausedUntil);
    Fail(state, error, generation);
    return false;
}

// The next listings of a search into `state`.
bool TradeService::Fetch(HttpClient& http, SearchState& state, unsigned generation) {
    std::string ids;
    const size_t end = (std::min)(state.ids.size(), state.fetched + kListings);
    for (size_t i = state.fetched; i < end; ++i) ids += (ids.empty() ? "" : ",") + state.ids[i];
    if (ids.empty()) return true;
    const std::wstring path = L"/api/trade/fetch/" + Widen(ids) + L"?query=" + Widen(UrlEncode(state.queryId)) + L"&realm=poe2";
    const auto r = Ask(http, m_fetchLimit, path, nullptr, kMorePatience, state, generation);
    if (!r || !Good(m_fetchLimit, *r, state, generation)) return false;
    if (!ParseListings(r->body, state.listings)) {
        state.detail = "unexpected answer";
        Fail(state, SearchError::Server, generation);
        return false;
    }
    state.fetched = end;
    return true;
}

bool TradeService::FromCache(const std::string& key, unsigned generation) {
    std::erase_if(m_cache, [now = Clock::now()](const auto& entry) { return entry.second.until <= now; });
    const auto it = m_cache.find(key);
    if (it == m_cache.end()) return false;
    Publish(it->second.state, generation);
    return true;
}

void TradeService::RunSearch(HttpClient& http, const std::string& wanted, std::string query, const std::string& fallback, unsigned generation) {
    SearchState state;
    state.league = ResolveLeague(wanted);
    if (state.league.empty()) return FailLeagues(state, generation);
    state.key = state.league + '\n' + query;
    if (FromCache(state.key, generation)) return;

    std::wstring path = L"/api/trade/search/poe2/" + Widen(UrlEncode(state.league));
    bool renewed = false;
    std::optional<HttpResponse> search;
    if (!MayAsk(m_fetchLimit, kPatience, state, generation)) return;   // a search without its listings would be wasted
    for (int patience = kPatience;; patience = kMorePatience) {
        if (!Current(generation)) return;   // from here on a replaced search goes to its end, for the cache
        search = Ask(http, m_searchLimit, path, &query, patience, state, generation);
        if (!search) return;
        std::string message;
        if (Classify(*search, message) != SearchError::Rejected) break;
        if (state.repairs < 3 && RepairQuery(query, message, fallback)) {
            ++state.repairs;
            continue;
        }
        // The saved list can name a league that ended: the new one tells.
        if (renewed || !WaitForLeagues()) break;
        renewed = true;
        const std::string league = ResolveLeague(wanted);
        if (league == state.league) break;
        state.league = league;
        state.key = league + '\n' + query;
        path = L"/api/trade/search/poe2/" + Widen(UrlEncode(league));
    }
    if (!Good(m_searchLimit, *search, state, generation)) return;
    const json answer = json::parse(search->body);
    state.query = query;
    state.queryId = answer.at("id").get<std::string>();
    for (const json& id : answer.at("result")) state.ids.push_back(id.get<std::string>());
    state.total = answer.value("total", static_cast<int>(state.ids.size()));
    if (!Fetch(http, state, generation)) return;
    state.status = SearchStatus::Done;
    m_cache[state.key] = { state, Clock::now() + kCacheTime };
    Publish(state, generation);
}

void TradeService::RunExchange(HttpClient& http, const std::string& wanted, const std::string& tag, unsigned generation) {
    SearchState state;
    state.exchange = true;
    state.league = ResolveLeague(wanted);
    if (state.league.empty()) return FailLeagues(state, generation);
    state.key = state.league + "\nexchange\n" + tag;
    if (FromCache(state.key, generation)) return;

    json have = json::array();
    for (const char* currency : { "exalted", "divine" })
        if (tag != currency) have.push_back(currency);
    const std::string body = json{ { "query", { { "status", { { "option", "online" } } }, { "have", have }, { "want", json::array({ tag }) } } },
                                   { "sort", { { "have", "asc" } } }, { "engine", "new" } }.dump();
    const auto r = Ask(http, m_exchangeLimit, L"/api/trade/exchange/poe2/" + Widen(UrlEncode(state.league)), &body, kPatience, state, generation);
    if (!r || !Good(m_exchangeLimit, *r, state, generation)) return;
    if (!ParseOffers(r->body, state.listings)) {
        state.detail = "unexpected answer";
        return Fail(state, SearchError::Server, generation);
    }
    state.queryId = json::parse(r->body).value("id", "");
    state.total = static_cast<int>(state.listings.size());
    state.status = SearchStatus::Done;
    m_cache[state.key] = { state, Clock::now() + kCacheTime };
    Publish(state, generation);
}
