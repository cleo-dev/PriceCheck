// Keeps requests under the limits the trade site states in its X-Rate-Limit-* headers. The site counts
// by address, so other programs on it (the host itself, a browser) are in its count too. There are two
// counts here: the plugin's own requests, whose times are known, and the site's total.
//   A limit over hours: half of it for the plugin. While the total is high one request passes now and
//   then, to read the count again: when the others' requests leave the window nobody here can know.
//   A short limit: 60% of it for the plugin, down to 30% as its half of the long one runs out.
// Not thread-safe: one owner thread.
#pragma once

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

class RateLimiter {
public:
    using Clock = std::chrono::steady_clock;
    struct Rule { int max; int seconds; };

    // `rules` hold until the first answer brings the current ones.
    explicit RateLimiter(const std::vector<Rule>& rules) {
        for (const Rule& rule : rules) m_windows.push_back({ rule.max, std::chrono::seconds(rule.seconds) });
    }

    // Zero when a request may be sent now.
    std::chrono::seconds Wait(Clock::time_point now) const {
        double spent = 0.0;   // of the plugin's half
        for (const Window& w : m_windows)
            if (w.length >= kLong) spent = (std::max)(spent, static_cast<double>(Own(w, now)) / (std::max)(1, w.max / 2));
        const double share = 0.6 - 0.6 * (std::clamp(spent, 0.5, 1.0) - 0.5);
        Clock::time_point ready = (std::max)(now, m_blockedUntil);
        for (const Window& w : m_windows) {
            const bool isLong = w.length >= kLong;
            ready = (std::max)({ ready, OwnBelow(w, isLong ? w.max / 2 : static_cast<int>(w.max * share + 1e-6), now), TotalBelow(w, isLong, now) });
        }
        return std::chrono::ceil<std::chrono::seconds>(ready - now);
    }

    // The site itself refused, and for how long is known: the wait is not the plugin's own choice.
    bool Refused(Clock::time_point now) const { return m_blockedUntil > now; }

    void Sent(Clock::time_point now) {
        m_sent.push_back(now);
        auto longest = std::chrono::seconds(0);
        for (const Window& w : m_windows) longest = (std::max)(longest, w.length);
        while (!m_sent.empty() && m_sent.front() + longest <= now) m_sent.pop_front();
    }

    // The X-Rate-Limit-<rule> ("5:10:60,15:60:300": max:window:penalty) and -State ("1:10:0,...":
    // used:window:penalty left) values of an answer, in the same order.
    void Update(const std::string& limits, const std::string& state, Clock::time_point now) {
        std::vector<Triple> states = Parse(state);
        for (const Triple& s : states)
            if (s.c > 0) Block(std::chrono::seconds(s.c), now);
        std::vector<Window> windows;
        for (const Triple& t : Parse(limits)) {
            if (t.a <= 0 || t.b <= 0) continue;
            Window w{ t.a, std::chrono::seconds(t.b) };
            const auto s = std::find_if(states.begin(), states.end(), [&](const Triple& x) { return x.b == t.b; });
            if (s != states.end()) {
                w.others = (std::max)(0, s->a - Own(w, now));
                w.read = now;
                s->b = 0;   // used: another rule can have the same window
            }
            windows.push_back(w);
        }
        if (windows.empty()) return;
        // What is in a window and not in a shorter one is older than the shorter one.
        for (Window& w : windows) {
            w.othersUntil = now + w.length;
            for (const Window& shorter : windows)
                if (shorter.length < w.length && shorter.others == 0 && shorter.read == now) w.othersUntil = (std::min)(w.othersUntil, now + w.length - shorter.length);
        }
        m_windows = std::move(windows);
    }

    void Block(std::chrono::seconds duration, Clock::time_point now) { m_blockedUntil = (std::max)(m_blockedUntil, now + duration); }

    // What the site keeps counting after a restart of the program.
    const std::deque<Clock::time_point>& History() const { return m_sent; }
    Clock::time_point BlockedUntil() const { return m_blockedUntil; }
    void Restore(std::vector<Clock::time_point> sent, Clock::time_point blockedUntil) {
        m_sent.insert(m_sent.end(), sent.begin(), sent.end());
        std::sort(m_sent.begin(), m_sent.end());
        m_blockedUntil = (std::max)(m_blockedUntil, blockedUntil);
    }

private:
    static constexpr auto kLong = std::chrono::hours(1);
    struct Triple { int a = 0, b = 0, c = 0; };
    struct Window {
        int max = 0;
        std::chrono::seconds length{};
        int others = 0;                    // in the site's count at `read` and not sent from here
        Clock::time_point read{};
        Clock::time_point othersUntil{};   // by then they left the window
    };

    static std::vector<Triple> Parse(const std::string& text) {
        std::vector<Triple> out;
        for (size_t at = 0; at < text.size();) {
            const size_t comma = (std::min)(text.find(',', at), text.size());
            Triple t;
            if (std::sscanf(text.substr(at, comma - at).c_str(), "%d:%d:%d", &t.a, &t.b, &t.c) == 3) out.push_back(t);
            at = comma + 1;
        }
        return out;
    }

    int Own(const Window& w, Clock::time_point now) const {
        return static_cast<int>(m_sent.end() - std::find_if(m_sent.begin(), m_sent.end(), [&](auto t) { return t + w.length > now; }));
    }

    // When fewer than `allowed` of the plugin's own are in the window; at least one is always allowed.
    Clock::time_point OwnBelow(const Window& w, int allowed, Clock::time_point now) const {
        allowed = (std::max)(1, allowed);
        const int own = Own(w, now);
        return own < allowed ? now : m_sent[m_sent.size() - static_cast<size_t>(allowed)] + w.length;
    }

    // When the site's total is below 85% of the limit, or it is time to look again.
    Clock::time_point TotalBelow(const Window& w, bool isLong, Clock::time_point now) const {
        const int most = (std::max)(1, static_cast<int>(w.max * 0.85));
        const int others = w.othersUntil > now ? w.others : 0, total = Own(w, now) + others;
        if (total < most) return now;
        Clock::time_point again = w.othersUntil;
        if (isLong) {
            // Going over blocks every program on the address, so the closer to it the longer the pause.
            const auto pause = std::chrono::minutes(total >= w.max ? 60 : total >= w.max * 95 / 100 ? 30 : 12);
            again = (std::max)(w.read, m_sent.empty() ? w.read : m_sent.back()) + pause;
        } else if (others > 0) {
            again = (std::max)(again, OwnBelow(w, most, now));
        }
        if (others < most) {   // the plugin's own can be enough
            const Clock::time_point own = OwnBelow(w, most - others, now);
            again = others > 0 || isLong ? (std::min)(again, own) : own;
        }
        return (std::max)(now, again);
    }

    std::vector<Window> m_windows;
    std::deque<Clock::time_point> m_sent;   // ascending
    Clock::time_point m_blockedUntil{};
};
