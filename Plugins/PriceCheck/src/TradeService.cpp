#include "TradeService.h"

#include "Files.h"

#include "../lib/nlohmann/json.hpp"

#include <algorithm>
#include <cstdlib>
#include <optional>

using nlohmann::json;
using Clock = std::chrono::steady_clock;

namespace {

constexpr wchar_t kHost[] = L"www.pathofexile.com";
constexpr auto kCacheTime = std::chrono::minutes(5);
constexpr auto kLeagueTime = std::chrono::hours(3);
constexpr size_t kListings = 10;    // the most ids one fetch takes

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
        if (line.starts_with("Quality") && !property["values"].empty())
            l.quality = std::atoi(property["values"][0][0].get<std::string>().c_str());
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
    std::vector<std::string> leagues;
    const json answer = json::parse(body, nullptr, false);
    if (!answer.is_object() || !answer.contains("result") || !answer["result"].is_array()) return leagues;
    for (const json& league : answer["result"])
        if (league.is_object() && league.value("realm", "") == "poe2")
            if (const std::string id = league.value("id", ""); !id.empty()) leagues.push_back(id);
    return leagues;
}

std::string SellerQuery(const std::string& query, const std::string& account) {
    json q = json::parse(query);
    json& filters = q["query"]["filters"]["trade_filters"]["filters"];
    filters["account"]["input"] = account;
    filters.erase("collapse");   // it hides all but one of a seller's
    return q.dump();
}

TravelState::Problem ReadTicket(const std::string& body, const std::string& id, std::string& ticket) {
    const json answer = json::parse(body, nullptr, false);
    if (!answer.is_object() || !answer.contains("result") || !answer["result"].is_array()) return TravelState::Problem::Refused;
    for (const json& entry : answer["result"]) {
        if (!entry.is_object() || entry.value("id", "") != id || !entry.contains("listing")) continue;
        const json& listing = entry["listing"];
        if (listing.contains("hideout_token") && listing["hideout_token"].is_string()) ticket = listing["hideout_token"].get<std::string>();
        if (!ticket.empty()) return TravelState::Problem::None;
        // A login the site does not take gets the answer of a visitor: the listing without a ticket.
        return listing.contains("fee") ? TravelState::Problem::Session : TravelState::Problem::Gone;
    }
    return TravelState::Problem::Gone;
}

TravelState ReadTravel(const HttpResponse& r, bool anyway) {
    using Problem = TravelState::Problem;
    TravelState t;
    t.status = TravelState::Status::Failed;
    const SearchError error = Classify(r, t.detail);
    if (error == SearchError::None) {
        const json body = json::parse(r.body, nullptr, false);
        const bool done = body.is_object() && body.contains("success") && body["success"] == true;
        if (done) t.status = TravelState::Status::Done;
        else t.problem = anyway ? Problem::Gone : Problem::InDemand;
        return t;
    }
    switch (error) {
    case SearchError::Network:     t.problem = Problem::NoAnswer; break;
    case SearchError::RateLimited:
        t.problem = Problem::Limited;
        t.wait = (std::max)(1, std::atoi(Header(r, "retry-after").c_str()));
        break;
    case SearchError::Login:       t.problem = Problem::Session; break;
    case SearchError::Blocked:     t.problem = Problem::Blocked; break;
    default:
        // "Invalid query; Your account must be in-game to use this feature", "Resource not found; Item no longer available"
        t.problem = t.detail.find("same league") != std::string::npos ? Problem::League :
                    t.detail.find("in-game") != std::string::npos ? Problem::NotInGame : r.status == 404 ? Problem::Gone : Problem::Refused;
    }
    return t;
}

TradeService::TradeService(const std::filesystem::path& cache) : m_leagueFile(cache / "leagues.json") {
    m_worker.Post([this] {
        if (const auto saved = ReadFile(m_leagueFile)) {
            std::vector<std::string> leagues = ParseLeagues(*saved);
            std::lock_guard lock(m_mutex);
            m_leagues = std::move(leagues);
        }
        HttpClient http(kHost, m_worker.Stop());
        LoadLeagues(http);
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
        const bool good = Fetch(http, state, generation);
        state.loadingMore = false;
        if (!good) {   // the listings on the screen stay
            state.status = SearchStatus::Done;
            state.error = SearchError::None;
        }
        Publish(state, generation);
        if (good) m_cache[state.key] = { state, Clock::now() + kCacheTime };
    });
}

void TradeService::Travel(const SearchState& search, const Listing& listing, const std::string& session, bool anyway) {
    {
        std::lock_guard lock(m_mutex);
        if (m_travel.status == TravelState::Status::Working) return;
        m_travel = TravelState();
        m_travel.status = TravelState::Status::Working;
        m_travel.id = listing.id;
    }
    m_worker.Post([=, this, league = search.league, id = listing.id, query = SellerQuery(search.query, listing.account)] {
        TravelState t;
        try {
            t = RunTravel(league, query, id, session, anyway);
        } catch (const std::exception&) {   // its text could hold a part of the answer
            t.status = TravelState::Status::Failed;
            t.problem = TravelState::Problem::Refused;
        }
        t.id = id;
        std::lock_guard lock(m_mutex);
        m_travel = t;
    });
}

TravelState TradeService::Travelling() const {
    std::lock_guard lock(m_mutex);
    return m_travel;
}

void TradeService::ForgetTravel() {
    std::lock_guard lock(m_mutex);
    if (m_travel.status != TravelState::Status::Working) m_travel = TravelState();
}

// Only a search and a fetch with the login give the ticket, which is good for five minutes: it is
// asked for on the click. The other searches stay without a login.
TravelState TradeService::RunTravel(const std::string& league, const std::string& query, const std::string& id, const std::string& session, bool anyway) {
    using Problem = TravelState::Problem;
    constexpr unsigned kNoSearch = 0;   // a generation no search on the screen has
    TravelState failed;
    failed.status = TravelState::Status::Failed;
    if (const auto wait = m_travelLimit.Wait(Clock::now()); wait.count() > 0) {
        failed.problem = Problem::Limited;
        failed.wait = static_cast<int>(wait.count());
        return failed;
    }
    HttpClient http(kHost, m_worker.Stop(), session);
    if (m_ticket.id != id || m_ticket.session != session || Clock::now() >= m_ticket.until) {
        m_ticket = Ticket();
        SearchState state;
        const auto ask = [&](RateLimiter& limiter, const std::wstring& path, const std::string* body) -> std::optional<HttpResponse> {
            auto r = Ask(http, limiter, path, body, state, kNoSearch);
            if (r && Good(limiter, *r, state, kNoSearch)) return r;
            failed.detail = state.detail;
            switch (state.error) {
            case SearchError::RateLimited:
                failed.problem = Problem::Limited;
                failed.wait = (std::max)(1, static_cast<int>(std::chrono::ceil<std::chrono::seconds>(state.retryAt - Clock::now()).count()));
                break;
            case SearchError::Login:   failed.problem = Problem::Session; break;
            case SearchError::Blocked: failed.problem = Problem::Blocked; break;
            default:                   failed.problem = Problem::Refused; break;
            }
            return std::nullopt;
        };
        const auto search = ask(m_searchLimit, L"/api/trade2/search/poe2/" + Widen(UrlEncode(league)), &query);
        if (!search) return failed;
        const json found = json::parse(search->body);
        const auto ids = found.at("result").get<std::vector<std::string>>();
        if (std::find(ids.begin(), ids.end(), id) == ids.end()) {
            failed.problem = Problem::Gone;
            return failed;
        }
        const std::wstring page = L"/trade2/search/poe2/" + Widen(UrlEncode(league)) + L"/" + Widen(UrlEncode(found.at("id").get<std::string>()));
        http.SetReferer(page);
        const auto fetched = ask(m_fetchLimit, L"/api/trade2/fetch/" + Widen(id) + L"?query=" + Widen(UrlEncode(found.at("id").get<std::string>())) + L"&realm=poe2", nullptr);
        if (!fetched) return failed;
        std::string text;
        failed.problem = ReadTicket(fetched->body, id, text);
        if (failed.problem != Problem::None) return failed;
        m_ticket = { id, session, text, page, Clock::now() + std::chrono::minutes(4) };   // the site: five
    }
    http.SetReferer(m_ticket.page);

    json body{ { "token", m_ticket.text } };
    if (anyway) body["continue"] = true;
    m_travelLimit.Sent(Clock::now());
    const HttpResponse r = http.Post(L"/api/trade2/whisper", body.dump());   // not through Ask, which repeats
    if (r.ok) UpdateLimits(m_travelLimit, r);
    const TravelState t = ReadTravel(r, anyway);
    const bool again = t.problem == Problem::InDemand || t.problem == Problem::NotInGame || t.problem == Problem::League || t.problem == Problem::Limited;
    if (!again) m_ticket = Ticket();
    return t;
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

void TradeService::LoadLeagues(HttpClient& http) {
    const HttpResponse r = http.Get(L"/api/trade2/data/leagues");
    std::vector<std::string> leagues;
    if (r.ok && r.status == 200) leagues = ParseLeagues(r.body);
    if (leagues.empty()) {   // the known ones stay; ask again when the site allows it
        const int wait = std::atoi(Header(r, "retry-after").c_str());
        m_leaguesUntil = Clock::now() + std::chrono::seconds(std::clamp(wait, 20, 3600));
        return;
    }
    m_leaguesUntil = Clock::now() + kLeagueTime;
    WriteFileSafely(m_leagueFile, r.body);
    std::lock_guard lock(m_mutex);
    m_leagues = std::move(leagues);
}

// The league to search: the wanted one while it exists, otherwise the current softcore league.
std::string TradeService::ResolveLeague(HttpClient& http, const std::string& wanted) {
    if (Clock::now() >= m_leaguesUntil) LoadLeagues(http);
    const std::vector<std::string> leagues = Leagues();
    if (leagues.empty()) return wanted;
    const bool exists = std::find(leagues.begin(), leagues.end(), wanted) != leagues.end();
    return exists ? wanted : leagues.front();
}

void TradeService::Fail(SearchState& state, SearchError error, unsigned generation) {
    state.status = SearchStatus::Failed;
    state.error = error;
    Publish(state, generation);
}

// Sends now or fails with the time to come back: a check that waits minutes is of no use. A site
// that does not answer, or answers with an error of its own, is asked once more.
std::optional<HttpResponse> TradeService::Ask(HttpClient& http, RateLimiter& limiter, const std::wstring& path, const std::string* body,
                                              SearchState& state, unsigned generation) {
    for (int attempt = 0;; ++attempt) {
        const auto wait = limiter.Wait(Clock::now());
        if (wait.count() > 3 || (wait.count() > 0 && !m_worker.Sleep(static_cast<DWORD>(wait.count() * 1000)))) {
            state.retryAt = Clock::now() + wait;
            Fail(state, SearchError::RateLimited, generation);
            return std::nullopt;
        }
        limiter.Sent(Clock::now());
        HttpResponse r = body ? http.Post(path, *body) : http.Get(path);
        if (r.ok) UpdateLimits(limiter, r);
        if ((!r.ok || r.status >= 500) && attempt == 0 && m_worker.Sleep(1200)) continue;
        return r;
    }
}

bool TradeService::Good(RateLimiter& limiter, const HttpResponse& r, SearchState& state, unsigned generation) {
    state.detail.clear();
    const SearchError error = Classify(r, state.detail);
    if (error == SearchError::None) return true;
    const auto now = Clock::now();
    state.retryAt = now + limiter.Wait(now);
    Fail(state, error, generation);
    return false;
}

// The next listings of a search into `state`.
bool TradeService::Fetch(HttpClient& http, SearchState& state, unsigned generation) {
    std::string ids;
    const size_t end = (std::min)(state.ids.size(), state.fetched + kListings);
    for (size_t i = state.fetched; i < end; ++i) ids += (ids.empty() ? "" : ",") + state.ids[i];
    if (ids.empty()) return true;
    const std::wstring path = L"/api/trade2/fetch/" + Widen(ids) + L"?query=" + Widen(UrlEncode(state.queryId));
    const auto r = Ask(http, m_fetchLimit, path, nullptr, state, generation);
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
    state.league = ResolveLeague(http, wanted);
    if (state.league.empty()) return Fail(state, SearchError::Network, generation);
    state.key = state.league + '\n' + query;
    if (FromCache(state.key, generation)) return;

    const std::wstring path = L"/api/trade2/search/poe2/" + Widen(UrlEncode(state.league));
    std::optional<HttpResponse> search;
    while (true) {
        search = Ask(http, m_searchLimit, path, &query, state, generation);
        if (!search) return;
        std::string message;
        if (Classify(*search, message) != SearchError::Rejected || state.repairs >= 3 || !RepairQuery(query, message, fallback)) break;
        ++state.repairs;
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
    state.league = ResolveLeague(http, wanted);
    if (state.league.empty()) return Fail(state, SearchError::Network, generation);
    state.key = state.league + "\nexchange\n" + tag;
    if (FromCache(state.key, generation)) return;

    json have = json::array();
    for (const char* currency : { "exalted", "divine" })
        if (tag != currency) have.push_back(currency);
    const std::string body = json{ { "query", { { "status", { { "option", "online" } } }, { "have", have }, { "want", json::array({ tag }) } } },
                                   { "sort", { { "have", "asc" } } }, { "engine", "new" } }.dump();
    const auto r = Ask(http, m_exchangeLimit, L"/api/trade2/exchange/poe2/" + Widen(UrlEncode(state.league)), &body, state, generation);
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
