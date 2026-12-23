// Searches the trade site on a thread of its own. The UI thread hands it work and reads snapshots;
// it never waits for it.
#pragma once

#include "HttpClient.h"
#include "RateLimiter.h"
#include "Worker.h"

#include <chrono>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

struct ListedMod { std::string text, type, tier; };   // type "" = a plain modifier; tier "P5"

struct Listing {
    std::string id;              // empty for a currency offer
    double amount = 0.0;         // for one item, or one unit of a currency
    std::string currency;        // the site's code: "divine"
    std::string account;
    std::string indexed;         // "2026-12-20T16:17:31Z"
    int  itemLevel = 0;
    int  quality = 0;
    int  stack = 1;              // of a currency offer: the seller's stock
    bool corrupted = false;
    bool online = false;
    bool instant = false;        // bought without the seller

    std::string name, base, rarity, icon;   // the item itself; empty for a currency offer
    std::vector<std::string> properties;
    std::vector<ListedMod> mods;
};

enum class SearchStatus { Idle, Searching, Done, Failed };
enum class SearchError { None, Network, RateLimited, Blocked, Login, Rejected, Server };

struct SearchState {
    SearchStatus status = SearchStatus::Idle;
    SearchError  error = SearchError::None;
    std::string  detail;         // the site's own message, or an HTTP status
    std::string  queryId;
    std::string  league;         // the league searched
    std::string  query;          // what the site accepted
    int  total = 0;
    int  repairs = 0;            // what the site did not know and was searched without
    bool exchange = false;       // offers of a currency, not listings of an item
    bool loadingMore = false;
    std::vector<Listing> listings;
    std::vector<std::string> ids;    // every listing found (the site gives up to 100)
    size_t fetched = 0;              // how many of `ids` were asked for
    std::string key;                 // of the cache
    std::chrono::steady_clock::time_point retryAt{};   // for RateLimited

    bool HasMore() const { return status == SearchStatus::Done && fetched < ids.size(); }
};

// The travel to a seller's hideout, where the player buys the item: one click, one request.
struct TravelState {
    enum class Status { Idle, Working, Done, Failed };
    enum class Problem {
        None,
        Session,     // the site did not take the login
        Gone,        // sold or taken down
        NotInGame,   // the game is not running with this account
        InDemand,    // others are buying from this seller; the site wants to be asked again
        League,      // the character is not online in the seller's league
        Limited,     // too many requests: `wait`
        Blocked,
        NoAnswer,    // the travel may have started all the same
        Refused,
    };
    Status  status = Status::Idle;
    Problem problem = Problem::None;
    std::string id;              // the listing
    std::string detail;          // the site's own message, or an HTTP status
    int wait = 0;                // seconds
};

class TradeService {
public:
    explicit TradeService(const std::filesystem::path& cache);   // a folder of its own files
    TradeService(const TradeService&) = delete;
    TradeService& operator=(const TradeService&) = delete;

    std::vector<std::string> Leagues() const;   // the current softcore league first; empty until known

    // Each replaces a search that has not started yet. An empty league, or one that ended, is the
    // current softcore one. `fallback` is searched when the site does not know the item of `query`.
    void Search(const std::string& league, const std::string& query, const std::string& fallback = {});
    void Exchange(const std::string& league, const std::string& tag);   // offers of a currency
    void More();                                // the next listings of the search shown
    // To the seller of a listing of `search`, with the player's login; `anyway` answers InDemand.
    // Never repeated by itself, and one at a time.
    void Travel(const SearchState& search, const Listing& listing, const std::string& session, bool anyway);
    TravelState Travelling() const;
    void ForgetTravel();                        // the outcome of the last one was seen
    void Reset();                               // forgets the last search
    SearchState State() const;
    // Copies the state into `state` when it is not the one `seen` stands for: cheap on every frame.
    void Refresh(SearchState& state, unsigned& seen) const;

private:
    unsigned Begin();
    void Post(unsigned generation, std::function<void(HttpClient&)> job);
    void LoadLeagues(HttpClient& http);
    std::string ResolveLeague(HttpClient& http, const std::string& wanted);
    std::optional<HttpResponse> Ask(HttpClient& http, RateLimiter& limiter, const std::wstring& path, const std::string* body,
                                    SearchState& state, unsigned generation);
    bool Good(RateLimiter& limiter, const HttpResponse& r, SearchState& state, unsigned generation);
    void Fail(SearchState& state, SearchError error, unsigned generation);
    bool Fetch(HttpClient& http, SearchState& state, unsigned generation);
    bool FromCache(const std::string& key, unsigned generation);
    void RunSearch(HttpClient& http, const std::string& league, std::string query, const std::string& fallback, unsigned generation);
    void RunExchange(HttpClient& http, const std::string& league, const std::string& tag, unsigned generation);
    TravelState RunTravel(const std::string& league, const std::string& query, const std::string& id, const std::string& session, bool anyway);
    void Publish(const SearchState& state, unsigned generation);

    struct Cached { SearchState state; std::chrono::steady_clock::time_point until; };

    const std::filesystem::path m_leagueFile;   // the last list, for when the site gives none

    // The worker's own.
    RateLimiter m_searchLimit{ { { 5, 10 }, { 15, 60 }, { 30, 300 } } };
    RateLimiter m_fetchLimit{ { { 12, 4 }, { 16, 12 }, { 50, 300 } } };
    RateLimiter m_exchangeLimit{ { { 5, 15 }, { 10, 90 }, { 30, 300 } } };
    RateLimiter m_travelLimit{ { { 15, 60 }, { 75, 600 } } };
    // The last ticket: it stays good for another click after a refusal.
    struct Ticket { std::string id, session, text; std::wstring page; std::chrono::steady_clock::time_point until; };
    Ticket m_ticket;
    std::unordered_map<std::string, Cached> m_cache;
    std::chrono::steady_clock::time_point m_leaguesUntil{};

    mutable std::mutex m_mutex;
    std::vector<std::string> m_leagues;
    unsigned m_generation = 0;                  // moves with every search and Reset
    SearchState m_state;
    TravelState m_travel;
    unsigned m_version = 1;                     // moves with every change of m_state

    Worker m_worker;                            // last: its jobs use everything above
};

// For URLs: everything but letters, digits and -_.~ as %XX.
std::string UrlEncode(const std::string& text);
// The current softcore league first; empty when the text is not the site's list.
std::vector<std::string> ParseLeagues(const std::string& body);
// The answers of the trade site; false when the text is not the JSON expected.
bool ParseListings(const std::string& body, std::vector<Listing>& listings);
bool ParseOffers(const std::string& body, std::vector<Listing>& listings);
// Changes a refused query so that it can be sent again; false when the site's message names
// nothing that can be left out.
bool RepairQuery(std::string& query, const std::string& message, const std::string& fallback);
// `query` for the listings of one seller, all of them.
std::string SellerQuery(const std::string& query, const std::string& account);
// The ticket for the travel in a listing fetched with a login; a problem when there is none.
TravelState::Problem ReadTicket(const std::string& body, const std::string& id, std::string& ticket);
// What the site answered to the travel.
TravelState ReadTravel(const HttpResponse& answer, bool anyway);
