/* The port's screens over the game's window, drawn with Dear ImGui through the
 * toolkit's rsx_ui (libs/video/rsx_ui.h): the in-game menu (F1, or Select+Start
 * held half a second) and the FPS counter. Every change is written to
 * user/settings.ini at once (settings.h); the options marked live apply now,
 * the others at the next start. */
#include "settings.h"
#include "ui.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <thread>

#ifdef PS3RECOMP_UI

#include "imgui.h"
#include "rsx_ui.h"

#include <SDL2/SDL.h>
#ifdef PORT_HAVE_PNG
#include <png.h>
#endif
#ifdef INFAMOUS_COOP
#include "coop_session.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"
#ifdef COOP_HAVE_VIDEO
#include "coop_video.h"
#endif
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
extern "C" const char* cellPad_kbm_binding(int i, char* key, int keycap);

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

#ifdef INFAMOUS_COOP
bool coop_icon_wanted();
void net_panel_body();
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
        const char* cur = SDL_GetDisplayName(s.display < nd ? s.display : 0);
        if (ImGui::BeginCombo("Monitor", cur ? cur : "?")) {
            for (int i = 0; i < nd; i++) {
                const char* n = SDL_GetDisplayName(i);
                char label[160]; snprintf(label, sizeof label, "%d: %s", i + 1, n ? n : "?");
                if (ImGui::Selectable(label, i == s.display)) { s.display = i; save(); }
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

void page_mods(port_settings& s)
{
    ImGui::TextUnformatted("Além do PS3");
    bool b = s.fullres_particles;
    pin_begin(PORT_PIN_PARTICLES);
    if (ImGui::Checkbox("Partículas em resolução cheia", &b)) { s.fullres_particles = b; save(); }
    pin_end(PORT_PIN_PARTICLES);
    hint("Fogo, faíscas, fumaça e raios: o jogo os desenha em 512x288 e estica; "
         "ligado, saem na resolução do resto da imagem.");
    static const char* const k_aniso_names[] = { "Do jogo", "2x", "4x", "8x", "16x" };
    static const int k_aniso[] = { 0, 2, 4, 8, 16 };
    int ai = 0;
    for (int i = 0; i < 5; i++) if (k_aniso[i] == s.aniso) ai = i;
    pin_begin(PORT_PIN_ANISO);
    if (ImGui::Combo("Filtro anisotrópico", &ai, k_aniso_names, 5)) { s.aniso = k_aniso[ai]; save(); }
    pin_end(PORT_PIN_ANISO);
    hint("Chão e paredes nítidos à distância e em ângulo. O PS3 quase não usava.");

    ImGui::Separator();
    ImGui::TextUnformatted("Mods instalados");
    static port_mod mods[64];
    static int nmods = -1;
    if (nmods < 0 || ImGui::Button("Procurar de novo")) nmods = port_mods_scan(mods, 64);
    if (!nmods) {
        hint("Nenhum mod na pasta mods/. Cada mod é uma pasta com files/ espelhando o USRDIR do "
             "jogo e, se quiser, um mod.ini (name, author, version, description). "
             "Detalhes em docs/MODS.md.");
    }
    for (int i = 0; i < nmods; i++) {
        bool on = port_mod_enabled(&s, mods[i].dir);
        char label[200];
        snprintf(label, sizeof label, "%s%s%s##%s", mods[i].name, mods[i].version[0] ? "  v" : "",
                 mods[i].version, mods[i].dir);
        if (ImGui::Checkbox(label, &on)) { port_mod_set(&s, mods[i].dir, on); save(); }
        if (mods[i].description[0] || mods[i].author[0]) {
            char d[400];
            snprintf(d, sizeof d, "%s%s%s", mods[i].description, mods[i].author[0] ? "  -- " : "", mods[i].author);
            hint(d);
        }
    }
    hint("Os mods ligados por último têm prioridade quando dois trocam o mesmo arquivo. "
         "As opções desta aba valem a partir da próxima vez que o jogo abrir.");
}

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

void page_kbm(port_settings& s)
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
    hint("O mouse faz o papel do analógico direito: a câmera gira na velocidade do próprio jogo, "
         "ainda sem mira 1:1. \"Início do giro\" é onde o analógico começa no menor movimento: "
         "suba se o mouse devagar não mexe a câmera, desça se ela dá tranco. O mouse é capturado "
         "no primeiro clique ou tecla dentro do jogo; Alt+Tab e F1 soltam. Funciona junto com o "
         "controle. Para trocar teclas: [keyboard] map em user/settings.ini.");
    /* The layout as cellPad has it (the default plus [keyboard] map). It
     * scrolls inside what is left above the menu's bottom row. */
    const float fs = ImGui::GetFontSize();
    const float h = ImGui::GetContentRegionAvail().y - fs * 3.6f;
    if (h < fs * 3.0f) return;
    if (ImGui::BeginChild("kbm_keys", ImVec2(0, h), ImGuiChildFlags_Borders)) {
        if (ImGui::BeginTable("kbm_map", 2, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
            char key[32];
            for (int i = 0;; i++) {
                const char* a = cellPad_kbm_binding(i, key, sizeof key);
                if (!a) break;
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(0);
                ImGui::TextUnformatted(kbm_key_label(key));
                ImGui::TableSetColumnIndex(1);
                ImGui::TextUnformatted(kbm_action_label(a));
            }
            ImGui::EndTable();
        }
    }
    ImGui::EndChild();
}

/* What changed since the game started and needs a restart. */
std::string restart_note(const port_settings& s)
{
    std::string n;
    auto add = [&](const char* w) { n += n.empty() ? "" : ", "; n += w; };
    if (s.scale != g_boot.scale) add("resolução");
    if (s.display != g_boot.display) add("monitor");
    if (strcmp(s.voice, g_boot.voice) || strcmp(s.text, g_boot.text)) add("idioma");
    if (s.record_thread != g_boot.record_thread) add("thread de gravação");
    if (s.ultrawide != g_boot.ultrawide) add("ultrawide");
    return n;
}

void draw_menu()
{
    port_settings& s = *port_settings_get();
    ImGuiIO& io = ImGui::GetIO();
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), io.DisplaySize, IM_COL32(0, 0, 0, 150));
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowPos(ImVec2(io.DisplaySize.x * 0.5f, io.DisplaySize.y * 0.5f), ImGuiCond_Always,
                            ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(fs * 38.0f < io.DisplaySize.x * 0.92f ? fs * 38.0f : io.DisplaySize.x * 0.92f,
                                    fs * 26.0f < io.DisplaySize.y * 0.9f ? fs * 26.0f : io.DisplaySize.y * 0.9f),
                             ImGuiCond_Always);
    ImGui::Begin("inFAMOUS 2  ·  Opções", nullptr,
                 ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse |
                 ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::BeginTabBar("pages")) {
        if (ImGui::BeginTabItem("Vídeo")) { page_video(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Idioma")) { page_language(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Desempenho")) { page_performance(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Mods")) { page_mods(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Controle e saves")) { page_controller(s); ImGui::EndTabItem(); }
        if (ImGui::BeginTabItem("Teclado e mouse")) { page_kbm(s); ImGui::EndTabItem(); }
#ifdef INFAMOUS_COOP
        if (ImGui::BeginTabItem("Online")) { net_panel_body(); ImGui::EndTabItem(); }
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
enum MenuPage { MENU_MAIN, MENU_LOAD, MENU_NEW, MENU_OPTIONS };
MenuPage g_page = MENU_MAIN;
bool g_page_focus = true;      /* focus the page's first item on its first frame */

const ImU32 k_accent = IM_COL32(70, 200, 255, 255);

/* One line of the menu: big text, an optional line under it, a bar beside
 * the one under the pointer or the pad. */
bool menu_item(const char* id, const char* label, const char* sub, float scale = 1.0f)
{
    const float fs = ImGui::GetFontSize();
    ImFont* tf = (ImFont*)rsx_ui_title_font();
    const float big = fs * 1.75f * scale;
    const float h = big * 1.25f + (sub ? fs * 1.35f : 0.0f);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (g_page_focus) { ImGui::SetKeyboardFocusHere(); g_page_focus = false; }
    const bool pressed = ImGui::Selectable(id, false, 0, ImVec2(ImGui::GetContentRegionAvail().x, h));
    const bool hot = ImGui::IsItemHovered() || ImGui::IsItemFocused();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    if (hot) dl->AddRectFilled(p, ImVec2(p.x + fs * 0.22f, p.y + h - fs * 0.25f), k_accent);
    dl->AddText(tf, big, ImVec2(p.x + fs * 0.85f, p.y), hot ? IM_COL32(255, 255, 255, 255)
                                                            : IM_COL32(190, 196, 206, 210), label);
    if (sub)
        dl->AddText(ImVec2(p.x + fs * 0.9f, p.y + big * 1.12f), hot ? IM_COL32(150, 215, 255, 255)
                                                                    : IM_COL32(150, 158, 170, 190), sub);
    return pressed;
}

/* PIC1.PNG filling the window, darkened on the left where the menu is. */
void draw_backdrop(const ImVec2& d)
{
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    int iw = 0, ih = 0;
    if (void* tex = rsx_ui_image(&iw, &ih)) {
        const float da = d.x / d.y, ia = (float)iw / (float)ih;
        ImVec2 uv0(0, 0), uv1(1, 1);
        if (da > ia) { const float v = ia / da; uv0.y = (1 - v) * 0.5f; uv1.y = 1 - uv0.y; }
        else         { const float u = da / ia; uv0.x = (1 - u) * 0.5f; uv1.x = 1 - uv0.x; }
        bg->AddImage((ImTextureID)(uintptr_t)tex, ImVec2(0, 0), d, uv0, uv1);
    } else {
        bg->AddRectFilledMultiColor(ImVec2(0, 0), d, IM_COL32(14, 22, 38, 255), IM_COL32(8, 12, 22, 255),
                                    IM_COL32(2, 3, 6, 255), IM_COL32(4, 6, 12, 255));
    }
    const ImU32 dark = IM_COL32(0, 0, 0, 225), clear = IM_COL32(0, 0, 0, 0);
    bg->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(d.x * 0.65f, d.y), dark, clear, clear, dark);
    bg->AddRectFilled(ImVec2(0, 0), d, IM_COL32(0, 0, 0, g_page == MENU_OPTIONS ? 120 : 40));
}

void go_page(MenuPage p) { g_page = p; g_page_focus = true; }

/* A sub-page's name, in the menu's type. */
void page_title(const char* t)
{
    const float fs = ImGui::GetFontSize();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddText((ImFont*)rsx_ui_title_font(), fs * 1.3f, ImVec2(p.x + fs * 0.85f, p.y),
                                        k_accent, t);
    ImGui::Dummy(ImVec2(0, fs * 2.0f));
}

void draw_start()
{
    port_settings& s = *port_settings_get();
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 d = io.DisplaySize;
    const float fs = ImGui::GetFontSize();
    if (!g_saves_read) { read_saves(); g_saves_read = true; }
    draw_backdrop(d);

    /* the title, top left */
    ImDrawList* bg = ImGui::GetBackgroundDrawList();
    ImFont* tf = (ImFont*)rsx_ui_title_font();
    const ImVec2 tp(d.x * 0.07f, d.y * 0.10f);
    const float th = fs * 3.4f;
    bg->AddText(tf, th, tp, IM_COL32(255, 255, 255, 255), "inFAMOUS 2");
    bg->AddRectFilled(ImVec2(tp.x + 4, tp.y + th * 1.06f), ImVec2(tp.x + 4 + fs * 5.0f, tp.y + th * 1.06f + 5), k_accent);

    /* Circle, Escape: back to the main page. */
    if (g_page != MENU_MAIN &&
        (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false)))
        go_page(MENU_MAIN);

    const float top = tp.y + th * 1.06f + fs * 2.4f;
    const float width = g_page == MENU_OPTIONS ? (fs * 38.0f < d.x * 0.86f ? fs * 38.0f : d.x * 0.86f)
                                               : (fs * 34.0f < d.x * 0.62f ? fs * 34.0f : d.x * 0.62f);
    const float height = d.y - top - fs * 3.2f;
    ImGui::SetNextWindowPos(ImVec2(tp.x - fs * 0.9f, top), ImGuiCond_Always);
    ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
    if (g_page != MENU_OPTIONS) ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_NavHighlight, ImVec4(0, 0, 0, 0));
    ImGui::Begin("##start", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                 ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings |
                 ImGuiWindowFlags_NoScrollbar);
    bool go = false;
    switch (g_page) {
    case MENU_MAIN: {
        if (!g_saves.empty()) {
            const SaveInfo& n = g_saves[0];
            const std::string sub = n.title + "   ·   " + n.detail + "   ·   " + n.when;
            if (menu_item("##continue", "CONTINUAR", sub.c_str())) {
                /* The newest save. The game would pick its autosave itself;
                 * naming it only when it is another one keeps the usual
                 * start free of a backup. */
                const size_t k = n.dir.size();
                g_choice = (k >= 2 && n.dir.compare(k - 2, 2, "_0") == 0) ? -1 : 0;
                go = true;
            }
        }
        if (menu_item("##new", "NOVO JOGO", nullptr)) {
            if (g_saves.empty()) { g_choice = -1; go = true; }   /* the game's new-game screen comes anyway */
            else go_page(MENU_NEW);
        }
        if (!g_saves.empty() && menu_item("##load", "CARREGAR JOGO", nullptr)) go_page(MENU_LOAD);
#ifdef INFAMOUS_COOP
        if (menu_item("##online", "JOGAR ONLINE", "Hospedar ou entrar no mundo de um amigo")) g_net_open = true;
#endif
        if (menu_item("##options", "OPÇÕES", nullptr)) go_page(MENU_OPTIONS);
        if (menu_item("##quit", "SAIR", nullptr)) {
            port_log_drain();
            _Exit(0);
        }
        break; }
    case MENU_LOAD: {
        page_title("CARREGAR JOGO");
        for (int i = 0; i < (int)g_saves.size(); i++) {
            const SaveInfo& si = g_saves[i];
            const std::string sub = si.detail + "   ·   " + si.when;
            char id[32]; snprintf(id, sizeof id, "##save%d", i);
            if (menu_item(id, si.title.c_str(), sub.c_str(), 0.62f)) { g_choice = i; go = true; }
        }
        ImGui::Spacing();
        hint("O jogo grava o autosave por cima do atual logo depois de carregar, como no PS3. "
             "Antes, os saves são copiados para user/backups.");
        break; }
    case MENU_NEW: {
        page_title("NOVO JOGO");
        hint("Abre a tela de jogo novo do próprio inFAMOUS 2. Quando o jogo novo salvar, o autosave atual "
             "é substituído, como no PS3; antes, todos os saves são copiados para user/backups.");
        ImGui::Spacing();
        if (menu_item("##newyes", "COMEÇAR", nullptr, 0.8f)) { g_choice = -2; go = true; }
        if (menu_item("##newno", "VOLTAR", nullptr, 0.8f)) go_page(MENU_MAIN);
        break; }
    case MENU_OPTIONS: {
        ImGui::PopStyleColor(4);   /* the options' own widgets keep their colours */
        if (ImGui::BeginTabBar("pages")) {
            if (ImGui::BeginTabItem("Vídeo")) { page_video(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Idioma")) { page_language(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Desempenho")) { page_performance(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Mods")) { page_mods(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Controle e saves")) { page_controller(s); ImGui::EndTabItem(); }
            if (ImGui::BeginTabItem("Teclado e mouse")) { page_kbm(s); ImGui::EndTabItem(); }
            ImGui::EndTabBar();
        }
        const std::string note = restart_note(s);
        ImGui::SetCursorPosY(height - fs * 3.0f);
        ImGui::Separator();
        if (g_page_focus) { ImGui::SetKeyboardFocusHere(); g_page_focus = false; }
        if (ImGui::Button("VOLTAR", ImVec2(fs * 8.0f, fs * 1.8f))) go_page(MENU_MAIN);
        ImGui::SameLine();
        hint(note.empty() ? "As opções ficam gravadas. F1 (ou Select+Start segurados) abre esta tela no jogo."
                          : ("Ao entrar no jogo ele reabre para aplicar: " + note + ".").c_str());
        ImGui::PushStyleColor(ImGuiCol_Header, ImVec4(0, 0, 0, 0));   /* rebalance the pop above */
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImVec4(0, 0, 0, 0));
        ImGui::PushStyleColor(ImGuiCol_NavHighlight, ImVec4(0, 0, 0, 0));
        break; }
    }
    if (g_backup_failed) {
        ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(1.0f, 0.55f, 0.45f, 1.0f));
        ImGui::TextWrapped("Não deu para copiar os saves para user/backups, então o jogo não começou. "
                           "Veja o log.");
        ImGui::PopStyleColor();
    }
    ImGui::End();
    ImGui::PopStyleColor(4);

    /* the controls, bottom left */
    const char* keys = g_page == MENU_MAIN ? "X / Enter  selecionar" : "X / Enter  selecionar      O / Esc  voltar";
    bg->AddText(ImVec2(tp.x, d.y - fs * 2.2f), IM_COL32(200, 205, 214, 200), keys);
    if (go) play();
}

#ifdef INFAMOUS_COOP
/* ---- online co-op in the host's world: the Wi-Fi icon and its panel (coop_session.c) ----
 * The icon sits in the top-left corner: bars by link quality (green under 60 ms, yellow under
 * 120, red above or over 5% loss, grey offline), the ping beside it. A click (where the mouse
 * is the UI's: the start screen, the F1 menu, JOIN mode), F2, or Select+Triangle held half a
 * second opens the panel: status, host, join, disconnect, this machine's addresses, the video
 * preset. In game the panel takes the mouse the way the menu does, without the menu. */
bool g_join_mode = false;      /* this process is a JOIN thin client (port_coop_join_main) */
bool g_net_menu = false;       /* in game: the panel opened the menu for the mouse, not drawn */
bool g_net_init = false;
char g_net_addr[128];          /* the address field */
int  g_net_port = CR_DEFAULT_PORT;
int  g_net_confirm = 0;        /* in game: 1 = hosting needs a restart, 2 = joining does */
std::string g_net_note;        /* a line under the buttons */
double g_net_hold = 0.0;       /* Select+Triangle held, seconds */
char g_addrs[6][96];
int  g_naddrs = -1;

bool coop_icon_wanted()
{
    if (g_join_mode) return true;
    cr_status st; cr_get_status(&st);
    return port_settings_get()->coop_icon || st.state != CR_OFF;
}

/* The settings into the session (preset, split, overlay, video port). */
void net_apply_opts()
{
    const port_settings& s = *port_settings_get();
    uint16_t vp = 0;
    if (const char* v = getenv("PS3RECOMP_COOP_VIDEO_PORT")) vp = (uint16_t)atoi(v);
    cr_set_opts(s.coop_quality, s.coop_split, s.coop_overlay_video, vp);
}

/* Bars lit and their colour. */
int net_quality(const cr_status& st, ImU32* col)
{
    const double t = ImGui::GetTime();
    switch (st.state) {
    case CR_CONNECTED:
        if (st.loss_pct > 5.0f || st.rtt_ms >= 120) { *col = IM_COL32(255, 80, 70, 255); return 1; }
        if (st.rtt_ms >= 60 || st.rtt_ms < 0)      { *col = IM_COL32(255, 205, 60, 255); return 2; }
        *col = IM_COL32(80, 220, 120, 255); return 3;
    case CR_LOST:
        *col = fmod(t, 1.0) < 0.5 ? IM_COL32(255, 80, 70, 255) : IM_COL32(120, 40, 36, 255); return 1;
    case CR_JOINING:
        *col = IM_COL32(150, 190, 230, 255); return 1 + (int)fmod(t * 3.0, 3.0);
    case CR_HOSTING:
        *col = IM_COL32(150, 160, 175, 255); return 3;
    default:
        *col = IM_COL32(110, 116, 128, 255); return 0;
    }
}

const char* net_short(const cr_status& st, char* b, size_t n)
{
    switch (st.state) {
    case CR_CONNECTED: if (st.rtt_ms >= 0) snprintf(b, n, "%d ms", st.rtt_ms); else snprintf(b, n, "-- ms"); break;
    case CR_LOST:      snprintf(b, n, "reconectando"); break;
    case CR_JOINING:   snprintf(b, n, "conectando"); break;
    case CR_HOSTING:   snprintf(b, n, "aguardando"); break;
    default:           snprintf(b, n, "offline"); break;
    }
    return b;
}

/* The icon at `p` (top-left); true when clicked. */
bool net_icon(ImVec2 p, bool clickable)
{
    cr_status st; cr_get_status(&st);
    const float fs = ImGui::GetFontSize();
    const float sz = fs * 1.25f;
    char txt[32]; net_short(st, txt, sizeof txt);
    const ImVec2 ts = ImGui::CalcTextSize(txt);
    const ImVec2 a(p.x, p.y), b(p.x + sz + fs * 0.5f + ts.x + fs * 0.7f, p.y + sz + fs * 0.4f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const bool hot = clickable && ImGui::IsMouseHoveringRect(a, b, false);
    dl->AddRectFilled(a, b, hot ? IM_COL32(30, 60, 90, 200) : IM_COL32(0, 0, 0, 150), fs * 0.35f);
    ImU32 col; const int lit = net_quality(st, &col);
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

const char* net_state_text(const cr_status& st, char* b, size_t n)
{
    switch (st.state) {
    case CR_CONNECTED: snprintf(b, n, st.is_host ? "Jogando com %s" : "No mundo de %s", st.peer); break;
    case CR_LOST:      snprintf(b, n, st.is_host ? "O amigo (%s) caiu: esperando ele voltar" : "Conexão com %s perdida: reconectando...", st.peer); break;
    case CR_JOINING:   snprintf(b, n, "Conectando a %s...", st.peer); break;
    case CR_HOSTING:   snprintf(b, n, "Hospedando na porta UDP %d: esperando o amigo", port_settings_get()->coop_port); break;
    default:           snprintf(b, n, "Desligado"); break;
    }
    return b;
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
    std::vector<std::string> set = { std::string("PS3RECOMP_COOP_JOIN=") + addr };
    std::vector<std::string> drop = { "PS3RECOMP_COOP_HOST" };
    if (char** env = net_env(set, drop, false)) exec_self(env);
    g_net_note = "Não deu para reiniciar no modo convidado: veja o log.";
}

void net_host_click()
{
    port_settings& s = *port_settings_get();
    s.coop_port = g_net_port; save();
    net_apply_opts();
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
    char h[128]; uint16_t p;
    if (cs_parse_addr(g_net_addr, h, sizeof h, &p, CR_DEFAULT_PORT) != 0) {
        g_net_note = "Endereço inválido: use ip, ip:porta ou [ipv6]:porta.";
        return;
    }
    port_settings& s = *port_settings_get();
    snprintf(s.coop_peer, sizeof s.coop_peer, "%s", g_net_addr);
    save();
    g_net_note.clear();
    if (g_join_mode) { net_apply_opts(); cr_join(g_net_addr); return; }
    if (g_start) net_restart_join(g_net_addr);
    else g_net_confirm = 2;
}

void net_panel_body()
{
    port_settings& s = *port_settings_get();
    if (!g_net_init) {
        g_net_init = true;
        snprintf(g_net_addr, sizeof g_net_addr, "%s", s.coop_peer);
        g_net_port = s.coop_port;
    }
    cr_status st; cr_get_status(&st);
    const float fs = ImGui::GetFontSize();
    char b[192];
    ImU32 col; net_quality(st, &col);
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::ColorConvertU32ToFloat4(st.state == CR_OFF ? IM_COL32(200, 205, 214, 255) : col));
    ImGui::TextWrapped("%s", net_state_text(st, b, sizeof b));
    ImGui::PopStyleColor();
    if (st.state == CR_CONNECTED) {
        ImGui::Text("Ping %s   Perda %.1f%%   Vídeo %u kbps   Papel: %s", st.rtt_ms >= 0 ? (std::to_string(st.rtt_ms) + " ms").c_str() : "--",
                    st.loss_pct, st.video_kbps, st.is_host ? "host" : "convidado");
        const cs_quality* q = cs_quality_preset(cr_quality());
#ifdef COOP_HAVE_VIDEO
        cv_stats vs; memset(&vs, 0, sizeof vs);
        cv_get_stats(&vs);
        if (vs.running) {
            ImGui::TextDisabled("Imagem: %s, %dx%d, %.0f fps, %s, perda de vídeo %.1f%%%s", q->name, vs.width, vs.height,
                                vs.fps, vs.codec, vs.loss_pct,
                                vs.latency_ms >= 0 ? (", atraso " + std::to_string(vs.latency_ms) + " ms").c_str() : "");
        } else
#endif
        ImGui::TextDisabled("Imagem do amigo: %s", q->name);
    }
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

    if (!g_join_mode) {
        ImGui::SeparatorText("Hospedar: o amigo entra no seu mundo");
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
            if (ImGui::SmallButton("Copiar")) { ImGui::SetClipboardText(full.c_str()); g_net_note = "Copiado: " + full; }
            ImGui::PopID();
            ImGui::SameLine();
            ImGui::Text("%s: %s", label.c_str(), full.c_str());
        }
    }

    ImGui::SeparatorText(g_join_mode ? "Conectar a outro host" : "Entrar no mundo de um amigo");
    ImGui::SetNextItemWidth(fs * 15.0f);
    const bool enter = ImGui::InputTextWithHint("##addr", "100.x.y.z ou [ipv6]:porta", g_net_addr, sizeof g_net_addr,
                                                ImGuiInputTextFlags_EnterReturnsTrue);
    ImGui::SameLine();
    if (ImGui::Button("Conectar") || enter) net_join_click();

    int q = s.coop_quality;
    const char* qn[CS_QUALITY_N];
    for (int i = 0; i < CS_QUALITY_N; i++) qn[i] = cs_quality_preset(i)->name;
    ImGui::SetNextItemWidth(fs * 13.0f);
    if (ImGui::Combo("Qualidade do vídeo", &q, qn, CS_QUALITY_N)) { s.coop_quality = q; save(); cr_set_quality(q); }
    if (ImGui::IsItemHovered())
        ImGui::SetTooltip("O host escolhe; o convidado pode pedir menos. Vale na hora.");
    if (!g_join_mode) {
        bool v = s.coop_icon;
        if (ImGui::Checkbox("Mostrar o ícone de rede sempre", &v)) { s.coop_icon = v; save(); ui_visible_refresh(); }
    }
    if (!g_net_note.empty()) hint(g_net_note.c_str());
    hint(g_join_mode
         ? "Controle (ou WASD/IJKL/Espaço) joga como o segundo Cole. F2 ou Esc abre este painel, F11 tela cheia."
         : "Longe de casa: os dois na mesma tailnet do Tailscale (o host convida o amigo) e a porta UDP "
           "liberada na ACL. Atrás de CGNAT, o Tailscale resolve. Detalhes em docs/coop/REMOTE_SESSION.md. "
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
    if (net_icon(ImVec2(12.0f, 12.0f), clickable)) {
        if (g_start) g_net_open = !g_net_open; else net_toggle_ingame();
    }
    if (g_net_open) net_panel();
}

/* ---- JOIN mode: the friend's window (no game) -------------------------------------------
 * The picture is coop_video's (cv_present_frame, SDL_Renderer); the icon, the panel and the
 * banners are drawn over it with ImGui's SDL_Renderer backend from its overlay hook. Without
 * coop_video in the build the window is this file's own, black, with the same overlay: input
 * still goes to the host. */
struct JoinWin {
    SDL_Window* win = nullptr;       /* own window (no coop_video) */
    SDL_Renderer* ren = nullptr;
    bool imgui = false;
    bool frame = false;              /* a video frame has been shown */
} g_jw;

void join_fonts()
{
    ImGuiIO& io = ImGui::GetIO();
    static const char* const paths[] = {
        "/usr/share/fonts/rsms-inter-fonts/Inter-Medium.ttf",
        "/usr/share/fonts/truetype/inter/Inter-Medium.ttf",
        "/usr/share/fonts/inter/Inter-Medium.ttf",
        "/usr/share/fonts/TTF/Inter-Medium.ttf",
        "/usr/share/fonts/google-noto/NotoSans-Medium.ttf",
        "/usr/share/fonts/truetype/noto/NotoSans-Medium.ttf",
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

void join_draw(int w, int h)
{
    cr_status st; cr_get_status(&st);
    const float fs = ImGui::GetFontSize();
    if (st.state != CR_CONNECTED || !g_jw.frame) {
        char b[256], err[200];
        cr_last_error(err, sizeof err);
        if (st.state == CR_OFF) snprintf(b, sizeof b, "%s", err[0] ? err : "Desconectado. F2 abre o painel para conectar.");
        else if (st.state == CR_CONNECTED) snprintf(b, sizeof b, "Conectado a %s. Esperando a imagem do host...", st.peer);
        else net_state_text(st, b, sizeof b);
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        const float wrap = (float)w * 0.6f;
        const ImVec2 ts = ImGui::CalcTextSize(b, nullptr, false, wrap);
        const ImVec2 p((float)w * 0.5f - ts.x * 0.5f, (float)h * 0.5f - ts.y * 0.5f);
        dl->AddRectFilled(ImVec2(p.x - fs, p.y - fs * 0.7f), ImVec2(p.x + ts.x + fs, p.y + ts.y + fs * 0.7f), IM_COL32(0, 0, 0, 170), fs * 0.5f);
        dl->AddText(nullptr, 0.0f, p, IM_COL32(230, 235, 242, 255), b, nullptr, wrap);
    }
    if (net_icon(ImVec2(12.0f, 12.0f), true)) g_net_open = !g_net_open;
    if (g_net_open) net_panel();
}

void join_overlay(void* renderer, int w, int h, void*)
{
    SDL_Renderer* r = (SDL_Renderer*)renderer;
    if (!g_jw.imgui) {
#ifdef COOP_HAVE_VIDEO
        SDL_Window* win = g_jw.win ? g_jw.win : (SDL_Window*)cv_present_window();
#else
        SDL_Window* win = g_jw.win;
#endif
        if (!win || !r) return;
        IMGUI_CHECKVERSION();
        ImGui::CreateContext();
        ImGuiIO& io = ImGui::GetIO();
        io.IniFilename = nullptr;
        io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
        join_fonts();
        style();
        if (!ImGui_ImplSDL2_InitForSDLRenderer(win, r) || !ImGui_ImplSDLRenderer2_Init(r)) {
            fprintf(stderr, "[coop join] the overlay could not start: no icon or panel\n");
            ImGui::DestroyContext();
            g_jw.ren = nullptr;
            return;
        }
        g_jw.win = win; g_jw.ren = r; g_jw.imgui = true;
    }
    ImGui_ImplSDLRenderer2_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    { ImGuiIO& io = ImGui::GetIO();
      const float sc = io.DisplaySize.y > 0 ? io.DisplaySize.y / 1080.0f * 20.0f / 36.0f : 0.55f;
      io.FontGlobalScale = sc < 0.42f ? 0.42f : sc > 1.6f ? 1.6f : sc; }
    ImGui::NewFrame();
    join_draw((int)ImGui::GetIO().DisplaySize.x, (int)ImGui::GetIO().DisplaySize.y);
    (void)w; (void)h;
    ImGui::Render();
    ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), r);
}

uint8_t join_axis(Sint16 v) { return (uint8_t)(((int)v + 32768) >> 8); }

/* The local pad (the first controller) plus the keyboard and mouse, as cellPad reads them. */
cs_sample join_read_pad(SDL_GameController* gc, bool ui_keys, bool ui_mouse)
{
    cs_sample p; memset(&p, 0, sizeof p);
    p.lx = p.ly = p.rx = p.ry = 128;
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
        if (SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 8000) p.buttons |= 1u << 8;    /* L2 */
        if (SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 8000) p.buttons |= 1u << 9;   /* R2 */
        p.lx = join_axis(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX));
        p.ly = join_axis(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY));
        p.rx = join_axis(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTX));
        p.ry = join_axis(SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_RIGHTY));
    }
    if (!ui_keys) {   /* cellPad's default keyboard layout (pad_kbm.h), without the mouse camera */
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
        const int kx = (ks[SDL_SCANCODE_D] ? 1 : 0) - (ks[SDL_SCANCODE_A] ? 1 : 0);
        const int ky = (ks[SDL_SCANCODE_S] ? 1 : 0) - (ks[SDL_SCANCODE_W] ? 1 : 0);
        const int cx = (ks[SDL_SCANCODE_L] ? 1 : 0) - (ks[SDL_SCANCODE_J] ? 1 : 0);
        const int cy = (ks[SDL_SCANCODE_K] ? 1 : 0) - (ks[SDL_SCANCODE_I] ? 1 : 0);
        if (kx || ky) { p.lx = (uint8_t)(128 + kx * 127); p.ly = (uint8_t)(128 + ky * 127); }
        if (cx || cy) { p.rx = (uint8_t)(128 + cx * 127); p.ry = (uint8_t)(128 + cy * 127); }
    }
    if (!ui_mouse) {
        const Uint32 mb = SDL_GetMouseState(nullptr, nullptr);
        if (mb & SDL_BUTTON(SDL_BUTTON_LEFT)) p.buttons |= 1u << 11;    /* R1: shoot */
        if (mb & SDL_BUTTON(SDL_BUTTON_RIGHT)) p.buttons |= 1u << 10;   /* L1: aim */
    }
    return p;
}

SDL_GameController* join_open_pad()
{
    for (int i = 0; i < SDL_NumJoysticks(); i++)
        if (SDL_IsGameController(i))
            if (SDL_GameController* gc = SDL_GameControllerOpen(i)) {
                fprintf(stderr, "[coop join] controller: %s\n", SDL_GameControllerName(gc) ? SDL_GameControllerName(gc) : "?");
                return gc;
            }
    return nullptr;
}
#endif /* INFAMOUS_COOP */

void draw(void*)
{
    if (!g_styled) { style(); g_styled = true; }
    /* Frames presented over half a second. */
    g_fps_t += rsx_ui_frame_dt();
    if (g_fps_t >= 0.5) {
        const unsigned f = ppu_boot_frames_presented();
        g_fps = (double)(f - g_fps_frames) / g_fps_t;
        g_fps_frames = f; g_fps_t = 0.0;
    }
#ifdef INFAMOUS_COOP
    if (g_start) { draw_start(); net_overlay(); return; }
    if (port_settings_get()->fps_counter) draw_fps();
    if (rsx_ui_menu_open() && !g_net_menu) draw_menu();
    net_overlay();
#else
    if (g_start) { draw_start(); return; }
    if (port_settings_get()->fps_counter) draw_fps();
    if (rsx_ui_menu_open()) draw_menu();
#endif
}

} /* namespace */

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
    g_boot = *port_settings_get();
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

#ifdef INFAMOUS_COOP
/* JOIN mode (ui.h). */
int port_coop_join_main(int argc, char** argv, const char* addr)
{
    g_argc = argc; g_argv = argv;
    g_join_mode = true;
    port_settings* ps = port_settings_get();
    port_settings_load(ps, port_settings_path());
    g_net_init = true;
    g_net_port = ps->coop_port;
    snprintf(g_net_addr, sizeof g_net_addr, "%s", addr && *addr ? addr : ps->coop_peer);
    if (g_net_addr[0] && strcmp(ps->coop_peer, g_net_addr)) {   /* remembered for the next time */
        snprintf(ps->coop_peer, sizeof ps->coop_peer, "%s", g_net_addr);
        save();
    }
    fprintf(stderr, "[coop join] JOIN mode: no game here, the host's world in this window (build %s)\n", cs_build_id());
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "[coop join] SDL could not start: %s\n", SDL_GetError());
        return 1;
    }
    net_apply_opts();
    if (g_net_addr[0]) cr_join(g_net_addr);
    else g_net_open = true;
#ifdef COOP_HAVE_VIDEO
    cv_present_set_overlay(join_overlay, nullptr);
#else
    g_jw.win = SDL_CreateWindow("inFAMOUS 2 - co-op", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1280, 720,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    g_jw.ren = g_jw.win ? SDL_CreateRenderer(g_jw.win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC) : nullptr;
    if (!g_jw.ren) {
        fprintf(stderr, "[coop join] no window: %s\n", SDL_GetError());
        cr_disconnect(); SDL_Quit();
        return 1;
    }
    fprintf(stderr, "[coop join] this build has no coop_video.c: input goes to the host, no picture here\n");
#endif
    SDL_GameController* gc = join_open_pad();
    double hold = 0.0;
    Uint64 last = SDL_GetPerformanceCounter();
    unsigned no_window = 0;
    bool quit = false;
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (g_jw.imgui) ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT) quit = true;
            else if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_CLOSE) quit = true;
            else if (e.type == SDL_CONTROLLERDEVICEADDED && !gc) gc = join_open_pad();
            else if (e.type == SDL_CONTROLLERDEVICEREMOVED && gc &&
                     e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(gc))) {
                SDL_GameControllerClose(gc); gc = join_open_pad();
            } else if (e.type == SDL_KEYDOWN && !e.key.repeat) {
                const bool typing = g_jw.imgui && ImGui::GetIO().WantTextInput;
                if (e.key.keysym.sym == SDLK_F11 && g_jw.win) {
                    const bool fsw = SDL_GetWindowFlags(g_jw.win) & SDL_WINDOW_FULLSCREEN_DESKTOP;
                    SDL_SetWindowFullscreen(g_jw.win, fsw ? 0 : SDL_WINDOW_FULLSCREEN_DESKTOP);
                } else if (e.key.keysym.sym == SDLK_F2 || (e.key.keysym.sym == SDLK_ESCAPE && !typing)) {
                    g_net_open = !g_net_open;
                }
            }
        }
        const Uint64 now = SDL_GetPerformanceCounter();
        const double dt = (double)(now - last) / (double)SDL_GetPerformanceFrequency();
        last = now;
        /* Select+Triangle held half a second: the panel, as in the game */
        if (gc && SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK) && SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_Y)) {
            const double before = hold; hold += dt;
            if (before < 0.5 && hold >= 0.5) g_net_open = !g_net_open;
        } else hold = 0.0;
        /* the pad goes to the host unless the panel has it */
        const bool ui_keys = g_net_open || (g_jw.imgui && ImGui::GetIO().WantCaptureKeyboard);
        const bool ui_mouse = g_net_open || (g_jw.imgui && ImGui::GetIO().WantCaptureMouse);
        const bool focus = g_jw.win && (SDL_GetWindowFlags(g_jw.win) & SDL_WINDOW_INPUT_FOCUS);
        cs_sample p;
        if (g_net_open) { memset(&p, 0, sizeof p); p.lx = p.ly = p.rx = p.ry = 128; }
        else p = join_read_pad(gc, ui_keys || !focus, ui_mouse || !focus);
        cr_client_pad(&p);
#ifdef COOP_HAVE_VIDEO
        const int r = cv_present_frame();
        if (r == 1) g_jw.frame = true;
        if (r < 0) {
            if (++no_window == 200) { fprintf(stderr, "[coop join] the video presenter has no window: giving up\n"); quit = true; }
        } else no_window = 0;
        if (!g_jw.win && r >= 0) g_jw.win = (SDL_Window*)cv_present_window();
        if (r != 1) SDL_Delay(4);   /* the 120 Hz input sender runs on its own thread */
#else
        (void)no_window;
        int ow = 0, oh = 0;
        SDL_GetRendererOutputSize(g_jw.ren, &ow, &oh);
        SDL_SetRenderDrawColor(g_jw.ren, 8, 10, 16, 255);
        SDL_RenderClear(g_jw.ren);
        join_overlay(g_jw.ren, ow, oh, nullptr);
        SDL_RenderPresent(g_jw.ren);
#endif
    }
    fprintf(stderr, "[coop join] window closed: leaving\n");
    cr_disconnect();
    if (g_jw.imgui) { ImGui_ImplSDLRenderer2_Shutdown(); ImGui_ImplSDL2_Shutdown(); ImGui::DestroyContext(); g_jw.imgui = false; }
#ifdef COOP_HAVE_VIDEO
    cv_present_set_overlay(nullptr, nullptr);
    cv_present_close();
#else
    SDL_DestroyRenderer(g_jw.ren); SDL_DestroyWindow(g_jw.win);
#endif
    if (gc) SDL_GameControllerClose(gc);
    SDL_Quit();
    port_log_drain();
    return 0;
}
#endif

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
        int disp = 0;
        const char* e = getenv("PS3RECOMP_VK_DISPLAY");
        if (e && *e) disp = atoi(e);
        if (disp < 0 || disp >= SDL_GetNumVideoDisplays()) disp = 0;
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

#ifndef PS3RECOMP_UI

void port_ui_init(int, char**) {}
void port_ui_backend_ready(void) {}
void port_ui_wait_start(void) {}
int port_ui_start_screen(void) { return 0; }

#endif

#ifdef INFAMOUS_COOP
#include "coop_session.h"
/* libs/input/cellPad.c (the fork): the host program feeds a pad port */
extern "C" void cellPad_remote_set(int port, uint16_t buttons, uint8_t lx, uint8_t ly, uint8_t rx, uint8_t ry, uint32_t now_ms);
extern "C" void cellPad_remote_clear(int port);

/* The friend's pad onto port 1, where stream mode's clone reads (coop.c claim_pad1). */
static void coop_pad_sink(void*, int active, const cs_sample* p)
{
    if (active) cellPad_remote_set(1, p->buttons, p->lx, p->ly, p->rx, p->ry, 0);
    else cellPad_remote_clear(1);
}

void port_coop_boot(void)
{
    const port_settings& s = *port_settings_get();
    uint16_t vp = 0;
    if (const char* v = getenv("PS3RECOMP_COOP_VIDEO_PORT")) vp = (uint16_t)atoi(v);
    cr_set_opts(s.coop_quality, s.coop_split, s.coop_overlay_video, vp);
    cr_set_pad_sink(coop_pad_sink, nullptr);
    const char* h = getenv("PS3RECOMP_COOP_HOST");
    if (!h || !*h) return;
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
