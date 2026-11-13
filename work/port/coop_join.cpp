/* coop_join.cpp - JOIN mode, the friend's window in online co-op (docs/coop/REMOTE_SESSION.md).
 *
 * No game here: the host's picture of P2 (coop_video's presenter, an SDL_Renderer), the host's
 * sound (coop_audio), the local controller, keyboard and mouse sent as P2's pad (coop_session),
 * and over the picture the Wi-Fi icon, the state banners ("Conectando...", "Sem sinal") and the
 * panel, drawn with Dear ImGui's SDL_Renderer backend. Both the game's executable (--join) and
 * infamous_join, the JOIN-only client built without any of the game, run this file; it needs
 * nothing of rsx_ui or the port's other screens. */
#if defined(PS3RECOMP_UI) || defined(COOP_JOIN_STANDALONE)

#include "coop_netui.h"
#include "coop_session.h"
#include "settings.h"
#include "ui.h"

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#include <SDL2/SDL.h>

#ifdef COOP_HAVE_VIDEO
#include "coop_video.h"
#endif
#ifdef COOP_HAVE_AUDIO
#include "coop_audio.h"
#endif

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" void port_log_drain(void);   /* main.cpp, or join_main.cpp */

namespace {

struct JoinWin {
    SDL_Window* win = nullptr;       /* own window (no coop_video) */
    SDL_Renderer* ren = nullptr;
    bool imgui = false;
    Uint64 frame_ms = 0;             /* the last fresh video frame */
    bool ever_frame = false;
    bool panel = false;
    bool panel_note = false;         /* "how to open the panel", shown once a session starts */
    Uint64 note_until = 0;
    char addr[128] = "";
    char code[32] = "";
    std::string note;
    Uint64 retry_at = 0;             /* the session ended by itself: try again then */
    bool mouse_grab = false;
} g;

/* ---- the settings this window keeps ------------------------------------------------------ */
void apply_audio()
{
#ifdef COOP_HAVE_AUDIO
    const port_settings& s = *port_settings_get();
    ca_client_set_volume((float)s.coop_volume / 100.0f);
    ca_client_set_mute(s.coop_mute);
#endif
}

void apply_opts()
{
    const port_settings& s = *port_settings_get();
    uint16_t vp = 0;
    if (const char* v = getenv("PS3RECOMP_COOP_VIDEO_PORT")) { const int x = atoi(v); if (x >= 1024 && x <= 65535) vp = (uint16_t)x; }
    cr_set_opts(s.coop_quality, 0, 0, vp);
}

/* "addr#CODE" into the two fields */
void split_addr()
{
    if (char* h = strchr(g.addr, '#')) {
        snprintf(g.code, sizeof g.code, "%s", h + 1);
        *h = 0;
    }
}

void connect()
{
    split_addr();
    char h[128]; uint16_t p;
    if (cs_parse_addr(g.addr, h, sizeof h, &p, CR_DEFAULT_PORT) != 0) { g.note = "Endereço inválido: use ip, ip:porta ou [ipv6]:porta."; return; }
    char code[16];
    netui::code_display(g.code, code, sizeof code);
    if (!code[0]) { g.note = "Digite o código que aparece no painel Online do host (8 letras e números)."; g.panel = true; return; }
    port_settings& s = *port_settings_get();
    snprintf(s.coop_peer, sizeof s.coop_peer, "%s", g.addr);
    snprintf(s.coop_peer_code, sizeof s.coop_peer_code, "%s", code);
    snprintf(g.code, sizeof g.code, "%s", code);
    netui::save_settings();
    g.note.clear();
    g.retry_at = 0;
    apply_opts();
    cr_set_code(code);
    cr_join(g.addr);
    g.panel_note = true;
    g.note_until = SDL_GetTicks64() + 8000;
}

/* ---- the panel --------------------------------------------------------------------------- */
void panel_body()
{
    port_settings& s = *port_settings_get();
    cr_status st; cr_get_status(&st);
    char b[256];
    ImU32 col; netui::quality(st, &col);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(st.state == CR_OFF ? IM_COL32(200, 205, 214, 255) : col));
    ImGui::TextWrapped("%s", netui::state_text(st, b, sizeof b, s.coop_port));
    ImGui::PopStyleColor();
    netui::stats_lines(st);
    char err[200]; cr_last_error(err, sizeof err);
    if (err[0] && st.state != CR_CONNECTED) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
        ImGui::TextWrapped("%s", err);
        ImGui::PopStyleColor();
    }
    if (st.state != CR_OFF) { if (ImGui::Button("Desconectar")) { cr_disconnect(); g.retry_at = 0; } }

    ImGui::SeparatorText("Host");
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextItemWidth(fs * 13.0f);
    bool enter = ImGui::InputTextWithHint("##addr", "100.x.y.z ou [ipv6]:porta", g.addr, sizeof g.addr,
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fs * 7.0f);
    enter |= ImGui::InputTextWithHint("##code", "código", g.code, sizeof g.code,
                                      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("O código de 8 caracteres do painel Online do host. Só ele deixa entrar.");
    ImGui::SameLine();
    if (ImGui::Button("Conectar") || enter) connect();

    int q = s.coop_quality;
    const char* qn[CS_QUALITY_N];
    for (int i = 0; i < CS_QUALITY_N; i++) qn[i] = cs_quality_preset(i)->name;
    ImGui::SetNextItemWidth(fs * 13.0f);
    if (ImGui::Combo("Qualidade do vídeo", &q, qn, CS_QUALITY_N)) { s.coop_quality = q; netui::save_settings(); cr_set_quality(q); }
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("O host escolhe o máximo; você pode pedir menos. A taxa ainda se adapta à rede.");

    ImGui::SeparatorText("Som e controles");
    netui::audio_controls();
    bool m = s.coop_mouse;
    if (ImGui::Checkbox("Mouse mexe a câmera", &m)) { s.coop_mouse = m; netui::save_settings(); }
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fs * 8.0f);
    float sens = (float)s.coop_mouse_sens / 100.0f;
    ImGui::BeginDisabled(!m);
    if (ImGui::SliderFloat("Sensibilidade", &sens, 0.1f, 5.0f, "%.2f")) s.coop_mouse_sens = (int)(sens * 100.0f + 0.5f);
    if (ImGui::IsItemDeactivatedAfterEdit()) netui::save_settings();
    ImGui::EndDisabled();
    if (!g.note.empty()) netui::hint(g.note.c_str());
    netui::hint("Controle, ou teclado e mouse (WASD, mouse = câmera, botões = R1/L1, Q/R = R2/L2), jogam como o "
                "segundo Cole. O painel: F2 ou Esc, Guide, o touchpad, ou Select+Triângulo segurados. "
                "Fecha com Bolinha/B ou Start. F11 tela cheia.");
}

void panel()
{
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f + fs * 2.2f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(fs * 26.0f, 0), ImVec2(fs * 40.0f, ImGui::GetIO().DisplaySize.y * 0.85f));
    bool open = true;
    if (ImGui::Begin("Online##join", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                             ImGuiWindowFlags_AlwaysAutoResize))
        panel_body();
    ImGui::End();
    if (!open) g.panel = false;
}

/* ---- over the picture: banners, icon, panel ---------------------------------------------- */
void banner(int w, int h, const char* text, bool dim)
{
    const float fs = ImGui::GetFontSize();
    ImDrawList* dl = ImGui::GetBackgroundDrawList();
    if (dim) dl->AddRectFilled(ImVec2(0, 0), ImVec2((float)w, (float)h), IM_COL32(0, 0, 0, 110));
    const float wrap = (float)w * 0.6f;
    const ImVec2 ts = ImGui::CalcTextSize(text, nullptr, false, wrap);
    const ImVec2 p((float)w * 0.5f - ts.x * 0.5f, (float)h * 0.5f - ts.y * 0.5f);
    dl->AddRectFilled(ImVec2(p.x - fs, p.y - fs * 0.7f), ImVec2(p.x + ts.x + fs, p.y + ts.y + fs * 0.7f), IM_COL32(0, 0, 0, 180), fs * 0.5f);
    dl->AddText(nullptr, 0.0f, p, IM_COL32(235, 240, 246, 255), text, nullptr, wrap);
}

void draw(int w, int h)
{
    cr_status st; cr_get_status(&st);
    const Uint64 now = SDL_GetTicks64();
    char b[320];
    const bool stale = g.ever_frame && now - g.frame_ms > 1500;
    if (st.state == CR_OFF) {
        char err[200]; cr_last_error(err, sizeof err);
        if (g.retry_at) {
            const int left = (int)((g.retry_at > now ? g.retry_at - now : 0) / 1000) + 1;
            snprintf(b, sizeof b, "%s\nTentando de novo em %d s...", err[0] ? err : "Sem conexão.", left);
        } else snprintf(b, sizeof b, "%s", err[0] ? err : "Desconectado. F2 abre o painel para conectar.");
        banner(w, h, b, g.ever_frame);
    } else if (st.state == CR_JOINING) {
        snprintf(b, sizeof b, "Conectando a %s...", st.peer);
        banner(w, h, b, g.ever_frame);
    } else if (st.state == CR_LOST) {
        snprintf(b, sizeof b, "Sem sinal\nReconectando a %s (%d s)...", st.peer, st.silent_ms > 0 ? st.silent_ms / 1000 : 0);
        banner(w, h, b, true);
    } else if (!g.ever_frame) {
        snprintf(b, sizeof b, "Conectado a %s. Esperando a imagem do host...", st.peer);
        banner(w, h, b, false);
    } else if (stale) {
        snprintf(b, sizeof b, "Sem sinal de vídeo há %d s", (int)((now - g.frame_ms) / 1000));
        banner(w, h, b, true);
    }
    if (g.panel_note && st.state == CR_CONNECTED && now < g.note_until && !g.panel) {
        const char* t = "Painel: F2/Esc, Guide, touchpad, ou Select+Triângulo segurados";
        const float fs = ImGui::GetFontSize();
        const ImVec2 ts = ImGui::CalcTextSize(t);
        const ImVec2 p((float)w * 0.5f - ts.x * 0.5f, (float)h - ts.y - fs * 1.2f);
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        dl->AddRectFilled(ImVec2(p.x - fs * 0.6f, p.y - fs * 0.35f), ImVec2(p.x + ts.x + fs * 0.6f, p.y + ts.y + fs * 0.35f), IM_COL32(0, 0, 0, 150), fs * 0.4f);
        dl->AddText(p, IM_COL32(220, 226, 235, 230), t);
    }
    if (netui::icon(ImVec2(12.0f, 12.0f), !g.mouse_grab)) g.panel = !g.panel;
    if (g.panel) panel();
}

void fonts()
{
    ImGuiIO& io = ImGui::GetIO();
    static const char* const paths[] = {
        "/usr/share/fonts/rsms-inter-fonts/Inter-Medium.ttf",
        "/usr/share/fonts/truetype/inter/Inter-Medium.ttf",
        "/usr/share/fonts/inter/Inter-Medium.ttf",
        "/usr/share/fonts/TTF/Inter-Medium.ttf",
        "/usr/share/fonts/google-noto/NotoSans-Medium.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Medium.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "C:\\Windows\\Fonts\\segoeui.ttf",
        "/System/Library/Fonts/Supplemental/Arial.ttf",
    };
    ImFontConfig cfg; cfg.OversampleH = 2;
    const char* env = getenv("PS3RECOMP_UI_FONT");
    ImFont* f = nullptr;
    if (env && *env) f = io.Fonts->AddFontFromFileTTF(env, 36.0f, &cfg, io.Fonts->GetGlyphRangesDefault());
    for (const char* p : paths) {
        if (f) break;
        FILE* t = fopen(p, "rb");
        if (!t) continue;
        fclose(t);
        f = io.Fonts->AddFontFromFileTTF(p, 36.0f, &cfg, io.Fonts->GetGlyphRangesDefault());
    }
    if (!f) { ImFontConfig d; d.SizePixels = 36.0f; io.Fonts->AddFontDefault(&d); }
}

void overlay(void* renderer, int w, int h, void*)
{
    SDL_Renderer* r = (SDL_Renderer*)renderer;
    if (!g.imgui) {
#ifdef COOP_HAVE_VIDEO
        SDL_Window* win = g.win ? g.win : (SDL_Window*)cv_present_window();
#else
        SDL_Window* win = g.win;
#endif
        if (!win || !r) return;
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        fonts();
        netui::style();
        if (!ImGui_ImplSDL2_InitForSDLRenderer(win, r) || !ImGui_ImplSDLRenderer2_Init(r)) {
            fprintf(stderr, "[coop join] the overlay could not start: no icon or panel\n");
            ImGui::DestroyContext();
            g.ren = nullptr;
            return;
        }
        g.win = win; g.ren = r; g.imgui = true;
    }
    ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    { ImGuiIO& io = ImGui::GetIO();
      const float sc = io.DisplaySize.y > 0 ? io.DisplaySize.y / 1080.0f * 20.0f / 36.0f : 0.55f;
      io.FontGlobalScale = sc < 0.42f ? 0.42f : sc > 1.6f ? 1.6f : sc; }
    ImGui::NewFrame();
    draw((int)ImGui::GetIO().DisplaySize.x, (int)ImGui::GetIO().DisplaySize.y);
    (void)w; (void)h;
    ImGui::Render();
    ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), r);
}

/* ---- input ------------------------------------------------------------------------------- */
uint8_t axis8(Sint16 v) { return (uint8_t)(((int)v + 32768) >> 8); }
uint8_t trig8(Sint16 v) { return (uint8_t)(v <= 0 ? 0 : v >= 32767 ? 255 : (v * 255 + 16383) / 32767); }

/* the mouse as P2's right stick: its speed over the last moments, through the sensitivity */
struct MouseLook { double vx = 0, vy = 0; int dx = 0, dy = 0; } g_ml;

void mouse_step(double dt, float sens, uint8_t* rx, uint8_t* ry)
{
    /* pixels a second, smoothed over ~25 ms: a flick turns, a still mouse stops at once */
    const double k = dt > 0 ? 1.0 - std::exp(-dt / 0.025) : 1.0;
    const double ix = dt > 0 ? g_ml.dx / dt : 0, iy = dt > 0 ? g_ml.dy / dt : 0;
    g_ml.vx += (ix - g_ml.vx) * k;
    g_ml.vy += (iy - g_ml.vy) * k;
    g_ml.dx = g_ml.dy = 0;
    /* 1200 px/s at sensitivity 1 is the stick at the edge; a little under it is still a turn */
    double sx = g_ml.vx * sens / 1200.0, sy = g_ml.vy * sens / 1200.0;
    const double mag = std::sqrt(sx * sx + sy * sy);
    if (mag < 0.01) return;
    const double out = 0.18 + 0.82 * (mag > 1.0 ? 1.0 : mag);   /* past the game's dead zone */
    sx = sx / mag * out; sy = sy / mag * out;
    const int x = 128 + (int)std::lround(sx * 127.0), y = 128 + (int)std::lround(sy * 127.0);
    const int ox = *rx - 128, oy = *ry - 128;
    /* the pad's own stick wins when it is further out */
    if ((x - 128) * (x - 128) + (y - 128) * (y - 128) > ox * ox + oy * oy) {
        *rx = (uint8_t)(x < 0 ? 0 : x > 255 ? 255 : x);
        *ry = (uint8_t)(y < 0 ? 0 : y > 255 ? 255 : y);
    }
}

/* the local pad (the first controller) plus the keyboard and mouse, as cellPad reads them */
cs_sample read_pad(SDL_GameController* gc, bool keys, bool mouse, double dt)
{
    cs_sample p = cs_neutral();
    if (gc) {
        static const struct { SDL_GameControllerButton b; uint16_t bit; } k[] = {
            { SDL_CONTROLLER_BUTTON_BACK, 1u << 0 }, { SDL_CONTROLLER_BUTTON_LEFTSTICK, 1u << 1 },
            { SDL_CONTROLLER_BUTTON_RIGHTSTICK, 1u << 2 }, { SDL_CONTROLLER_BUTTON_START, 1u << 3 },
            { SDL_CONTROLLER_BUTTON_DPAD_UP, 1u << 4 }, { SDL_CONTROLLER_BUTTON_DPAD_RIGHT, 1u << 5 },
            { SDL_CONTROLLER_BUTTON_DPAD_DOWN, 1u << 6 }, { SDL_CONTROLLER_BUTTON_DPAD_LEFT, 1u << 7 },
            { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, 1u << 10 }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, 1u << 11 },
            { SDL_CONTROLLER_BUTTON_Y, 1u << 12 }, { SDL_CONTROLLER_BUTTON_B, 1u << 13 },
            { SDL_CONTROLLER_BUTTON_A, 1u << 14 }, { SDL_CONTROLLER_BUTTON_X, 1u << 15 },
        };
        for (const auto& e : k) if (SDL_GameControllerGetButton(gc, e.b)) p.buttons |= e.bit;
        /* analog triggers: the travel (PRESS_L2/R2), and the digital press past ~12% */
        p.l2 = trig8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT));
        p.r2 = trig8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT));
        if (p.l2 > 30) p.buttons |= 1u << 8;
        if (p.r2 > 30) p.buttons |= 1u << 9;
        p.lx = axis8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX));
        p.ly = axis8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY));
        p.rx = axis8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX));
        p.ry = axis8(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY));
        /* Select+Triangle is the panel's combo: neither goes to the host while both are down */
        if ((p.buttons & 0x1001u) == 0x1001u) p.buttons &= (uint16_t)~0x1001u;
    }
    if (keys) {   /* cellPad's default keyboard layout (pad_kbm.h) */
        const Uint8* ks = SDL_GetKeyboardState(nullptr);
        static const struct { SDL_Scancode k; uint16_t bit; } kb[] = {
            { SDL_SCANCODE_SPACE, 1u << 14 }, { SDL_SCANCODE_LSHIFT, 1u << 13 }, { SDL_SCANCODE_BACKSPACE, 1u << 13 },
            { SDL_SCANCODE_F, 1u << 15 }, { SDL_SCANCODE_E, 1u << 12 }, { SDL_SCANCODE_Q, 1u << 9 },
            { SDL_SCANCODE_R, 1u << 8 }, { SDL_SCANCODE_LCTRL, 1u << 1 }, { SDL_SCANCODE_V, 1u << 2 },
            { SDL_SCANCODE_RETURN, 1u << 3 }, { SDL_SCANCODE_P, 1u << 3 }, { SDL_SCANCODE_TAB, 1u << 0 },
            { SDL_SCANCODE_UP, 1u << 4 }, { SDL_SCANCODE_RIGHT, 1u << 5 }, { SDL_SCANCODE_DOWN, 1u << 6 },
            { SDL_SCANCODE_LEFT, 1u << 7 }, { SDL_SCANCODE_1, 1u << 4 }, { SDL_SCANCODE_2, 1u << 5 },
            { SDL_SCANCODE_3, 1u << 6 }, { SDL_SCANCODE_4, 1u << 7 },
        };
        for (const auto& e : kb) if (ks[e.k]) p.buttons |= e.bit;
        if (ks[SDL_SCANCODE_R]) p.l2 = 255;
        if (ks[SDL_SCANCODE_Q]) p.r2 = 255;
        const int kx = (ks[SDL_SCANCODE_D] ? 1 : 0) - (ks[SDL_SCANCODE_A] ? 1 : 0);
        const int ky = (ks[SDL_SCANCODE_S] ? 1 : 0) - (ks[SDL_SCANCODE_W] ? 1 : 0);
        const int cx = (ks[SDL_SCANCODE_L] ? 1 : 0) - (ks[SDL_SCANCODE_J] ? 1 : 0);
        const int cy = (ks[SDL_SCANCODE_K] ? 1 : 0) - (ks[SDL_SCANCODE_I] ? 1 : 0);
        if (kx || ky) { p.lx = (uint8_t)(128 + kx * 127); p.ly = (uint8_t)(128 + ky * 127); }
        if (cx || cy) { p.rx = (uint8_t)(128 + cx * 127); p.ry = (uint8_t)(128 + cy * 127); }
    }
    if (mouse) {
        const Uint32 mb = SDL_GetMouseState(nullptr, nullptr);
        if (mb & SDL_BUTTON(SDL_BUTTON_LEFT)) p.buttons |= 1u << 11;    /* R1: shoot */
        if (mb & SDL_BUTTON(SDL_BUTTON_RIGHT)) p.buttons |= 1u << 10;   /* L1: aim */
        if (mb & SDL_BUTTON(SDL_BUTTON_MIDDLE)) p.buttons |= 1u << 2;   /* R3 */
        const port_settings& s = *port_settings_get();
        if (s.coop_mouse) mouse_step(dt, (float)s.coop_mouse_sens / 100.0f, &p.rx, &p.ry);
    } else {
        g_ml = MouseLook();
    }
    return p;
}

SDL_GameController* open_pad()
{
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i))
            if (SDL_GameController* gc = SDL_GameControllerOpen(i)) {
                fprintf(stderr, "[coop join] controller: %s\n", SDL_GameControllerName(gc) ? SDL_GameControllerName(gc) : "?");
                return gc;
            }
    return nullptr;
}

/* a session that ended by itself: the host left or never answered -- try again in 5 s (not
 * after a refusal: a wrong code or another build stays on screen) */
void auto_retry(Uint64 now)
{
    cr_status st; cr_get_status(&st);
    if (st.state != CR_OFF) { g.retry_at = 0; return; }
    const int why = cr_last_end();
    if (why != CR_END_HOST_LEFT && why != CR_END_NO_ANSWER) { g.retry_at = 0; return; }
    if (!g.retry_at) { g.retry_at = now + 5000; return; }
    if (now >= g.retry_at) {
        fprintf(stderr, "[coop join] trying %s again\n", g.addr);
        g.retry_at = 0;
        apply_opts();
        cr_join(g.addr);
    }
}

} // namespace

/* JOIN mode (ui.h). */
int port_coop_join_main(int argc, char** argv, const char* addr)
{
    port_settings* ps = port_settings_get();
    port_settings_load(ps, port_settings_path());
    snprintf(g.addr, sizeof g.addr, "%s", addr && *addr ? addr : ps->coop_peer);
    /* the code: --code X, PS3RECOMP_COOP_CODE, "addr#CODE", or the one saved for this host */
    const char* code = getenv("PS3RECOMP_COOP_CODE");
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--code") && i + 1 < argc) code = argv[i + 1];
        else if (!strncmp(argv[i], "--code=", 7)) code = argv[i] + 7;
    }
    split_addr();
    if (code && *code) snprintf(g.code, sizeof g.code, "%s", code);
    else if (!g.code[0] && !strcmp(g.addr, ps->coop_peer)) snprintf(g.code, sizeof g.code, "%s", ps->coop_peer_code);
    fprintf(stderr, "[coop join] JOIN mode: no game here, the host's world in this window (build %s)\n", cs_build_id());
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[coop join] SDL could not start: %s\n", SDL_GetError());
        return 1;
    }
    apply_audio();
    if (g.addr[0]) connect();
    else g.panel = true;
#ifdef COOP_HAVE_VIDEO
    cv_present_set_overlay(overlay, nullptr);
#else
    g.win = SDL_CreateWindow("inFAMOUS 2 - co-op", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                             SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    g.ren = g.win ? SDL_CreateRenderer(g.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : nullptr;
    if (!g.ren) {
        fprintf(stderr, "[coop join] no window: %s\n", SDL_GetError());
        cr_disconnect(); SDL_Quit();
        return 1;
    }
    fprintf(stderr, "[coop join] this build has no coop_video.c: input goes to the host, no picture here\n");
#endif
    SDL_GameController* gc = open_pad();
    double hold = 0.0;
    bool prev_guide = false, prev_touch = false, prev_close = false;
    Uint64 last = SDL_GetPerformanceCounter();
    unsigned no_window = 0;
    bool quit = false;
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (g.imgui) ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT) quit = true;
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE) quit = true;
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !gc) gc = open_pad();
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED && gc &&
                     e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc))) {
                SDL_GameControllerClose(gc); gc = open_pad();
            } else if (e.type == SDL_MOUSEMOTION && g.mouse_grab) {
                g_ml.dx += e.motion.xrel; g_ml.dy += e.motion.yrel;
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                const bool typing = g.imgui && ImGui::GetIO().WantTextInput;
                if (e.key.keysym.sym == SDLK_F11 && g.win) {
                    const bool fsw = SDL_GetWindowFlags(g.win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                    SDL_SetWindowFullscreen(g.win, fsw ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                } else if (e.key.keysym.sym == SDLK_F2 || (e.key.keysym.sym == SDLK_ESCAPE && !typing)) {
                    g.panel = !g.panel;
                }
            }
        }
        const Uint64 now = SDL_GetPerformanceCounter();
        const double dt = (double)(now - last) / (double)SDL_GetPerformanceFrequency();
        last = now;
        const Uint64 ms = SDL_GetTicks64();
        /* the panel from the controller: Select+Triangle held half a second, Guide, the touchpad;
         * Circle/B or Start close it (unless a text field has the keys) */
        if (gc) {
            if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK) && SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y)) {
                const double before = hold; hold += dt;
                if (before < 0.5 && hold >= 0.5) g.panel = !g.panel;
            } else hold = 0.0;
            const bool guide = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_GUIDE) != 0;
#if SDL_VERSION_ATLEAST(2, 0, 14)
            const bool touch = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_TOUCHPAD) != 0;
#else
            const bool touch = false;
#endif
            if ((guide && !prev_guide) || (touch && !prev_touch)) g.panel = !g.panel;
            prev_guide = guide; prev_touch = touch;
            const bool close_btn = SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B) ||
                                   SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START);
            if (g.panel && close_btn && !prev_close && !(g.imgui && ImGui::GetIO().WantTextInput)) g.panel = false;
            prev_close = close_btn;
        }
        /* the pad goes to the host unless the panel has it; the mouse is P2's camera while the
         * window has the focus and the panel is closed (relative mode: no pointer) */
        const bool focus = g.win && (SDL_GetWindowFlags(g.win) & SDL_WINDOW_INPUT_FOCUS);
        const bool ui_keys = g.panel || (g.imgui && ImGui::GetIO().WantCaptureKeyboard);
        const bool want_grab = focus && !g.panel && port_settings_get()->coop_mouse;
        if (want_grab != g.mouse_grab) {
            SDL_SetRelativeMouseMode(want_grab ? SDL_TRUE : SDL_FALSE);
            g.mouse_grab = want_grab;
            g_ml = MouseLook();
        }
        cs_sample p = cs_neutral();
        if (!g.panel) p = read_pad(gc, !ui_keys && focus, focus && (g.mouse_grab || !(g.imgui && ImGui::GetIO().WantCaptureMouse)), dt);
        else (void)dt;
        cr_client_pad(&p);
        auto_retry(ms);
#ifdef COOP_HAVE_VIDEO
        const int r = cv_present_frame();
        if (r == 1) { g.ever_frame = true; g.frame_ms = ms; }
        if (r < 0) {
            if (++no_window == 200) { fprintf(stderr, "[coop join] the video presenter has no window: giving up\n"); quit = true; }
        } else no_window = 0;
        if (!g.win && r >= 0) g.win = (SDL_Window*)cv_present_window();
        /* no new frame: wait for the decoder rather than sleep, so the next one goes up as soon as
         * it is out (a 4 ms sleep added 0..4 ms); the 120 Hz input sender runs on its own thread */
        if (r == 0) cv_present_wait(4);
        else if (r < 0) SDL_Delay(4);
#else
        (void)no_window;
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(g.ren, &ow, &oh);
        SDL_SetRenderDrawColor(g.ren, 8, 10, 16, 255);
        SDL_RenderClear(g.ren);
        overlay(g.ren, ow, oh, nullptr);
        SDL_RenderPresent(g.ren);
#endif
    }
    fprintf(stderr, "[coop join] window closed: leaving\n");
    if (g.mouse_grab) SDL_SetRelativeMouseMode(SDL_FALSE);
    cr_disconnect();
    if (g.imgui) { ImGui_ImplSDLRenderer2_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext(); g.imgui = false; }
#ifdef COOP_HAVE_VIDEO
    cv_present_set_overlay(nullptr, nullptr);
    cv_present_close();
#else
    SDL_DestroyRenderer(g.ren); SDL_DestroyWindow(g.win);
#endif
    if (gc) SDL_GameControllerClose(gc);
    SDL_Quit();
    port_log_drain();
    return 0;
}

#endif /* PS3RECOMP_UI || COOP_JOIN_STANDALONE */
