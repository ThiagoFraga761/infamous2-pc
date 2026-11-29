/* The port's screens over the game's window, drawn with Dear ImGui through the
 * toolkit's rsx_ui (libs/video/rsx_ui.h): the in-game menu (F1, or Select+Start
 * held half a second) and the FPS counter. Every change is written to
 * user/settings.ini at once (settings.h); the options marked live apply now,
 * the others at the next start. */
#include "settings.h"
#include "ui.h"
#include "modfmt.h"       /* community mods: always built, with or without the remaster */
#include "modfmt_ui.h"
#ifdef INFAMOUS_MOD_REMASTER
#include "mods/remaster/remaster_mod.h"
#endif
#ifdef INFAMOUS_MOD_UPSCALE
#include "mods/upscale/upscale_mod.h"
#endif
#ifdef INFAMOUS_MOD_SKIPCUT
#include "mods/skipcut/skipcut_mod.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#ifdef PS3RECOMP_UI

#include "imgui.h"
#include "ui_kit.h"
#include "ui_covers.h"
#include "rsx_ui.h"

#include <SDL2/SDL.h>
#include "rsx_display_pick.h"
#ifdef PORT_HAVE_PNG
#include <png.h>
#endif
#ifdef INFAMOUS_COOP
#include "coop_auth.h"
#include "coop_netui.h"
#include "coop_session.h"
#include "coop_ally.h"
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <thread>
#include <vector>
#include <algorithm>
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#else
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
extern char** environ;
#endif
#include <filesystem>

extern "C" void port_log_restore(void);   /* main.cpp */
extern "C" void rsx_vulkan_backend_set_fullscreen(int on);
extern "C" void rsx_vulkan_backend_set_vsync(int on);
extern "C" void rsx_vulkan_backend_set_stretch(int on);
extern "C" void rsx_vulkan_backend_set_fps_limit(int fps);
extern "C" void rsx_vulkan_backend_set_pipe_skip(int on);
extern "C" void rsx_vulkan_backend_set_post_aa(int mode);
extern "C" void rsx_vulkan_backend_set_upscale(int mode);
extern "C" void rsx_vulkan_backend_set_downscale(int mode);
extern "C" void rsx_vulkan_backend_set_sharpen(float s);
extern "C" int rsx_vulkan_backend_fullscreen(void);
extern "C" void ppu_native_set_fov_scale(float k);   /* ppu_native.cpp: CView::SetFov */
extern "C" unsigned ppu_boot_frames_presented(void);
extern "C" volatile int g_savedata_title;   /* libs/system/cellSaveData.c */
extern "C" char g_savedata_load[32];        /* ...and the save to continue */
extern "C" void port_log_drain(void);       /* main.cpp: the log reaches its file */
/* libs/input/cellPad.c (pad_kbm.h): keyboard and mouse as the pad. Called from
 * the menu, which runs on the window's thread like the feed itself. */
extern "C" void cellPad_kbm_set_enabled(int on);
extern "C" void cellPad_kbm_set_sensitivity(float s);
extern "C" void cellPad_kbm_set_invert_y(int on);
extern "C" void cellPad_kbm_set_deadzone(float d);
extern "C" void cellPad_prompt_set_mode(int mode);
extern "C" const char* cellPad_kbm_binding(int i, char* key, int keycap);
extern "C" int cellPad_kbm_set_map(const char* spec);
extern "C" int cellPad_kbm_get_map(char* out, int cap);
extern "C" int cellPad_kbm_code_name(int code, char* out, int cap);

namespace {

struct Lang { const char* pack; const char* name; bool voice; };
const Lang k_langs[] = {
    { "brazilian",  "Português (Brasil)",          true },
    { "english",    "Inglês",                       true },
    { "latino",     "Espanhol (América Latina)",    true },
    { "spanish",    "Espanhol (Espanha)",           true },
    { "french",     "Francês",                      true },
    { "german",     "Alemão",                       true },
    { "italian",    "Italiano",                     true },
    { "portuguese", "Português (Portugal)",         true },
    { "russian",    "Russo",                        true },
    { "polish",     "Polonês",                      true },
    { "dutch",      "Holandês",                     true },
    { "turkish",    "Turco",                        true },
    { "japanese",   "Japonês",                      true },
    { "british",    "Inglês (Reino Unido)",         false },
    { "korean",     "Coreano (experimental)",       false },
    { "chinese",    "Chinês (experimental)",        false },
};
const char* const k_scales[] = { "720p (1x)", "1440p (2x)", "4K (3x)", "5K (4x, supersampling)" };
const char* const k_aa[] = { "Desligado", "FXAA", "SMAA 1x" };
const char* const k_up[] = { "Bilinear", "FSR 1" };
const char* const k_down[] = { "Bilinear", "Média por área" };
const int k_fps_limits[] = { 0, 30, 40, 60, 80, 120, 240, -1 };
const char* const k_fps_names[] = { "Sem limite", "30", "40", "60", "80", "120", "240", "Taxa do monitor" };
const int k_fps_n = (int)(sizeof k_fps_limits / sizeof k_fps_limits[0]);

port_settings g_boot;          /* as the game started: what a restart would change */
int g_argc; char** g_argv;
std::atomic<int> g_go{1};      /* the main thread may boot the guest */
bool g_want_start = false;     /* the start screen was asked for */
std::atomic<bool> g_start{false};  /* ...and is showing */
double g_fps = 0.0, g_fps_t = 0.0;
unsigned g_fps_frames = 0;
bool g_styled = false;
bool g_backup_failed = false;  /* "Play" refused: the saves could not be backed up */

/* [mods] coop = 0|1 (1 when absent): the co-op mod's own switch, in the Mods tab. Off hides what
 * leads to it (the start screen's JOGAR ONLINE, the F1 Online tab, the Wi-Fi icon and panel). */
bool coop_mod_on() { const char* v = port_mod_opt("mods", "coop"); return !v || strcmp(v, "0") != 0; }
#ifdef INFAMOUS_COOP
bool coop_icon_wanted();
void net_panel_body();
void net_apply_opts();
bool g_net_open = false;       /* the co-op panel (net_overlay, below) */
#endif
/* Whether the UI pass runs in game: the FPS counter, or the co-op Wi-Fi icon. */
void ui_visible_refresh()
{
#ifdef INFAMOUS_COOP
    rsx_ui_set_visible(port_settings_get()->fps_counter || coop_icon_wanted());
#else
    rsx_ui_set_visible(port_settings_get()->fps_counter);
#endif
}

void style()
{
    ImGuiStyle& s = ImGui::GetStyle();
    ImGui::StyleColorsDark(&s);
    s.WindowRounding = 10.0f; s.FrameRounding = 6.0f; s.TabRounding = 6.0f;
    s.GrabRounding = 6.0f; s.PopupRounding = 6.0f; s.TabRounding = 10.0f; s.TabBarBorderSize = 1.0f;
    s.WindowPadding = ImVec2(22, 18); s.FramePadding = ImVec2(12, 7);
    s.ItemSpacing = ImVec2(12, 12); s.WindowBorderSize = 0.0f;
    ImVec4* c = s.Colors;
    const ImVec4 accent(0.27f, 0.78f, 1.00f, 1.00f);                 /* #46c8ff */
    c[ImGuiCol_WindowBg]        = ImVec4(0.04f, 0.06f, 0.10f, 0.94f);
    c[ImGuiCol_PopupBg]         = ImVec4(0.06f, 0.08f, 0.13f, 0.98f);
    c[ImGuiCol_FrameBg]         = ImVec4(0.11f, 0.14f, 0.20f, 1.00f);
    c[ImGuiCol_FrameBgHovered]  = ImVec4(0.15f, 0.20f, 0.29f, 1.00f);
    c[ImGuiCol_FrameBgActive]   = ImVec4(0.17f, 0.24f, 0.35f, 1.00f);
    c[ImGuiCol_Tab]             = ImVec4(1.00f, 1.00f, 1.00f, 0.04f);
    c[ImGuiCol_TabHovered]      = ImVec4(0.27f, 0.78f, 1.00f, 0.22f);
    c[ImGuiCol_TabSelected]     = ImVec4(0.27f, 0.78f, 1.00f, 0.30f);
    c[ImGuiCol_TabSelectedOverline] = accent;
    c[ImGuiCol_TabDimmed]       = ImVec4(1.00f, 1.00f, 1.00f, 0.03f);
    c[ImGuiCol_TabDimmedSelected] = ImVec4(0.27f, 0.78f, 1.00f, 0.24f);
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

void save()
{
    if (port_settings_save(port_settings_get(), port_settings_path()))
        fprintf(stderr, "[ui] could not write %s\n", port_settings_path());
}

int lang_index(const char* pack)
{
    for (int i = 0; i < (int)(sizeof k_langs / sizeof k_langs[0]); i++)
        if (!strcmp(k_langs[i].pack, pack)) return i;
    return 0;
}

/* A combo over the language list; only voice packs when `voice`. */
bool lang_combo(const char* label, char* pack, size_t cap, bool voice)
{
    const Lang& cur = k_langs[lang_index(pack)];
    bool changed = false;
    if (ImGui::BeginCombo(label, cur.name)) {
        for (const Lang& l : k_langs) {
            if (voice && !l.voice) continue;
            const bool sel = !strcmp(l.pack, pack);
            if (ImGui::Selectable(l.name, sel) && !sel) {
                snprintf(pack, cap, "%s", l.pack);
                changed = true;
            }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    return changed;
}

void hint(const char* t)
{
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("%s", t);
    ImGui::PopStyleColor();
}

/* A row an environment variable decides (settings.h): shown, not editable. */
bool pinned(unsigned bit) { return (port_settings_pinned() & bit) != 0; }
void pin_begin(unsigned bit) { ImGui::BeginDisabled(pinned(bit)); }
void pin_end(unsigned bit)
{
    ImGui::EndDisabled();
    if (pinned(bit) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Definido por uma variável de ambiente (play.sh ou o terminal)");
}

const char* saves_dir()
{
    const char* e = getenv("PS3_SAVEDATA_ROOT");
    return (e && *e) ? e : "gamedata/dev_hdd0/home/00000001/savedata";
}

#ifdef _WIN32
/* One argument onto a CreateProcess command line, quoted the way the CRT's
 * argv parser takes it apart again. */
void win_quote_arg(std::string& cmd, const char* a)
{
    if (!cmd.empty()) cmd += ' ';
    if (*a && !strpbrk(a, " \t\n\v\"")) { cmd += a; return; }
    cmd += '"';
    for (const char* p = a;; p++) {
        size_t bs = 0;
        while (*p == '\\') { p++; bs++; }
        if (!*p) { cmd.append(bs * 2, '\\'); break; }
        cmd.append(*p == '"' ? bs * 2 + 1 : bs, '\\');
        cmd += *p;
    }
    cmd += '"';
}

/* What execve does on Linux: the same binary, the same arguments, the new
 * environment. Windows has no exec, so a new process and this one exits.
 * Returns only on failure. */
void win_restart(char** argv, char** env)
{
    char self[4096];
    const DWORD n = GetModuleFileNameA(NULL, self, sizeof self);
    if (!n || n >= sizeof self) return;
    std::string cmd;
    for (char** a = argv; *a; a++) win_quote_arg(cmd, *a);
    std::string block;
    for (char** e = env; *e; e++) { block += *e; block += '\0'; }
    block += '\0';
    STARTUPINFOA si = {};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi = {};
    if (!CreateProcessA(self, &cmd[0], NULL, NULL, TRUE, 0, &block[0], NULL, &si, &pi)) return;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    _Exit(0);
}
#endif

void open_folder(const char* path)
{
#ifdef _WIN32
    char full[MAX_PATH];
    if (!GetFullPathNameA(path, sizeof full, full, NULL)) snprintf(full, sizeof full, "%s", path);
    for (char* p = full; *p; p++) if (*p == '/') *p = '\\';
    if ((INT_PTR)ShellExecuteA(NULL, "open", full, NULL, NULL, SW_SHOWNORMAL) <= 32)
        fprintf(stderr, "[ui] could not open %s\n", path);
#else
    /* posix_spawn, not system(): a fork of this process copies its page
     * tables and stops every thread for seconds. */
    char* argv[] = { (char*)"xdg-open", (char*)path, NULL };
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid;
    if (posix_spawnp(&pid, "xdg-open", &fa, NULL, argv, environ) != 0)
        fprintf(stderr, "[ui] could not open %s\n", path);
    else
        std::thread([pid] { int st; waitpid(pid, &st, 0); }).detach();
    posix_spawn_file_actions_destroy(&fa);
#endif
}

std::string g_last_backup;

bool backup_saves()
{
    struct stat st;
    if (stat(saves_dir(), &st) != 0) { g_last_backup = "Nenhum save para copiar"; return true; }
    char ts[32];
    const time_t t = time(nullptr);
    strftime(ts, sizeof ts, "%Y%m%d-%H%M%S", localtime(&t));
    const char* u = getenv("PS3_USER_DIR");
    const std::string dst = std::string(u && *u ? u : "user") + "/backups/" + ts;
    /* In process: system() would fork, and a fork stops the game for seconds. */
    std::error_code ec;
    std::filesystem::create_directories(dst, ec);
    if (!ec) std::filesystem::copy(saves_dir(), dst, std::filesystem::copy_options::recursive, ec);
    const bool ok = !ec;
    g_last_backup = ok ? "Backup em " + dst : "O backup dos saves falhou";
    return ok;
}

void page_video(port_settings& s)
{
    int sc = s.scale - 1;
    pin_begin(PORT_PIN_SCALE);
    if (ImGui::Combo("Resolução", &sc, k_scales, 4)) { s.scale = sc + 1; save(); }
    pin_end(PORT_PIN_SCALE);
    /* The present chain: these four take effect at the next frame. */
    pin_begin(PORT_PIN_POST_AA);
    if (ImGui::Combo("Anti-aliasing", &s.post_aa, k_aa, 3)) { rsx_vulkan_backend_set_post_aa(s.post_aa); save(); }
    pin_end(PORT_PIN_POST_AA);
    pin_begin(PORT_PIN_UPSCALE);
    if (ImGui::Combo("Ampliar para a janela", &s.upscale, k_up, 2)) { rsx_vulkan_backend_set_upscale(s.upscale); save(); }
    pin_end(PORT_PIN_UPSCALE);
    pin_begin(PORT_PIN_DOWNSCALE);
    if (ImGui::Combo("Reduzir para a janela", &s.downscale, k_down, 2)) {
        rsx_vulkan_backend_set_downscale(s.downscale); save();
    }
    pin_end(PORT_PIN_DOWNSCALE);
    pin_begin(PORT_PIN_SHARPEN);
    bool autos = s.sharpen < 0;
    if (ImGui::Checkbox("Nitidez automática", &autos)) {
        s.sharpen = autos ? -1 : 0;
        rsx_vulkan_backend_set_sharpen(autos ? -1.0f : 0.0f); save();
    }
    if (!autos) {
        ImGui::SameLine();
        float f = s.sharpen / 1000.0f;
        ImGui::SetNextItemWidth(ImGui::GetFontSize() * 9.0f);
        if (ImGui::SliderFloat("Nitidez", &f, 0.0f, 1.0f, "%.2f")) {
            s.sharpen = (int)(f * 1000.0f + 0.5f);
            rsx_vulkan_backend_set_sharpen(f);
        }
        if (ImGui::IsItemDeactivatedAfterEdit()) save();
    }
    pin_end(PORT_PIN_SHARPEN);
    /* The window as it is: F11 changes it without the menu. */
    bool b = rsx_vulkan_backend_fullscreen();
    if (ImGui::Checkbox("Tela cheia  (F11)", &b)) { s.fullscreen = b; rsx_vulkan_backend_set_fullscreen(b); save(); }
    b = s.vsync;
    if (ImGui::Checkbox("VSync", &b)) { s.vsync = b; rsx_vulkan_backend_set_vsync(b); save(); }
    b = s.stretch;
    if (ImGui::Checkbox("Esticar a imagem (sem barras pretas)", &b)) {
        s.stretch = b; rsx_vulkan_backend_set_stretch(b); save();
    }
    /* Live: each camera takes the new scale on its next SetFov, which the game
     * calls every frame. Saved once the slider is let go, not on every step. */
    int fov = s.fov;
    pin_begin(PORT_PIN_FOV);
    if (ImGui::SliderInt("Campo de visão", &fov, 0, 30, fov ? "+%d%%" : "Do jogo", ImGuiSliderFlags_AlwaysClamp)) {
        s.fov = fov; ppu_native_set_fov_scale(1.0f + fov / 100.0f);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    pin_end(PORT_PIN_FOV);
    /* From the next start: the targets' size and the camera are set once. */
    b = s.ultrawide;
    pin_begin(PORT_PIN_ULTRAWIDE);
    if (ImGui::Checkbox("Ultrawide (imagem no formato do monitor)", &b)) { s.ultrawide = b; save(); }
    pin_end(PORT_PIN_ULTRAWIDE);
    if (const char* a = getenv("PS3RECOMP_RT_ASPECT")) {
        ImGui::SameLine();
        ImGui::TextDisabled("agora: %s", a);
    }
    const int nd = SDL_GetNumVideoDisplays();
    if (nd > 1 && !pinned(PORT_PIN_DISPLAY)) {
        /* By connector (rsx_display_pick.h): SDL's numbers are not stable. */
        char cur[160] = "O maior";
        for (int i = 0; i < nd && s.display_name[0]; i++) {
            char c[64];
            rsx_display_connector(i, c, sizeof c);
            if (!strcmp(c, s.display_name)) {
                const char* n = SDL_GetDisplayName(i);
                SDL_DisplayMode m;
                if (SDL_GetDesktopDisplayMode(i, &m) == 0) snprintf(cur, sizeof cur, "%s (%dx%d)", n ? n : c, m.w, m.h);
                else snprintf(cur, sizeof cur, "%s", n ? n : c);
            }
        }
        if (ImGui::BeginCombo("Monitor", cur)) {
            if (ImGui::Selectable("O maior", !s.display_name[0])) { s.display_name[0] = 0; save(); }
            for (int i = 0; i < nd; i++) {
                const char* n = SDL_GetDisplayName(i);
                char c[64];
                rsx_display_connector(i, c, sizeof c);
                SDL_DisplayMode m;
                char label[200];
                if (SDL_GetDesktopDisplayMode(i, &m) == 0) snprintf(label, sizeof label, "%s (%dx%d)", n ? n : "?", m.w, m.h);
                else snprintf(label, sizeof label, "%s", n ? n : "?");
                if (c[0] && ImGui::Selectable(label, !strcmp(c, s.display_name))) {
                    s.display = i;
                    snprintf(s.display_name, sizeof s.display_name, "%s", c);
                    save();
                }
            }
            ImGui::EndCombo();
        }
    }
    hint("Resolução e monitor valem a partir da próxima vez que o jogo abrir; o resto, na hora. "
         "FSR 1 amplia quando a imagem é menor que a janela (720p numa tela 1440p); a média por "
         "área reduz quando é maior (4K ou 5K numa tela 1440p). O anti-aliasing também suaviza o HUD do jogo. "
         "Campo de visão: mais mundo na tela também é mais trabalho para a CPU. "
         "Ultrawide (vale na próxima vez que o jogo abrir): o mundo ocupa o monitor inteiro, "
         "21:9 ou 32:9, e o HUD, os menus e os vídeos ficam no meio, em 16:9. Também pesa na CPU. "
         "Em monitor 16:9 não muda nada.");
}

void page_language(port_settings& s)
{
    pin_begin(PORT_PIN_VOICE);
    if (lang_combo("Dublagem", s.voice, sizeof s.voice, true)) save();
    pin_end(PORT_PIN_VOICE);
    pin_begin(PORT_PIN_TEXT);
    if (lang_combo("Legendas e textos", s.text, sizeof s.text, false)) save();
    pin_end(PORT_PIN_TEXT);
    hint("Dá para misturar, por exemplo vozes em inglês e legendas em português. "
         "Ligar ou desligar as legendas fica no menu de opções do próprio jogo. "
         "O idioma vale a partir da próxima vez que o jogo abrir.");
}

void page_performance(port_settings& s)
{
    ImGui::TextUnformatted("Predefinição");
    const char* names[] = { "Desempenho (720p)", "Equilibrado (1440p)", "Qualidade (4K)" };
    pin_begin(PORT_PIN_SCALE | PORT_PIN_RECORD_THREAD);
    for (int i = 0; i < 3; i++) {
        if (i) ImGui::SameLine();
        if (ImGui::Button(names[i])) { s.scale = i + 1; s.record_thread = 1; save(); }
    }
    pin_end(PORT_PIN_SCALE | PORT_PIN_RECORD_THREAD);
    int li = 0;
    for (int i = 0; i < k_fps_n; i++) if (k_fps_limits[i] == s.fps_limit) li = i;
    if (s.fps_limit > 0 && k_fps_limits[li] != s.fps_limit) li = k_fps_n - 1;
    pin_begin(PORT_PIN_FPS_LIMIT);
    if (ImGui::Combo("Limite de FPS", &li, k_fps_names, k_fps_n)) {
        int v = k_fps_limits[li];
        if (v < 0) {
            SDL_DisplayMode dm;
            v = SDL_GetCurrentDisplayMode(rsx_ui_display_index(), &dm) == 0 && dm.refresh_rate > 0
                ? dm.refresh_rate : 60;
        }
        s.fps_limit = v; rsx_vulkan_backend_set_fps_limit(v); save();
    }
    pin_end(PORT_PIN_FPS_LIMIT);
    bool b = s.fps_counter;
    if (ImGui::Checkbox("Contador de FPS na tela", &b)) { s.fps_counter = b; ui_visible_refresh(); save(); }
    b = s.record_thread;
    pin_begin(PORT_PIN_RECORD_THREAD);
    if (ImGui::Checkbox("Thread de gravação Vulkan (+12% nas áreas pesadas)", &b)) { s.record_thread = b; save(); }
    pin_end(PORT_PIN_RECORD_THREAD);
    hint("A thread de gravação vale a partir da próxima vez que o jogo abrir.");
    b = s.async_effects;
    pin_begin(PORT_PIN_ASYNC_EFFECTS);
    if (ImGui::Checkbox("Compilar efeitos novos em segundo plano (pode sumir por 1-2 frames)", &b)) {
        s.async_effects = b; rsx_vulkan_backend_set_pipe_skip(b); save();
    }
    pin_end(PORT_PIN_ASYNC_EFFECTS);
    hint("Um efeito que aparece pela primeira vez (explosão, poder novo) precisa ser compilado. "
         "Desligado, o jogo espera e o quadro engasga; ligado, o efeito some até ficar pronto "
         "(alguns frames; mais na primeira vez numa área nova). Vale na hora.");
}

/* The co-op mod's rows (Mods tab). Not built: where to get it. */
void coop_block(port_settings& s)
{
#ifdef INFAMOUS_COOP
    cr_status st; cr_get_status(&st);
    bool on = coop_mod_on();
    ImGui::BeginDisabled(st.state != CR_OFF);   /* not under a running session */
    if (ImGui::Checkbox("Ligado##coop", &on)) { port_mod_opt_set("mods", "coop", on ? "1" : "0"); save(); ui_visible_refresh(); }
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::TextDisabled(on ? "JOGAR ONLINE, o ícone de Wi-Fi e a aba Online" : "desligado: nada disso aparece");
    ImGui::BeginDisabled(!on);
    bool v = s.coop_split;
    if (ImGui::Checkbox("Tela dividida ao hospedar##coop", &v)) { s.coop_split = v; save(); net_apply_opts(); }
    hint("Hospedando, a tela dividida também aparece na janela de quem hospeda (o jogo reinicia quando a hospedagem começa).");
    v = s.coop_icon;
    if (ImGui::Checkbox("Ícone de Wi-Fi sempre visível##coop", &v)) { s.coop_icon = v; save(); ui_visible_refresh(); }
    static const char* const q[] = { "Leve (540p30)", "Equilibrada (720p60)", "Alta (1080p60)" };
    int qi = s.coop_quality < 0 ? 0 : s.coop_quality > 2 ? 2 : s.coop_quality;
    if (ImGui::Combo("Vídeo para o amigo##coop", &qi, q, 3)) { s.coop_quality = qi; save(); net_apply_opts(); }
    ImGui::EndDisabled();
    hint("Hospedar e entrar: JOGAR ONLINE na tela inicial, ou o ícone de Wi-Fi no jogo (F2). docs/coop/.");
#else
    (void)s;
    ImGui::TextDisabled("Não está neste build.");
    hint("O co-op (tela dividida e online) é um mod de compilação: scripts/build.sh --coop, ou cmake -DINFAMOUS_COOP=ON "
         "em work/port. As opções aparecem aqui quando o executável o tem. docs/coop/MOD_BUILD.md.");
#endif
}

void coop_chars_block(port_settings& s)
{
#ifdef INFAMOUS_COOP
    bool on = s.mod_coop_chars != 0;
    if (ImGui::Checkbox("Ligado##chars", &on)) { s.mod_coop_chars = on; save(); }
    ImGui::SameLine();
    ImGui::TextDisabled(on ? "skins e aliados no co-op" : "desligado: o Cole do jogo para os dois");
    ImGui::BeginDisabled(!on);
    auto pick = [&](const char* label, char* cur, size_t cap, const char* const* ids, const char* const* names, int n) {
        int idx = 0;
        for (int i = 0; i < n; i++) if (!strcmp(ids[i], cur)) idx = i;
        if (ImGui::BeginCombo(label, names[idx])) {
            for (int i = 0; i < n; i++)
                if (ImGui::Selectable(names[i], i == idx) && i != idx) { snprintf(cur, cap, "%s", ids[i]); save(); }
            ImGui::EndCombo();
        }
    };
    static const char* const ch_id[] = { "cole", "zeke", "zeke_classic", "kuo", "kuo_fbi", "kuo_prisoner", "nix", "nix_militia",
                                         "john", "bertrand", "sara", "ice_soldier", "swamp_monster", "militia_heavy" };
    static const char* const ch_nm[] = { "Cole", "Zeke (New Marais)", "Zeke (prólogo)", "Kuo", "Kuo (FBI)", "Kuo (prisioneiro)", "Nix",
                                         "Nix (milícia)", "John", "Bertrand", "Sara", "Soldado de gelo", "Monstro do pântano", "Milícia pesada" };
    pick("Personagem do P2 (p2_char)", s.coop_p2_char, sizeof s.coop_p2_char, ch_id, ch_nm, 14);
    static const char* const sk_id[] = { "", "default", "kessler", "gold_amp", "jbintro" };
    static const char* const sk_nm[] = { "Igual ao P1", "Padrão", "Kessler", "Amp dourado", "Introdução (JB)" };
    pick("Skin do P2 (p2_skin)", s.coop_p2_skin, sizeof s.coop_p2_skin, sk_id, sk_nm, 5);
    pick("Skin do P1 (p1_skin)", s.coop_p1_skin, sizeof s.coop_p1_skin, sk_id, sk_nm, 5);
    static const char* const pw_id[] = { "auto", "cole", "ice", "fire" };
    static const char* const pw_nm[] = { "Automático (Kuo gelo, Nix fogo)", "Os do P1", "Gelo", "Fogo" };
    pick("Poderes do P2 (p2_powers)", s.coop_p2_powers, sizeof s.coop_p2_powers, pw_id, pw_nm, 4);
    ImGui::EndDisabled();
    hint("Valem na próxima vez que o jogo abrir (a skin do P1 recarrega o mundo). docs/coop/ALLIES.md, docs/coop/P2_POWERS.md.");
#else
    (void)s;
    ImGui::TextDisabled("Não está neste build.");
    hint("As skins e os aliados do co-op vêm com o mod de co-op: scripts/build.sh --coop, ou cmake -DINFAMOUS_COOP=ON. "
         "As chaves ficam guardadas em user/settings.ini ([mods] coop_characters, [coop] p2_char...). docs/MODS.md.");
#endif
}

/* Each built-in mod's colour on its drawn cover. */
ImU32 mod_tint(const char* id)
{
    if (!strcmp(id, "coop")) return IM_COL32(48, 110, 230, 255);
    if (!strcmp(id, "chars")) return IM_COL32(226, 120, 40, 255);
    if (!strcmp(id, "upscale")) return IM_COL32(40, 170, 120, 255);
    if (!strcmp(id, "remaster")) return IM_COL32(200, 150, 40, 255);
    if (!strcmp(id, "skipcut")) return IM_COL32(200, 50, 70, 255);
    return 0;
}

/* One of the port's own mods as a card: its name, whether it is in this build and on, a switch, a line about
 * it, and its options under "Opções". `body` draws the options; `key_on` is the switch (null: none here). */
template <class Body>
void mod_card(const char* id, const char* name, const char* about, bool built, bool on, bool* switch_on,
              bool can_switch, Body body, const char* extra_button = nullptr, bool* extra_pressed = nullptr)
{
    const float fs = ImGui::GetFontSize();
    ImGui::PushID(id);
    uik::card_begin("##card", built && on);
    /* user/covers/<id>.png when the player put one there, else a drawn cover in the mod's colour */
    covers::draw(id, covers::user_cover(id), name, built && on, fs * 8.5f, mod_tint(id));
    ImGui::SameLine(0, fs * 0.9f);
    ImGui::BeginGroup();
    uik::title_text(name, 1.0f, IM_COL32(244, 247, 252, 255));
    ImGui::SameLine();
    uik::chip(!built ? "FORA DO BUILD" : on ? "LIGADO" : "DESLIGADO", !built ? uik::k_dim : on ? uik::k_ok : uik::k_dim);
    if (built && switch_on) {
        uik::right_align(fs * 2.5f);
        uik::toggle("on", switch_on, can_switch);
    }
    hint(about);
    if (built && extra_button) {
        if (ImGui::Button(extra_button) && extra_pressed) *extra_pressed = true;
    }
    ImGui::EndGroup();
    if (ImGui::TreeNodeEx("Opções", ImGuiTreeNodeFlags_SpanAvailWidth)) { body(); ImGui::TreePop(); }
    uik::card_end();
    ImGui::PopID();
}

/* The mods that are the port's own. */
void builtin_mods(port_settings& s)
{
    auto sw = [](const char* key, int def) { return port_mod_opt_int("mods", key, def, 0, 1) != 0; };
#ifdef INFAMOUS_COOP
    const bool coop_built = true;
    cr_status st; cr_get_status(&st);
    bool coop_on = coop_mod_on();
    bool open_net = false;
    mod_card("coop", "Co-op: tela dividida e online", "Um segundo jogador na mesma tela, ou um amigo entrando no seu mundo pela internet.",
             true, coop_on, &coop_on, st.state == CR_OFF, [&] { coop_block(s); }, coop_on ? "JOGAR ONLINE: hospedar ou entrar" : nullptr, &open_net);
    if (coop_on != coop_mod_on()) { port_mod_opt_set("mods", "coop", coop_on ? "1" : "0"); save(); ui_visible_refresh(); }
    if (open_net) g_net_open = true;
    bool chars_on = s.mod_coop_chars != 0;
    mod_card("chars", "Co-op: personagens e skins", "Escolha quem é o segundo jogador e a skin de cada um.",
             true, chars_on, &chars_on, true, [&] { coop_chars_block(s); });
    if (chars_on != (s.mod_coop_chars != 0)) { s.mod_coop_chars = chars_on; save(); }
#else
    const bool coop_built = false;
    mod_card("coop", "Co-op: tela dividida e online", "Um segundo jogador na mesma tela, ou um amigo entrando no seu mundo.",
             false, false, nullptr, false, [&] { coop_block(s); });
    mod_card("chars", "Co-op: personagens e skins", "Escolha quem é o segundo jogador e a skin de cada um.",
             false, false, nullptr, false, [&] { coop_chars_block(s); });
#endif
    (void)coop_built;
    {
        bool on = sw("upscale", 0);
#ifdef INFAMOUS_MOD_UPSCALE
        mod_card("upscale", "Upscaler temporal", "FSR, XeSS ou DLSS para renderizar menos pixels e ampliar.", true, on, &on, true,
                 [&] { upscale_mod_ui(s, save); });
        if (on != sw("upscale", 0)) { port_mod_opt_set("mods", "upscale", on ? "1" : "0"); save(); }
#else
        mod_card("upscale", "Upscaler temporal", "FSR, XeSS ou DLSS para renderizar menos pixels e ampliar.", false, false, nullptr, false,
                 [&] { ImGui::TextDisabled("Não está neste build."); hint("cmake -DINFAMOUS_MOD_UPSCALE=ON em work/port (docs/UPSCALERS.md)."); });
#endif
    }
    {
        bool on = sw("remaster", 1);
#ifdef INFAMOUS_MOD_REMASTER
        mod_card("remaster", "Remaster", "Texturas, sombras e cor que o PS3 não desenhava: o jogo mais próximo do que era para ser.", true, on, &on, true,
                 [&] { remaster_mod_ui(s, save); });
        if (on != sw("remaster", 1)) { port_mod_opt_set("mods", "remaster", on ? "1" : "0"); save(); }
#else
        mod_card("remaster", "Remaster", "Texturas, sombras e cor que o PS3 não desenhava.", false, false, nullptr, false,
                 [&] { ImGui::TextDisabled("Não está neste build."); hint("cmake -DINFAMOUS_MOD_REMASTER=ON em work/port (docs/REMASTER.md)."); });
#endif
    }
    {
        bool on = sw("skipcut", 1);
#ifdef INFAMOUS_MOD_SKIPCUT
        mod_card("skipcut", "Pular cutscenes", "Segure START para pular um vídeo, e \"Pular vídeo\" no menu de pausa de toda cutscene.",
                 true, on, &on, true, [&] { skipcut_mod_ui(s, save); });
        if (on != sw("skipcut", 1)) { skipcut_mod_set_on(on); save(); }
#else
        mod_card("skipcut", "Pular cutscenes", "Segure START para pular um vídeo, e \"Pular vídeo\" no menu de pausa.", false, false, nullptr, false,
                 [&] { ImGui::TextDisabled("Não está neste build."); hint("cmake -DINFAMOUS_MOD_SKIPCUT=ON em work/port (docs/MODS.md)."); });
#endif
    }
}

/* PS3_UI_TAB=mods: the options open on the Mods tab (for a screenshot of it). */
/* PS3_UI_MODTAB=comm|add: the start screen's Mods page opens on that tab (for a screenshot of it). */
ImGuiTabItemFlags modpage_tab_flags(const char* which)
{
    static const char* want = getenv("PS3_UI_MODTAB");
    static bool used = false;
    if (!used && want && !strcmp(want, which)) { used = true; return ImGuiTabItemFlags_SetSelected; }
    return 0;
}

ImGuiTabItemFlags skins_tab_flags()   /* PS3_UI_TAB=skins: the F1 menu opens on the Skins tab (for a screenshot) */
{
    static int pending = -1;
    if (pending < 0) { const char* t = getenv("PS3_UI_TAB"); pending = t && !strcmp(t, "skins"); }
    if (pending == 1) { pending = 2; return ImGuiTabItemFlags_SetSelected; }
    return 0;
}

ImGuiTabItemFlags mods_tab_flags()
{
    static int pending = -1;
    if (pending < 0) { const char* t = getenv("PS3_UI_TAB"); pending = t && !strcmp(t, "mods"); }
    if (pending == 1) { pending = 2; return ImGuiTabItemFlags_SetSelected; }
    return 0;
}

void page_mods(port_settings& s)
{
    /* Partículas em resolução cheia and the anisotropic filter moved into the
     * remaster mod with the rest of what the PS3 did not draw. */
    ImGui::TextUnformatted("Mods incluídos no port");
    builtin_mods(s);
    ImGui::Separator();
    community_mods_ui(s, save);
    hint("As opções desta aba valem a partir da próxima vez que o jogo abrir, salvo onde está dito que valem na hora.");
}


#ifdef INFAMOUS_COOP
bool primary_btn_skin(const char* label, bool enabled, float wfs = 11.0f)
{
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, uik::k_accent);
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, uik::mix(uik::k_accent, IM_COL32(255, 255, 255, 255), 0.2f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, uik::mix(uik::k_accent, IM_COL32(0, 0, 0, 255), 0.2f));
    ImGui::PushStyleColor(ImGuiCol_Text, IM_COL32(4, 12, 20, 255));
    const bool hit = ImGui::Button(label, ImVec2(ImGui::GetFontSize() * wfs, 0));
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    return hit;
}
#endif

void g_skins_tab_mark();
#ifdef INFAMOUS_COOP
/* ---- a toast: one line over the game, whatever tab or menu is open ---- */
struct Toast { char text[128]; double t0; bool on; } g_toast = { "", 0.0, false };
void toast(const char* text)
{
    snprintf(g_toast.text, sizeof g_toast.text, "%s", text);
    g_toast.t0 = ImGui::GetTime();
    g_toast.on = true;
}
void draw_toast()
{
    if (!g_toast.on) return;
    const double age = ImGui::GetTime() - g_toast.t0;
    if (age > 4.6) { g_toast.on = false; return; }
    const float a = age < 0.25 ? (float)(age / 0.25) : age > 3.9 ? (float)((4.6 - age) / 0.7) : 1.0f;
    const ImGuiIO& io = ImGui::GetIO();
    const float fs = ImGui::GetFontSize();
    const ImVec2 sz = ImGui::CalcTextSize(g_toast.text);
    const ImVec2 p0(io.DisplaySize.x * 0.5f - sz.x * 0.5f - fs, io.DisplaySize.y * 0.08f + (1.0f - a) * -fs);
    const ImVec2 p1(p0.x + sz.x + fs * 2.0f, p0.y + sz.y + fs * 1.0f);
    ImDrawList* d = ImGui::GetForegroundDrawList();
    d->AddRectFilled(p0, p1, IM_COL32(8, 12, 20, (int)(225 * a)), fs * 0.6f);
    d->AddRect(p0, p1, uik::alpha(uik::k_accent, 0.8f * a), fs * 0.6f, 0, fs * 0.08f);
    d->AddText(ImVec2(p0.x + fs, p0.y + fs * 0.5f), IM_COL32(236, 240, 248, (int)(255 * a)), g_toast.text);
}

/* ---- the Skins page's pictures (docs/coop/SKINS_ANYTIME.md) ----
 * A picture of Cole in a skin is a frame of the game itself, taken when that skin has just been put on. The video
 * backend writes the frame it hands the window (before the port's UI is drawn, so the menu is not in it) as a PPM
 * for as long as a gate file exists (settings.cpp points PS3RECOMP_VK_POST_SHOT, _EVERY=1 and _GATE at
 * user/skin_previews/.shots): the gate is made, the first PPM that appears is taken, the gate is removed, and a
 * thread crops Cole out, scales him to 256 x 256 and writes user/skin_previews/<skin>.png. They stay on the player's
 * disk: the game's imagery is never in the repository (user/ is not).
 * The UI shows a picture through one of its image slots, which take one picture per slot per run: the pictures
 * are packed into an atlas (4 x 2 cells), handed over once the page needs them (slot 1) and, if more were taken
 * since, once more (slot 3). Pictures taken after that show the next time the game opens. */
namespace skp {
const int k_px = 256, k_cols = 4, k_rows = 2;
const int k_slot[2] = { 1, 3 };

std::string dir()
{
    const char* d = getenv("PS3_USER_DIR");
    return std::string(d && *d ? d : "user") + "/skin_previews";
}
std::string png_of(const std::string& id) { return dir() + "/" + id + ".png"; }
std::string shots() { const char* s = getenv("PS3RECOMP_VK_POST_SHOT"); return s ? s : ""; }
bool have_png(const std::string& id) { return covers::file_exists(png_of(id)); }

/* The picture-taking works when settings.cpp pointed the backend's shots at user/skin_previews/.shots. */
bool available()
{
#ifdef PORT_HAVE_PNG
    const char* g = getenv("PS3RECOMP_VK_POST_SHOT_GATE");
    const std::string s = shots();
    return port_settings_get()->coop_skin_previews && g && !s.empty() && s == dir() + "/.shots" && std::string(g) == s + "/gate";
#else
    return false;
#endif
}

std::vector<std::string> ppms()
{
    std::vector<std::string> v;
    if (DIR* d = opendir(shots().c_str())) {
        while (const dirent* e = readdir(d)) {
            const std::string n = e->d_name;
            if (n.size() > 4 && n.compare(0, 5, "post_") == 0 && n.compare(n.size() - 4, 4, ".ppm") == 0) v.push_back(shots() + "/" + n);
        }
        closedir(d);
    }
    std::sort(v.begin(), v.end());
    return v;
}

/* ---- one capture: gate, first frame, crop ---- */
enum { C_IDLE = 0, C_GATE, C_WORK, C_RETRY };
struct Cap {
    int st = C_IDLE;
    double t0 = 0, retry_at = 0, done_at = -100;
    std::string id;
    int tries = 0;
    std::atomic<int> result{0};   /* 0 working, 1 written, 2 too dark, 3 failed */
} cap;

/* Cole out of a PPM of the window: a square 0.64 of the picture's height, its bottom on the bottom edge, centred where the camera keeps him (a little
 * right of the middle, the lower half), box-filtered to k_px. Too dark (a fade, a loading black): result 2. */
void work(std::string file, std::vector<std::string> all, std::string out)
{
    int res = 3;
    do {
        FILE* f = fopen(file.c_str(), "rb");
        if (!f) break;
        int w = 0, h = 0, mx = 0;
        if (fscanf(f, "P6 %d %d %d", &w, &h, &mx) != 3 || w < 64 || h < 64 || w > 8192 || h > 8192 || mx != 255) { fclose(f); break; }
        fgetc(f);
        std::vector<unsigned char> px((size_t)w * h * 3);
        const bool rd = fread(px.data(), 1, px.size(), f) == px.size();
        fclose(f);
        if (!rd) break;
        const int side = (int)(h * 0.64f);
        int x0 = (int)(w * 0.515f) - side / 2, y0 = h - side;
        x0 = std::max(0, std::min(x0, w - side));
        std::vector<unsigned char> rgba((size_t)k_px * k_px * 4);
        double luma = 0.0;
        for (int y = 0; y < k_px; y++)
            for (int x = 0; x < k_px; x++) {
                const int sx0 = x0 + x * side / k_px, sx1 = std::max(sx0 + 1, x0 + (x + 1) * side / k_px);
                const int sy0 = y0 + y * side / k_px, sy1 = std::max(sy0 + 1, y0 + (y + 1) * side / k_px);
                unsigned acc[3] = { 0, 0, 0 }, cnt = 0;
                for (int sy = sy0; sy < sy1 && sy < h; sy++)
                    for (int sx = sx0; sx < sx1 && sx < w; sx++) {
                        const unsigned char* p = &px[((size_t)sy * w + sx) * 3];
                        acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; cnt++;
                    }
                unsigned char* d = &rgba[((size_t)y * k_px + x) * 4];
                for (int k = 0; k < 3; k++) d[k] = (unsigned char)(cnt ? acc[k] / cnt : 0);
                d[3] = 255;
                luma += 0.2126 * d[0] + 0.7152 * d[1] + 0.0722 * d[2];
            }
        luma /= (double)k_px * k_px;
        if (luma < 14.0) { res = 2; break; }
#ifdef PORT_HAVE_PNG
        png_image im;
        memset(&im, 0, sizeof im);
        im.version = PNG_IMAGE_VERSION;
        im.width = k_px; im.height = k_px; im.format = PNG_FORMAT_RGBA;
        const std::string tmp = out + ".tmp";
        if (png_image_write_to_file(&im, tmp.c_str(), 0, rgba.data(), 0, nullptr)) {
            if (rename(tmp.c_str(), out.c_str()) == 0) res = 1;
            else remove(tmp.c_str());
        }
        png_image_free(&im);
#endif
    } while (0);
    for (const std::string& p : all) remove(p.c_str());
    cap.result = res;
}

std::string gate_path() { return shots() + "/gate"; }

bool cap_start(const std::string& id)
{
    if (!available() || cap.st != C_IDLE) return false;
    for (const std::string& p : ppms()) remove(p.c_str());   /* what an earlier gate left */
    FILE* g = fopen(gate_path().c_str(), "w");
    if (!g) return false;
    fclose(g);
    cap.st = C_GATE; cap.t0 = ImGui::GetTime(); cap.id = id; cap.result = 0;
    cap.tries++;
    fprintf(stderr, "[ui] skin picture: %s (try %d)\n", id.c_str(), cap.tries);
    return true;
}

/* Once a frame. Returns true while the capture is busy. */
bool cap_poll()
{
    const double now = ImGui::GetTime();
    if (cap.st == C_GATE) {
        const std::vector<std::string> v = ppms();
        if (!v.empty() && now - cap.t0 > 0.35) {   /* a few frames in: the newest is the one that is whole and settled */
            remove(gate_path().c_str());
            cap.st = C_WORK;
            const std::vector<std::string> v2 = ppms();
            std::thread(work, v2.back(), v2, png_of(cap.id)).detach();
        } else if (now - cap.t0 > 8.0) {
            remove(gate_path().c_str());
            fprintf(stderr, "[ui] skin picture: the backend wrote no frame in 8 s (is the present chain on?)\n");
            cap.st = C_IDLE; cap.result = 3; cap.done_at = now;
        }
    } else if (cap.st == C_WORK && cap.result.load() != 0) {
        const int r = cap.result.load();
        if (r == 2 && cap.tries < 3) { cap.st = C_RETRY; cap.retry_at = now + 1.5; }
        else {
            fprintf(stderr, "[ui] skin picture: %s %s\n", cap.id.c_str(), r == 1 ? "saved" : r == 2 ? "stayed dark" : "failed");
            cap.st = C_IDLE; cap.done_at = now;
            if (r != 1) cap.result = 3;
        }
    } else if (cap.st == C_RETRY && now >= cap.retry_at) {
        cap.st = C_IDLE;
        cap_start(cap.id);
    }
    return cap.st != C_IDLE;
}

/* ---- "tirar prévias": every skin the player can wear, one after the other, then back to the one he had ---- */
struct Batch {
    bool on = false;
    std::vector<std::string> todo;
    std::string orig, cur;
    int stage = 0, total = 0, done = 0, gen0 = 0;
    double t = 0, free_since = 0;
} bt;

/* One skin's turn after a change (or on the spot): wait for the world to settle and the hero to be free, then shoot. */
struct Pend { std::string id; double t = 0, free_since = 0; bool on = false; } pend;

/* ---- the atlas ---- */
struct Atlas { std::vector<std::string> cells; std::atomic<bool> pub{false}; };
Atlas atlases[2];
int builds = 0;                      /* atlases handed over so far */
std::vector<std::string> built_set;  /* the pictures the last one held */
std::atomic<bool> building{false};

void atlas_build(int g, std::vector<std::string> ids, covers::decode_fn dec)
{
    std::vector<std::vector<unsigned char>> px;
    std::vector<std::string> names;
    for (const std::string& id : ids) {
        if ((int)names.size() >= k_cols * k_rows) break;
        std::vector<unsigned char> p; int w = 0, h = 0;
        if (!dec(png_of(id).c_str(), p, w, h) || w != k_px || h != k_px) continue;
        px.push_back(std::move(p)); names.push_back(id);
    }
    if (!names.empty()) {
        const int aw = k_cols * k_px, ah = k_rows * k_px;
        std::vector<unsigned char> at((size_t)aw * ah * 4, 0);
        for (size_t i = 0; i < names.size(); i++) {
            const int cx = (int)(i % k_cols) * k_px, cy = (int)(i / k_cols) * k_px;
            for (int y = 0; y < k_px; y++) memcpy(&at[((size_t)(cy + y) * aw + cx) * 4], &px[i][(size_t)y * k_px * 4], (size_t)k_px * 4);
        }
        rsx_ui_set_image_slot(k_slot[g], at.data(), aw, ah);
        atlases[g].cells = names;
        atlases[g].pub = true;
        fprintf(stderr, "[ui] skin pictures: atlas %d, %d picture(s)\n", g, (int)names.size());
    }
    building = false;
}

/* The pictures on disk among `ids`, in order. */
std::vector<std::string> on_disk(const std::vector<std::string>& ids)
{
    std::vector<std::string> v;
    for (const std::string& id : ids) if (have_png(id)) v.push_back(id);
    return v;
}

/* Hands over an atlas when there is something the last one lacks: the first as soon as the page asks, the second
 * once nothing is being taken for a while. */
void maybe_build(const std::vector<std::string>& ids)
{
    static double t_check = 0;
    const double now = ImGui::GetTime();
    if (building || builds >= 2 || now - t_check < 1.0 || cap.st != C_IDLE || now - cap.done_at < 6.0 || bt.on || pend.on) return;
    t_check = now;
    const std::vector<std::string> have = on_disk(ids);
    if (have.empty() || have == built_set) return;
    covers::decode_fn dec = covers::decoder();
    if (!dec) return;
    building = true;
    built_set = have;
    std::thread(atlas_build, builds, have, dec).detach();
    builds++;
}

/* Where a skin's picture is: the newest atlas that has it. false: none yet. */
bool uv_of(const std::string& id, ImTextureID* tex, ImVec2* a, ImVec2* b)
{
    for (int g = 1; g >= 0; g--) {
        if (!atlases[g].pub.load()) continue;
        const auto& c = atlases[g].cells;
        for (size_t i = 0; i < c.size(); i++) {
            if (c[i] != id) continue;
            int aw = 0, ah = 0;
            void* t = rsx_ui_image_slot(k_slot[g], &aw, &ah);
            if (!t || aw <= 0 || ah <= 0) return false;
            const float u0 = (float)((i % k_cols) * k_px) / aw, v0 = (float)((i / k_cols) * k_px) / ah;
            *tex = (ImTextureID)t; *a = ImVec2(u0, v0); *b = ImVec2(u0 + (float)k_px / aw, v0 + (float)k_px / ah);
            return true;
        }
    }
    return false;
}

}  // namespace skp

const char* skin_label(const char* id)
{
    if (!strcmp(id, "cole_default")) return "Padrão";
    if (!strcmp(id, "cole_gold_amp")) return "Amp dourado";
    if (!strcmp(id, "cole_jbintro")) return "Introdução (JB)";
    if (!strcmp(id, "cole_kessler")) return "Kessler";
    return !strncmp(id, "cole_", 5) ? id + 5 : id;
}
ImU32 skin_color(const char* id)
{
    if (!strcmp(id, "cole_gold_amp")) return IM_COL32(244, 196, 64, 255);
    if (!strcmp(id, "cole_jbintro")) return IM_COL32(110, 232, 190, 255);
    if (!strcmp(id, "cole_kessler")) return IM_COL32(176, 188, 208, 255);
    return uik::k_accent;
}
const char* skin_block_text(int b)
{
    switch (b) {
    case SKIN_BLOCK_SCENE: return "o Cole está numa cena, num diálogo ou no menu do jogo";
    case SKIN_BLOCK_DEAD: return "o Cole está morrendo";
    case SKIN_BLOCK_LOADING: return "o mundo está carregando";
    default: return "um instante";
    }
}

/* Every frame, whatever page is open: results become toasts, and the picture-taking runs (a batch, or the shot that
 * follows a change). */
void skins_poll()
{
    using namespace skp;
    const double now = ImGui::GetTime();
    coop_skin_info sk[8];
    const int n = coop_skins_snapshot(sk, 8);
    std::vector<std::string> ids;
    int cur = -1;
    for (int i = 0; i < n; i++) { ids.push_back(sk[i].name); if (sk[i].current) cur = i; }
    char name[24] = "";
    int gen = 0;
    const int res = coop_skin_result(&gen, name, sizeof name);
    static int seen_gen = 0;
    const bool fresh = gen != seen_gen;
    if (fresh) {
        seen_gen = gen;
        if (res == SKIN_FAILED) { char b[128]; snprintf(b, sizeof b, "Não deu para pôr a skin %s", skin_label(name)); toast(b); }
        else if (!bt.on) { char b[128]; snprintf(b, sizeof b, "Skin aplicada: %s", skin_label(name)); toast(b); }
        if (res != SKIN_FAILED && available() && !have_png(name) && !bt.on) { pend.on = true; pend.id = name; pend.t = now; pend.free_since = 0; }
    }
    const bool busy_cap = cap_poll();

    /* a shot after a change: the world settled, the hero free for a second */
    if (pend.on && !bt.on) {
        const bool free_now = coop_skin_blocker() == SKIN_BLOCK_NONE && cur >= 0 && !strcmp(sk[cur].name, pend.id.c_str());
        if (!free_now) pend.free_since = 0; else if (pend.free_since == 0) pend.free_since = now;
        if (now - pend.t > 60.0) pend.on = false;   /* the hero never came free, or the skin went away */
        else if (!busy_cap && pend.free_since > 0 && now - pend.free_since > 1.2 && now - pend.t > 2.5) { cap.tries = 0; cap_start(pend.id); pend.on = false; }
    }

    /* the batch */
    if (bt.on) {
        char st_name[24];
        const int st = coop_skin_state(st_name, sizeof st_name);
        switch (bt.stage) {
        case 0:   /* next skin, or the way back */
            if (!bt.todo.empty()) {
                bt.cur = bt.todo.front(); bt.todo.erase(bt.todo.begin());
                const bool is_cur = cur >= 0 && bt.cur == sk[cur].name;
                if (is_cur) { bt.stage = 3; bt.t = now; bt.free_since = 0; }
                else { coop_skin_request(bt.cur.c_str()); bt.gen0 = gen; bt.stage = 2; bt.t = now; }
            } else if (cur >= 0 && !bt.orig.empty() && bt.orig != sk[cur].name) {
                coop_skin_request(bt.orig.c_str()); bt.gen0 = gen; bt.stage = 5; bt.t = now;
            } else { bt.on = false; toast("Prévias prontas"); }
            break;
        case 2:   /* waiting for the change (the game may be waiting for a free moment) */
            if (gen != bt.gen0) { bt.stage = res == SKIN_FAILED ? 4 : 3; bt.t = now; bt.free_since = 0; bt.done++; }
            else if (st == SKIN_IDLE || st == SKIN_LOCKED || st == SKIN_UNKNOWN || st == SKIN_SAME) { bt.stage = 4; bt.t = now; }
            else if (now - bt.t > 90.0) { coop_skin_cancel(); bt.stage = 4; bt.t = now; }
            break;
        case 3: {   /* the world settles, the hero is free for a second: shoot */
            const bool on_it = cur >= 0 && bt.cur == sk[cur].name;
            const bool free_now = on_it && coop_skin_blocker() == SKIN_BLOCK_NONE;
            if (!free_now) bt.free_since = 0; else if (bt.free_since == 0) bt.free_since = now;
            if (!busy_cap && bt.free_since > 0 && now - bt.free_since > 1.2 && now - bt.t > 2.5) {
                cap.tries = 0;
                if (cap_start(bt.cur)) bt.stage = 31; else bt.stage = 4;
            } else if (now - bt.t > 40.0) bt.stage = 4;
            break;
        }
        case 31:
            if (!busy_cap) bt.stage = 4;
            break;
        case 4: bt.stage = 0; break;
        case 5:   /* back on the player's own skin */
            if (gen != bt.gen0 || st == SKIN_IDLE) { bt.on = false; toast("Prévias prontas"); }
            else if (now - bt.t > 90.0) { coop_skin_cancel(); bt.on = false; }
            break;
        }
    }
    maybe_build(ids);
}

void skins_batch_start()
{
    using namespace skp;
    coop_skin_info sk[8];
    const int n = coop_skins_snapshot(sk, 8);
    if (n == 0 || bt.on || !available()) return;
    bt = Batch();
    int cur = -1;
    for (int i = 0; i < n; i++) if (sk[i].current) cur = i;
    if (cur >= 0) { bt.orig = sk[cur].name; bt.todo.push_back(sk[cur].name); }
    for (int i = 0; i < n; i++) if (sk[i].open && i != cur) bt.todo.push_back(sk[i].name);
    bt.total = (int)bt.todo.size();
    bt.on = true; bt.stage = 0;
    fprintf(stderr, "[ui] skin pictures: batch of %d\n", bt.total);
}

/* A round arrow button; dir -1 left, +1 right. Not on the pad's focus path: the d-pad and the arrow keys pick. */
bool skin_arrow(const char* id, int dir, float r, bool enabled)
{
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    ImGui::BeginDisabled(!enabled);
    const bool hit = ImGui::InvisibleButton(id, ImVec2(r * 2, r * 2));
    ImGui::EndDisabled();
    ImGui::PopItemFlag();
    const bool hot = ImGui::IsItemHovered() && enabled;
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImVec2 c(p.x + r, p.y + r);
    d->AddCircleFilled(c, r, hot ? uik::alpha(uik::k_accent, 0.35f) : IM_COL32(255, 255, 255, enabled ? 24 : 10));
    d->AddCircle(c, r, uik::alpha(uik::k_accent, hot ? 0.9f : 0.35f), 0, ImGui::GetFontSize() * 0.08f);
    const float a = r * 0.34f, t = ImGui::GetFontSize() * 0.14f;
    const ImU32 col = enabled ? IM_COL32(236, 240, 248, 255) : IM_COL32(120, 128, 140, 255);
    d->AddLine(ImVec2(c.x - dir * a * 0.6f, c.y - a), ImVec2(c.x + dir * a * 0.6f, c.y), col, t);
    d->AddLine(ImVec2(c.x + dir * a * 0.6f, c.y), ImVec2(c.x - dir * a * 0.6f, c.y + a), col, t);
    return hit && enabled;
}

/* ---- the F1 menu's Skins page: Cole's costume while the game runs ----
 * Every skin of the table can be worn (skins_all: the unlock check is lifted in RAM, the save is not touched), at
 * any time: the game's own change reloads the world in place (2-3 s of black, Cole stays where he is), and goes
 * by itself as soon as the hero can be swapped out (coop_ally.h). Left and right pick, the button wears. */
void page_skins()
{
    g_skins_tab_mark();
    using namespace skp;
    const float fs = ImGui::GetFontSize();
    coop_skin_info sk[8];
    const int n = coop_skins_snapshot(sk, 8);
    char asked[24] = "";
    const int st = coop_skin_state(asked, sizeof asked);
    int cur = -1;
    for (int i = 0; i < n; i++) if (sk[i].current) cur = i;
    const bool changing = st == SKIN_ASKED || st == SKIN_CHANGING;
    const bool waiting = st == SKIN_WAITING;
    port_settings& ps = *port_settings_get();

    uik::title_text("SKINS DO COLE", 0.9f, uik::k_accent);
    hint("Troque quando quiser: o mundo recarrega no mesmo lugar. Numa cena, num menu do jogo ou morrendo, a troca espera e sai sozinha.");
    ImGui::Spacing();
    if (n == 0) {
        uik::card_begin("##skinwait", false);
        ImGui::TextUnformatted(changing ? "Trocando a skin..." : "O mundo ainda está carregando, ou o jogo está fora de uma fase.");
        uik::card_end();
        return;
    }
    static int sel = -1;
    static char sel_name[24] = "";
    if (sel < 0 || sel >= n || strcmp(sk[sel].name, sel_name) != 0) {   /* the list changed under us: find the same skin, else the worn one */
        int f = -1;
        for (int i = 0; i < n; i++) if (!strcmp(sk[i].name, sel_name)) f = i;
        sel = f >= 0 ? f : cur >= 0 ? cur : 0;
    }
    {   /* PS3_UI_SKIN_SEL=<id>: start on that skin; PS3_UI_SKIN_AUTO=1 also asks for it after a few seconds;
         * PS3_UI_SKIN_BATCH=1 takes every picture after a few seconds (tests) */
        static bool seeded = false;
        const char* want = getenv("PS3_UI_SKIN_SEL");
        if (!seeded && want && want[0]) {
            seeded = true;
            for (int i = 0; i < n; i++) if (strstr(sk[i].name, want)) sel = i;
        }
        static double t_auto = 0.0; static bool asked_once = false;
        const char* au = getenv("PS3_UI_SKIN_AUTO");
        if (au && au[0] == '1' && !asked_once && !changing && !waiting) {
            if (t_auto == 0.0) t_auto = ImGui::GetTime();
            if (ImGui::GetTime() - t_auto > 4.0) { asked_once = true; coop_skin_request(sk[sel].name); }
        }
        static double t_batch = 0.0; static bool batch_once = false;
        const char* ba = getenv("PS3_UI_SKIN_BATCH");
        if (ba && ba[0] == '1' && !batch_once) {
            if (t_batch == 0.0) t_batch = ImGui::GetTime();
            if (ImGui::GetTime() - t_batch > 5.0) { batch_once = true; skins_batch_start(); }
        }
    }
    if (!changing && !bt.on) {
        const bool l = ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, false);
        const bool r = ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false);
        if (l) sel = (sel + n - 1) % n;
        if (r) sel = (sel + 1) % n;
    }

    const float W = ImGui::GetContentRegionAvail().x, H = fs * 9.4f;
    const ImVec2 p0 = ImGui::GetCursorScreenPos(), p1(p0.x + W, p0.y + H);
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImU32 col = skin_color(sk[sel].name);
    d->AddRectFilled(p0, p1, IM_COL32(255, 255, 255, 10), fs);
    d->AddRectFilledMultiColor(p0, ImVec2(p1.x, p0.y + H * 0.55f), uik::alpha(col, 0.20f), uik::alpha(col, 0.20f), uik::alpha(col, 0.0f), uik::alpha(col, 0.0f));
    d->AddRect(p0, p1, uik::alpha(col, 0.5f), fs, 0, fs * 0.07f);
    /* the picture: Cole in this skin, from the game's own frame; until one is taken, the skin's colour */
    const float side = fs * 4.6f;
    const ImVec2 mid((p0.x + p1.x) * 0.5f, p0.y + fs * 0.5f + side * 0.5f);
    const ImVec2 q0(mid.x - side * 0.5f, mid.y - side * 0.5f), q1(mid.x + side * 0.5f, mid.y + side * 0.5f);
    ImTextureID tex = (ImTextureID)0; ImVec2 uv0, uv1;
    if (uv_of(sk[sel].name, &tex, &uv0, &uv1)) {
        d->AddImageRounded(tex, q0, q1, uv0, uv1, IM_COL32_WHITE, fs * 0.8f);
    } else {
        d->AddRectFilled(q0, q1, uik::alpha(col, 0.16f), fs * 0.8f);
        d->AddCircleFilled(mid, fs * 1.4f, uik::alpha(col, 0.55f));
        const char* nt = have_png(sk[sel].name) ? "prévia no próximo início" : available() ? "sem prévia ainda" : "prévias desligadas";
        const ImVec2 ts = ImGui::CalcTextSize(nt);
        d->AddText(ImVec2(mid.x - ts.x * 0.5f, q1.y - fs * 1.6f), IM_COL32(170, 178, 190, 255), nt);
    }
    d->AddRect(q0, q1, uik::alpha(col, 0.7f), fs * 0.8f, 0, fs * 0.1f);
    ImFont* tf = (ImFont*)rsx_ui_title_font();
    const char* name = skin_label(sk[sel].name);
    const float ns = fs * 1.5f;
    const ImVec2 nsz = tf ? tf->CalcTextSizeA(ns, 1e9f, 0, name) : ImGui::CalcTextSize(name);
    const float ny = q1.y + fs * 0.3f;
    if (tf) d->AddText(tf, ns, ImVec2(mid.x - nsz.x * 0.5f, ny), IM_COL32(244, 247, 252, 255), name);
    else d->AddText(ImVec2(mid.x - nsz.x * 0.5f, ny), IM_COL32(244, 247, 252, 255), name);
    const char* tag = sk[sel].current ? "EM USO" : sk[sel].owned ? "DESBLOQUEADA" : sk[sel].open ? "LIBERADA" : "BLOQUEADA";
    const ImU32 tag_col = sk[sel].current ? uik::k_accent : sk[sel].open ? uik::k_ok : uik::k_warn;
    const ImVec2 tsz = ImGui::CalcTextSize(tag);
    const ImVec2 tp(mid.x - tsz.x * 0.5f - fs * 0.6f, ny + ns * 1.1f);
    d->AddRectFilled(tp, ImVec2(tp.x + tsz.x + fs * 1.2f, tp.y + tsz.y + fs * 0.4f), uik::alpha(tag_col, 0.2f), fs);
    d->AddText(ImVec2(tp.x + fs * 0.6f, tp.y + fs * 0.2f), tag_col, tag);
    for (int i = 0; i < n; i++) {   /* where in the row */
        const float x = mid.x + (i - (n - 1) * 0.5f) * fs * 1.1f, y = p1.y - fs * 0.8f;
        d->AddCircleFilled(ImVec2(x, y), i == sel ? fs * 0.28f : fs * 0.2f, i == sel ? col : IM_COL32(255, 255, 255, 60));
    }
    const float ar = fs * 1.4f;
    ImGui::SetCursorScreenPos(ImVec2(p0.x + fs * 1.0f, mid.y - ar));
    if (skin_arrow("##skinprev", -1, ar, !changing && !bt.on && n > 1)) sel = (sel + n - 1) % n;
    ImGui::SetCursorScreenPos(ImVec2(p1.x - fs * 1.0f - ar * 2, mid.y - ar));
    if (skin_arrow("##skinnext", 1, ar, !changing && !bt.on && n > 1)) sel = (sel + 1) % n;
    ImGui::SetCursorScreenPos(ImVec2(p0.x, p1.y + fs * 0.8f));

    const bool can = !changing && !bt.on && !sk[sel].current && sk[sel].open;
    snprintf(sel_name, sizeof sel_name, "%s", sk[sel].name);
    if (primary_btn_skin("USAR ESTA SKIN", can)) coop_skin_request(sk[sel].name);
    ImGui::SameLine();
    if (changing) ImGui::TextUnformatted("Trocando a skin: o mundo recarrega...");
    else if (waiting) {
        ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "Na fila (%s).", skin_block_text(coop_skin_blocker()));
        ImGui::SameLine();
        if (ImGui::Button("Cancelar a troca")) coop_skin_cancel();
    }
    else if (st == SKIN_LOCKED || !sk[sel].open) ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f), "O save não liberou essa skin: ligue a opção abaixo.");
    else if (sk[sel].current) ImGui::TextDisabled("O Cole já está com essa skin.");
    else ImGui::TextDisabled("Setas escolhem; o botão veste.");

    bool all = coop_skins_all() != 0;
    if (ImGui::Checkbox("Liberar todas as skins (vale na hora, não mexe no save)", &all)) {
        coop_skins_set_all(all); ps.coop_skins_all = all ? 1 : 0; save();
    }
    if (!available()) {
        ImGui::TextDisabled("Prévias desligadas ([coop] skin_previews = 0, ou outro programa já usa a captura de quadros do vídeo).");
    } else if (bt.on) {
        ImGui::Text("Tirando as prévias: %d de %d...", std::min(bt.total, bt.total - (int)bt.todo.size()), bt.total);
        if (ImGui::Button("Parar")) { bt.on = false; coop_skin_cancel(); }
    } else {
        if (ImGui::Button("Tirar as prévias de todas as skins")) skins_batch_start();
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Veste cada skin, fotografa o Cole e volta para a atual.");
    }
}
#endif

void page_controller(port_settings& s)
{
    SDL_GameController* gc = nullptr;
    for (int i = 0; i < SDL_NumJoysticks() && !gc; i++)
        if (SDL_IsGameController(i)) gc = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i));
    const char* name = gc ? SDL_GameControllerName(gc) : nullptr;
    ImGui::Text("Controle: %s", name ? name : "nenhum encontrado (conecte antes de abrir o jogo)");
    if (gc) {
        static const struct { SDL_GameControllerButton b; const char* n; } k[] = {
            { SDL_CONTROLLER_BUTTON_A, "Xis/A" }, { SDL_CONTROLLER_BUTTON_B, "Bola/B" },
            { SDL_CONTROLLER_BUTTON_X, "Quadrado/X" }, { SDL_CONTROLLER_BUTTON_Y, "Triângulo/Y" },
            { SDL_CONTROLLER_BUTTON_LEFTSHOULDER, "L1" }, { SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, "R1" },
            { SDL_CONTROLLER_BUTTON_BACK, "Select" }, { SDL_CONTROLLER_BUTTON_START, "Start" },
            { SDL_CONTROLLER_BUTTON_LEFTSTICK, "L3" }, { SDL_CONTROLLER_BUTTON_RIGHTSTICK, "R3" },
        };
        std::string held;
        for (const auto& e : k)
            if (SDL_GameControllerGetButton(gc, e.b)) { held += held.empty() ? "" : "  "; held += e.n; }
        ImGui::Text("Apertados: %s", held.empty() ? "nenhum" : held.c_str());
    }
    ImGui::Separator();
    if (ImGui::Button("Abrir pasta dos saves")) open_folder(saves_dir());
    ImGui::SameLine();
    if (ImGui::Button("Fazer backup dos saves")) backup_saves();
    ImGui::SameLine();
    if (ImGui::Button("Abrir pasta dos logs")) open_folder("work/runs");
    if (!g_last_backup.empty()) hint(g_last_backup.c_str());
    hint("Continuar, jogo novo e carregar ficam no menu da tela inicial do port; dentro do jogo, "
         "em Start > Dados salvos.");
    ImGui::Separator();
    bool b = s.skip_launcher;
    if (ImGui::Checkbox("Pular a tela de opções ao abrir o jogo (F1 abre no jogo)", &b)) { s.skip_launcher = b; save(); }
}

/* A pad control by the name cellPad gives it, in the menu's words. */
const char* kbm_action_label(const char* a)
{
    static const struct { const char* a; const char* t; } k[] = {
        { "CROSS", "Xis" }, { "CIRCLE", "Bola" }, { "SQUARE", "Quadrado" }, { "TRIANGLE", "Triângulo" },
        { "START", "Start" }, { "SELECT", "Select" },
        { "UP", "Direcional: cima" }, { "DOWN", "Direcional: baixo" },
        { "LEFT", "Direcional: esquerda" }, { "RIGHT", "Direcional: direita" },
        { "LS_UP", "Andar: frente" }, { "LS_DOWN", "Andar: trás" },
        { "LS_LEFT", "Andar: esquerda" }, { "LS_RIGHT", "Andar: direita" },
        { "RS_UP", "Câmera: cima" }, { "RS_DOWN", "Câmera: baixo" },
        { "RS_LEFT", "Câmera: esquerda" }, { "RS_RIGHT", "Câmera: direita" },
        { "WALK", "Andar devagar" },
    };
    for (const auto& e : k)
        if (!strcmp(e.a, a)) return e.t;
    return a;   /* L1, R1, L2, R2, L3, R3 */
}

/* A key by the name cellPad gives it, where the menu's words differ. */
const char* kbm_key_label(const char* key)
{
    static const struct { const char* k; const char* t; } m[] = {
        { "MouseLeft", "Mouse: esquerdo" }, { "MouseRight", "Mouse: direito" },
        { "MouseMiddle", "Mouse: meio" }, { "Mouse4", "Mouse: lateral 1" }, { "Mouse5", "Mouse: lateral 2" },
        { "WheelUp", "Roda: para cima" }, { "WheelDown", "Roda: para baixo" },
        { "Space", "Espaço" }, { "LShift", "Shift esquerdo" }, { "LCtrl", "Ctrl esquerdo" },
        { "Up", "Seta para cima" }, { "Down", "Seta para baixo" },
        { "Left", "Seta para a esquerda" }, { "Right", "Seta para a direita" },
    };
    for (const auto& e : m)
        if (!strcmp(e.k, key)) return e.t;
    return key;
}

/* The rows of the rebinding table, in the order a player looks for them. */
const char* const k_kbm_rows[] = {
    "LS_UP", "LS_DOWN", "LS_LEFT", "LS_RIGHT", "WALK",
    "CROSS", "CIRCLE", "SQUARE", "TRIANGLE", "L1", "R1", "L2", "R2", "L3", "R3",
    "UP", "DOWN", "LEFT", "RIGHT", "START", "SELECT",
    "RS_UP", "RS_DOWN", "RS_LEFT", "RS_RIGHT",
};

/* A rebinding under way: waiting for the key that does `action`, in place of
 * `replace` ("" adds a key). */
struct {
    const char* action = nullptr;
    std::string replace, warn;
} g_kbm_cap;
std::string g_kbm_note;        /* what the last change did, under the buttons */

/* One change to the layout ("Key=ACTION ..."), applied now and saved. The
 * map in the settings stays what cellPad reports, only what differs from the
 * default. */
bool kbm_edit(port_settings& s, const std::string& edit)
{
    cellPad_kbm_set_map((std::string(s.kbm_map) + " " + edit).c_str());
    char out[sizeof s.kbm_map];
    if (cellPad_kbm_get_map(out, sizeof out) < 0) {
        cellPad_kbm_set_map(s.kbm_map);
        g_kbm_note = "Teclas trocadas demais para gravar: restaure o padrão de alguma.";
        return false;
    }
    memcpy(s.kbm_map, out, sizeof out);
    save();
    return true;
}

void kbm_capture_begin(const char* action, const std::string& replace)
{
    g_kbm_cap.action = action;
    g_kbm_cap.replace = replace;
    g_kbm_cap.warn.clear();
    g_kbm_note.clear();
    rsx_ui_capture_input(1);
}

void kbm_capture_end()
{
    g_kbm_cap.action = nullptr;
    rsx_ui_capture_input(0);
    ImGui::CloseCurrentPopup();
}

/* A key, a mouse button or the wheel answers. Modal, so that nothing behind
 * it can be clicked. Circle on the pad cancels on its release: its press
 * would also be the start screen's "back" once this has closed. */
void kbm_capture_popup(port_settings& s)
{
    if (!g_kbm_cap.action) return;
    static const char* const id = "Trocar tecla";
    if (!ImGui::IsPopupOpen(id)) ImGui::OpenPopup(id);
    const ImVec2 c = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(c, ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal(id, nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove |
                                             ImGuiWindowFlags_NoSavedSettings))
        return;
    ImGui::Text("Aperte a tecla ou o botão do mouse para: %s", kbm_action_label(g_kbm_cap.action));
    if (!g_kbm_cap.warn.empty()) ImGui::TextUnformatted(g_kbm_cap.warn.c_str());
    ImGui::TextDisabled("Esc cancela");
    const int code = rsx_ui_captured_input();
    char key[32];
    if (code == SDL_SCANCODE_ESCAPE || ImGui::IsKeyReleased(ImGuiKey_GamepadFaceRight)) {
        kbm_capture_end();
    } else if (code == SDL_SCANCODE_F1) {
        g_kbm_cap.warn = "F1 abre o menu: escolha outra tecla.";
    } else if (code >= 0 && !cellPad_kbm_code_name(code, key, sizeof key)) {
        g_kbm_cap.warn = "Essa tecla não pode ser usada: escolha outra.";
    } else if (code >= 0) {
        /* A key does one thing: if it did another, it moves here. */
        std::string was;
        char k[32];
        for (int i = 0;; i++) {
            const char* a = cellPad_kbm_binding(i, k, sizeof k);
            if (!a) break;
            if (!strcmp(k, key) && strcmp(a, g_kbm_cap.action)) was = a;
        }
        std::string edit;
        if (!g_kbm_cap.replace.empty() && g_kbm_cap.replace != key) edit = g_kbm_cap.replace + "=NONE ";
        edit += std::string(key) + "=" + g_kbm_cap.action;
        if (kbm_edit(s, edit) && !was.empty())
            g_kbm_note = std::string(kbm_key_label(key)) + " saiu de \"" + kbm_action_label(was.c_str()) + "\".";
        kbm_capture_end();
    }
    ImGui::EndPopup();
}

/* One row per action, whether or not it has a key: click a key to change it,
 * x to take it off, + to add another. */
void kbm_table(port_settings& s)
{
    struct Bound { std::string key; std::string action; };
    std::vector<Bound> all;
    char key[32];
    for (int i = 0;; i++) {
        const char* a = cellPad_kbm_binding(i, key, sizeof key);
        if (!a) break;
        all.push_back({ key, a });
    }
    const float fs = ImGui::GetFontSize();
    const ImGuiStyle& st = ImGui::GetStyle();
    const float gap = fs * 0.5f, pad = fs * 0.4f;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(pad, fs * 0.12f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(st.ItemSpacing.x, fs * 0.25f));
    for (const char* a : k_kbm_rows) {
        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(kbm_action_label(a));
        ImGui::TableSetColumnIndex(1);
        ImGui::PushID(a);
        const float room = ImGui::GetContentRegionAvail().x;
        float used = 0.0f;
        const auto place = [&](float w) {   /* on this line if it fits, else the next */
            if (used > 0.0f && used + gap + w <= room) { ImGui::SameLine(0.0f, gap); used += gap + w; }
            else used = w;
        };
        const float x_w = ImGui::CalcTextSize("x").x + pad * 2.0f;
        for (const Bound& b : all) {
            if (b.action != a) continue;
            const char* label = kbm_key_label(b.key.c_str());
            place(ImGui::CalcTextSize(label).x + pad * 2.0f + 2.0f + x_w);
            ImGui::PushID(b.key.c_str());
            if (ImGui::Button(label)) kbm_capture_begin(a, b.key);
            ImGui::SameLine(0.0f, 2.0f);
            if (ImGui::Button("x")) { g_kbm_note.clear(); kbm_edit(s, b.key + "=NONE"); }
            ImGui::PopID();
        }
        place(ImGui::CalcTextSize("+").x + pad * 2.0f);
        if (ImGui::Button("+")) kbm_capture_begin(a, "");
        ImGui::PopID();
    }
    ImGui::PopStyleVar(2);
}

void page_kbm_options(port_settings& s)
{
    bool b = s.kbm;
    pin_begin(PORT_PIN_KBM);
    if (ImGui::Checkbox("Jogar com teclado e mouse", &b)) { s.kbm = b; cellPad_kbm_set_enabled(b); save(); }
    pin_end(PORT_PIN_KBM);
    ImGui::BeginDisabled(!s.kbm);
    /* Live; saved once a slider is let go, not on every step. */
    float sens = s.kbm_sens / 100.0f;
    pin_begin(PORT_PIN_KBM_SENS);
    if (ImGui::SliderFloat("Sensibilidade do mouse", &sens, 0.10f, 5.00f, "%.2f",
                           ImGuiSliderFlags_Logarithmic | ImGuiSliderFlags_AlwaysClamp)) {
        s.kbm_sens = (int)lroundf(sens * 100.0f);
        cellPad_kbm_set_sensitivity(s.kbm_sens / 100.0f);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    pin_end(PORT_PIN_KBM_SENS);
    b = s.kbm_invert_y;
    pin_begin(PORT_PIN_KBM_INVERT_Y);
    if (ImGui::Checkbox("Inverter o eixo vertical", &b)) { s.kbm_invert_y = b; cellPad_kbm_set_invert_y(b); save(); }
    pin_end(PORT_PIN_KBM_INVERT_Y);
    int dz = s.kbm_deadzone;
    pin_begin(PORT_PIN_KBM_DEADZONE);
    if (ImGui::SliderInt("Início do giro", &dz, 0, 60, "%d%%", ImGuiSliderFlags_AlwaysClamp)) {
        s.kbm_deadzone = dz;
        cellPad_kbm_set_deadzone(dz / 100.0f);
    }
    if (ImGui::IsItemDeactivatedAfterEdit()) save();
    pin_end(PORT_PIN_KBM_DEADZONE);
    ImGui::EndDisabled();
    /* The icons of the game's prompts ("Segure R1 ..."): outside the keyboard switch, a
     * player on a pad can still pick "keys" to see them. */
    {
        static const char* const names[] = { "Automático (o último usado)", "Botões do PlayStation", "Teclas e mouse" };
        int pm = s.kbm_prompts >= 0 && s.kbm_prompts <= 2 ? s.kbm_prompts : 0;
        pin_begin(PORT_PIN_KBM_PROMPTS);
        if (ImGui::Combo("Ícones dos botões na tela", &pm, names, 3)) {
            s.kbm_prompts = pm;
            cellPad_prompt_set_mode(pm);
            save();
        }
        pin_end(PORT_PIN_KBM_PROMPTS);
    }
    hint("O mouse faz o papel do analógico direito: a câmera gira na velocidade do próprio jogo, "
         "ainda sem mira 1:1. \"Início do giro\" é onde o analógico começa no menor movimento: "
         "suba se o mouse devagar não mexe a câmera, desça se ela dá tranco. O mouse é capturado "
         "no primeiro clique ou tecla dentro do jogo; Alt+Tab e F1 soltam. Funciona junto com o "
         "controle.");
}

void page_kbm_keys(port_settings& s)
{
    hint("Clique numa tecla para trocá-la; + acrescenta outra e x tira. Vale na hora.");
    const bool locked = !s.kbm || pinned(PORT_PIN_KBM_MAP);
    ImGui::BeginDisabled(locked);
    if (ImGui::Button("Restaurar teclas padrão")) {
        g_kbm_note.clear();
        cellPad_kbm_set_map("");
        s.kbm_map[0] = 0;
        save();
    }
    ImGui::EndDisabled();
    if (pinned(PORT_PIN_KBM_MAP) && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
        ImGui::SetTooltip("Definido por uma variável de ambiente (play.sh ou o terminal)");
    if (!g_kbm_note.empty()) { ImGui::SameLine(); ImGui::TextUnformatted(g_kbm_note.c_str()); }
    /* The layout as cellPad has it (the default plus [keyboard] map). It
     * scrolls inside what is left above the menu's bottom row. */
    const float fs = ImGui::GetFontSize();
    const float h = ImGui::GetContentRegionAvail().y - fs * 3.6f;
    if (h >= fs * 3.0f) {
        if (ImGui::BeginChild("kbm_keys", ImVec2(0, h), ImGuiChildFlags_Borders)) {
            ImGui::BeginDisabled(locked);
            if (ImGui::BeginTable("kbm_map", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
                ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthStretch, 1.0f);
                ImGui::TableSetupColumn("##keys", ImGuiTableColumnFlags_WidthStretch, 2.0f);
                kbm_table(s);
                ImGui::EndTable();
            }
            ImGui::EndDisabled();
        }
        ImGui::EndChild();
    }
    kbm_capture_popup(s);
}

void page_kbm(port_settings& s)
{
    if (!ImGui::BeginTabBar("kbm_pages")) return;
    if (ImGui::BeginTabItem("Mouse")) { page_kbm_options(s); ImGui::EndTabItem(); }
    if (ImGui::BeginTabItem("Teclas")) { page_kbm_keys(s); ImGui::EndTabItem(); }
    ImGui::EndTabBar();
}

/* The mods as the next start will take them: the folders handed to the file layer, the
 * built-in switches and the co-op characters. Compared with the one at start. */
std::string g_mods_boot, g_mods_now;
std::string mods_signature(const port_settings& s)
{
    std::string t = modfmt::roots_env(&s) + "|";
    for (const char* k : { "remaster", "upscale", "coop" }) { const char* v = port_mod_opt("mods", k); t += std::string(v ? v : "-") + ","; }
    for (const char* k : { "method", "quality" }) { const char* v = port_mod_opt("mod.upscale", k); t += std::string(v ? v : "-") + ","; }
    t += std::to_string(s.mod_coop_chars) + "," + s.coop_p2_char + "," + s.coop_p2_skin + "," + s.coop_p1_skin + "," + s.coop_p2_powers;
    return t;
}

/* What changed since the game started and needs a restart. */
std::string restart_note(const port_settings& s)
{
    std::string n;
    auto add = [&](const char* w) { n += n.empty() ? "" : ", "; n += w; };
    { static unsigned f; if (!(f++ % 30) || g_mods_now.empty()) g_mods_now = mods_signature(s); }
    if (g_mods_now != g_mods_boot) add("mods");
    if (s.scale != g_boot.scale) add("resolução");
    if (s.display != g_boot.display || strcmp(s.display_name, g_boot.display_name)) add("monitor");
    if (strcmp(s.voice, g_boot.voice) || strcmp(s.text, g_boot.text)) add("idioma");
    if (s.record_thread != g_boot.record_thread) add("thread de gravação");
    if (s.ultrawide != g_boot.ultrawide) add("ultrawide");
    return n;
}

bool g_skins_tab = false;   /* the Skins tab was drawn last frame: the menu steps aside so Cole stays in view */
void g_skins_tab_mark() { g_skins_tab = true; }

void draw_menu()
{
    port_settings& s = *port_settings_get();
    ImGuiIO& io = ImGui::GetIO();
    const bool skins_view = g_skins_tab;
    g_skins_tab = false;
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, skins_view ? 45 : 150));
    const float fs = ImGui::GetFontSize();
    if (skins_view) ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.03f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.0f, 0.5f));
    else ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(fs * 38.0f < io.DisplaySize.x * 0.92f ? fs * 38.0f : io.DisplaySize.x * 0.92f,
                                    (skins_view ? fs * 30.0f : fs * 28.0f) < io.DisplaySize.y * 0.9f ? (skins_view ? fs * 30.0f : fs * 28.0f) : io.DisplaySize.y * 0.9f),
                             ImGuiCond_Always);
    ImGui::Begin("inFAMOUS 2  ·  Opções", nullptr,
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::BeginTabBar("pages")) {
        if (ImGui::BeginTabItem("Vídeo")) { page_video(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Idioma")) { page_language(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Desempenho")) { page_performance(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Mods", nullptr, mods_tab_flags())) { page_mods(s); ImGui::EndTabItem(); }
#ifdef INFAMOUS_COOP
        if (ImGui::BeginTabItem("Skins", nullptr, skins_tab_flags())) { page_skins(); ImGui::EndTabItem(); }
#endif
        if (ImGui::BeginTabItem("Controle e saves")) { page_controller(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Teclado e mouse")) { page_kbm(s); ImGui::EndTabItem(); }
#ifdef INFAMOUS_COOP
        if (coop_mod_on() && ImGui::BeginTabItem("Online")) { net_panel_body(); ImGui::EndTabItem(); }
#endif
        ImGui::EndTabBar();
    }
    const std::string note = restart_note(s);
    ImGui::SetCursorPosY(ImGui::GetWindowHeight() - fs * 3.2f);
    ImGui::Separator();
    if (!note.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
        ImGui::Text("Reinicie o jogo para aplicar: %s.", note.c_str());
        ImGui::PopStyleColor();
        ImGui::SameLine();
    }
    /* Escape opens this menu now, so quitting is here, behind a second click:
     * whatever the game has not saved is lost. */
    static bool quit_armed = false;
    if (!rsx_ui_menu_open()) quit_armed = false;
    ImGui::SetCursorPosX(ImGui::GetWindowWidth() - fs * (quit_armed ? 22.0f : 14.5f));
    if (ImGui::Button(quit_armed ? "Sair sem salvar? Confirmar" : "Sair do jogo")) {
        if (quit_armed) { port_log_drain(); _Exit(0); }
        quit_armed = true;
    }
    ImGui::SameLine();
    if (ImGui::Button("Fechar  (F1)")) { quit_armed = false; rsx_ui_set_menu_open(0); }
    ImGui::End();
}

void draw_fps()
{
    const ImGuiIO& io = ImGui::GetIO();
    const char* t = nullptr;
    char b[32];
    snprintf(b, sizeof b, "%.0f fps", g_fps);
    t = b;
    const ImVec2 sz = ImGui::CalcTextSize(t);
    const ImVec2 p(io.DisplaySize.x - sz.x - 18.0f, 12.0f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    dl->AddRectFilled(ImVec2(p.x - 8, p.y - 4), ImVec2(p.x + sz.x + 8, p.y + sz.y + 4), IM_COL32(0, 0, 0, 150), 6.0f);
    dl->AddText(p, IM_COL32(120, 220, 255, 255), t);
}

/* The saves, as the "Game" page lists them. */
struct SaveInfo { std::string dir, title, detail, when; time_t mtime; };
std::vector<SaveInfo> g_saves;
bool g_saves_read = false;
int g_choice = -1;             /* -1 continue as the game does, -2 its title screen, else g_saves[i] */

/* One string from a PARAM.SFO: the console's binary one (little-endian
 * header and index, UTF-8 data), or the "KEY=value" lines cellSaveData
 * writes, where a line with no '=' continues the value above it. */
std::string sfo_field(const std::vector<unsigned char>& d, const char* key)
{
    if (d.size() < 4 || memcmp(d.data(), "\0PSF", 4)) {
        const std::string t(d.begin(), d.end()), k = std::string(key) + "=";
        std::string v;
        bool in = false;
        for (size_t a = 0; a < t.size();) {
            size_t b = t.find('\n', a);
            if (b == std::string::npos) b = t.size();
            const std::string line = t.substr(a, b - a);
            if (!line.compare(0, k.size(), k)) { v = line.substr(k.size()); in = true; }
            else if (in && line.find('=') == std::string::npos) v += "\n" + line;
            else if (in) break;
            a = b + 1;
        }
        return v;
    }
    auto u32 = [&](size_t o) { return o + 4 <= d.size() ? (unsigned)d[o] | (unsigned)d[o + 1] << 8 |
                                                         (unsigned)d[o + 2] << 16 | (unsigned)d[o + 3] << 24 : 0u; };
    auto u16 = [&](size_t o) { return o + 2 <= d.size() ? (unsigned)d[o] | (unsigned)d[o + 1] << 8 : 0u; };
    if (d.size() < 20 || memcmp(d.data(), "\0PSF", 4)) return {};
    const unsigned keys = u32(8), data = u32(12), n = u32(16);
    for (unsigned i = 0; i < n && 20 + i * 16 + 16 <= d.size(); i++) {
        const size_t e = 20 + (size_t)i * 16;
        const size_t ko = keys + u16(e), dl = u32(e + 4), dof = data + u32(e + 12);
        if (ko >= d.size() || dof + dl > d.size()) continue;
        if (strcmp((const char*)d.data() + ko, key)) continue;
        std::string v((const char*)d.data() + dof, dl);
        v.resize(strnlen(v.c_str(), v.size()));
        return v;
    }
    return {};
}

void read_saves()
{
    g_saves.clear();
    DIR* dir = opendir(saves_dir());
    if (!dir) return;
    while (dirent* e = readdir(dir)) {
        if (e->d_name[0] == '.') continue;
        const std::string sfo = std::string(saves_dir()) + "/" + e->d_name + "/PARAM.SFO";
        struct stat st;
        if (strlen(e->d_name) >= 32 || stat(sfo.c_str(), &st) != 0) continue;
        FILE* f = fopen(sfo.c_str(), "rb");
        if (!f) continue;
        std::vector<unsigned char> d(st.st_size > 0 && st.st_size < 65536 ? (size_t)st.st_size : 0);
        const size_t got = d.empty() ? 0 : fread(d.data(), 1, d.size(), f);
        fclose(f);
        d.resize(got);
        SaveInfo si;
        si.dir = e->d_name;
        si.title = sfo_field(d, "SUB_TITLE");
        si.detail = sfo_field(d, "DETAIL");
        si.detail = si.detail.substr(0, si.detail.find('\n'));
        if (si.title.empty()) si.title = si.dir;
        si.mtime = st.st_mtime;
        char when[32];
        strftime(when, sizeof when, "%d/%m %H:%M", localtime(&si.mtime));
        si.when = when;
        g_saves.push_back(si);
    }
    closedir(dir);
    std::sort(g_saves.begin(), g_saves.end(), [](const SaveInfo& a, const SaveInfo& b) { return a.mtime > b.mtime; });
}

/* This binary again with `env`. Returns only on failure. */
void exec_self(char** env)
{
    fflush(stderr); fflush(stdout);
    /* The binary's own path, not /proc/self/exe: the process keeps
     * its name (MyGameRecomp), which play.sh and the scripts look for. */
#ifdef _WIN32
    win_restart(g_argv, env);
#else
    port_log_restore();
    char self[4096];
    const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n > 0) { self[n] = 0; execve(self, g_argv, env); }
    execve("/proc/self/exe", g_argv, env);
#endif
}

/* "Play": boot, or start the process again when an option that only takes
 * effect at start changed here, starting where the menu says (g_choice). */
void play()
{
    port_settings& s = *port_settings_get();
    save();
    const bool title = g_choice == -2;
    const bool other = g_choice >= 0 && g_choice < (int)g_saves.size();
    /* No backup, no changing where it starts: the next autosave would write
     * over the newest save with nothing to go back to. The screen stays. */
    if ((title || other) && !backup_saves()) {
        fprintf(stderr, "[ui] the saves could not be backed up: starting where the game would\n");
        g_backup_failed = true;
        return;
    }
    static std::string extra;
    if (title) {
        fprintf(stderr, "[ui] the game's title screen (%s)\n", g_last_backup.c_str());
        extra = "PS3_SAVEDATA_TITLE=1";
    } else if (other) {
        fprintf(stderr, "[ui] continuing %s (%s)\n", g_saves[g_choice].dir.c_str(), g_last_backup.c_str());
        extra = "PS3_SAVEDATA_LOAD=" + g_saves[g_choice].dir;
    }
    if (!restart_note(s).empty() && g_argv) {
        fprintf(stderr, "[ui] starting again with the new settings\n");
        if (char** env = port_settings_restart_env(extra.empty() ? nullptr : extra.c_str())) {
            exec_self(env);
            free(env);
        }
        fprintf(stderr, "[ui] could not start again: the old settings stay for this run\n");
    }
    if (title) g_savedata_title = 1;
    if (other) snprintf(g_savedata_load, sizeof g_savedata_load, "%s", g_saves[g_choice].dir.c_str());
    g_start = false;
    rsx_ui_set_modal(0);
    rsx_ui_set_menu_open(0);
    ui_visible_refresh();
    g_go = 1;
}

/* The start screen: a game's main menu. inFAMOUS 2 has none of its own --
 * with a save it continues it, without one it shows its new-game screen -- so
 * this is that menu, over the disc's own picture (PIC1.PNG). Continue, a new
 * game (the game's own new-game screen), load a save, the port's options,
 * quit. A pad moves through it as a keyboard or a mouse does. */
enum MenuPage { MENU_MAIN, MENU_LOAD, MENU_NEW, MENU_MODS, MENU_OPTIONS };
MenuPage g_page = MENU_MAIN;
bool g_page_focus = true;      /* focus the page's first item on its first frame */
double g_page_t0 = 0.0;        /* when the page was entered: the rows slide in from here */
int g_page_epoch = 0;          /* bumped on every page change: row animations start from their state then */
int g_row_i = 0;               /* row counter of this frame, for the staggered entry */

const ImU32 k_accent = uik::k_accent;
const ImU32 k_red = uik::k_red;
ImU32 col_a(ImU32 c, float a) { return uik::alpha(c, a); }                 /* c with its alpha multiplied by a */
ImU32 col_mix(ImU32 a, ImU32 b, float t) { return uik::mix(a, b, t); }
float ease_out(float x) { x = x < 0 ? 0 : x > 1 ? 1 : x; return 1 - (1 - x) * (1 - x) * (1 - x); }

/* Entry of row n of this page: 0..1, each row a little after the one above. */
float row_entry(int n)
{
    return ease_out((float)((ImGui::GetTime() - g_page_t0 - n * 0.045) / 0.3));
}

enum MenuIcon { MI_PLAY, MI_NEW, MI_LOAD, MI_MODS, MI_GEAR, MI_POWER, MI_BACK };

/* Icons from lines and circles: sharp at any resolution, no image files. */
void menu_icon(MenuIcon k, ImVec2 c, float s, ImU32 col)
{
    ImDrawList* d = ImGui::GetWindowDrawList();
    const float t = s * 0.13f > 1.0f ? s * 0.13f : 1.0f;
    auto P = [&](float x, float y) { return ImVec2(c.x + x * s, c.y + y * s); };
    switch (k) {
    case MI_PLAY:
        d->AddTriangleFilled(P(-0.28f, -0.42f), P(-0.28f, 0.42f), P(0.46f, 0.0f), col);
        break;
    case MI_NEW:
        d->AddLine(P(0, -0.42f), P(0, 0.42f), col, t * 1.2f);
        d->AddLine(P(-0.42f, 0), P(0.42f, 0), col, t * 1.2f);
        break;
    case MI_LOAD:
        d->AddRect(P(-0.46f, -0.3f), P(0.46f, 0.34f), col, s * 0.1f, 0, t);
        d->AddLine(P(-0.46f, -0.1f), P(0.46f, -0.1f), col, t);
        d->AddRectFilled(P(-0.46f, -0.44f), P(-0.08f, -0.3f), col, s * 0.05f);
        break;
    case MI_MODS:   /* three blocks and a fourth set apart: a kit of parts */
        d->AddRect(P(-0.46f, -0.46f), P(-0.06f, -0.06f), col, s * 0.06f, 0, t);
        d->AddRect(P(0.06f, -0.46f), P(0.46f, -0.06f), col, s * 0.06f, 0, t);
        d->AddRect(P(-0.46f, 0.06f), P(-0.06f, 0.46f), col, s * 0.06f, 0, t);
        d->AddRectFilled(P(0.08f, 0.08f), P(0.46f, 0.46f), col, s * 0.06f);
        break;
    case MI_GEAR:
        d->AddCircle(c, s * 0.2f, col, 16, t);
        for (int i = 0; i < 8; i++) {
            const float a = i * 0.785398f;
            d->AddLine(P(cosf(a) * 0.32f, sinf(a) * 0.32f), P(cosf(a) * 0.5f, sinf(a) * 0.5f), col, t * 1.4f);
        }
        d->AddCircle(c, s * 0.36f, col, 24, t);
        break;
    case MI_POWER:
        d->PathArcTo(c, s * 0.4f, -1.0f, 4.14f, 20);
        d->PathStroke(col, 0, t);
        d->AddLine(P(0, -0.5f), P(0, -0.08f), col, t * 1.2f);
        break;
    case MI_BACK:
        d->AddLine(P(0.3f, 0), P(-0.4f, 0), col, t * 1.1f);
        d->AddLine(P(-0.4f, 0), P(-0.1f, -0.3f), col, t * 1.1f);
        d->AddLine(P(-0.4f, 0), P(-0.1f, 0.3f), col, t * 1.1f);
        break;
    }
}

/* "Completo: 24%" in a save's detail line -> 24, or -1. */
float save_pct(const std::string& detail)
{
    const size_t pc = detail.find('%');
    if (pc == std::string::npos || pc == 0) return -1.0f;
    size_t a = pc;
    while (a > 0 && isdigit((unsigned char)detail[a - 1])) a--;
    if (a == pc) return -1.0f;
    const long v = strtol(detail.substr(a, pc - a).c_str(), nullptr, 10);
    return (float)(v > 100 ? 100 : v);
}

/* One row of the menu: an icon in a disc, the label in the title face, an
 * optional line under it, and for a save a progress bar. The row under the
 * pointer or the pad lights: tinted background, the bar on the left, the disc
 * filled. `anim` eases between the two states. */
bool menu_row(const char* id, const char* label, const char* sub, MenuIcon ic, float pct = -1.0f,
              bool hero = false, bool quiet = false, const char* badge = nullptr, const char* right = nullptr)
{
    const float fs = ImGui::GetFontSize();
    ImFont* tf = (ImFont*)rsx_ui_title_font();
    const bool tall = hero || pct >= 0.0f;                    /* label, line, bar: content from the top */
    const float h = hero ? fs * 5.6f : tall ? fs * 5.2f : (sub ? fs * 3.5f : fs * 2.9f);
    const float w = ImGui::GetContentRegionAvail().x;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (g_page_focus) { ImGui::SetKeyboardFocusHere(); g_page_focus = false; }
    const bool pressed = ImGui::Selectable(id, false, 0, ImVec2(w, h));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    float* anim = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), 0.0f);
    int* seen = ImGui::GetStateStorage()->GetIntRef(ImGui::GetItemID() ^ 0x5bd1e995u, -1);
    if (*seen != g_page_epoch) { *anim = hot ? 1.0f : 0.0f; *seen = g_page_epoch; }   /* no flash from the last visit */
    const float dt = ImGui::GetIO().DeltaTime;
    *anim += ((hot ? 1.0f : 0.0f) - *anim) * (dt * 14.0f > 1.0f ? 1.0f : dt * 14.0f);
    const float k = *anim;
    const float e = row_entry(g_row_i++);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float ox = (1.0f - e) * fs * 1.6f;                 /* slides in from the left */
    const ImVec2 a(p.x + ox, p.y), b(p.x + w + ox, p.y + h - fs * 0.35f);
    const float r = fs * 0.95f;

    ImU32 base = hero ? col_a(k_accent, 0.10f + 0.10f * k) : col_a(k_accent, 0.16f * k);
    dl->AddRectFilled(a, b, col_a(base, e), r);
    if (hero) dl->AddRect(a, b, col_a(k_accent, (0.30f + 0.5f * k) * e), r, 0, fs * 0.07f);
    else if (k > 0.01f) dl->AddRect(a, b, col_a(k_accent, 0.35f * k * e), r, 0, fs * 0.06f);
    const float bar = (b.y - a.y) * (0.34f + 0.3f * k);
    dl->AddRectFilled(ImVec2(a.x, (a.y + b.y) * 0.5f - bar * 0.5f), ImVec2(a.x + fs * 0.2f, (a.y + b.y) * 0.5f + bar * 0.5f),
                      col_a(k_accent, (hero ? 0.9f : k) * e), fs * 0.1f);

    const float cy = tall ? a.y + fs * 2.3f : (a.y + b.y) * 0.5f;
    const ImVec2 cc(a.x + fs * 1.9f, cy);
    dl->AddCircleFilled(cc, fs * 1.05f, col_a(col_mix(IM_COL32(255, 255, 255, 22), k_accent, hero ? 0.55f + 0.45f * k : k), e));
    menu_icon(ic, cc, fs * 1.15f, col_a(col_mix(IM_COL32(236, 240, 248, 235), IM_COL32(6, 14, 22, 255), hero ? 0.9f : k), e));

    const float tx = a.x + fs * 3.6f;
    const ImU32 lab = quiet ? col_mix(IM_COL32(150, 156, 168, 230), IM_COL32(255, 150, 140, 255), k)
                            : col_mix(IM_COL32(212, 217, 228, 240), IM_COL32(255, 255, 255, 255), k);
    const float ls = hero ? fs * 1.5f : fs * 1.2f;
    const float ty = tall ? a.y + fs * 0.95f : (sub ? cc.y - fs * 1.0f : cc.y - ls * 0.5f);
    const float rx = b.x - fs * 1.6f;                           /* right edge of the text area */
    float rw = 0.0f;
    if (right) {
        rw = ImGui::CalcTextSize(right).x;
        dl->AddText(ImVec2(rx - rw, ty + ls * 0.22f), col_a(IM_COL32(150, 160, 176, 220), e), right);
        rw += fs * 0.9f;
    }
    dl->PushClipRect(ImVec2(tx, a.y), ImVec2(rx - rw, b.y), true);
    dl->AddText(tf, ls, ImVec2(tx + k * fs * 0.2f, ty), col_a(lab, e), label);
    dl->PopClipRect();
    if (sub) {
        dl->PushClipRect(ImVec2(tx, a.y), ImVec2(rx - (badge ? ImGui::CalcTextSize(badge).x + fs * 2.2f : 0.0f), b.y), true);
        dl->AddText(ImVec2(tx + k * fs * 0.2f, ty + ls * 1.1f), col_a(col_mix(IM_COL32(150, 160, 176, 220), IM_COL32(170, 224, 255, 255), k), e), sub);
        dl->PopClipRect();
    }
    if (pct >= 0.0f) {
        char pc[16]; snprintf(pc, sizeof pc, "%d%%", (int)(pct > 100 ? 100 : pct));
        const float pw = ImGui::CalcTextSize(pc).x;
        const float bx0 = tx, bx1 = rx - pw - fs * 0.7f, by = b.y - fs * 1.15f, bh = fs * 0.3f;
        dl->AddRectFilled(ImVec2(bx0, by), ImVec2(bx1, by + bh), col_a(IM_COL32(255, 255, 255, 30), e), bh);
        const float fx = bx0 + (bx1 - bx0) * (pct > 100 ? 1.0f : pct / 100.0f);
        if (fx > bx0 + 1) dl->AddRectFilledMultiColor(ImVec2(bx0, by), ImVec2(fx, by + bh), col_a(k_red, e), col_a(k_accent, e), col_a(k_accent, e), col_a(k_red, e));
        dl->AddText(ImVec2(rx - pw, by + bh * 0.5f - ImGui::GetFontSize() * 0.5f), col_a(IM_COL32(200, 208, 220, 230), e), pc);
    }
    if (badge) {
        const ImVec2 ts = ImGui::CalcTextSize(badge);
        const float px = fs * 0.55f, py = fs * 0.18f;
        const ImVec2 bp(rx - ts.x - px * 2, ty + ls * 1.1f - py * 0.5f);
        dl->AddRectFilled(bp, ImVec2(bp.x + ts.x + px * 2, bp.y + ts.y + py * 2), col_a(k_accent, 0.2f * e), fs);
        dl->AddText(ImVec2(bp.x + px, bp.y + py), col_a(k_accent, e), badge);
    }
    if (k > 0.02f) {                                           /* the chevron of the lit row */
        const ImVec2 q(b.x - fs * 0.8f + (1.0f - k) * fs * 0.4f, cy);
        const ImU32 cc2 = col_a(k_accent, k * e);
        dl->AddLine(ImVec2(q.x - fs * 0.18f, q.y - fs * 0.3f), ImVec2(q.x + fs * 0.12f, q.y), cc2, fs * 0.11f);
        dl->AddLine(ImVec2(q.x + fs * 0.12f, q.y), ImVec2(q.x - fs * 0.18f, q.y + fs * 0.3f), cc2, fs * 0.11f);
    }
    return pressed;
}

/* The disc's picture filling the window, drifting slowly, with the left side
 * dark where the menu is and soft shadow at the top and bottom. */
void draw_backdrop(const ImVec2& d)
{
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    int iw = 0, ih = 0;
    if (void* tex = rsx_ui_image(&iw, &ih)) {
        const float da = d.x / d.y, ia = (float)iw / (float)ih;
        ImVec2 uv0(0, 0), uv1(1, 1);
        if (da > ia) { const float v = ia / da; uv0.y = (1 - v) * 0.5f; uv1.y = 1 - uv0.y; }
        else         { const float u = da / ia; uv0.x = (1 - u) * 0.5f; uv1.x = 1 - uv0.x; }
        const float z = 0.012f + 0.012f * sinf((float)ImGui::GetTime() * 0.15f);   /* slow breathing zoom */
        const ImVec2 c((uv0.x + uv1.x) * 0.5f, (uv0.y + uv1.y) * 0.5f);
        uv0 = ImVec2(c.x + (uv0.x - c.x) * (1 - z), c.y + (uv0.y - c.y) * (1 - z));
        uv1 = ImVec2(c.x + (uv1.x - c.x) * (1 - z), c.y + (uv1.y - c.y) * (1 - z));
        bg->AddImage((ImTextureID)(uintptr_t)tex, ImVec2(0, 0), d, uv0, uv1);
    } else {
        bg->AddRectFilledMultiColor(ImVec2(0, 0), d, IM_COL32(14, 22, 38, 255), IM_COL32(8, 12, 22, 255),
                                    IM_COL32(2, 3, 6, 255), IM_COL32(4, 6, 12, 255));
    }
    const ImU32 dark = IM_COL32(2, 3, 7, 215), clear = IM_COL32(2, 3, 7, 0);
    bg->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(d.x * 0.62f, d.y), dark, clear, clear, dark);
    bg->AddRectFilledMultiColor(ImVec2(0, d.y * 0.7f), d, clear, clear, IM_COL32(2, 3, 7, 190), IM_COL32(2, 3, 7, 190));
    bg->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(d.x, d.y * 0.18f), IM_COL32(2, 3, 7, 120), IM_COL32(2, 3, 7, 120), clear, clear);
    if (g_page == MENU_OPTIONS || g_page == MENU_MODS) bg->AddRectFilled(ImVec2(0, 0), d, IM_COL32(0, 0, 0, 110));
}

void go_page(MenuPage p) { g_page = p; g_page_focus = true; g_page_t0 = ImGui::GetTime(); g_page_epoch++; }

/* A sub-page's name over its rows. */
void page_title(const char* t)
{
    const float fs = ImGui::GetFontSize();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float e = row_entry(g_row_i++);
    dl->AddText((ImFont*)rsx_ui_title_font(), fs * 1.45f, ImVec2(p.x + fs * 0.5f + (1.0f - e) * fs, p.y), col_a(k_accent, e), t);
    dl->AddRectFilled(ImVec2(p.x + fs * 0.5f, p.y + fs * 2.15f), ImVec2(p.x + fs * 3.0f, p.y + fs * 2.15f + fs * 0.16f), col_a(k_red, e), fs * 0.1f);
    ImGui::Dummy(ImVec2(0, fs * 2.7f));
}

/* A key and what it does, as a small keycap and a word. Returns its width. */
float key_hint(ImDrawList* dl, ImVec2 p, const char* key, const char* what)
{
    const float fs = ImGui::GetFontSize();
    const ImVec2 ks = ImGui::CalcTextSize(key), ws = ImGui::CalcTextSize(what);
    const float px = fs * 0.55f, py = fs * 0.22f;
    dl->AddRectFilled(p, ImVec2(p.x + ks.x + px * 2, p.y + ks.y + py * 2), IM_COL32(255, 255, 255, 30), fs * 0.4f);
    dl->AddRect(p, ImVec2(p.x + ks.x + px * 2, p.y + ks.y + py * 2), IM_COL32(255, 255, 255, 55), fs * 0.4f, 0, 1.0f);
    dl->AddText(ImVec2(p.x + px, p.y + py), IM_COL32(236, 240, 248, 235), key);
    dl->AddText(ImVec2(p.x + ks.x + px * 2 + fs * 0.5f, p.y + py), IM_COL32(176, 184, 198, 220), what);
    return ks.x + px * 2 + fs * 0.5f + ws.x + fs * 1.4f;
}

void draw_start()
{
    port_settings& s = *port_settings_get();
    uik::title_font() = (ImFont*)rsx_ui_title_font();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 d = io.DisplaySize;
    const float fs = ImGui::GetFontSize();
    if (!g_saves_read) { read_saves(); g_saves_read = true; g_page_t0 = ImGui::GetTime(); }
    g_row_i = 0;
    {   /* PS3_UI_FPSLOG=1: how often the start screen is drawn, every 2 s, on stderr */
        static int on = -1; static double t0 = 0; static int n = 0;
        if (on < 0) { const char* e = getenv("PS3_UI_FPSLOG"); on = e && e[0] == '1'; }
        if (on) { n++; const double t = ImGui::GetTime(); if (t0 == 0) t0 = t;
                  if (t - t0 >= 2.0) { fprintf(stderr, "[ui] start screen: %.1f draws/s\n", n / (t - t0)); t0 = t; n = 0; } }
    }
    draw_backdrop(d);

    /* the title lockup, top left: a small kicker, the name, a red-to-blue rule */
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    ImFont* tf = (ImFont*)rsx_ui_title_font();
    const ImVec2 tp(d.x * 0.07f, d.y * 0.085f);
    const float th = fs * 3.0f;
    {
        const char* kick = "PORT NATIVO PARA PC";
        float x = tp.x + 3;
        for (const char* c = kick; *c; c++) {                       /* letter-spaced */
            char one[2] = {*c, 0};
            bg->AddText(ImVec2(x, tp.y - fs * 0.2f), col_a(k_accent, 0.9f), one);
            x += ImGui::CalcTextSize(one).x + fs * 0.16f;
        }
    }
    const ImVec2 np(tp.x, tp.y + fs * 1.1f);
    bg->AddText(tf, th, ImVec2(np.x + 2, np.y + 3), IM_COL32(0, 0, 0, 120), "inFAMOUS 2");
    bg->AddText(tf, th, np, IM_COL32(255, 255, 255, 255), "inFAMOUS");
    const float w1 = (tf ? tf : ImGui::GetFont())->CalcTextSizeA(th, 1e9f, 0, "inFAMOUS ").x;
    bg->AddText(tf, th, ImVec2(np.x + w1, np.y), k_accent, "2");
    const float ry = np.y + th * 1.08f;
    bg->AddRectFilledMultiColor(ImVec2(tp.x + 4, ry), ImVec2(tp.x + 4 + fs * 4.2f, ry + fs * 0.26f), k_red, k_accent, k_accent, k_red);

    /* Circle, Escape: back to the main page. */
    if (g_page != MENU_MAIN && !g_kbm_cap.action &&
        (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        go_page(MENU_MAIN);

    const float top = ry + fs * 2.2f;
    const bool widgets = g_page == MENU_OPTIONS || g_page == MENU_MODS;
    const float width = g_page == MENU_OPTIONS ? (fs * 38.0f < d.x * 0.86f ? fs * 38.0f : d.x * 0.86f)
                      : g_page == MENU_MODS    ? (fs * 44.0f < d.x * 0.9f ? fs * 44.0f : d.x * 0.9f)
                                               : (fs * 29.0f < d.x * 0.62f ? fs * 29.0f : d.x * 0.62f);
    const float maxh = d.y - top - fs * 3.4f;
    ImGui::SetNextWindowPos(ImVec2(tp.x - fs * 0.7f, top), ImGuiCond_Always);
    bool glass = !widgets;
    if (glass) {
        ImGui::SetNextWindowSizeConstraints(ImVec2(width, 0), ImVec2(width, maxh));
        ImGui::SetNextWindowBgAlpha(0.0f);
    } else {
        ImGui::SetNextWindowSize(ImVec2(width, maxh), ImGuiCond_Always);
    }
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_NavHighlight, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(fs * 0.5f, fs * 0.3f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(fs * 0.7f, fs * 0.7f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, fs * 1.3f);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, glass ? 0.0f : 1.0f);
    ImGui::Begin("##start", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoScrollbar | (glass ? ImGuiWindowFlags_AlwaysAutoResize : 0));
    if (widgets) { ImGui::PopStyleVar(4); ImGui::PopStyleColor(4); }   /* these pages keep the widgets' own look */
    /* the glass panel is drawn first, behind the rows; its height is last frame's */
    if (glass) {
        const ImVec2 wp = ImGui::GetWindowPos();
        ImDrawList* wd = ImGui::GetWindowDrawList();
        const float e = row_entry(0);
        wd->AddRectFilled(wp, ImVec2(wp.x + width, wp.y + ImGui::GetWindowHeight()), IM_COL32(6, 8, 14, (int)(150 * e)), fs * 1.3f);
        wd->AddRect(wp, ImVec2(wp.x + width, wp.y + ImGui::GetWindowHeight()), IM_COL32(255, 255, 255, (int)(26 * e)), fs * 1.3f, 0, 1.2f);
    }
    bool go = false;
    switch (g_page) {
    case MENU_MAIN: {
        if (!g_saves.empty()) {
            const SaveInfo& n = g_saves[0];
            if (menu_row("##continue", "CONTINUAR", n.title.c_str(), MI_PLAY, save_pct(n.detail), true, false, nullptr, n.when.c_str())) {
                /* The newest save. The game would pick its autosave itself;
                 * naming it only when it is another one keeps the usual
                 * start free of a backup. */
                const size_t k = n.dir.size();
                g_choice = (k >= 2 && n.dir.compare(k - 2, 2, "_0") == 0) ? -1 : 0;
                go = true;
            }
        }
        if (menu_row("##new", "NOVO JOGO", nullptr, MI_NEW)) {
            if (g_saves.empty()) { g_choice = -1; go = true; }   /* the game's new-game screen comes anyway */
            else go_page(MENU_NEW);
        }
        if (!g_saves.empty() && menu_row("##load", "CARREGAR JOGO", nullptr, MI_LOAD)) go_page(MENU_LOAD);
        if (menu_row("##mods", "MODS", "Co-op online, upscaler, remaster e mods da comunidade", MI_MODS)) go_page(MENU_MODS);
        if (menu_row("##options", "OPÇÕES", nullptr, MI_GEAR)) go_page(MENU_OPTIONS);
        {
            const ImVec2 q = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(q.x + fs * 0.4f, q.y + fs * 0.1f), ImVec2(q.x + ImGui::GetContentRegionAvail().x - fs * 0.4f, q.y + fs * 0.1f),
                                                IM_COL32(255, 255, 255, 26));
            ImGui::Dummy(ImVec2(0, fs * 0.4f));
        }
        if (menu_row("##quit", "SAIR", nullptr, MI_POWER, -1.0f, false, true)) {
            port_log_drain();
            _Exit(0);
        }
        break; }
    case MENU_LOAD: {
        page_title("CARREGAR JOGO");
        for (int i = 0; i < (int)g_saves.size(); i++) {
            const SaveInfo& si = g_saves[i];
            char id[32]; snprintf(id, sizeof id, "##save%d", i);
            const float pc = save_pct(si.detail);
            const std::string sub = pc >= 0 ? si.when : si.detail + "  ·  " + si.when;
            if (menu_row(id, si.title.c_str(), sub.c_str(), MI_LOAD, pc, false, false, i == 0 ? "MAIS RECENTE" : nullptr)) { g_choice = i; go = true; }
        }
        ImGui::Spacing();
        hint("O jogo grava o autosave por cima do atual logo depois de carregar, como no PS3. "
             "Antes, os saves são copiados para user/backups.");
        ImGui::Spacing();
        if (menu_row("##loadback", "VOLTAR", nullptr, MI_BACK, -1.0f, false, true)) go_page(MENU_MAIN);
        break; }
    case MENU_NEW: {
        page_title("NOVO JOGO");
        hint("Abre a tela de jogo novo do próprio inFAMOUS 2. Quando o jogo novo salvar, o autosave atual "
             "é substituído, como no PS3; antes, todos os saves são copiados para user/backups.");
        ImGui::Spacing();
        if (menu_row("##newyes", "COMEÇAR", nullptr, MI_PLAY)) { g_choice = -2; go = true; }
        if (menu_row("##newno", "VOLTAR", nullptr, MI_BACK, -1.0f, false, true)) go_page(MENU_MAIN);
        break; }
    case MENU_OPTIONS: {
        if (ImGui::BeginTabBar("pages")) {
            if (ImGui::BeginTabItem("Vídeo")) { page_video(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Idioma")) { page_language(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Desempenho")) { page_performance(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Controle e saves")) { page_controller(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Teclado e mouse")) { page_kbm(s); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }
        const std::string note = restart_note(s);
        ImGui::SetCursorPosY(maxh - fs * 3.0f);
        ImGui::Separator();
        if (g_page_focus) { ImGui::SetKeyboardFocusHere(); g_page_focus = false; }
        if (ImGui::Button("VOLTAR", ImVec2(fs * 8.0f, fs * 1.8f))) go_page(MENU_MAIN);
        ImGui::SameLine();
        hint(note.empty() ? "As opções ficam gravadas. F1 (ou Select+Start segurados) abre esta tela no jogo."
                          : ("Ao entrar no jogo ele reabre para aplicar: " + note + ".").c_str());
        break; }
    case MENU_MODS: {
        page_title("MODS");
        ImGui::SetCursorPosY(ImGui::GetCursorPosY() - fs * 0.6f);
        if (ImGui::BeginTabBar("modtabs")) {
            if (ImGui::BeginTabItem("Incluídos no port")) {
                ImGui::BeginChild("##modsbody", ImVec2(0, (maxh - fs * 8.6f > fs * 6.0f ? maxh - fs * 8.6f : fs * 6.0f)), false);
                builtin_mods(s);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            int n_on = 0;
            const int n = community_mods_count(s, &n_on, save);
            char lab[64]; snprintf(lab, sizeof lab, "Da comunidade (%d)###comm", n);
            if (ImGui::BeginTabItem(lab, nullptr, modpage_tab_flags("comm"))) {
                ImGui::BeginChild("##modsbody", ImVec2(0, (maxh - fs * 8.6f > fs * 6.0f ? maxh - fs * 8.6f : fs * 6.0f)), false);
                community_mods_installed_ui(s, save);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            if (ImGui::BeginTabItem("Adicionar um mod", nullptr, modpage_tab_flags("add"))) {
                ImGui::BeginChild("##modsbody", ImVec2(0, (maxh - fs * 8.6f > fs * 6.0f ? maxh - fs * 8.6f : fs * 6.0f)), false);
                community_mods_add_ui(s, save);
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
            ImGui::EndTabBar();
        }
        ImGui::SetCursorPosY(maxh - fs * 3.0f);
        ImGui::Separator();
        if (g_page_focus) { ImGui::SetKeyboardFocusHere(); g_page_focus = false; }
        if (ImGui::Button("VOLTAR", ImVec2(fs * 8.0f, fs * 1.8f))) go_page(MENU_MAIN);
        ImGui::SameLine();
        hint("Os mods valem a partir da próxima vez que o jogo abrir, salvo onde está dito que valem na hora.");
        break; }
    }
    if (g_backup_failed) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
        ImGui::TextWrapped("Não deu para copiar os saves para user/backups, então o jogo não começou. "
                           "Veja o log.");
        ImGui::PopStyleColor();
    }
    if (widgets) {   /* balance what was popped after Begin, so the pops below hold on every page */
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
        ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
        for (int i = 0; i < 4; i++) ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
    }
    ImGui::End();
    ImGui::PopStyleVar(4);
    ImGui::PopStyleColor(4);

    /* the controls, bottom left, as keycaps */
    {
        ImVec2 q(tp.x, d.y - fs * 2.6f);
        q.x += key_hint(bg, q, "X / Enter", "selecionar");
        if (g_page != MENU_MAIN) key_hint(bg, q, "O / Esc", "voltar");
    }
    if (go) play();
}

#ifdef INFAMOUS_COOP
/* ---- online co-op in the host's world: the Wi-Fi icon and its panel (coop_session.c) ----
 * The icon sits in the top-left corner: bars by link quality (green under 60 ms, yellow under
 * 120, red above or over 5% loss, grey offline), the ping beside it. A click (where the mouse
 * is the UI's: the start screen, the F1 menu, JOIN mode), F2, or Select+Triangle held half a
 * second opens the panel: status, host, join, disconnect, this machine's addresses, the video
 * preset. In game the panel takes the mouse the way the menu does, without the menu. */
bool g_net_menu = false;       /* in game: the panel opened the menu for the mouse, not drawn */
bool g_net_init = false;
char g_net_addr[128];          /* the address field */
int  g_net_port = CR_DEFAULT_PORT;
int  g_net_confirm = 0;        /* in game: 1 = hosting needs a restart, 2 = joining does */
std::string g_net_note;        /* a line under the buttons */
double g_net_hold = 0.0;       /* Select+Triangle held, seconds */
char g_addrs[6][96];
int  g_naddrs = -1;
char g_net_code[32];           /* the friend's host's code field */

/* This machine's pairing code (shown in the panel; the friend types it once): the environment's
 * PS3RECOMP_COOP_CODE, else [coop] code, made and saved the first time. */
const char* net_host_code()
{
    static char code[16];
    const char* e = getenv("PS3RECOMP_COOP_CODE");
    char d[16];
    if (e && *e) { netui::code_display(e, d, sizeof d); if (d[0]) { snprintf(code, sizeof code, "%s", d); return code; } }
    port_settings& s = *port_settings_get();
    netui::code_display(s.coop_code, d, sizeof d);
    if (!d[0]) {
        if (cauth_new_code(d)) { code[0] = 0; return code; }
        snprintf(s.coop_code, sizeof s.coop_code, "%s", d);
        save();
    }
    snprintf(code, sizeof code, "%s", d);
    return code;
}

bool coop_icon_wanted()
{
    cr_status st; cr_get_status(&st);
    return st.state != CR_OFF || (coop_mod_on() && port_settings_get()->coop_icon);
}

/* The settings into the session (preset, split, overlay, video port). */
void net_apply_opts()
{
    const port_settings& s = *port_settings_get();
    uint16_t vp = 0;
    if (const char* v = getenv("PS3RECOMP_COOP_VIDEO_PORT")) { const int x = atoi(v); if (x >= 1024 && x <= 65535) vp = (uint16_t)x; }
    cr_set_opts(s.coop_quality, s.coop_split, s.coop_overlay_video, vp);
}

/* The environment of this process, minus `drop`, plus `set` ("NAME=value"), for exec_self.
 * port_settings_restart_env adds PS3_SKIP_LAUNCHER=1 (straight into the game); drop_launcher
 * takes it out again. */
char** net_env(const std::vector<std::string>& set, const std::vector<std::string>& drop, bool drop_launcher)
{
    static std::vector<std::string> keep;
    static std::vector<char*> out;
    keep = set;
    out.clear();
    char** base = port_settings_restart_env(nullptr);
    if (!base) return nullptr;
    auto named = [](const char* e, const std::string& name) {
        return !strncmp(e, name.c_str(), name.size()) && e[name.size()] == '=';
    };
    for (char** e = base; *e; e++) {
        bool skip = drop_launcher && named(*e, "PS3_SKIP_LAUNCHER");
        for (const std::string& d : drop) skip = skip || named(*e, d);
        for (const std::string& v : set) skip = skip || named(*e, v.substr(0, v.find('=')));
        if (!skip) out.push_back(*e);
    }
    free(base);   /* the array only: its strings are environ's */
    for (std::string& v : keep) out.push_back(&v[0]);
    out.push_back(nullptr);
    return out.data();
}

/* Start again as the host: stream mode (the clone on pad 1), P2's own camera and the video
 * capture of it (PS3RECOMP_COOP_REMOTE=host), the session. All three are read by coop.c's
 * constructor and hook the game before it runs, so they cannot be turned on in a running one. */
void net_restart_host()
{
    const port_settings& s = *port_settings_get();
    std::vector<std::string> set = { "PS3RECOMP_COOP_MODE=stream", "PS3RECOMP_COOP_VIEW2=1",
                                     "PS3RECOMP_COOP_REMOTE=host",
                                     "PS3RECOMP_COOP_HOST=" + std::to_string(s.coop_port) };
    std::vector<std::string> drop = { "PS3RECOMP_COOP_JOIN", "PS3RECOMP_COOP_SEND", "PS3RECOMP_COOP_RECV" };
    if (s.coop_split) set.push_back("PS3RECOMP_COOP_SPLIT=1"); else drop.push_back("PS3RECOMP_COOP_SPLIT");
    fprintf(stderr, "[coop session] starting again as the host (UDP %d, split %s)\n", s.coop_port, s.coop_split ? "on" : "off");
    if (char** env = net_env(set, drop, false)) exec_self(env);
    g_net_note = "Não deu para reiniciar o jogo: veja o log.";
}

/* Start again as a JOIN thin client of `addr`. */
void net_restart_join(const char* addr)
{
    fprintf(stderr, "[coop session] starting again to join %s\n", addr);
    /* the code goes with it ([coop] peer_code has it too); the host's own does not */
    std::vector<std::string> set = { std::string("PS3RECOMP_COOP_JOIN=") + addr,
                                     std::string("PS3RECOMP_COOP_CODE=") + port_settings_get()->coop_peer_code };
    std::vector<std::string> drop = { "PS3RECOMP_COOP_HOST" };
    if (char** env = net_env(set, drop, false)) exec_self(env);
    g_net_note = "Não deu para reiniciar no modo convidado: veja o log.";
}

void net_host_click()
{
    port_settings& s = *port_settings_get();
    s.coop_port = g_net_port; save();
    net_apply_opts();
    cr_set_code(net_host_code());
    const char* m = getenv("PS3RECOMP_COOP_MODE");
    const char* r = getenv("PS3RECOMP_COOP_REMOTE");
    if (m && !strcmp(m, "stream") && r && !strcmp(r, "host")) {   /* clone on pad 1, P2's view captured: just listen */
        cr_host((uint16_t)s.coop_port);
        ui_visible_refresh();
        g_net_note.clear();
        return;
    }
    if (g_start) net_restart_host();
    else g_net_confirm = 1;
}

void net_join_click()
{
    if (char* hash = strchr(g_net_addr, '#')) { snprintf(g_net_code, sizeof g_net_code, "%s", hash + 1); *hash = 0; }
    char h[128]; uint16_t p;
    if (cs_parse_addr(g_net_addr, h, sizeof h, &p, CR_DEFAULT_PORT) != 0) {
        g_net_note = "Endereço inválido: use ip, ip:porta ou [ipv6]:porta.";
        return;
    }
    char code[16];
    netui::code_display(g_net_code, code, sizeof code);
    if (!code[0]) { g_net_note = "Falta o código do host (8 letras e números, no painel Online dele)."; return; }
    port_settings& s = *port_settings_get();
    snprintf(s.coop_peer, sizeof s.coop_peer, "%s", g_net_addr);
    snprintf(s.coop_peer_code, sizeof s.coop_peer_code, "%s", code);
    snprintf(g_net_code, sizeof g_net_code, "%s", code);
    save();
    g_net_note.clear();
    if (g_start) net_restart_join(g_net_addr);
    else g_net_confirm = 2;
}

void net_panel_body()
{
    port_settings& s = *port_settings_get();
    if (!g_net_init) {
        g_net_init = true;
        snprintf(g_net_addr, sizeof g_net_addr, "%s", s.coop_peer);
        snprintf(g_net_code, sizeof g_net_code, "%s", s.coop_peer_code);
        g_net_port = s.coop_port;
    }
    cr_status st; cr_get_status(&st);
    const float fs = ImGui::GetFontSize();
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
    if (st.state != CR_OFF) {
        if (ImGui::Button(st.is_host ? "Parar de hospedar" : "Desconectar")) { cr_disconnect(); ui_visible_refresh(); }
    }

    if (g_net_confirm) {
        ImGui::Separator();
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.78f, 0.35f, 1.0f));
        ImGui::TextWrapped(g_net_confirm == 1
            ? "Para hospedar o jogo reinicia com o modo co-op ligado e continua o save mais recente. O que não foi salvo se perde."
            : "Para entrar no mundo do amigo o jogo fecha e abre só a janela do convidado. O que não foi salvo se perde.");
        ImGui::PopStyleColor();
        if (ImGui::Button("Reiniciar agora")) {
            const int what = g_net_confirm; g_net_confirm = 0;
            if (what == 1) net_restart_host(); else net_restart_join(g_net_addr);
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancelar")) g_net_confirm = 0;
    }

    {
        ImGui::SeparatorText("Hospedar: o amigo entra no seu mundo");
        /* the code: without it nobody gets in; Copiar gives "address#code" in one paste */
        const char* code = net_host_code();
        ImGui::Text("Código: %s", code[0] ? code : "(sem gerador de aleatórios aqui)");
        ImGui::SameLine();
        if (ImGui::SmallButton("Novo código")) {
            char nc[16];
            if (!cauth_new_code(nc)) {
                snprintf(s.coop_code, sizeof s.coop_code, "%s", nc); save();
                g_net_note = "Código novo. Vale na próxima vez que hospedar (o amigo digita o novo).";
            }
        }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Quem tem o código entra no seu mundo. Troque se ele vazou.");
        ImGui::BeginDisabled(st.state != CR_OFF && st.is_host);
        ImGui::SetNextItemWidth(fs * 7.0f);
        if (ImGui::InputInt("Porta UDP", &g_net_port, 0, 0)) g_net_port = g_net_port < 1024 ? 1024 : g_net_port > 65534 ? 65534 : g_net_port;
        ImGui::SameLine();
        if (ImGui::Button("Hospedar")) net_host_click();
        ImGui::EndDisabled();
        bool v = s.coop_split;
        if (ImGui::Checkbox("Tela dividida aqui também", &v)) { s.coop_split = v; save(); net_apply_opts(); }
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Vale quando a hospedagem começa (o jogo reinicia para ela).");
        if (g_naddrs < 0 || ImGui::SmallButton("Atualizar endereços")) g_naddrs = cs_local_addrs(g_addrs, 6);
        if (!g_naddrs) hint("Nenhum endereço encontrado (sem rede?).");
        for (int i = 0; i < g_naddrs; i++) {
            const char* bar = strchr(g_addrs[i], '|');
            if (!bar) continue;
            const std::string label(g_addrs[i], bar - g_addrs[i]);
            const std::string full = std::string(bar + 1) + (s.coop_port == CR_DEFAULT_PORT ? std::string() : ":" + std::to_string(s.coop_port));
            ImGui::PushID(i);
            if (ImGui::SmallButton("Copiar")) {
                const std::string with_code = full + "#" + code;
                ImGui::SetClipboardText(with_code.c_str());
                g_net_note = "Copiado com o código: " + with_code + " (cole no campo de endereço do amigo)";
            }
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::Text("%s: %s", label.c_str(), full.c_str());
        }
    }

    ImGui::SeparatorText("Entrar no mundo de um amigo");
    ImGui::SetNextItemWidth(fs * 13.0f);
    bool enter = ImGui::InputTextWithHint("##addr", "100.x.y.z ou [ipv6]:porta", g_net_addr, sizeof g_net_addr,
                                          ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fs * 7.0f);
    enter |= ImGui::InputTextWithHint("##code", "código", g_net_code, sizeof g_net_code,
                                      ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsUppercase);
    ImGui::SameLine();
    if (ImGui::Button("Conectar") || enter) net_join_click();

    int q = s.coop_quality;
    const char* qn[CS_QUALITY_N];
    for (int i = 0; i < CS_QUALITY_N; i++) qn[i] = cs_quality_preset(i)->name;
    ImGui::SetNextItemWidth(fs * 13.0f);
    if (ImGui::Combo("Qualidade do vídeo", &q, qn, CS_QUALITY_N)) { s.coop_quality = q; save(); cr_set_quality(q); }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("O host escolhe; o convidado pode pedir menos. Vale na hora.");
    {
        bool v = s.coop_icon;
        if (ImGui::Checkbox("Mostrar o ícone de rede sempre", &v)) { s.coop_icon = v; save(); ui_visible_refresh(); }
    }
    if (!g_net_note.empty()) hint(g_net_note.c_str());
    hint("Longe de casa: os dois na mesma tailnet do Tailscale (o host convida o amigo) e a porta UDP "
         "liberada na ACL. Atrás de CGNAT, o Tailscale resolve. O amigo não precisa do jogo: o pacote "
         "infamous_join basta. Detalhes em docs/coop/REMOTE_SESSION.md. "
         "F2 ou Select+Triângulo abrem este painel no jogo.");
}

void net_panel()
{
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(12.0f, 12.0f + fs * 2.2f), ImGuiCond_Appearing);
    ImGui::SetNextWindowSizeConstraints(ImVec2(fs * 26.0f, 0), ImVec2(fs * 40.0f, ImGui::GetIO().DisplaySize.y * 0.85f));
    bool open = true;
    if (ImGui::Begin("Online##net", &open, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                                            ImGuiWindowFlags_AlwaysAutoResize))
        net_panel_body();
    ImGui::End();
    if (!open) g_net_open = false;
}

/* In game: open or close the panel, taking the mouse from the game while it is open. */
void net_toggle_ingame()
{
    if (g_net_open) {
        g_net_open = false; g_net_confirm = 0;
        if (g_net_menu) { g_net_menu = false; rsx_ui_set_menu_open(0); }
        return;
    }
    g_net_open = true;
    if (!rsx_ui_menu_open()) { rsx_ui_set_menu_open(1); g_net_menu = true; }
}

/* Each UI frame of the game's window (start screen and in game). */
void net_overlay()
{
    { cr_status st0; cr_get_status(&st0);
      if (!coop_mod_on() && st0.state == CR_OFF) { g_net_open = false; return; } }
    if (!coop_icon_wanted()) {
        if (g_net_open && !g_start) net_toggle_ingame();
        if (!g_start) return;
    }
    if (!g_start) {
        if (ImGui::IsKeyPressed(ImGuiKey_F2, false)) net_toggle_ingame();
        /* Select+Triangle held half a second; Select+Start is the menu's */
        SDL_GameController* gc = nullptr;
        SDL_LockJoysticks();
        for (int i = 0; i < SDL_NumJoysticks() && !gc; i++)
            if (SDL_IsGameController(i)) gc = SDL_GameControllerFromInstanceID(SDL_JoystickGetDeviceInstanceID(i));
        const bool both = gc && SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK) &&
                          SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y);
        SDL_UnlockJoysticks();
        if (both) {
            const double before = g_net_hold;
            g_net_hold += rsx_ui_frame_dt();
            if (before < 0.5 && g_net_hold >= 0.5) net_toggle_ingame();
        } else g_net_hold = 0.0;
        /* F1 or Escape closed the menu under the panel: the panel goes with it */
        if (g_net_menu && !rsx_ui_menu_open()) { g_net_menu = false; g_net_open = false; g_net_confirm = 0; }
    } else if (g_net_open && ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
        g_net_open = false;
    } else if (!g_net_open && ImGui::IsKeyPressed(ImGuiKey_F2, false)) {
        g_net_open = true;
    }
    const bool clickable = g_start || rsx_ui_menu_open();
    if (netui::icon(ImVec2(12.0f, 12.0f), clickable)) {
        if (g_start) g_net_open = !g_net_open; else net_toggle_ingame();
    }
    if (g_net_open) net_panel();
}

#endif /* INFAMOUS_COOP */

void draw(void*)
{
    if (!g_styled) { style(); g_styled = true; }
    covers::build_once();   /* the Mods tab's pictures, once, after the first frame that drew it */
    uik::title_font() = (ImFont*)rsx_ui_title_font();
    /* PS3_UI_MENU=1: the F1 menu opens by itself in game (for a screenshot of it). */
    { static int once = -1;
      if (once < 0) { const char* m = getenv("PS3_UI_MENU"); once = m && m[0] == '1'; }
      if (once == 1 && !g_start) { once = 2; rsx_ui_set_menu_open(1); } }
    /* Frames presented over half a second. */
    g_fps_t += rsx_ui_frame_dt();
    if (g_fps_t >= 0.5) {
        const unsigned f = ppu_boot_frames_presented();
        g_fps = (double)(f - g_fps_frames) / g_fps_t;
        g_fps_frames = f; g_fps_t = 0.0;
    }
#ifdef INFAMOUS_COOP
    if (g_start) { draw_start(); net_overlay(); return; }
    skins_poll();
    if (port_settings_get()->fps_counter) draw_fps();
    if (rsx_ui_menu_open() && !g_net_menu) draw_menu();
    draw_toast();
    net_overlay();
#else
    if (g_start) { draw_start(); return; }
    if (port_settings_get()->fps_counter) draw_fps();
    if (rsx_ui_menu_open()) draw_menu();
#endif
#ifdef INFAMOUS_MOD_SKIPCUT
    /* The mod turns the UI pass on while a video plays; when its hint ends, back to what the rest wants. */
    { static int hinted = 0; const int h = skipcut_mod_draw();
      if (hinted && !h) ui_visible_refresh();
      hinted = h; }
#endif
}

} /* namespace */

/* A PNG as RGBA8, for the Mods tab's covers (ui_covers.h). */
static bool cover_png(const char* path, std::vector<unsigned char>& rgba, int& w, int& h)
{
#ifdef PORT_HAVE_PNG
    png_image im;
    memset(&im, 0, sizeof im);
    im.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&im, path)) return false;
    im.format = PNG_FORMAT_RGBA;
    if (im.width > 8192 || im.height > 8192) { png_image_free(&im); return false; }
    rgba.resize(PNG_IMAGE_SIZE(im));
    const bool ok = png_image_finish_read(&im, nullptr, rgba.data(), 0, nullptr) != 0;
    w = (int)im.width; h = (int)im.height;
    png_image_free(&im);
    if (!ok) fprintf(stderr, "[ui] cover %s: not a readable PNG\n", path);
    return ok;
#else
    (void)path; (void)rgba; (void)w; (void)h;
    return false;
#endif
}

/* The disc's PIC1.PNG (PS3_GAME, beside USRDIR) for the start screen. */
static void load_backdrop(const char* eboot)
{
#ifdef PORT_HAVE_PNG
    std::string dir = eboot ? eboot : "";
    for (int up = 0; up < 2; up++) {
        const size_t k = dir.find_last_of('/');
        dir = k == std::string::npos ? std::string(".") : dir.substr(0, k);
    }
    const std::string path = dir + "/PIC1.PNG";
    png_image im;
    memset(&im, 0, sizeof im);
    im.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&im, path.c_str())) {
        fprintf(stderr, "[ui] no picture at %s: the start screen has a plain backdrop\n", path.c_str());
        return;
    }
    im.format = PNG_FORMAT_RGBA;
    std::vector<unsigned char> px(PNG_IMAGE_SIZE(im));
    if (png_image_finish_read(&im, nullptr, px.data(), 0, nullptr))
        rsx_ui_set_image(px.data(), (int)im.width, (int)im.height);
    png_image_free(&im);
#else
    (void)eboot;
#endif
}

void port_ui_init(int argc, char** argv)
{
    covers::decoder() = cover_png;
    g_boot = *port_settings_get();
    g_mods_boot = mods_signature(g_boot);
    g_argc = argc; g_argv = argv;
    rsx_ui_set_draw(draw, nullptr);
    ui_visible_refresh();
    bool play_arg = false;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--play")) play_arg = true;
        /* --title: straight to the game's title screen (see play()). */
        if (!strcmp(argv[i], "--title")) {
            play_arg = true;
            if (backup_saves()) {
                fprintf(stderr, "[ui] the game's title screen (%s)\n", g_last_backup.c_str());
                g_savedata_title = 1;
            } else {
                fprintf(stderr, "[ui] the saves could not be backed up: the game continues the newest save\n");
            }
        }
    }
    const char* skip = getenv("PS3_SKIP_LAUNCHER");
    g_want_start = !play_arg && !(skip && skip[0] == '1') && !port_settings_get()->skip_launcher;
    if (g_want_start) load_backdrop(argc > 1 ? argv[1] : nullptr);
    /* PS3_UI_PAGE=load|new|options: open the start screen on that page (for
     * a screenshot of it). */
    if (const char* pg = getenv("PS3_UI_PAGE")) {
        if (!strcmp(pg, "load")) g_page = MENU_LOAD;
        else if (!strcmp(pg, "new")) g_page = MENU_NEW;
        else if (!strcmp(pg, "options")) g_page = MENU_OPTIONS;
        else if (!strcmp(pg, "mods")) g_page = MENU_MODS;
    }
    if (g_want_start) g_go = 0;            /* port_ui_backend_ready decides */
}

void port_ui_backend_ready(void)
{
    if (!g_want_start) return;
    if (!rsx_ui_available()) {
        fprintf(stderr, "[ui] no UI: the game starts without its start screen\n");
        g_go = 1;
        return;
    }
    g_start = true;
    rsx_ui_set_modal(1);
    rsx_ui_set_visible(1);
}

void port_ui_wait_start(void)
{
    while (!g_go.load()) {
        /* The window went away under the start screen: nothing can press Play. */
        if (g_start.load() && !rsx_ui_available()) {
            fprintf(stderr, "[ui] the start screen is gone: the game starts\n");
            g_start = false;
            g_go = 1;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
}

int port_ui_start_screen(void) { return g_start.load() ? 1 : 0; }


#endif

static void env_put(const char* name, const char* value)
{
#ifdef _WIN32
    _putenv_s(name, value ? value : "");   /* "" removes it */
#else
    if (value) setenv(name, value, 1); else unsetenv(name);
#endif
}

#ifdef INFAMOUS_COOP
/* ---- co-op split screen (PS3RECOMP_COOP_SPLIT=1 with VIEW2, port/coop.c) ----
 * Each player gets half the window, top and bottom, so the picture wanted is the WINDOW's width
 * over half its height. The monitor read below is not that window: under niri (XWayland) the
 * full-screen window lands on whichever output the compositor picks, and a live run read a
 * 1080x1920 portrait monitor while the window was 3440x1440 -- 16:9 targets, stretched across a
 * 4.8:1 half. So with a window the shape comes from the real swapchain: the Vulkan backend calls
 * rsx_window_shape_hook right after creating it, before anything sizes a target, and main waits
 * for it (port_split_wait_shape) before any other thread runs, so the environment is written
 * with no reader.
 *
 * Set (each only when not set by hand; "auto" counts as not set):
 *   PS3RECOMP_RT_ASPECT / PS3RECOMP_ASPECT  the half's WxH when wider than 16:9 (else 16:9 with
 *                                           bars), so the targets and both cameras (the SetFov
 *                                           wrap's force_a; coop.c makes sure v2 goes through it)
 *                                           take that shape
 *   PS3RECOMP_RES_SCALE_Y                   rows/720, rows = half height x supersampling, the
 *                                           supersampling being the one the player's own scale
 *                                           gives a full-screen picture on this window
 *                                           (720 x PS3RECOMP_RES_SCALE / window height), 1..2
 * PS3RECOMP_COOP_SPLIT_SS=<k>      supersampling per half instead (0.5..3; 1 = the half's pixels)
 * PS3RECOMP_COOP_SPLIT_MAXASPECT   narrower halves (e.g. 32:9), pillarboxed, for fewer draws */
static std::atomic<int> s_split_shape{0};   /* 0 not wanted, 1 waiting for the window, 2 done */

static bool split_wanted(void)
{
    const char* sp = getenv("PS3RECOMP_COOP_SPLIT");
    const char* v2 = getenv("PS3RECOMP_COOP_VIEW2");
    return sp && sp[0] == '1' && v2 && v2[0] == '1';
}
static bool env_unset_or_auto(const char* name)
{
    const char* v = getenv(name);
    return !v || !*v || !strcmp(v, "auto");
}

static void split_apply_shape(int W, int H, const char* from)
{
    int w = W, h = H / 2;
    if (const char* m = getenv("PS3RECOMP_COOP_SPLIT_MAXASPECT")) {
        double a = atof(m);
        const char* sep = strpbrk(m, ":/x");
        if (sep && atof(sep + 1) > 0) a /= atof(sep + 1);
        if (a > 16.0 / 9.0 && (double)w > h * a) w = (int)(h * a + 0.5);
    }
    const bool wide = (long long)w * 900 > (long long)h * 1616;
    char v[32];
    snprintf(v, sizeof v, "%dx%d", w, h);
    if (env_unset_or_auto("PS3RECOMP_RT_ASPECT")) env_put("PS3RECOMP_RT_ASPECT", wide ? v : nullptr);
    if (env_unset_or_auto("PS3RECOMP_ASPECT")) env_put("PS3RECOMP_ASPECT", wide ? v : nullptr);
    /* The picture's rows: wide, the half's height; narrower than 16:9, the height a 16:9 picture
     * as wide as the half has. Times the supersampling. */
    const int rows_fit = wide ? h : (int)((long long)w * 9 / 16);
    double ss = 0.0;
    if (const char* e = getenv("PS3RECOMP_COOP_SPLIT_SS")) ss = atof(e);
    if (!(ss > 0.0)) {
        const char* sc = getenv("PS3RECOMP_RES_SCALE");
        const double scale = sc && atof(sc) > 0 ? atof(sc) : 1.0;
        ss = 720.0 * scale / (double)H;
        if (ss < 1.0) ss = 1.0;
        if (ss > 2.0) ss = 2.0;
    }
    if (ss < 0.5) ss = 0.5;
    if (ss > 3.0) ss = 3.0;
    const int rows = (int)(rows_fit * ss + 0.5);
    if (!getenv("PS3RECOMP_RES_SCALE_Y")) {
        char y[32];
        snprintf(y, sizeof y, "%d/720", rows > 0 ? rows : 720);
        env_put("PS3RECOMP_RES_SCALE_Y", y);
    }
    fprintf(stderr, "[ui] split screen (%s %dx%d): each half %s%s, %d rows (x%.2f), RT_ASPECT %s, ASPECT %s, RES_SCALE_Y %s\n",
            from, W, H, v, wide ? "" : " (narrower than 16:9: 16:9 with bars)", rows, ss,
            getenv("PS3RECOMP_RT_ASPECT") ? getenv("PS3RECOMP_RT_ASPECT") : "16:9",
            getenv("PS3RECOMP_ASPECT") ? getenv("PS3RECOMP_ASPECT") : "16:9", getenv("PS3RECOMP_RES_SCALE_Y"));
}

extern "C" void rsx_window_shape_hook(uint32_t w, uint32_t h)
{
    int want = 1;
    if (!s_split_shape.compare_exchange_strong(want, 3)) return;   /* not waiting, or main gave up */
    split_apply_shape((int)w, (int)h, "window");
    s_split_shape.store(2);
}

void port_split_wait_shape(void)
{
    if (s_split_shape.load() != 1) return;
    for (int i = 0; i < 1500 && s_split_shape.load() != 2; i++)   /* 15 s */
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    int want = 1;
    if (s_split_shape.compare_exchange_strong(want, 3)) {   /* no window came: a 16:9 one */
        fprintf(stderr, "[ui] split screen: no window shape in 15 s\n");
        split_apply_shape(1920, 1080, "assumed");
        s_split_shape.store(2);
    }
    while (s_split_shape.load() != 2) std::this_thread::sleep_for(std::chrono::milliseconds(1));
}
#else
/* Without the co-op mod (CMake INFAMOUS_COOP) there is no split screen to shape. */
void port_split_wait_shape(void) {}
#endif /* INFAMOUS_COOP */

void port_resolve_aspect_auto(void)
{
#ifdef INFAMOUS_COOP
    if (split_wanted()) {
        const char* win = getenv("PS3RECOMP_VK_WINDOW");
        if (win && win[0] && win[0] != '0') {
            s_split_shape.store(1);
            fprintf(stderr, "[ui] split screen: the halves take the window's shape when it opens\n");
        } else {
            split_apply_shape(1920, 1080, "no window, assumed");
        }
        return;
    }
#endif
    const char* rt = getenv("PS3RECOMP_RT_ASPECT");
    const char* fa = getenv("PS3RECOMP_ASPECT");
    const bool rt_auto = rt && !strcmp(rt, "auto"), fa_auto = fa && !strcmp(fa, "auto");
    if (!rt_auto && !fa_auto) return;
    int w = 0, h = 0;
#ifdef PS3RECOMP_UI
    /* The monitor the backend will open the window on (vk_window_open), at
     * its desktop mode, which is what full screen takes. Video is shut down
     * again here: the rsx thread brings it up for itself. */
    const char* win = getenv("PS3RECOMP_VK_WINDOW");
    if (win && win[0] && win[0] != '0' && SDL_InitSubSystem(SDL_INIT_VIDEO) == 0) {
        const int disp = rsx_display_pick();   /* the monitor the backend will open on */
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(disp, &dm) == 0) { w = dm.w; h = dm.h; }
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
#endif
    /* Wider than 16:9 by more than 1%: a 16:10 or a 16:9 monitor stays as it was. */
    const bool wide = w > 0 && h > 0 && (long long)w * 900 > (long long)h * 1616;
    char v[32];
    snprintf(v, sizeof v, "%dx%d", w, h);
    if (rt_auto) env_put("PS3RECOMP_RT_ASPECT", wide ? v : nullptr);
    if (fa_auto) env_put("PS3RECOMP_ASPECT", wide ? v : nullptr);
    if (wide) fprintf(stderr, "[ui] ultrawide: the picture at the monitor's %s\n", v);
    else if (w > 0) fprintf(stderr, "[ui] ultrawide: the monitor is %s, no wider than 16:9; the picture stays 16:9\n", v);
    else fprintf(stderr, "[ui] ultrawide: no monitor to take the shape of; the picture stays 16:9\n");
}

void port_sdl_preinit(void)
{
#ifdef PS3RECOMP_UI
    /* SDL's game controller and audio subsystems, here, on the main thread
     * before any other thread exists. cellPad and cellAudio bring them up
     * themselves when the guest first calls them -- on a guest thread, while
     * the rsx thread pumps SDL events and the overlay asks X11 for the
     * mouse. SDL_InitSubSystem is not thread-safe against either, and that
     * is the heap corruption of 25/10 (7 boots) and 12/11 09:00 (1):
     * "malloc(): unaligned tcache chunk detected" on the rsx thread inside
     * SDL_GetGlobalMouseState, one line after "[cellPad] Init". The joystick
     * lock of 25/10 covers opening a pad, not the subsystem coming up.
     * With them up already, both find SDL_WasInit set and skip the init. */
    const Uint32 want = SDL_INIT_GAMECONTROLLER | SDL_INIT_AUDIO;
    const Uint32 missing = want & ~SDL_WasInit(want);
    if (missing && SDL_InitSubSystem(missing) != 0)
        fprintf(stderr, "[ui] SDL pad/audio init on the main thread failed (%s); "
                        "cellPad and cellAudio will try on their own\n", SDL_GetError());
#endif
}

#ifndef PS3RECOMP_UI

void port_ui_init(int, char**) {}
void port_ui_backend_ready(void) {}
void port_ui_wait_start(void) {}
int port_ui_start_screen(void) { return 0; }

#endif

#ifdef INFAMOUS_COOP
#include "coop_auth.h"
#include "coop_session.h"
/* libs/input/cellPad.c (the fork): the host program feeds a pad port */
extern "C" void cellPad_remote_set2(int port, uint16_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry,
                                    uint8_t l2, uint8_t r2);
extern "C" void cellPad_remote_clear(int port);

/* The friend's pad onto port 1, where stream mode's clone reads (coop.c claim_pad1), with the
 * analog L2/R2 (BUG_HUNT M9). */
static void coop_pad_sink(void*, int active, const cs_sample* p)
{
    if (active) cellPad_remote_set2(1, p->buttons, p->lx, p->ly, p->rx, p->ry, p->l2, p->r2);
    else cellPad_remote_clear(1);
}

void port_coop_boot(void)
{
    port_settings& s = *port_settings_get();
    uint16_t vp = 0;
    if (const char* v = getenv("PS3RECOMP_COOP_VIDEO_PORT")) { const int x = atoi(v); if (x >= 1024 && x <= 65535) vp = (uint16_t)x; }
    cr_set_opts(s.coop_quality, s.coop_split, s.coop_overlay_video, vp);
    cr_set_pad_sink(coop_pad_sink, nullptr);
    const char* h = getenv("PS3RECOMP_COOP_HOST");
    if (!h || !*h) return;
    /* the pairing code: PS3RECOMP_COOP_CODE, else [coop] code, else a new one, saved */
    char norm[CAUTH_CODE_LEN + 1], code[16] = "";
    const char* ec = getenv("PS3RECOMP_COOP_CODE");
    if (ec && !cauth_norm_code(ec, norm)) snprintf(code, sizeof code, "%.4s-%.4s", norm, norm + 4);
    else if (!cauth_norm_code(s.coop_code, norm)) snprintf(code, sizeof code, "%.4s-%.4s", norm, norm + 4);
    else if (!cauth_new_code(code)) {
        snprintf(s.coop_code, sizeof s.coop_code, "%s", code);
        if (port_settings_save(&s, port_settings_path())) fprintf(stderr, "[coop session] could not save the new code\n");
    }
    if (!code[0]) { fprintf(stderr, "[coop session] no randomness for a pairing code: not hosting\n"); return; }
    cr_set_code(code);
    fprintf(stderr, "[coop session] pairing code %s (the friend types it once; the Online panel shows it)\n", code);
    int port = atoi(h);
    if (port < 1024 || port > 65534) port = s.coop_port;
    const char* m = getenv("PS3RECOMP_COOP_MODE");
    const char* r = getenv("PS3RECOMP_COOP_REMOTE");
    if (!m || strcmp(m, "stream"))
        fprintf(stderr, "[coop session] PS3RECOMP_COOP_HOST without PS3RECOMP_COOP_MODE=stream: there is no clone on pad 1 for the friend\n");
    if (!r || strcmp(r, "host"))
        fprintf(stderr, "[coop session] PS3RECOMP_COOP_HOST without PS3RECOMP_COOP_REMOTE=host: P2's view is not captured, the friend gets no picture\n");
    cr_host((uint16_t)port);
}

#if !defined(PS3RECOMP_UI)
int port_coop_join_main(int, char**, const char*)
{
    fprintf(stderr, "[coop join] this build has no UI (Dear ImGui): JOIN mode needs it\n");
    return 2;
}
#endif
#endif /* INFAMOUS_COOP */
