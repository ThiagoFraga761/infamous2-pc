// infamous2-launcher: the Setup and Play window (SDL2 + Dear ImGui).
//
//   infamous2-launcher [--dir PORTABLE] [--root KIT] [--game PATH] [--rpcs3 PATH] [--dry-build]
//   --start pc|game|install|play   open on that step (play = as if already installed)
//   test hooks: --screen N --screenshot FILE.bmp [--demo]   (render N frames, save, exit)
//               --auto-install   (with --game: run the install without clicks, exit 0/1)
//
// The window only drives tools/setup's core (detect, check-game, import) and the
// kit's build script; nothing here knows how a game is decrypted or compiled.
// Keyboard, mouse, touch (SDL's touch-to-mouse) and gamepad (ImGui nav) all work.
#include "decrypt.hpp"
#include "fsutil.hpp"
#include "import.hpp"
#include "setup_core.hpp"

#include "imgui.h"
#include "imgui_impl_sdl2.h"
#include "imgui_impl_sdlrenderer2.h"

#include <SDL2/SDL.h>

#ifdef SETUP_HAVE_STB
#include "stb_image.h"
#endif

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <thread>

#include "imgui_internal.h"
#ifndef IM_PI
#define IM_PI 3.14159265358979323846f
#endif

using namespace setup;

namespace {

// ---------------------------------------------------------------- text (en / pt-BR)
enum Str {
    S_TITLE, S_SUB, S_STEP_PC, S_STEP_GAME, S_STEP_INSTALL, S_STEP_PLAY,
    S_PC_H, S_PC_HELP, S_CPU, S_RAM, S_DISK, S_GPU, S_DECRYPT, S_PRESET, S_OK, S_WARN, S_BLOCK, S_NONE_FOUND, S_RECHECK, S_NEXT, S_BACK,
    S_GAME_H, S_GAME_HELP, S_PICK_FOLDER, S_PICK_ISO, S_DROP, S_PATH, S_GAME_OK, S_GAME_IMAGE, S_GAME_BAD, S_NO_PICKER, S_GAME_BIN,
    S_INST_H, S_INST_HELP, S_INSTALL, S_CANCEL, S_ETA, S_LOG, S_DONE, S_RETRY,
    S_PLAY_H, S_PLAY_HELP, S_PLAY, S_NO_LAUNCHER, S_FOLDER, S_LEGAL,
    S_RECOMMENDED, S_DROP_BIG, S_DROP_SMALL, S_OPEN_FOLDER, S_INSTALLED_AT, S_FREE, S_TOTAL, S_T_COPY, S_T_DUMP, S_T_TOOLS,
    S_T_TOOLKIT, S_T_LIFT, S_T_BUILD, S_WORKING, S_COUNT
};
const char *const kText[S_COUNT][2] = {
    {"inFAMOUS 2", "inFAMOUS 2"},
    {"PC PORT", "PORT PARA PC"},
    {"Your PC", "Seu PC"}, {"Your game", "Seu jogo"}, {"Install", "Instalar"}, {"Play", "Jogar"},
    {"Checking your PC", "Verificando seu PC"},
    {"Setup reads your hardware and picks a starting preset. Nothing is changed on your system.",
     "O Setup lê seu hardware e escolhe um preset inicial. Nada é alterado no seu sistema."},
    {"Processor", "Processador"}, {"Memory", "Memória"}, {"Disk", "Disco"}, {"Graphics", "Gráficos"}, {"Decryptor", "Decifrador"}, {"Preset", "Preset"},
    {"OK", "OK"}, {"CHECK", "ATENÇÃO"}, {"BLOCKED", "BLOQUEADO"},
    {"Not found: install RPCS3 (with the PS3 firmware) or its flatpak", "Não achei: instale o RPCS3 (com o firmware do PS3) ou o flatpak"},
    {"Check again", "Verificar de novo"}, {"Continue", "Continuar"}, {"Back", "Voltar"},
    {"Choose your game", "Escolha seu jogo"},
    {"Use your own copy: the game's folder (the one with PS3_GAME) or a disc image (.iso). Nothing of the game is downloaded or shared.",
     "Use a sua cópia: a pasta do jogo (a que tem PS3_GAME) ou uma imagem de disco (.iso). Nada do jogo é baixado nem compartilhado."},
    {"Choose folder", "Escolher pasta"}, {"Choose .iso", "Escolher .iso"},
    {"or drop it on this window", "ou solte nesta janela"},
    {"Path", "Caminho"},
    {"Found inFAMOUS 2 (BCUS98125 01.00). Ready to install.", "inFAMOUS 2 encontrado (BCUS98125 01.00). Pronto para instalar."},
    {"Disc image of inFAMOUS 2 (BCUS98125). Setup will extract and decrypt it.", "Imagem de disco do inFAMOUS 2 (BCUS98125). O Setup vai extrair e decifrar."},
    {"This is not usable yet", "Isto ainda não serve"},
    {"No file picker found (zenity or kdialog): type the path or drop it here.", "Nenhum seletor de arquivos (zenity ou kdialog): digite o caminho ou solte aqui."},
    {"Only the encrypted EBOOT.BIN is there. Setup will decrypt it.", "Só o EBOOT.BIN cifrado está aí. O Setup vai decifrar."},
    {"Install", "Instalar"},
    {"Setup copies your game into its own folder, decrypts the executable, translates the game's code and builds it. The build is the long part.",
     "O Setup copia o jogo para a pasta dele, decifra o executável, traduz o código do jogo e compila. A compilação é a parte demorada."},
    {"Install now", "Instalar agora"}, {"Cancel", "Cancelar"},
    {"left", "restantes"}, {"Details", "Detalhes"}, {"Installed.", "Instalado."}, {"Try again", "Tentar de novo"},
    {"Ready to play", "Pronto para jogar"},
    {"The game runs natively with the settings of your preset. Press F1 inside the game for its menu.",
     "O jogo roda nativo com as configurações do seu preset. Aperte F1 no jogo para abrir o menu."},
    {"Play", "Jogar"}, {"The game's start script was not found next to Setup.", "O script de início do jogo não foi encontrado ao lado do Setup."},
    {"Portable folder", "Pasta portátil"},
    {"Your game is never included or downloaded. Setup works only on the copy you own.", "O jogo nunca vem junto nem é baixado. O Setup trabalha só na cópia que você tem."},
    {"recommended for this PC", "recomendado para este PC"},
    {"Drop your game here", "Solte seu jogo aqui"}, {"a folder with PS3_GAME, or a .iso", "uma pasta com PS3_GAME, ou um .iso"},
    {"Open folder", "Abrir pasta"}, {"Installed at", "Instalado em"}, {"free", "livres"}, {"total", "total"},
    {"Copy and decrypt", "Copiar e decifrar"}, {"Check the game", "Conferir o jogo"}, {"Check the tools", "Conferir as ferramentas"},
    {"Get the translator", "Baixar o tradutor"}, {"Translate the game's code", "Traduzir o código do jogo"}, {"Build the port", "Compilar o port"},
    {"Working", "Trabalhando"},
};

// ---------------------------------------------------------------- state
enum class Step { Pc, Game, Install, Play };

struct Job {
    std::atomic<bool> running{false}, done{false}, ok{false}, cancel{false};
    std::mutex m;
    std::string stage, message;
    int stage_kind = 0;               // 0 import, 1 build
    double fraction = 0;              // overall 0..1
    uint64_t io_done = 0, io_total = 0;
    std::chrono::steady_clock::time_point t0;
    std::deque<std::string> log;
    std::thread th;
};

struct App {
    std::string dir, root, game_path, rpcs3;
    bool root_given = false;
    bool dry_build = false, demo = false, karma = false, auto_install = false;
    int lang = 0;
    Step step = Step::Pc;

    Hardware hw;
    std::vector<std::string> decryptors;
    GameCheck game;
    bool game_checked = false;
    char path_buf[2048] = "";
    std::string checked_path;

    Job job;
    std::string picker;               // "zenity", "kdialog" or ""
    std::atomic<bool> picking{false};
    std::mutex pick_m;
    std::string pick_result;
    bool pick_ready = false;
    std::thread pick_th;
    pid_t game_pid = 0;               // the launched game, reaped in the frame loop
    bool launch_failed = false;
    float scale = 1.0f;

    // look
    Step shown_step = Step::Pc;
    int fade_from = -1;
    float fade = 1.0f;
    bool step_fade_enabled = true;
    bool drag_hover = false;
    bool show_log = false;
    float shown = 0;                  // smoothed install progress for the ring
};

const char *T(const App &a, Str s) { return kText[s][a.lang]; }

// ---------------------------------------------------------------- helpers
std::string kit_script(const App &a) {
    for (const char *rel : {"build-from-my-disc.sh", "scripts/kit/build-from-my-disc.sh"})
        if (fs::is_file(fs::join(a.root, rel))) return fs::join(a.root, rel);
    return "";
}
std::string play_script(const App &a) {
    for (const char *rel : {"Jogar.sh", "work/play.sh"})
        if (fs::is_file(fs::join(a.root, rel))) return fs::join(a.root, rel);
    return "";
}
std::string fmt_mb(long long mb) {
    char b[48];
    if (mb >= 1024) snprintf(b, sizeof b, "%.1f GB", mb / 1024.0);
    else snprintf(b, sizeof b, "%lld MB", mb);
    return b;
}
std::string fmt_eta(double s) {
    char b[32];
    if (s < 0 || s > 99 * 3600) return "";
    if (s >= 3600) snprintf(b, sizeof b, "%d h %02d min", (int)(s / 3600), (int)(fmod(s, 3600) / 60));
    else if (s >= 60) snprintf(b, sizeof b, "%d min", (int)(s / 60) + 1);
    else snprintf(b, sizeof b, "%d s", (int)s + 1);
    return b;
}

void refresh_pc(App &a) {
    a.hw = detect_hardware(a.dir);
    DecryptOptions o;
    o.rpcs3_path = a.rpcs3;
    a.decryptors = decrypt_providers(o);
}
void refresh_game(App &a) {
    a.checked_path = a.path_buf;
    a.game = a.checked_path.empty() ? GameCheck() : check_game(a.checked_path, kExpectEboot);
    a.game_checked = !a.checked_path.empty();
}
bool game_usable(const App &a) {
    return a.game_checked && (a.game.status == GameStatus::Ok || a.game.status == GameStatus::Image || a.game.status == GameStatus::Encrypted);
}
bool pc_blocked(const App &a) {
    for (const Problem &p : a.hw.problems) if (p.blocking) return true;
    return false;
}

void set_stage(Job &j, const std::string &s, int kind) {
    std::lock_guard<std::mutex> l(j.m);
    j.stage = s;
    j.stage_kind = kind;
}
void add_log(Job &j, const std::string &line) {
    std::lock_guard<std::mutex> l(j.m);
    j.log.push_back(line);
    if (j.log.size() > 400) j.log.pop_front();
}

struct InstallSpec {
    std::string source, game_dir, rpcs3, root;
    std::string root_dir;
    bool dry_build = false;
};

void run_install(App *ap, InstallSpec spec) {
    App &a = *ap;
    Job &j = a.job;
    auto fail = [&](const std::string &msg) {
        std::lock_guard<std::mutex> l(j.m);
        j.message = msg;
        j.ok = false;
        j.done = true;
        j.running = false;
    };

    ImportOptions o;
    o.source = spec.source;
    o.game_dir = spec.game_dir;
    o.expect_sha256 = kExpectEboot;
    o.decrypt.rpcs3_path = spec.rpcs3;
    o.decrypt.cancel = &j.cancel;
    o.progress = [&](uint64_t done, uint64_t total) {
        std::lock_guard<std::mutex> l(j.m);
        j.io_done = done;
        j.io_total = total;
        j.fraction = 0.25 * (total ? (double)done / (double)total : 0);
        return !j.cancel.load();
    };
    o.stage = [&](const std::string &s) { set_stage(j, s, 0); add_log(j, "==> " + s); };
    ImportResult r = import_game(o);
    if (!r.ok) { fail(r.message); return; }
    add_log(j, r.message);
    { std::lock_guard<std::mutex> l(j.m); j.fraction = 0.25; }
    if (j.cancel) { fail("cancelled"); return; }

    std::string script = spec.root;
    if (script.empty()) { fail("the build script (build-from-my-disc.sh) was not found next to Setup"); return; }
    set_stage(j, "1/5", 1);
    std::vector<std::string> argv = {"bash", script, o.game_dir};
    if (spec.dry_build) argv.push_back("--check");
    int rc = fs::run_stream(argv, [&](const std::string &line) {
        add_log(j, line);
        if (line.compare(0, 4, "==> ") == 0 && line.size() > 6 && isdigit((unsigned char)line[4]) && line[5] == '/') {
            int n = line[4] - '0';
            std::lock_guard<std::mutex> l(j.m);
            j.stage = line.substr(4);
            j.fraction = std::min(1.0, 0.25 + 0.15 * (n - 1));
        }
    }, j.cancel, spec.root_dir);
    if (j.cancel || rc == -2) { fail("cancelled"); return; }
    if (rc != 0) { fail("the build stopped (exit " + std::to_string(rc) + "); see Details"); return; }
    std::lock_guard<std::mutex> l(j.m);
    j.fraction = 1;
    j.ok = true;
    j.done = true;
    j.running = false;
}

void start_install(App &a) {
    if (a.job.th.joinable()) a.job.th.join();
    {
        std::lock_guard<std::mutex> l(a.job.m);
        a.job.log.clear();
        a.job.message.clear();
        a.job.stage.clear();
        a.job.fraction = 0;
        a.job.io_done = a.job.io_total = 0;
    }
    a.job.cancel = false;
    a.job.done = false;
    a.job.ok = false;
    a.job.running = true;
    a.job.t0 = std::chrono::steady_clock::now();
    InstallSpec spec;
    spec.source = a.checked_path;
    spec.game_dir = fs::join(a.dir, "game");
    spec.rpcs3 = a.rpcs3;
    spec.root = kit_script(a);
    spec.root_dir = a.root;
    spec.dry_build = a.dry_build;
    a.job.th = std::thread(run_install, &a, spec);
}

void pick(App &a, bool iso) {
    if (a.picking) return;
    std::vector<std::string> argv;
    if (a.picker == "zenity") {
        argv = {"zenity", "--file-selection"};
        if (!iso) argv.push_back("--directory");
        else argv.push_back("--file-filter=*.iso *.ISO");
    } else if (a.picker == "kdialog") {
        argv = iso ? std::vector<std::string>{"kdialog", "--getopenfilename", ".", "*.iso"} : std::vector<std::string>{"kdialog", "--getexistingdirectory", "."};
    } else {
        return;
    }
    if (a.pick_th.joinable()) a.pick_th.join();
    a.picking = true;
    a.pick_th = std::thread([&a, argv]() {
        std::string p = fs::run_capture(argv, 600);
        std::lock_guard<std::mutex> l(a.pick_m);
        a.pick_result = p;
        a.pick_ready = true;
        a.picking = false;
    });
}

void poll_picker(App &a) {
    std::string p;
    {
        std::lock_guard<std::mutex> l(a.pick_m);
        if (!a.pick_ready) return;
        p = a.pick_result;
        a.pick_ready = false;
    }
    if (!p.empty() && p.size() < sizeof a.path_buf) { snprintf(a.path_buf, sizeof a.path_buf, "%s", p.c_str()); refresh_game(a); }
}

void poll_game(App &a) {
    if (a.game_pid <= 0) return;
    int st = 0;
    pid_t w = waitpid(a.game_pid, &st, WNOHANG);
    if (w == a.game_pid) {
        a.launch_failed = WIFEXITED(st) && WEXITSTATUS(st) == 127;
        a.game_pid = 0;
    }
}

// ---------------------------------------------------------------- look
ImFont *g_title = nullptr, *g_bold = nullptr, *g_big = nullptr;
SDL_Texture *g_hero[4] = {nullptr, nullptr, nullptr, nullptr};
int g_hero_w[4] = {0, 0, 0, 0}, g_hero_h[4] = {0, 0, 0, 0};
float g_alpha = 1.0f;   // page fade, applied by hand to every colour drawn through C()

struct Palette { ImU32 accent, accent_dim, bg, panel, panel2, line, text, dim, ok, warn, bad; };
Palette palette(bool karma) {
    Palette p;
    p.accent = karma ? IM_COL32(236, 70, 70, 255) : IM_COL32(52, 168, 255, 255);
    p.accent_dim = karma ? IM_COL32(120, 36, 40, 255) : IM_COL32(26, 82, 132, 255);
    p.bg = IM_COL32(9, 11, 17, 255);
    p.panel = IM_COL32(17, 20, 29, 255);
    p.panel2 = IM_COL32(27, 31, 44, 255);
    p.line = IM_COL32(255, 255, 255, 18);
    p.text = IM_COL32(236, 239, 247, 255);
    p.dim = IM_COL32(133, 142, 165, 255);
    p.ok = IM_COL32(70, 205, 140, 255);
    p.warn = IM_COL32(244, 184, 64, 255);
    p.bad = IM_COL32(244, 98, 98, 255);
    return p;
}

// colour with the page fade (and an optional extra factor) multiplied into its alpha
ImU32 C(ImU32 c, float mul = 1.0f) {
    float a = ((c >> IM_COL32_A_SHIFT) & 0xFF) * g_alpha * mul;
    return (c & ~IM_COL32_A_MASK) | ((ImU32)(a < 0 ? 0 : a > 255 ? 255 : a) << IM_COL32_A_SHIFT);
}
ImVec4 V(ImU32 c) { return ImGui::ColorConvertU32ToFloat4(C(c)); }
ImU32 mix(ImU32 a, ImU32 b, float t) {
    auto ch = [&](int s) { return (ImU32)(((a >> s) & 0xFF) * (1 - t) + ((b >> s) & 0xFF) * t); };
    return IM_COL32(ch(IM_COL32_R_SHIFT), ch(IM_COL32_G_SHIFT), ch(IM_COL32_B_SHIFT), ch(IM_COL32_A_SHIFT));
}

void apply_style(const Palette &p) {
    ImGuiStyle &s = ImGui::GetStyle();
    s = ImGuiStyle();
    ImGui::StyleColorsDark();
    ImVec4 *c = s.Colors;
    c[ImGuiCol_WindowBg] = V(p.bg);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Text] = V(p.text);
    c[ImGuiCol_TextDisabled] = V(p.dim);
    c[ImGuiCol_Button] = V(p.panel2);
    c[ImGuiCol_ButtonHovered] = V(mix(p.panel2, p.accent, 0.22f));
    c[ImGuiCol_ButtonActive] = V(mix(p.panel2, p.accent, 0.4f));
    c[ImGuiCol_FrameBg] = V(p.panel2);
    c[ImGuiCol_FrameBgHovered] = V(mix(p.panel2, p.accent, 0.1f));
    c[ImGuiCol_FrameBgActive] = V(mix(p.panel2, p.accent, 0.16f));
    c[ImGuiCol_Border] = V(p.line);
    c[ImGuiCol_NavHighlight] = V(p.accent);
    c[ImGuiCol_Header] = V(p.panel2);
    c[ImGuiCol_HeaderHovered] = V(mix(p.panel2, p.accent, 0.2f));
    c[ImGuiCol_HeaderActive] = V(mix(p.panel2, p.accent, 0.3f));
    c[ImGuiCol_ScrollbarBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_ScrollbarGrab] = V(p.accent_dim);
    s.WindowBorderSize = 0;
    s.FrameRounding = 12;
    s.ChildRounding = 16;
    s.FramePadding = ImVec2(20, 13);
    s.ItemSpacing = ImVec2(14, 14);
    s.ScrollbarRounding = 8;
    s.ScrollbarSize = 10;
}

// ---- vector icons, all drawn from lines and circles so they stay sharp at any scale
enum class Ico { Check, Warn, Cross, Cpu, Ram, Disk, Gpu, Key, Disc, Play, Download, Monitor, Spark, Folder };

void icon(Ico k, ImVec2 c, float s, ImU32 col) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    float t = std::max(1.6f, s * 0.11f);
    col = C(col);
    auto P = [&](float x, float y) { return ImVec2(c.x + x * s, c.y + y * s); };
    switch (k) {
        case Ico::Check:
            d->AddPolyline((ImVec2[]){P(-0.45f, 0.02f), P(-0.1f, 0.38f), P(0.5f, -0.34f)}, 3, col, 0, t * 1.2f);
            break;
        case Ico::Cross:
            d->AddLine(P(-0.38f, -0.38f), P(0.38f, 0.38f), col, t * 1.2f);
            d->AddLine(P(0.38f, -0.38f), P(-0.38f, 0.38f), col, t * 1.2f);
            break;
        case Ico::Warn:
            d->AddTriangle(P(0, -0.55f), P(0.55f, 0.42f), P(-0.55f, 0.42f), col, t);
            d->AddLine(P(0, -0.15f), P(0, 0.12f), col, t);
            d->AddCircleFilled(P(0, 0.28f), t * 0.7f, col);
            break;
        case Ico::Cpu:
            d->AddRect(P(-0.32f, -0.32f), P(0.32f, 0.32f), col, s * 0.08f, 0, t);
            d->AddRectFilled(P(-0.14f, -0.14f), P(0.14f, 0.14f), col, s * 0.04f);
            for (int i = -1; i <= 1; i++) {
                float v = i * 0.2f;
                d->AddLine(P(v, -0.32f), P(v, -0.52f), col, t); d->AddLine(P(v, 0.32f), P(v, 0.52f), col, t);
                d->AddLine(P(-0.32f, v), P(-0.52f, v), col, t); d->AddLine(P(0.32f, v), P(0.52f, v), col, t);
            }
            break;
        case Ico::Ram:
            d->AddRect(P(-0.55f, -0.3f), P(0.55f, 0.2f), col, s * 0.06f, 0, t);
            for (int i = 0; i < 4; i++) d->AddRectFilled(P(-0.4f + i * 0.27f, -0.14f), P(-0.28f + i * 0.27f, 0.06f), col);
            for (int i = 0; i < 6; i++) d->AddLine(P(-0.45f + i * 0.18f, 0.2f), P(-0.45f + i * 0.18f, 0.36f), col, t);
            break;
        case Ico::Disk:
            d->AddRect(P(-0.5f, -0.3f), P(0.5f, 0.3f), col, s * 0.12f, 0, t);
            d->AddLine(P(-0.5f, 0.08f), P(0.5f, 0.08f), col, t);
            d->AddCircleFilled(P(0.33f, 0.19f), t * 0.7f, col);
            break;
        case Ico::Gpu:
            d->AddRect(P(-0.55f, -0.3f), P(0.55f, 0.28f), col, s * 0.08f, 0, t);
            d->AddCircle(P(0.1f, 0), s * 0.2f, col, 20, t);
            d->AddLine(P(-0.4f, -0.3f), P(-0.4f, 0.28f), col, t);
            break;
        case Ico::Key:
            d->AddCircle(P(-0.25f, 0), s * 0.24f, col, 20, t);
            d->AddLine(P(-0.01f, 0), P(0.55f, 0), col, t);
            d->AddLine(P(0.35f, 0), P(0.35f, 0.18f), col, t);
            d->AddLine(P(0.5f, 0), P(0.5f, 0.14f), col, t);
            break;
        case Ico::Disc:
            d->AddCircle(c, s * 0.5f, col, 32, t);
            d->AddCircle(c, s * 0.14f, col, 16, t);
            d->PathArcTo(c, s * 0.32f, -0.9f, 0.1f, 12);
            d->PathStroke(col, 0, t * 0.8f);
            break;
        case Ico::Play:
            d->AddTriangleFilled(P(-0.28f, -0.42f), P(-0.28f, 0.42f), P(0.46f, 0), col);
            break;
        case Ico::Download:
            d->AddLine(P(0, -0.5f), P(0, 0.2f), col, t * 1.1f);
            d->AddPolyline((ImVec2[]){P(-0.3f, -0.1f), P(0, 0.22f), P(0.3f, -0.1f)}, 3, col, 0, t * 1.1f);
            d->AddLine(P(-0.5f, 0.45f), P(0.5f, 0.45f), col, t * 1.1f);
            break;
        case Ico::Monitor:
            d->AddRect(P(-0.55f, -0.42f), P(0.55f, 0.2f), col, s * 0.07f, 0, t);
            d->AddLine(P(0, 0.2f), P(0, 0.42f), col, t);
            d->AddLine(P(-0.25f, 0.45f), P(0.25f, 0.45f), col, t);
            break;
        case Ico::Spark:
            d->AddLine(P(0, -0.5f), P(0, 0.5f), col, t);
            d->AddLine(P(-0.5f, 0), P(0.5f, 0), col, t);
            d->AddLine(P(-0.28f, -0.28f), P(0.28f, 0.28f), col, t * 0.8f);
            d->AddLine(P(0.28f, -0.28f), P(-0.28f, 0.28f), col, t * 0.8f);
            break;
        case Ico::Folder:
            d->AddRect(P(-0.5f, -0.3f), P(0.5f, 0.32f), col, s * 0.08f, 0, t);
            d->AddLine(P(-0.5f, -0.12f), P(0.5f, -0.12f), col, t);
            break;
    }
}

// soft halo outside a rounded rect: stroked rings that fade out, never covering the content
void glow(ImVec2 a, ImVec2 b, float r, ImU32 col, float spread) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    for (int i = 1; i <= 8; i++) {
        float e = spread * i / 8.0f;
        d->AddRect(ImVec2(a.x - e, a.y - e), ImVec2(b.x + e, b.y + e), C(col, 0.22f * (1.0f - i / 9.0f)), r + e, 0, 2.0f);
    }
}

void card(ImVec2 a, ImVec2 b, const Palette &p, float r = 16, bool lit = false) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(a, b, C(p.panel), r);
    d->AddRectFilledMultiColor(ImVec2(a.x + r, a.y), ImVec2(b.x - r, a.y + 38), C(IM_COL32(255, 255, 255, 7)), C(IM_COL32(255, 255, 255, 7)), C(0), C(0));
    d->AddRect(a, b, C(lit ? p.accent : p.line, lit ? 0.7f : 1.0f), r, 0, 1.2f);
}

void pill(ImVec2 pos, const char *text, ImU32 col, ImU32 text_col) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    ImVec2 ts = ImGui::CalcTextSize(text);
    float padx = 12, pady = 4;
    d->AddRectFilled(pos, ImVec2(pos.x + ts.x + padx * 2, pos.y + ts.y + pady * 2), C(col), 100);
    d->AddText(ImVec2(pos.x + padx, pos.y + pady), C(text_col), text);
}

bool primary_button(const char *label, const Palette &p, bool enabled = true, float w = 0, float h = 0, ImFont *font = nullptr) {
    ImGui::BeginDisabled(!enabled);
    ImGui::PushStyleColor(ImGuiCol_Button, V(p.accent));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, V(mix(p.accent, IM_COL32(255, 255, 255, 255), 0.18f)));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, V(mix(p.accent, IM_COL32(0, 0, 0, 255), 0.2f)));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.02f, 0.05f, 0.09f, g_alpha));
    ImFont *use = font ? font : g_bold;
    if (use) ImGui::PushFont(use);
    bool hit = ImGui::Button(label, ImVec2(w, h));
    if (use) ImGui::PopFont();
    ImGui::PopStyleColor(4);
    ImGui::EndDisabled();
    if (enabled) {
        ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
        glow(a, b, ImGui::GetStyle().FrameRounding, p.accent, ImGui::IsItemHovered() ? 14.0f : 9.0f);
    }
    return hit;
}
bool ghost_button(const char *label, bool enabled = true, float w = 0) {
    ImGui::BeginDisabled(!enabled);
    bool hit = ImGui::Button(label, ImVec2(w, 0));
    ImGui::EndDisabled();
    return hit;
}

// image cropped to fill the rect (like CSS object-fit: cover), rounded corners
void cover_image(int slot, ImVec2 a, ImVec2 b, float r, float alpha, ImDrawFlags flags = 0) {
    if (!g_hero[slot]) return;
    float rw = b.x - a.x, rh = b.y - a.y, ir = (float)g_hero_w[slot] / (float)g_hero_h[slot];
    ImVec2 uv0(0, 0), uv1(1, 1);
    if (rw / rh > ir) { float v = (ir / (rw / rh)); uv0.y = (1 - v) * 0.5f; uv1.y = 1 - uv0.y; }
    else { float u = (rw / rh) / ir; uv0.x = (1 - u) * 0.5f; uv1.x = 1 - uv0.x; }
    ImGui::GetWindowDrawList()->AddImageRounded((ImTextureID)g_hero[slot], a, b, uv0, uv1, C(IM_COL32_WHITE, alpha), r, flags);
}

// `text` cut with "..." so it fits `maxw` pixels (from the end, or from the start for paths)
std::string fit(const std::string &text, float maxw, bool from_start = false) {
    if (ImGui::CalcTextSize(text.c_str()).x <= maxw) return text;
    std::string t = text;
    while (t.size() > 4) {
        if (from_start) t.erase(0, 1); else t.pop_back();
        std::string cand = from_start ? "..." + t : t + "...";
        if (ImGui::CalcTextSize(cand.c_str()).x <= maxw) return cand;
    }
    return "...";
}

// ---------------------------------------------------------------- screens
void draw_sidebar(App &a, const Palette &p, float w) {
    ImGui::BeginChild("side", ImVec2(w, 0), false);
    ImDrawList *d = ImGui::GetWindowDrawList();
    ImVec2 o = ImGui::GetWindowPos();
    float h = ImGui::GetWindowHeight();
    d->AddRectFilled(o, ImVec2(o.x + w, o.y + h), C(p.panel));
    d->AddRectFilledMultiColor(o, ImVec2(o.x + w, o.y + 220), C(mix(p.panel, p.accent, 0.16f)), C(mix(p.panel, p.accent, 0.04f)), C(p.panel), C(p.panel));
    d->AddLine(ImVec2(o.x + w - 0.5f, o.y), ImVec2(o.x + w - 0.5f, o.y + h), C(p.line));

    ImGui::SetCursorPos(ImVec2(30, 34));
    if (g_title) ImGui::PushFont(g_title);
    ImGui::TextColored(V(p.text), "%s", T(a, S_TITLE));
    if (g_title) ImGui::PopFont();
    ImGui::SetCursorPosX(30);
    ImVec2 pp = ImGui::GetCursorScreenPos();
    pill(pp, T(a, S_SUB), p.accent_dim, mix(p.accent, IM_COL32(255, 255, 255, 255), 0.55f));
    ImGui::Dummy(ImVec2(1, 52));

    const Str names[4] = {S_STEP_PC, S_STEP_GAME, S_STEP_INSTALL, S_STEP_PLAY};
    const Ico icos[4] = {Ico::Monitor, Ico::Disc, Ico::Download, Ico::Play};
    float row_h = 62, x0 = 18;
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 14);
    ImVec2 base = ImGui::GetCursorScreenPos();
    for (int i = 0; i < 4; i++) {
        bool cur = (int)a.step == i, past = (int)a.step > i;
        ImVec2 ra(base.x + x0 - 6, base.y + i * row_h), rb(base.x + w - 24, base.y + i * row_h + row_h - 8);
        if (cur) {
            d->AddRectFilled(ra, rb, C(mix(p.panel, p.accent, 0.13f)), 14);
            d->AddRectFilled(ImVec2(ra.x, ra.y + 14), ImVec2(ra.x + 3, rb.y - 14), C(p.accent), 3);
        }
        ImVec2 mid(ra.x + 36, (ra.y + rb.y) * 0.5f);
        if (i < 3) d->AddLine(ImVec2(mid.x, mid.y + 22), ImVec2(mid.x, mid.y + row_h - 22), C(past ? p.accent_dim : p.line), 2);
        float r = 19;
        if (cur) glow(ImVec2(mid.x - r, mid.y - r), ImVec2(mid.x + r, mid.y + r), r, p.accent, 8);
        d->AddCircleFilled(mid, r, C(cur ? p.accent : past ? p.accent_dim : p.panel2));
        if (past) icon(Ico::Check, mid, 18, p.text);
        else icon(icos[i], mid, 20, cur ? IM_COL32(6, 12, 20, 255) : p.dim);
        d->AddText(g_bold ? g_bold : ImGui::GetFont(), g_bold ? g_bold->FontSize / ImGui::GetIO().FontGlobalScale : 19, ImVec2(mid.x + 34, mid.y - 11), C(cur ? p.text : past ? mix(p.dim, p.text, 0.5f) : p.dim), T(a, names[i]));
    }

    ImGui::SetCursorPos(ImVec2(30, h - 140));
    ImGui::TextColored(V(p.dim), "%s", T(a, S_FOLDER));
    ImGui::SetCursorPosX(30);
    ImGui::TextUnformatted(fit(a.dir, w - 58, true).c_str());
    ImGui::SetCursorPosX(30);
    ImGui::SetCursorPosY(h - 70);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12, 6));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 100);
    if (ImGui::Button(a.karma ? "Karma: Infamous" : "Karma: Hero")) a.karma = !a.karma;
    ImGui::SameLine();
    if (ImGui::Button(a.lang ? "PT-BR" : "EN")) a.lang = !a.lang;
    ImGui::PopStyleVar(2);
    ImGui::EndChild();
}

// A screenshot banner with the screen's title and one line of help over a dark fade.
void hero(App &a, const Palette &p, int slot, const char *title, const char *help, float height) {
    float W = ImGui::GetContentRegionAvail().x - 32;
    ImVec2 pos = ImGui::GetCursorScreenPos(), end(pos.x + W, pos.y + height);
    ImDrawList *d = ImGui::GetWindowDrawList();
    d->AddRectFilled(pos, end, C(p.panel2), 20);
    if (g_hero[slot]) {
        if (a.fade_from >= 0 && a.fade_from != slot && a.fade < 1.0f) cover_image(a.fade_from, pos, end, 20, 1.0f);
        cover_image(slot, pos, end, 20, a.fade_from >= 0 && a.fade_from != slot ? std::min(1.0f, a.fade) : 1.0f);
    } else {
        d->AddRectFilledMultiColor(pos, end, C(mix(p.panel2, p.accent, 0.3f)), C(p.panel2), C(p.panel), C(mix(p.panel, p.accent, 0.15f)));
    }
    // left-to-right and bottom fades keep the text readable on any screenshot
    d->AddRectFilledMultiColor(pos, ImVec2(pos.x + W * 0.75f, end.y), C(IM_COL32(6, 8, 14, 235)), C(IM_COL32(6, 8, 14, 0)), C(IM_COL32(6, 8, 14, 0)), C(IM_COL32(6, 8, 14, 235)));
    d->AddRectFilledMultiColor(ImVec2(pos.x, end.y - height * 0.5f), end, C(0), C(0), C(IM_COL32(9, 11, 17, 200)), C(IM_COL32(9, 11, 17, 200)));
    d->AddRect(pos, end, C(p.line), 20, 0, 1.2f);
    d->AddRectFilled(ImVec2(pos.x + 28, end.y - height + 30), ImVec2(pos.x + 28 + 34, end.y - height + 33), C(p.accent), 2);
    ImFont *tf = g_title ? g_title : ImGui::GetFont();
    float tsz = g_title ? g_title->FontSize / ImGui::GetIO().FontGlobalScale : 28;
    d->AddText(tf, tsz, ImVec2(pos.x + 28, end.y - height + 46), C(p.text), title);
    d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(pos.x + 28, end.y - height + 46 + tsz + 8), C(mix(p.dim, p.text, 0.45f)), help, nullptr, std::min(W * 0.62f, 640.0f));
    ImGui::Dummy(ImVec2(W, height + 8));
}

struct TileOut { bool dummy; };
void tile(const Palette &p, ImVec2 pos, ImVec2 size, Ico ic, const char *label, const std::string &value, const std::string &sub, int status) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    ImVec2 b(pos.x + size.x, pos.y + size.y);
    ImU32 sc = status == 0 ? p.ok : status == 1 ? p.warn : status == 2 ? p.bad : p.accent;
    card(pos, b, p, 16, status == 2);
    d->AddCircleFilled(ImVec2(pos.x + 36, pos.y + 38), 21, C(mix(p.panel2, sc, 0.16f)));
    icon(ic, ImVec2(pos.x + 36, pos.y + 38), 22, sc);
    d->AddText(ImVec2(pos.x + 70, pos.y + 18), C(p.dim), label);
    const char *bt = status == 0 ? "OK" : status == 1 ? "!" : status == 2 ? "X" : "";
    (void)bt;
    ImVec2 c(b.x - 28, pos.y + 30);
    if (status <= 2) {
        d->AddCircle(c, 12, C(sc, 0.5f), 24, 1.6f);
        icon(status == 0 ? Ico::Check : status == 1 ? Ico::Warn : Ico::Cross, c, 15, sc);
    }
    ImFont *f = g_bold ? g_bold : ImGui::GetFont();
    float fs = g_bold ? g_bold->FontSize / ImGui::GetIO().FontGlobalScale : ImGui::GetFontSize();
    float vmax = size.x - 70 - 16;
    ImVec2 vs = f->CalcTextSizeA(fs, 1e9f, 0, value.c_str());
    std::string v = value;
    while (vs.x > vmax && v.size() > 4) { v.pop_back(); vs = f->CalcTextSizeA(fs, 1e9f, 0, (v + "...").c_str()); }
    if (v != value) v += "...";
    d->AddText(f, fs, ImVec2(pos.x + 70, pos.y + 40), C(p.text), v.c_str());
    d->AddText(ImVec2(pos.x + 20, pos.y + 76), C(p.dim), fit(sub, size.x - 40, sub.size() > 0 && sub[0] == '/').c_str());
}

void draw_pc(App &a, const Palette &p) {
    hero(a, p, 0, T(a, S_PC_H), T(a, S_PC_HELP), 190);
    const Hardware &h = a.hw;
    float W = ImGui::GetContentRegionAvail().x - 32, gap = 16;
    int cols = std::max(1, (int)((W + gap) / (250 + gap)));
    float tw = (W - gap * (cols - 1)) / cols, th = 112;
    ImVec2 origin = ImGui::GetCursorScreenPos();

    struct T6 { Ico ic; Str lab; std::string v, sub; int st; };
    std::vector<T6> tiles;
    {
        std::string cpu = h.cpu_model;
        for (const char *junk : {"AMD ", "Intel(R) ", "Core(TM) ", "(R)", "(TM)", " Processor", " CPU"}) {
            size_t at;
            while ((at = cpu.find(junk)) != std::string::npos) cpu.erase(at, strlen(junk));
        }
        {
            size_t at = cpu.find("-Core");
            while (at != std::string::npos) {
                size_t st = at;
                while (st > 0 && (isdigit((unsigned char)cpu[st - 1]))) st--;
                size_t en = at + 5;
                while (en < cpu.size() && cpu[en] == ' ') en++;
                if (st > 0 && cpu[st - 1] == ' ') st--;
                cpu.erase(st, en - st);
                at = cpu.find("-Core");
            }
            while (!cpu.empty() && cpu.back() == ' ') cpu.pop_back();
        }
        char b[160];
        snprintf(b, sizeof b, "%d threads, %s", h.threads, h.spu_march.empty() ? "baseline SIMD" : h.spu_march.c_str());
        tiles.push_back({Ico::Cpu, S_CPU, cpu, b, h.spu_march.empty() ? 1 : 0});
        snprintf(b, sizeof b, "%s %s, %s %s", fmt_mb(h.ram_avail_mb).c_str(), T(a, S_FREE), fmt_mb(h.ram_total_mb).c_str(), T(a, S_TOTAL));
        tiles.push_back({Ico::Ram, S_RAM, fmt_mb(h.ram_total_mb), b, h.ram_avail_mb < Limits::kBuildRamMB ? 1 : 0});
        tiles.push_back({Ico::Disk, S_DISK, h.disk_free_mb >= 0 ? fmt_mb(h.disk_free_mb) + " " + T(a, S_FREE) : "?", a.dir, h.disk_free_mb >= 0 && h.disk_free_mb < Limits::kMinDiskMB ? 2 : 0});
        std::string gv = h.gpu_vendor.empty() ? "?" : h.gpu_vendor;
        for (char &ch : gv) ch = (char)toupper((unsigned char)ch);
        tiles.push_back({Ico::Gpu, S_GPU, gv, std::string("Vulkan ") + (h.vulkan_loader ? "OK" : T(a, S_BLOCK)), h.vulkan_loader ? 0 : 2});
        tiles.push_back({Ico::Key, S_DECRYPT, a.decryptors.empty() ? "-" : a.decryptors[0], a.decryptors.empty() ? T(a, S_NONE_FOUND) : "", a.decryptors.empty() ? 1 : 0});
        tiles.push_back({Ico::Spark, S_PRESET, h.preset == "low-end" ? "Low-end PC" : "Standard", T(a, S_RECOMMENDED), 3});
    }
    int n = (int)tiles.size();
    for (int i = 0; i < n; i++) {
        ImVec2 pos(origin.x + (i % cols) * (tw + gap), origin.y + (i / cols) * (th + gap));
        tile(p, pos, ImVec2(tw, th), tiles[i].ic, T(a, tiles[i].lab), tiles[i].v, tiles[i].sub, tiles[i].st);
    }
    int rows = (n + cols - 1) / cols;
    ImGui::Dummy(ImVec2(W, rows * (th + gap)));
    for (const Problem &pr : h.problems) {
        ImVec2 c = ImGui::GetCursorScreenPos();
        icon(pr.blocking ? Ico::Cross : Ico::Warn, ImVec2(c.x + 12, c.y + 11), 16, pr.blocking ? p.bad : p.warn);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 32);
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W - 40);
        ImGui::TextColored(V(p.dim), "%s", pr.text.c_str());
        ImGui::PopTextWrapPos();
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - 32);
    }

    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 6, ImGui::GetWindowHeight() - 78));
    if (ghost_button(T(a, S_RECHECK))) refresh_pc(a);
    ImGui::SameLine();
    if (primary_button(T(a, S_NEXT), p, !pc_blocked(a))) a.step = Step::Game;
}

void dashed_rect(ImVec2 a, ImVec2 b, float r, ImU32 col, float dash, float gap) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    auto seg = [&](ImVec2 s, ImVec2 e) {
        float len = std::sqrt((e.x - s.x) * (e.x - s.x) + (e.y - s.y) * (e.y - s.y));
        float dx = (e.x - s.x) / len, dy = (e.y - s.y) / len;
        for (float t = 0; t < len; t += dash + gap) {
            float t2 = std::min(len, t + dash);
            d->AddLine(ImVec2(s.x + dx * t, s.y + dy * t), ImVec2(s.x + dx * t2, s.y + dy * t2), col, 1.6f);
        }
    };
    seg(ImVec2(a.x + r, a.y), ImVec2(b.x - r, a.y)); seg(ImVec2(a.x + r, b.y), ImVec2(b.x - r, b.y));
    seg(ImVec2(a.x, a.y + r), ImVec2(a.x, b.y - r)); seg(ImVec2(b.x, a.y + r), ImVec2(b.x, b.y - r));
    d->PathArcTo(ImVec2(a.x + r, a.y + r), r, IM_PI, IM_PI * 1.5f, 8); d->PathStroke(col, 0, 1.6f);
    d->PathArcTo(ImVec2(b.x - r, a.y + r), r, IM_PI * 1.5f, IM_PI * 2, 8); d->PathStroke(col, 0, 1.6f);
    d->PathArcTo(ImVec2(a.x + r, b.y - r), r, IM_PI * 0.5f, IM_PI, 8); d->PathStroke(col, 0, 1.6f);
    d->PathArcTo(ImVec2(b.x - r, b.y - r), r, 0, IM_PI * 0.5f, 8); d->PathStroke(col, 0, 1.6f);
}

void draw_game(App &a, const Palette &p) {
    hero(a, p, 1, T(a, S_GAME_H), T(a, S_GAME_HELP), 190);
    float W = ImGui::GetContentRegionAvail().x - 32;
    ImVec2 pos = ImGui::GetCursorScreenPos(), end(pos.x + W, pos.y + 168);
    ImDrawList *d = ImGui::GetWindowDrawList();
    bool hot = a.drag_hover;
    d->AddRectFilled(pos, end, C(hot ? mix(p.panel, p.accent, 0.12f) : p.panel), 18);
    dashed_rect(pos, end, 18, hot ? p.accent : mix(p.dim, p.panel, 0.45f), 7, 6);
    ImVec2 mid((pos.x + end.x) * 0.5f, pos.y + 52);
    d->AddCircleFilled(mid, 30, C(mix(p.panel2, p.accent, hot ? 0.3f : 0.14f)));
    icon(Ico::Disc, mid, 34, hot ? p.accent : mix(p.dim, p.text, 0.5f));
    ImFont *f = g_bold ? g_bold : ImGui::GetFont();
    float fs = g_bold ? g_bold->FontSize / ImGui::GetIO().FontGlobalScale : ImGui::GetFontSize();
    ImVec2 t1 = f->CalcTextSizeA(fs, 1e9f, 0, T(a, S_DROP_BIG));
    d->AddText(f, fs, ImVec2(mid.x - t1.x * 0.5f, pos.y + 98), C(p.text), T(a, S_DROP_BIG));
    ImVec2 t2 = ImGui::CalcTextSize(T(a, S_DROP_SMALL));
    d->AddText(ImVec2(mid.x - t2.x * 0.5f, pos.y + 128), C(p.dim), T(a, S_DROP_SMALL));
    ImGui::Dummy(ImVec2(W, 168 + 4));

    if (!a.picker.empty()) {
        ImGui::BeginDisabled(a.picking);
        if (ImGui::Button(T(a, S_PICK_FOLDER))) pick(a, false);
        ImGui::SameLine();
        if (ImGui::Button(T(a, S_PICK_ISO))) pick(a, true);
        ImGui::EndDisabled();
        ImGui::SameLine();
    }
    ImGui::SetNextItemWidth(W - ImGui::GetCursorPosX() + 32 - 8);
    if (ImGui::InputTextWithHint("##path", T(a, S_PATH), a.path_buf, sizeof a.path_buf, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll)) refresh_game(a);
    if (ImGui::IsItemDeactivatedAfterEdit()) refresh_game(a);
    if (a.picker.empty()) ImGui::TextColored(V(p.dim), "%s", T(a, S_NO_PICKER));

    if (a.game_checked) {
        const GameCheck &g = a.game;
        bool raw = g.message.find("raw encrypted") != std::string::npos;
        int st = (g.status == GameStatus::Ok || g.status == GameStatus::Image) ? 0 : (g.status == GameStatus::Encrypted && !raw) ? 1 : 2;
        const char *msg = g.status == GameStatus::Ok ? T(a, S_GAME_OK) : g.status == GameStatus::Image ? T(a, S_GAME_IMAGE)
                          : (g.status == GameStatus::Encrypted && !raw) ? T(a, S_GAME_BIN) : g.message.c_str();
        ImVec2 c = ImGui::GetCursorScreenPos();
        float cw = W, ch = 56;
        ImU32 sc = st == 0 ? p.ok : st == 1 ? p.warn : p.bad;
        d->AddRectFilled(c, ImVec2(c.x + cw, c.y + ch), C(mix(p.panel, sc, 0.1f)), 14);
        d->AddRect(c, ImVec2(c.x + cw, c.y + ch), C(sc, 0.4f), 14, 0, 1.2f);
        icon(st == 0 ? Ico::Check : st == 1 ? Ico::Warn : Ico::Cross, ImVec2(c.x + 30, c.y + ch * 0.5f), 20, sc);
        d->AddText(ImVec2(c.x + 58, c.y + ch * 0.5f - ImGui::GetFontSize() * 0.5f), C(p.text), msg);
        ImGui::Dummy(ImVec2(cw, ch + 4));
    }

    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 6, ImGui::GetWindowHeight() - 78));
    if (ghost_button(T(a, S_BACK))) a.step = Step::Pc;
    ImGui::SameLine();
    bool raw = a.game.message.find("raw encrypted") != std::string::npos;
    if (primary_button(T(a, S_NEXT), p, game_usable(a) && !(a.game.status == GameStatus::Encrypted && raw))) a.step = Step::Install;
}

void ring(ImVec2 c, float r, float frac, const Palette &p, float t, bool spin) {
    ImDrawList *d = ImGui::GetWindowDrawList();
    float th = 12;
    d->AddCircle(c, r, C(p.panel2), 64, th);
    if (frac > 0.002f) {
        d->PathArcTo(c, r, -IM_PI * 0.5f, -IM_PI * 0.5f + IM_PI * 2 * std::min(frac, 1.0f), 64);
        d->PathStroke(C(p.accent), 0, th);
        float ang = -IM_PI * 0.5f + IM_PI * 2 * std::min(frac, 1.0f);
        d->AddCircleFilled(ImVec2(c.x + std::cos(ang) * r, c.y + std::sin(ang) * r), th * 0.5f, C(p.accent));
    }
    if (spin) {
        d->PathArcTo(c, r + 18, t * 2.2f, t * 2.2f + 0.9f, 12);
        d->PathStroke(C(p.accent, 0.35f), 0, 3);
    }
}

void draw_install(App &a, const Palette &p) {
    Job &j = a.job;
    hero(a, p, 2, T(a, S_INST_H), T(a, S_INST_HELP), 170);
    float W = ImGui::GetContentRegionAvail().x - 32;
    ImDrawList *d = ImGui::GetWindowDrawList();

    std::string stage, message;
    double frac;
    uint64_t io_d, io_t;
    int kind;
    std::vector<std::string> log;
    {
        std::lock_guard<std::mutex> l(j.m);
        stage = j.stage; message = j.message; frac = j.fraction; io_d = j.io_done; io_t = j.io_total; kind = j.stage_kind;
        log.assign(j.log.begin(), j.log.end());
    }
    bool running = j.running, done = j.done, ok = j.ok;
    if (a.demo && !running && !done) { running = true; stage = "3/5  Toolkit"; frac = 0.46; kind = 1; log = {"==> 1/5  The game dump", "    game folder: /home/you/game", "==> 2/5  Tools", "    cmake, ninja, python3: ok", "==> 3/5  Toolkit (ps3recomp) and Python packages"}; }
    double target = ok ? 1.0 : frac;
    a.shown += (float)(target - a.shown) * std::min(1.0f, ImGui::GetIO().DeltaTime * 5.0f);
    if (!running && !done) a.shown = 0;

    int cur = kind == 0 ? 0 : (stage.size() > 0 && isdigit((unsigned char)stage[0]) ? stage[0] - '0' : 1);
    const Str names[6] = {S_T_COPY, S_T_DUMP, S_T_TOOLS, S_T_TOOLKIT, S_T_LIFT, S_T_BUILD};

    float ch = 300;
    ImVec2 pos = ImGui::GetCursorScreenPos(), end(pos.x + W, pos.y + ch);
    card(pos, end, p, 18);
    ImVec2 c(pos.x + 36 + 120, pos.y + ch * 0.5f);
    ring(c, 94, a.shown, p, (float)ImGui::GetTime(), running);
    char pct[16];
    snprintf(pct, sizeof pct, "%d%%", (int)std::lround(100 * (!running && !done ? 0.0 : a.shown)));
    ImFont *bf = g_big ? g_big : ImGui::GetFont();
    float bs = g_big ? g_big->FontSize / ImGui::GetIO().FontGlobalScale : 40;
    ImVec2 ts = bf->CalcTextSizeA(bs, 1e9f, 0, pct);
    d->AddText(bf, bs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f - 6), C(p.text), pct);
    double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - j.t0).count();
    std::string eta;
    if (running && kind == 0 && io_t && io_d > (io_t / 50)) eta = fmt_eta(secs * ((double)io_t / (double)io_d - 1.0)) + " " + T(a, S_ETA);
    if (!eta.empty()) {
        ImVec2 es = ImGui::CalcTextSize(eta.c_str());
        d->AddText(ImVec2(c.x - es.x * 0.5f, c.y + ts.y * 0.5f - 2), C(p.dim), eta.c_str());
    }

    float tx = pos.x + 300, ty = pos.y + 26;
    for (int i = 0; i < 6; i++) {
        bool is_done = ok || (running && i < cur), is_cur = running && i == cur;
        ImVec2 m(tx + 14, ty + i * 42 + 14);
        if (i < 5) d->AddLine(ImVec2(m.x, m.y + 15), ImVec2(m.x, m.y + 27), C(is_done ? p.accent_dim : p.line), 2);
        if (is_done) { d->AddCircleFilled(m, 13, C(p.accent_dim)); icon(Ico::Check, m, 15, p.accent); }
        else if (is_cur) {
            d->AddCircleFilled(m, 13, C(mix(p.panel2, p.accent, 0.2f)));
            d->PathArcTo(m, 10, (float)ImGui::GetTime() * 5, (float)ImGui::GetTime() * 5 + 4.2f, 14);
            d->PathStroke(C(p.accent), 0, 2.6f);
        } else d->AddCircle(m, 13, C(p.line, 2.5f), 24, 1.6f);
        d->AddText(ImVec2(m.x + 30, m.y - ImGui::GetFontSize() * 0.5f), C(is_cur ? p.text : is_done ? mix(p.dim, p.text, 0.5f) : p.dim), T(a, names[i]));
    }
    ImGui::Dummy(ImVec2(W, ch + 6));

    if (done && !ok) {
        ImVec2 q = ImGui::GetCursorScreenPos();
        d->AddRectFilled(q, ImVec2(q.x + W, q.y + 56), C(mix(p.panel, p.bad, 0.1f)), 14);
        d->AddRect(q, ImVec2(q.x + W, q.y + 56), C(p.bad, 0.45f), 14, 0, 1.2f);
        icon(Ico::Cross, ImVec2(q.x + 30, q.y + 28), 20, p.bad);
        d->PushClipRect(q, ImVec2(q.x + W - 12, q.y + 56), true);
        d->AddText(ImVec2(q.x + 58, q.y + 28 - ImGui::GetFontSize() * 0.5f), C(p.text), message.c_str());
        d->PopClipRect();
        ImGui::Dummy(ImVec2(W, 62));
    } else if (done && ok) {
        ImVec2 q = ImGui::GetCursorScreenPos();
        d->AddRectFilled(q, ImVec2(q.x + W, q.y + 56), C(mix(p.panel, p.ok, 0.1f)), 14);
        d->AddRect(q, ImVec2(q.x + W, q.y + 56), C(p.ok, 0.4f), 14, 0, 1.2f);
        icon(Ico::Check, ImVec2(q.x + 30, q.y + 28), 20, p.ok);
        d->AddText(ImVec2(q.x + 58, q.y + 28 - ImGui::GetFontSize() * 0.5f), C(p.text), T(a, S_DONE));
        ImGui::Dummy(ImVec2(W, 62));
    }
    if (!log.empty()) {
        ImVec2 q = ImGui::GetCursorScreenPos();
        if (ImGui::InvisibleButton("##details", ImVec2(150, 34))) a.show_log = !a.show_log;
        bool hov = ImGui::IsItemHovered();
        ImVec2 cc(q.x + 14, q.y + 17);
        d->AddTriangleFilled(a.show_log ? ImVec2(cc.x - 5, cc.y - 3) : ImVec2(cc.x - 3, cc.y - 5), a.show_log ? ImVec2(cc.x + 5, cc.y - 3) : ImVec2(cc.x - 3, cc.y + 5),
                             a.show_log ? ImVec2(cc.x, cc.y + 5) : ImVec2(cc.x + 5, cc.y), C(hov ? p.text : p.dim));
        d->AddText(ImVec2(q.x + 30, q.y + 17 - ImGui::GetFontSize() * 0.5f), C(hov ? p.text : p.dim), T(a, S_LOG));
        if (a.show_log) {
            ImGui::BeginChild("log", ImVec2(W, 150), ImGuiChildFlags_Borders);
            for (const std::string &l : log) ImGui::TextUnformatted(l.c_str());
            if (running && ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - 4) ImGui::SetScrollHereY(1.0f);
            ImGui::EndChild();
        }
    }

    ImGui::SetCursorPosY(std::max(ImGui::GetCursorPosY() + 6, ImGui::GetWindowHeight() - 78));
    if (ghost_button(T(a, S_BACK), !running)) a.step = Step::Game;
    ImGui::SameLine();
    if (running) {
        if (ghost_button(T(a, S_CANCEL))) j.cancel = true;
    } else if (done && ok) {
        if (primary_button(T(a, S_NEXT), p)) a.step = Step::Play;
    } else {
        if (primary_button(done ? T(a, S_RETRY) : T(a, S_INSTALL), p, game_usable(a))) start_install(a);
    }
}

void draw_play(App &a, const Palette &p) {
    hero(a, p, 3, T(a, S_PLAY_H), T(a, S_PLAY_HELP), 300);
    float W = ImGui::GetContentRegionAvail().x - 32;
    std::string script = play_script(a);
    ImGui::Dummy(ImVec2(0, 4));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(64, 20));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 20);
    if (primary_button(T(a, S_PLAY), p, !script.empty() && a.game_pid <= 0, 0, 0, g_title)) {
        a.launch_failed = false;
        pid_t pid = fork();
        if (pid == 0) {
            setsid();
            if (chdir(a.root.c_str()) != 0) _exit(126);
            execlp("bash", "bash", script.c_str(), (char *)nullptr);
            _exit(127);
        }
        if (pid > 0) a.game_pid = pid;
        else a.launch_failed = true;
    }
    ImGui::PopStyleVar(2);
    ImGui::SameLine();
    if (ghost_button(T(a, S_OPEN_FOLDER))) { std::string dir = a.dir; std::thread([dir]() { fs::run_process({"xdg-open", dir}, 10); }).detach(); }
    if (script.empty() || a.launch_failed) {
        ImVec2 c = ImGui::GetCursorScreenPos();
        icon(Ico::Warn, ImVec2(c.x + 12, c.y + 12), 16, p.warn);
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() + 32);
        ImGui::TextColored(V(p.dim), "%s", T(a, S_NO_LAUNCHER));
        ImGui::SetCursorPosX(ImGui::GetCursorPosX() - 32);
    }
    ImGui::Dummy(ImVec2(0, 6));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + W);
    ImGui::TextColored(V(p.dim), "%s  %s", T(a, S_INSTALLED_AT), a.dir.c_str());
    ImGui::TextColored(V(p.dim), "%s", T(a, S_LEGAL));
    ImGui::PopTextWrapPos();
}

void frame(App &a, SDL_Window *win) {
    Palette p = palette(a.karma);
    float dt = ImGui::GetIO().DeltaTime;
    if (a.step != a.shown_step) { a.fade_from = (int)a.shown_step; a.shown_step = a.step; a.fade = 0; }
    a.fade = std::min(1.0f, a.fade + dt / 0.28f);
    float e = 1 - std::pow(1 - a.fade, 3.0f);
    g_alpha = a.step_fade_enabled ? (0.25f + 0.75f * e) : 1.0f;
    apply_style(p);
    int w, h;
    SDL_GetWindowSize(win, &w, &h);
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImVec2((float)w, (float)h));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::Begin("root", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList *bg = ImGui::GetWindowDrawList();
    bg->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2((float)w, (float)h), C(p.bg), C(p.bg), C(mix(p.bg, p.accent, 0.07f)), C(mix(p.bg, p.accent, 0.03f)));
    float side = std::min(290.0f, w * 0.32f);
    draw_sidebar(a, p, side);
    ImGui::SameLine(0, 0);
    ImGui::BeginChild("content", ImVec2(0, 0), false, ImGuiWindowFlags_AlwaysUseWindowPadding | ImGuiWindowFlags_NoScrollbar);
    ImGui::Indent(32);
    ImGui::Dummy(ImVec2(0, 26));
    switch (a.step) {
        case Step::Pc: draw_pc(a, p); break;
        case Step::Game: draw_game(a, p); break;
        case Step::Install: draw_install(a, p); break;
        case Step::Play: draw_play(a, p); break;
    }
    ImGui::EndChild();
    ImGui::End();
    ImGui::PopStyleVar();
    g_alpha = 1.0f;
}

}  // namespace

int main(int argc, char **argv) {
    App a;
    const char *home = getenv("HOME");
    const char *ln = getenv("LANG");
    a.lang = ln && strncmp(ln, "pt", 2) == 0 ? 1 : 0;
    int shot_frames = 0;
    std::string shot, screen, start;
    for (int i = 1; i < argc; i++) {
        std::string s = argv[i];
        auto val = [&](std::string &out) { if (i + 1 < argc) out = argv[++i]; };
        if (s == "--dir") val(a.dir);
        else if (s == "--game") { std::string g; val(g); snprintf(a.path_buf, sizeof a.path_buf, "%s", g.c_str()); }
        else if (s == "--rpcs3") val(a.rpcs3);
        else if (s == "--root") { val(a.root); a.root_given = true; }
        else if (s == "--dry-build") a.dry_build = true;
        else if (s == "--demo") a.demo = true;
        else if (s == "--auto-install") a.auto_install = true;
        else if (s == "--start") val(start);
        else if (s == "--lang") { std::string l; val(l); a.lang = l == "pt" ? 1 : 0; }
        else if (s == "--karma") a.karma = true;
        else if (s == "--screenshot") val(shot);
        else if (s == "--screen") { std::string n; val(n); screen = n; shot_frames = 6; }
        else { fprintf(stderr, "unknown option %s\n", s.c_str()); return 2; }
    }
    char exe[4096];
    ssize_t n = readlink("/proc/self/exe", exe, sizeof exe - 1);
    std::string exe_dir = ".";
    if (n > 0) { exe[n] = 0; exe_dir = exe; exe_dir.resize(exe_dir.find_last_of('/')); }
    if (a.dir.empty()) a.dir = exe_dir;
    if (!a.root_given) a.root = a.dir;
    if (!a.root_given && !fs::is_file(fs::join(a.root, "build-from-my-disc.sh")) && !fs::is_file(fs::join(a.root, "scripts/kit/build-from-my-disc.sh"))) {
        std::string up = exe_dir;  // running from a build folder inside the repo
        for (int i = 0; i < 4; i++) {
            if (fs::is_file(fs::join(up, "scripts/kit/build-from-my-disc.sh"))) { a.root = up; break; }
            size_t cut = up.find_last_of('/');
            if (cut == std::string::npos || cut == 0) break;
            up.resize(cut);
        }
    }
    (void)home;
    a.picker = fs::run_capture({"sh", "-c", "command -v zenity || command -v kdialog"}, 5);
    if (!a.picker.empty()) a.picker = a.picker.substr(a.picker.find_last_of('/') + 1);
    fs::install_stop_handlers();

    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER | SDL_INIT_EVENTS) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_SetHint(SDL_HINT_IME_SHOW_UI, "1");
    SDL_Window *win = SDL_CreateWindow("inFAMOUS 2 - Setup", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, 1180, 720,
                                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI);
    if (!win) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
    SDL_Renderer *ren = SDL_CreateRenderer(win, -1, shot.empty() ? SDL_RENDERER_PRESENTVSYNC : SDL_RENDERER_SOFTWARE);
    if (!ren) ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    if (!ren) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    int ow, oh, ww, wh;
    SDL_GetRendererOutputSize(ren, &ow, &oh);
    SDL_GetWindowSize(win, &ww, &wh);
    float raster = ww > 0 ? (float)ow / (float)ww : 1.0f;   // HiDPI: glyphs are baked at raster x size
    io.FontGlobalScale = 1.0f / raster;
    a.scale = 1.0f;
    float px = 19.0f * raster;
    const char *regular[] = {"/usr/share/fonts/rsms-inter-fonts/Inter-Regular.ttf", "/usr/share/fonts/inter/Inter-Regular.ttf",
                             "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans.ttf",
                             "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf", "/usr/share/fonts/noto/NotoSans-Regular.ttf",
                             "C:\\Windows\\Fonts\\segoeui.ttf"};
    const char *bold[] = {"/usr/share/fonts/rsms-inter-fonts/Inter-SemiBold.ttf", "/usr/share/fonts/inter/Inter-SemiBold.ttf",
                          "/usr/share/fonts/google-noto-vf/NotoSans[wght].ttf", "/usr/share/fonts/dejavu-sans-fonts/DejaVuSans-Bold.ttf",
                          "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "C:\\Windows\\Fonts\\segoeuib.ttf"};
    std::string reg_path, bold_path;
    for (const char *f : regular) if (fs::is_file(f)) { reg_path = f; break; }
    for (const char *f : bold) if (fs::is_file(f)) { bold_path = f; break; }
    if (bold_path.empty()) bold_path = reg_path;
    if (!reg_path.empty() && io.Fonts->AddFontFromFileTTF(reg_path.c_str(), px)) {
        g_bold = io.Fonts->AddFontFromFileTTF(bold_path.c_str(), px);
        g_title = io.Fonts->AddFontFromFileTTF(bold_path.c_str(), 32.0f * raster);
        g_big = io.Fonts->AddFontFromFileTTF(bold_path.c_str(), 46.0f * raster);
    } else {
        ImFontConfig cfg; cfg.SizePixels = px; io.Fonts->AddFontDefault(&cfg);
    }
    ImGui_ImplSDL2_InitForSDLRenderer(win, ren);
    ImGui_ImplSDLRenderer2_Init(ren);

#ifdef SETUP_HAVE_STB
    {
        const char *shots[4] = {"01-pier", "03-new-marais", "04-cidade", "05-empire-city"};
        for (int i = 0; i < 4; i++) {
            std::string path;
            for (const std::string &base : {a.root, a.dir, a.root + "/..", a.dir + "/.."}) {
                std::string cand = fs::join(base, std::string("docs/screenshots/") + shots[i] + ".jpg");
                if (fs::is_file(cand)) { path = cand; break; }
            }
            if (path.empty()) continue;
            int w, h, n;
            unsigned char *px8 = stbi_load(path.c_str(), &w, &h, &n, 4);
            if (!px8) continue;
            SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
            if (tex) {
                SDL_UpdateTexture(tex, nullptr, px8, w * 4);
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_BLEND);
                g_hero[i] = tex; g_hero_w[i] = w; g_hero_h[i] = h;
            }
            stbi_image_free(px8);
        }
    }
#endif
    refresh_pc(a);
    if (a.path_buf[0]) refresh_game(a);
    if (screen.empty() && !start.empty()) screen = start;
    if (!screen.empty() && shot_frames) a.step_fade_enabled = false;
    if (screen == "game") a.step = Step::Game;
    else if (screen == "install") a.step = Step::Install;
    else if (screen == "play") a.step = Step::Play;
    a.shown_step = a.step;
    if (a.demo && screen == "install") a.game_checked = true;

    int auto_rc = -1;
    if (a.auto_install) {
        if (!game_usable(a)) { fprintf(stderr, "--auto-install needs a usable --game\n"); return 2; }
        a.step = Step::Install;
        start_install(a);
    }
    bool quit = false;
    int frames = 0;
    while (!quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT) quit = true;
            if (e.type == SDL_DROPBEGIN) a.drag_hover = true;
            if (e.type == SDL_DROPCOMPLETE) a.drag_hover = false;
            if (e.type == SDL_DROPFILE) {
                if (!a.job.running && strlen(e.drop.file) < sizeof a.path_buf) {
                    snprintf(a.path_buf, sizeof a.path_buf, "%s", e.drop.file);
                    refresh_game(a);
                    if (a.step == Step::Pc && game_usable(a)) a.step = Step::Game;
                }
                SDL_free(e.drop.file);
            }
        }
        if (fs::stop_flag().load()) quit = true;
        poll_picker(a);
        poll_game(a);
        if (a.auto_install && a.job.done) { auto_rc = a.job.ok ? 0 : 1; quit = true; }
        ImGui_ImplSDLRenderer2_NewFrame();
        ImGui_ImplSDL2_NewFrame();
        ImGui::NewFrame();
        frame(a, win);
        ImGui::Render();
        SDL_SetRenderDrawColor(ren, 12, 14, 20, 255);
        SDL_RenderClear(ren);
        ImGui_ImplSDLRenderer2_RenderDrawData(ImGui::GetDrawData(), ren);
        frames++;
        if (shot_frames && frames >= shot_frames) {
            SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, ow, oh, 32, SDL_PIXELFORMAT_ARGB8888);
            SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, s->pixels, s->pitch);
            if (!shot.empty()) SDL_SaveBMP(s, shot.c_str());
            SDL_FreeSurface(s);
            break;
        }
        SDL_RenderPresent(ren);
    }

    if (a.job.running) a.job.cancel = true;
    if (a.job.th.joinable()) a.job.th.join();
    if (a.pick_th.joinable()) a.pick_th.join();
    for (SDL_Texture *t : g_hero) if (t) SDL_DestroyTexture(t);
    ImGui_ImplSDLRenderer2_Shutdown();
    ImGui_ImplSDL2_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    if (auto_rc >= 0) {
        std::lock_guard<std::mutex> l(a.job.m);
        for (size_t i = a.job.log.size() > 12 ? a.job.log.size() - 12 : 0; i < a.job.log.size(); i++) printf("%s\n", a.job.log[i].c_str());
        printf("%s\n", auto_rc == 0 ? "install ok" : a.job.message.c_str());
        return auto_rc;
    }
    return 0;
}
