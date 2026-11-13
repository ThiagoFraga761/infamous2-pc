/* coop_netui.cpp - see coop_netui.h. Built where Dear ImGui is: the game with the toolkit's UI,
 * or infamous_join. */
#if defined(PS3RECOMP_UI) || defined(COOP_JOIN_STANDALONE)
#include "coop_netui.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

#include "coop_auth.h"
#include "coop_session.h"
#include "settings.h"
#ifdef COOP_HAVE_VIDEO
#include "coop_video.h"
#endif
#ifdef COOP_HAVE_AUDIO
#include "coop_audio.h"
#endif

namespace netui {

void style()
{
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 10.0f; s.FrameRounding = 6.0f; s.TabRounding = 6.0f;
    s.GrabRounding = 6.0f; s.PopupRounding = 6.0f;
    s.WindowPadding = ImVec2(22, 18); s.FramePadding = ImVec2(12, 7);
    s.ItemSpacing = ImVec2(12, 12); s.WindowBorderSize = 0.0f;
    ImVec4* c = s.Colors;
    const ImVec4 accent(0.27f, 0.78f, 1.00f, 1.00f);                 /* #46c8ff */
    c[ImGuiCol_WindowBg]        = ImVec4(0.04f, 0.06f, 0.10f, 0.94f);
    c[ImGuiCol_PopupBg]         = ImVec4(0.06f, 0.08f, 0.13f, 0.98f);
    c[ImGuiCol_FrameBg]         = ImVec4(0.11f, 0.14f, 0.20f, 1.00f);
    c[ImGuiCol_FrameBgHovered]  = ImVec4(0.15f, 0.20f, 0.29f, 1.00f);
    c[ImGuiCol_FrameBgActive]   = ImVec4(0.17f, 0.24f, 0.35f, 1.00f);
    c[ImGuiCol_Tab]             = ImVec4(0.10f, 0.13f, 0.19f, 1.00f);
    c[ImGuiCol_TabHovered]      = ImVec4(0.18f, 0.40f, 0.55f, 1.00f);
    c[ImGuiCol_TabSelected]     = ImVec4(0.13f, 0.42f, 0.60f, 1.00f);
    c[ImGuiCol_Button]          = ImVec4(0.13f, 0.18f, 0.27f, 1.00f);
    c[ImGuiCol_ButtonHovered]   = ImVec4(0.18f, 0.40f, 0.55f, 1.00f);
    c[ImGuiCol_ButtonActive]    = ImVec4(0.20f, 0.52f, 0.72f, 1.00f);
    c[ImGuiCol_Header]          = ImVec4(0.13f, 0.18f, 0.27f, 1.00f);
    c[ImGuiCol_HeaderHovered]   = ImVec4(0.18f, 0.40f, 0.55f, 1.00f);
    c[ImGuiCol_HeaderActive]    = ImVec4(0.20f, 0.52f, 0.72f, 1.00f);
    c[ImGuiCol_CheckMark]       = accent;
    c[ImGuiCol_SliderGrab]      = accent;
    c[ImGuiCol_NavHighlight]    = accent;
    c[ImGuiCol_Separator]       = ImVec4(0.20f, 0.25f, 0.33f, 1.00f);
    c[ImGuiCol_Text]            = ImVec4(0.90f, 0.93f, 0.97f, 1.00f);
    c[ImGuiCol_TextDisabled]    = ImVec4(0.55f, 0.60f, 0.68f, 1.00f);
}

void hint(const char* t)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("%s", t);
    ImGui::PopStyleColor();
}

void save_settings()
{
    if (port_settings_save(port_settings_get(), port_settings_path()))
        fprintf(stderr, "[ui] could not write %s\n", port_settings_path());
}

int quality(const cr_status& st, ImU32* col)
{
    const double t = ImGui::GetTime();
    switch (st.state) {
    case CR_CONNECTED:
        if (st.loss_pct > 5.0f || st.rtt_ms >= 120) { *col = IM_COL32(255, 80, 70, 255); return 1; }
        if (st.rtt_ms >= 60 || st.rtt_ms < 0)      { *col = IM_COL32(255, 205, 60, 255); return 2; }
        *col = IM_COL32(80, 220, 120, 255); return 3;
    case CR_LOST:
        *col = std::fmod(t, 1.0) < 0.5 ? IM_COL32(255, 80, 70, 255) : IM_COL32(120, 40, 36, 255); return 1;
    case CR_JOINING:
        *col = IM_COL32(150, 190, 230, 255); return 1 + (int)std::fmod(t * 3.0, 3.0);
    case CR_HOSTING:
        *col = IM_COL32(150, 160, 175, 255); return 3;
    default:
        *col = IM_COL32(110, 116, 128, 255); return 0;
    }
}

const char* short_text(const cr_status& st, char* b, size_t n)
{
    switch (st.state) {
    case CR_CONNECTED: {
        char ping[16];
        if (st.rtt_ms >= 0) snprintf(ping, sizeof ping, "%d ms", st.rtt_ms); else snprintf(ping, sizeof ping, "-- ms");
        /* the picture's rate: what the encoder aims at now (it adapts), else what was measured */
        const unsigned kb = st.video_target_kbps ? st.video_target_kbps : st.video_kbps;
        if (kb) snprintf(b, n, "%s  %.1f Mb/s", ping, kb / 1000.0);
        else snprintf(b, n, "%s", ping);
        break; }
    case CR_LOST:      snprintf(b, n, "sem sinal"); break;
    case CR_JOINING:   snprintf(b, n, "conectando"); break;
    case CR_HOSTING:   snprintf(b, n, "aguardando"); break;
    default:           snprintf(b, n, "offline"); break;
    }
    return b;
}

bool icon(ImVec2 p, bool clickable)
{
    cr_status st; cr_get_status(&st);
    const float fs = ImGui::GetFontSize();
    const float sz = fs * 1.25f;
    char txt[48]; short_text(st, txt, sizeof txt);
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    const ImVec2 a(p.x, p.y), b(p.x + sz + fs * 0.5f + ts.x + fs * 0.7f, p.y + sz + fs * 0.4f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const bool hot = clickable && ImGui::IsMouseHoveringRect(a, b, false);
    dl->AddRectFilled(a, b, hot ? IM_COL32(30, 60, 90, 200) : IM_COL32(0, 0, 0, 150), fs * 0.35f);
    ImU32 col; const int lit = quality(st, &col);
    const ImU32 dim = IM_COL32(90, 96, 108, 160);
    const ImVec2 c(a.x + fs * 0.35f + sz * 0.5f, a.y + fs * 0.2f + sz * 0.92f);   /* the arcs' centre */
    const float th = sz * 0.11f;
    for (int i = 0; i < 3; i++) {
        const float r = sz * (0.32f + 0.30f * (float)i);
        dl->PathArcTo(c, r, -3.14159265f * 0.75f, -3.14159265f * 0.25f, 12);
        dl->PathStroke(i < lit ? col : dim, 0, th);
    }
    dl->AddCircleFilled(c, th * 1.1f, lit ? col : dim);
    if (st.state == CR_OFF) dl->AddLine(ImVec2(c.x - sz * 0.45f, c.y - sz * 0.85f), ImVec2(c.x + sz * 0.45f, c.y), IM_COL32(200, 90, 80, 220), th * 0.8f);
    dl->AddText(ImVec2(a.x + fs * 0.35f + sz + fs * 0.35f, a.y + (b.y - a.y - ts.y) * 0.5f),
                st.state == CR_CONNECTED ? col : IM_COL32(200, 205, 214, 230), txt);
    return hot && ImGui::IsMouseClicked(ImGuiMouseButton_Left);
}

const char* state_text(const cr_status& st, char* b, size_t n, int host_port)
{
    switch (st.state) {
    case CR_CONNECTED: snprintf(b, n, st.is_host ? "Jogando com %s" : "No mundo de %s", st.peer); break;
    case CR_LOST:
        if (st.is_host) snprintf(b, n, "O amigo (%s) caiu: o P2 fica parado esperando ele voltar", st.peer);
        else snprintf(b, n, "Sem sinal de %s há %d s: reconectando...", st.peer, st.silent_ms > 0 ? st.silent_ms / 1000 : 0);
        break;
    case CR_JOINING:   snprintf(b, n, "Conectando a %s...", st.peer); break;
    case CR_HOSTING:   snprintf(b, n, "Hospedando na porta UDP %d: esperando o amigo", host_port); break;
    default:           snprintf(b, n, "Desligado"); break;
    }
    return b;
}

void stats_lines(const cr_status& st)
{
    if (st.state != CR_CONNECTED) return;
    std::string ping = st.rtt_ms >= 0 ? std::to_string(st.rtt_ms) + " ms" : std::string("--");
    ImGui::Text("Ping %s   Perda %.1f%%   Papel: %s", ping.c_str(), st.loss_pct, st.is_host ? "host" : "convidado");
    /* the adaptive rate: where it is, where it may climb back to */
    if (st.video_target_kbps && st.video_max_kbps)
        ImGui::Text("Vídeo %.1f Mb/s (taxa adaptativa %.1f de %.1f Mb/s)", st.video_kbps / 1000.0,
                    st.video_target_kbps / 1000.0, st.video_max_kbps / 1000.0);
    else
        ImGui::Text("Vídeo %.1f Mb/s", st.video_kbps / 1000.0);
    const cs_quality* q = cs_quality_preset(cr_quality());
#ifdef COOP_HAVE_VIDEO
    cv_stats vs; memset(&vs, 0, sizeof vs);
    cv_get_stats(&vs);
    if (vs.running) {
        char lat[32] = "";
        if (vs.latency_ms >= 0) snprintf(lat, sizeof lat, ", atraso %d ms", vs.latency_ms);
        ImGui::TextDisabled("Imagem: %s, %dx%d, %.0f fps, %s, perda %.1f%%%s%s", q->name, vs.width, vs.height,
                            vs.fps, vs.codec, vs.loss_pct, lat, vs.queue_ms > 5 ? ", fila na rede" : "");
    } else
#endif
    ImGui::TextDisabled("Imagem do amigo: %s", q->name);
#ifdef COOP_HAVE_AUDIO
    ca_stats as; ca_get_stats(&as);
    if (st.is_host) {
        if (as.running) ImGui::TextDisabled("Som do jogo: enviando, %u kb/s", as.kbps);
        else ImGui::TextDisabled("Som do jogo: %s", as.have_opus ? "parado" : "este build não tem Opus");
    } else if (as.running) {
        char d[32] = "";
        if (as.drift_ms != INT32_MIN) snprintf(d, sizeof d, ", %+d ms da imagem", as.drift_ms);
        ImGui::TextDisabled("Som: %u kb/s, buffer %d ms%s, %u perdidos (%u recuperados)", as.kbps, as.buffer_ms, d,
                            as.lost, as.recovered);
    } else ImGui::TextDisabled("Som: %s", !as.have_opus ? "este build não tem Opus" : st.audio_on ? "abrindo" : "o host não envia");
#endif
}

void audio_controls()
{
#ifdef COOP_HAVE_AUDIO
    port_settings& s = *port_settings_get();
    bool on = !s.coop_mute;
    if (ImGui::Checkbox("Som do jogo", &on)) { s.coop_mute = on ? 0 : 1; ca_client_set_mute(s.coop_mute); save_settings(); }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
    int v = s.coop_volume;
    ImGui::BeginDisabled(!on);
    if (ImGui::SliderInt("Volume", &v, 0, 100, "%d%%")) { s.coop_volume = v; ca_client_set_volume((float)v / 100.0f); }
    if (ImGui::IsItemDeactivatedAfterEdit()) save_settings();
    ImGui::EndDisabled();
#endif
}

void code_display(const char* in, char* out, size_t n)
{
    char norm[CAUTH_CODE_LEN + 1];
    if (!in || cauth_norm_code(in, norm)) { if (n) out[0] = 0; return; }
    snprintf(out, n, "%.4s-%.4s", norm, norm + 4);
}

} // namespace netui

#endif /* PS3RECOMP_UI || COOP_JOIN_STANDALONE */
