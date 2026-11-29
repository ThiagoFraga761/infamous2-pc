/* Small widgets shared by the port's screens (ui.cpp, modfmt_ui.cpp): an
 * animated switch, chips, and cards. Header-only, all sizes in font heights so
 * they follow the display. Drawn with ImGui's own draw list. */
#ifndef PORT_UI_KIT_H
#define PORT_UI_KIT_H

#include <imgui.h>

#include <cmath>
#include <cstdio>

namespace uik {

const ImU32 k_accent = IM_COL32(70, 200, 255, 255);
const ImU32 k_red = IM_COL32(240, 78, 64, 255);
const ImU32 k_ok = IM_COL32(86, 210, 146, 255);
const ImU32 k_warn = IM_COL32(244, 184, 64, 255);
const ImU32 k_dim = IM_COL32(150, 160, 176, 230);

/* The screens' big face (ui.cpp hands it over each frame); null = the normal font. */
inline ImFont*& title_font() { static ImFont* f = nullptr; return f; }

/* Text in the big face at `scale` x the normal size, as a line of its own. */
inline void title_text(const char* text, float scale, ImU32 col)
{
    ImFont* f = title_font();
    const float fs = ImGui::GetFontSize();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (!f) { ImGui::TextColored(ImGui::ColorConvertU32ToFloat4(col), "%s", text); return; }
    const ImVec2 ts = f->CalcTextSizeA(fs * scale, 1e9f, 0, text);
    ImGui::GetWindowDrawList()->AddText(f, fs * scale, p, col, text);
    ImGui::Dummy(ts);
}

inline ImU32 alpha(ImU32 c, float a)
{
    float v = ((c >> IM_COL32_A_SHIFT) & 0xFF) * a;
    return (c & ~IM_COL32_A_MASK) | ((ImU32)(v < 0 ? 0 : v > 255 ? 255 : v) << IM_COL32_A_SHIFT);
}
inline ImU32 mix(ImU32 a, ImU32 b, float t)
{
    auto ch = [&](int s) { return (ImU32)(((a >> s) & 0xFF) * (1 - t) + ((b >> s) & 0xFF) * t); };
    return IM_COL32(ch(IM_COL32_R_SHIFT), ch(IM_COL32_G_SHIFT), ch(IM_COL32_B_SHIFT), ch(IM_COL32_A_SHIFT));
}

/* A switch. Returns true on the frame it flips; *v is already updated. */
inline bool toggle(const char* id, bool* v, bool enabled = true)
{
    const float fs = ImGui::GetFontSize();
    const float w = fs * 2.5f, h = fs * 1.35f;
    ImGui::PushID(id);
    ImGui::BeginDisabled(!enabled);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const bool pressed = ImGui::InvisibleButton("##sw", ImVec2(w, h));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    float* k = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), *v ? 1.0f : 0.0f);
    const float dt = ImGui::GetIO().DeltaTime;
    *k += ((*v ? 1.0f : 0.0f) - *k) * (dt * 16.0f > 1.0f ? 1.0f : dt * 16.0f);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float a = enabled ? 1.0f : 0.4f;
    d->AddRectFilled(p, ImVec2(p.x + w, p.y + h), alpha(mix(IM_COL32(70, 78, 96, 255), k_accent, *k), a), h * 0.5f);
    if (hot && enabled) d->AddRect(ImVec2(p.x - 2, p.y - 2), ImVec2(p.x + w + 2, p.y + h + 2), alpha(k_accent, 0.7f), h * 0.5f + 2, 0, fs * 0.08f);
    const float r = h * 0.5f - fs * 0.15f;
    d->AddCircleFilled(ImVec2(p.x + h * 0.5f + (w - h) * *k, p.y + h * 0.5f), r, alpha(IM_COL32(250, 252, 255, 255), a));
    ImGui::EndDisabled();
    ImGui::PopID();
    if (pressed && enabled) *v = !*v;
    return pressed && enabled;
}

/* A small rounded label, drawn where the cursor is (inline: call SameLine first). */
inline void chip(const char* text, ImU32 col)
{
    const float fs = ImGui::GetFontSize();
    const ImVec2 ts = ImGui::CalcTextSize(text);
    const float px = fs * 0.55f, py = fs * 0.14f;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    d->AddRectFilled(p, ImVec2(p.x + ts.x + px * 2, p.y + ts.y + py * 2), alpha(col, 0.18f), fs);
    d->AddText(ImVec2(p.x + px, p.y + py), col, text);
    ImGui::Dummy(ImVec2(ts.x + px * 2, ts.y + py * 2));
}

/* A bordered, tinted block that grows with its content. Always pair with card_end(). */
inline bool card_begin(const char* id, bool lit = false)
{
    const float fs = ImGui::GetFontSize();
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, fs * 0.9f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 0.9f, fs * 0.75f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, lit ? alpha(k_accent, 0.07f) : IM_COL32(255, 255, 255, 12));
    ImGui::PushStyleColor(ImGuiCol_Border, lit ? alpha(k_accent, 0.45f) : IM_COL32(255, 255, 255, 26));
    return ImGui::BeginChild(id, ImVec2(0, 0), ImGuiChildFlags_Borders | ImGuiChildFlags_AutoResizeY | ImGuiChildFlags_AlwaysUseWindowPadding,
                             ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
}
inline void card_end()
{
    ImGui::EndChild();
    ImGui::PopStyleColor(2);
    ImGui::PopStyleVar(2);
}

/* Puts the next item's right edge at the content's right edge: call before a switch or button. */
inline void right_align(float item_width)
{
    ImGui::SameLine(ImGui::GetContentRegionMax().x - item_width);
}

}  // namespace uik

#endif
