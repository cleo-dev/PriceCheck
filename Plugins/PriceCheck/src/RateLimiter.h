// Keeps requests under the limits the trade site states in its X-Rate-Limit-* headers. The site counts
// by address, and other programs on it (the host itself, a browser) need their share: of a limit over
// hours half is the plugin's budget, and of the short ones it takes most while the budget is fresh
// and less and less as it runs out.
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
    explicit RateLimiter(std::vector<Rule> rules) : m_rules(std::move(rules)) {}

    // Zero when a request may be sent now.
    std::chrono::seconds Wait(Clock::time_point now) const {
        Clock::time_point ready = (std::max)(now, m_blockedUntil);
        const auto within = [&](const Rule& rule) {
            return std::find_if(m_sent.begin(), m_sent.end(), [&](auto t) { return t + std::chrono::seconds(rule.seconds) > now; });
        };
        double spent = 0.0;   // of the budget
        for (const Rule& rule : m_rules)
            if (rule.seconds >= kLong) spent = (std::max)(spent, static_cast<double>(m_sent.end() - within(rule)) / (std::max)(1, rule.max / 2));
        // 80% of a short limit until half of the budget is gone, then down to 30%.
        const double share = 0.8 - (std::clamp(spent, 0.5, 1.0) - 0.5);
        for (const Rule& rule : m_rules) {
            const auto window = std::chrono::seconds(rule.seconds);
            const int most = rule.seconds >= kLong ? rule.max / 2 : static_cast<int>(rule.max * share + 1e-6);
            const size_t allowed = static_cast<size_t>((std::max)(1, most));
            const auto first = within(rule);
            const size_t used = static_cast<size_t>(m_sent.end() - first);
            if (used >= allowed) ready = (std::max)(ready, *(first + (used - allowed)) + window);
        }
        return std::chrono::ceil<std::chrono::seconds>(ready - now);
    }

    void Sent(Clock::time_point now) {
        m_sent.push_back(now);
        int longest = 0;
        for (const Rule& rule : m_rules) longest = (std::max)(longest, rule.seconds);
        while (!m_sent.empty() && m_sent.front() + std::chrono::seconds(longest) <= now) m_sent.pop_front();
    }

    // The X-Rate-Limit-<rule> ("5:10:60,15:60:300": max:window:penalty) and -State ("1:10:0,...":
    // used:window:penalty left) values of an answer.
    void Update(const std::string& limits, const std::string& state, Clock::time_point now) {
        const std::vector<Triple> parsedLimits = Parse(limits);
        if (parsedLimits.empty()) return;
        m_rules.clear();
        for (const Triple& t : parsedLimits)
            if (t.a > 0 && t.b > 0) m_rules.push_back({ t.a, t.b });
        std::vector<Triple> states = Parse(state);
        std::sort(states.begin(), states.end(), [](const Triple& x, const Triple& y) { return x.b < y.b; });
        std::chrono::seconds shorter{ 0 };
        for (const Triple& t : states) {
            if (t.c > 0) Block(std::chrono::seconds(t.c), now);
            // The site can know requests this program does not (a restart, the browser). They are
            // older than the shorter windows, whose own counts are already settled.
            const auto window = std::chrono::seconds(t.b);
            int known = static_cast<int>(std::count_if(m_sent.begin(), m_sent.end(),
                                                       [&](auto sent) { return sent + window > now; }));
            for (; known < (std::min)(t.a, 1000); ++known) m_sent.push_back(now - shorter);
            std::sort(m_sent.begin(), m_sent.end());
            shorter = window;
        }
    }

    void Block(std::chrono::seconds duration, Clock::time_point now) {
        m_blockedUntil = (std::max)(m_blockedUntil, now + duration);
    }

private:
    static constexpr int kLong = 3600;      // seconds: a limit over this long is a budget
    struct Triple { int a = 0, b = 0, c = 0; };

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

    std::vector<Rule> m_rules;
    std::deque<Clock::time_point> m_sent;   // ascending
    Clock::time_point m_blockedUntil{};
};
