// The look of the price window: colours, cards and the clickable lines of the item card. Everything
// is drawn with shapes and the host's own font, but for the pictures of items (Images.h).
#pragma once

#include "../../../POEFixer/imgui/imgui.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Widgets {

constexpr ImU32 kText = IM_COL32(222, 214, 196, 255);
constexpr ImU32 kDim = IM_COL32(140, 133, 118, 255);
constexpr ImU32 kFaint = IM_COL32(92, 87, 77, 255);
constexpr ImU32 kGold = IM_COL32(170, 137, 82, 255);
constexpr ImU32 kMod = IM_COL32(141, 143, 238, 255);
constexpr ImU32 kRune = IM_COL32(150, 190, 210, 255);
constexpr ImU32 kPrefix = IM_COL32(222, 98, 90, 255);
constexpr ImU32 kSuffix = IM_COL32(104, 156, 226, 255);
constexpr ImU32 kRoll = IM_COL32(190, 120, 214, 255);
constexpr ImU32 kTotal = IM_COL32(222, 196, 128, 255);
constexpr ImU32 kGood = IM_COL32(128, 190, 110, 255);
constexpr ImU32 kBad = IM_COL32(214, 72, 62, 255);
constexpr ImU32 kWarn = IM_COL32(240, 150, 90, 255);
constexpr ImU32 kSelected = IM_COL32(74, 72, 80, 190);

inline ImU32 Fade(ImU32 color, float alpha) {
    const auto a = static_cast<ImU32>(static_cast<float>(color >> IM_COL32_A_SHIFT) * alpha);
    return (color & ~IM_COL32_A_MASK) | (a << IM_COL32_A_SHIFT);
}

// The window's colours while it exists.
class Theme {
public:
    explicit Theme(float opacity) {
        const auto color = [&](ImGuiCol index, ImU32 value) { ImGui::PushStyleColor(index, value); ++m_colors; };
        const auto alpha = static_cast<int>(opacity * 255.0f);
        color(ImGuiCol_WindowBg, IM_COL32(14, 13, 12, alpha));
        color(ImGuiCol_ChildBg, IM_COL32(22, 21, 19, alpha));
        color(ImGuiCol_PopupBg, IM_COL32(20, 19, 17, 250));
        color(ImGuiCol_Border, IM_COL32(66, 58, 43, 255));
        color(ImGuiCol_Text, kText);
        color(ImGuiCol_TextDisabled, kDim);
        color(ImGuiCol_FrameBg, IM_COL32(31, 29, 26, 255));
        color(ImGuiCol_FrameBgHovered, IM_COL32(46, 42, 36, 255));
        color(ImGuiCol_FrameBgActive, IM_COL32(58, 52, 43, 255));
        color(ImGuiCol_Button, IM_COL32(36, 33, 29, 255));
        color(ImGuiCol_ButtonHovered, IM_COL32(58, 51, 40, 255));
        color(ImGuiCol_ButtonActive, IM_COL32(76, 66, 48, 255));
        color(ImGuiCol_Header, IM_COL32(58, 51, 40, 255));
        color(ImGuiCol_HeaderHovered, IM_COL32(70, 61, 46, 255));
        color(ImGuiCol_HeaderActive, IM_COL32(82, 71, 52, 255));
        color(ImGuiCol_TableHeaderBg, IM_COL32(44, 43, 37, 255));
        color(ImGuiCol_TableRowBg, IM_COL32(18, 17, 16, 255));
        color(ImGuiCol_TableRowBgAlt, IM_COL32(24, 23, 21, 255));
        const auto var = [&](ImGuiStyleVar index, auto value) { ImGui::PushStyleVar(index, value); ++m_vars; };
        var(ImGuiStyleVar_WindowPadding, ImVec2(9.0f, 8.0f));
        var(ImGuiStyleVar_WindowRounding, 4.0f);
        var(ImGuiStyleVar_WindowBorderSize, 1.0f);
        var(ImGuiStyleVar_ChildRounding, 3.0f);
        var(ImGuiStyleVar_FrameRounding, 3.0f);
        var(ImGuiStyleVar_FrameBorderSize, 1.0f);
        var(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 4.0f));
        var(ImGuiStyleVar_ItemSpacing, ImVec2(6.0f, 5.0f));
    }
    ~Theme() { ImGui::PopStyleVar(m_vars); ImGui::PopStyleColor(m_colors); }
    Theme(const Theme&) = delete;
    Theme& operator=(const Theme&) = delete;
private:
    int m_colors = 0, m_vars = 0;
};

inline ImVec2 Measure(std::string_view text, float scale = 1.0f) {
    return ImGui::GetFont()->CalcTextSizeA(ImGui::GetFontSize() * scale, FLT_MAX, 0.0f, text.data(), text.data() + text.size());
}

inline void Draw(ImVec2 pos, ImU32 color, std::string_view text, float scale = 1.0f) {
    ImGui::GetWindowDrawList()->AddText(ImGui::GetFont(), ImGui::GetFontSize() * scale, ImVec2(std::floor(pos.x), std::floor(pos.y)),
                                        color, text.data(), text.data() + text.size());
}

// The lines of a text broken at `width`, each with its own width.
inline std::vector<std::pair<std::string_view, float>> Wrap(std::string_view text, float width, float scale = 1.0f) {
    std::vector<std::pair<std::string_view, float>> lines;
    const char* at = text.data();
    const char* const end = at + text.size();
    while (at < end) {
        const char* next = ImGui::GetFont()->CalcWordWrapPosition(ImGui::GetFontSize() * scale, at, end, width);
        if (next == at) ++next;
        const std::string_view line(at, static_cast<size_t>(next - at));
        lines.emplace_back(line, Measure(line, scale).x);
        for (at = next; at < end && *at == ' ';) ++at;
    }
    return lines;
}

// Text in the middle of the space left, at another size if wanted; long ones take several lines.
inline void Centered(std::string_view text, ImU32 color, float scale = 1.0f) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, height = ImGui::GetFontSize() * scale;
    const auto lines = Wrap(text, width, scale);
    for (size_t i = 0; i < lines.size(); ++i)
        Draw(ImVec2(pos.x + (width - lines[i].second) * 0.5f, pos.y + height * static_cast<float>(i)), color, lines[i].first, scale);
    ImGui::Dummy(ImVec2(width, height * static_cast<float>((std::max)(size_t{ 1 }, lines.size()))));
}

// A thin line that fades out to both sides.
inline void Rule() {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const float width = ImGui::GetContentRegionAvail().x, half = width * 0.5f, y = std::floor(pos.y + 3.0f);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImU32 on = Fade(kGold, 0.75f), off = Fade(kGold, 0.0f);
    draw->AddRectFilledMultiColor(ImVec2(pos.x + width * 0.12f, y), ImVec2(pos.x + half, y + 1.0f), off, on, on, off);
    draw->AddRectFilledMultiColor(ImVec2(pos.x + half, y), ImVec2(pos.x + width * 0.88f, y + 1.0f), on, off, off, on);
    ImGui::Dummy(ImVec2(width, 7.0f));
}

inline void Diamond(ImVec2 center, float radius, ImU32 color, bool filled) {
    const ImVec2 points[] = { { center.x, center.y - radius }, { center.x + radius, center.y },
                              { center.x, center.y + radius }, { center.x - radius, center.y } };
    if (filled) ImGui::GetWindowDrawList()->AddConvexPolyFilled(points, 4, color);
    else ImGui::GetWindowDrawList()->AddPolyline(points, 4, color, ImDrawFlags_Closed, 1.2f);
}

struct Span { std::string text; ImU32 color; };

// Text centred on `centerX`, broken into lines of at most `width`; a click on it answers true.
// A selected line has a lighter ground. Several spans stay on one line ("Item Level: " "79").
inline bool Line(const char* id, const std::vector<Span>& spans, float centerX, float width, bool selected, bool clickable) {
    const float height = ImGui::GetFontSize();
    std::vector<std::pair<std::string_view, float>> lines;   // text and width; of the only span
    float widest = 0.0f;
    if (spans.size() == 1) {
        lines = Wrap(spans[0].text, width);
        for (const auto& line : lines) widest = (std::max)(widest, line.second);
    } else {
        for (const Span& s : spans) widest += Measure(s.text).x;
    }

    const float top = ImGui::GetCursorScreenPos().y;
    const float full = height * static_cast<float>((std::max)(size_t{ 1 }, lines.size()));
    ImGui::SetCursorScreenPos(ImVec2(centerX - widest * 0.5f - 4.0f, top));
    ImGui::BeginDisabled(!clickable);
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(widest + 8.0f, full));
    ImGui::EndDisabled();
    const bool hovered = clickable && ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const auto ground = [&](float w, float y) {
        const ImVec2 low(centerX - w * 0.5f - 4.0f, y), high(centerX + w * 0.5f + 4.0f, y + height + 1.0f);
        if (selected) draw->AddRectFilled(low, high, kSelected);
        if (hovered) draw->AddRect(low, high, Fade(kGold, 0.7f));
    };
    const float alpha = selected || !clickable ? 1.0f : 0.7f;
    if (spans.size() == 1) {
        for (size_t i = 0; i < lines.size(); ++i) {
            const float y = top + height * static_cast<float>(i);
            ground(lines[i].second, y);
            Draw(ImVec2(centerX - lines[i].second * 0.5f, y), Fade(spans[0].color, alpha), lines[i].first);
        }
    } else {
        ground(widest, top);
        float x = centerX - widest * 0.5f;
        for (const Span& s : spans) {
            Draw(ImVec2(x, top), Fade(s.color, alpha), s.text);
            x += Measure(s.text).x;
        }
    }
    return clicked;
}

// The item's name (and base) on a framed plate in the colour of its rarity.
inline bool Plate(const std::string& name, const std::string& base, ImU32 color, bool selected, bool clickable) {
    const float em = ImGui::GetFontSize(), width = ImGui::GetContentRegionAvail().x, scale = 1.12f;
    const float line = em * scale;
    const float height = line * (base.empty() ? 1.0f : 2.0f) + em * 0.8f;
    const ImVec2 low = ImGui::GetCursorScreenPos(), high(low.x + width, low.y + height);
    ImGui::BeginDisabled(!clickable);
    const bool clicked = ImGui::InvisibleButton("##plate", ImVec2(width, height));
    ImGui::EndDisabled();
    const bool hovered = clickable && ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float middle = low.x + width * 0.5f;
    const ImU32 edge = Fade(color, 0.05f), centre = Fade(color, 0.24f);
    draw->AddRectFilledMultiColor(low, ImVec2(middle, high.y), edge, centre, centre, edge);
    draw->AddRectFilledMultiColor(ImVec2(middle, low.y), high, centre, edge, edge, centre);
    draw->AddRect(low, high, Fade(color, hovered ? 0.95f : 0.6f));
    draw->AddRect(ImVec2(low.x + 3.0f, low.y + 3.0f), ImVec2(high.x - 3.0f, high.y - 3.0f), Fade(color, 0.28f));
    for (const float x : { low.x + em * 0.95f, high.x - em * 0.95f }) {
        Diamond(ImVec2(x, low.y + height * 0.5f), em * 0.36f, Fade(color, 0.8f), false);
        Diamond(ImVec2(x, low.y + height * 0.5f), em * 0.15f, Fade(color, 0.8f), true);
    }
    float y = low.y + em * 0.4f;
    for (const std::string* text : { &name, &base }) {
        if (text->empty()) continue;
        const float w = Measure(*text, scale).x;
        if (text == &base && selected)
            draw->AddRectFilled(ImVec2(middle - w * 0.5f - 5.0f, y), ImVec2(middle + w * 0.5f + 5.0f, y + line + 1.0f), kSelected);
        Draw(ImVec2(middle - w * 0.5f, y), text == &base && !selected ? Fade(color, 0.6f) : color, *text, scale);
        y += line;
    }
    return clicked;
}

inline float RadioWidth(const char* label) { return ImGui::GetFontSize() * 1.25f + Measure(label).x; }

inline bool Radio(const char* id, const char* label, bool on) {
    const float em = ImGui::GetFontSize();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton(id, ImVec2(RadioWidth(label), em * 1.15f));
    const bool hovered = ImGui::IsItemHovered();
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    const ImVec2 center(pos.x + em * 0.5f, pos.y + em * 0.57f);
    Diamond(center, em * 0.42f, on || hovered ? kGold : kDim, false);
    if (on) Diamond(center, em * 0.2f, kText, true);
    Draw(ImVec2(pos.x + em * 1.25f, pos.y), on ? kText : hovered ? kText : kDim, label);
    return clicked;
}

inline bool CloseButton() {
    const float size = ImGui::GetFontSize();
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    const bool clicked = ImGui::InvisibleButton("##close", ImVec2(size, size));
    const ImU32 color = ImGui::IsItemHovered() ? kText : kDim;
    const float a = size * 0.25f, b = size * 0.75f;
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x + a, pos.y + a), ImVec2(pos.x + b, pos.y + b), color, 1.5f);
    ImGui::GetWindowDrawList()->AddLine(ImVec2(pos.x + b, pos.y + a), ImVec2(pos.x + a, pos.y + b), color, 1.5f);
    return clicked;
}

// The course of a price, over the full width given.
inline void Sparkline(const std::vector<float>& points, float width, float height, ImU32 color) {
    const ImVec2 pos = ImGui::GetCursorScreenPos();
    ImGui::Dummy(ImVec2(width, height));
    if (points.size() < 2) return;
    const auto [low, high] = std::minmax_element(points.begin(), points.end());
    const float range = (std::max)(1.0f, *high - *low);
    std::vector<ImVec2> line;
    for (size_t i = 0; i < points.size(); ++i)
        line.emplace_back(pos.x + width * static_cast<float>(i) / static_cast<float>(points.size() - 1),
                          pos.y + 2.0f + (height - 4.0f) * (1.0f - (points[i] - *low) / range));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddPolyline(line.data(), static_cast<int>(line.size()), color, 0, 1.6f);
    draw->AddCircleFilled(line.back(), 2.6f, color);
}

inline void BeginCard(const char* id) {
    ImGui::BeginChild(id, ImVec2(0.0f, 0.0f), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}
inline void EndCard() { ImGui::EndChild(); }

}  // namespace Widgets
