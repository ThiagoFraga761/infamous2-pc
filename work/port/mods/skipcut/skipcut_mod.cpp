/* The skip-cutscenes mod -- see skipcut_mod.h and rpi/skip-cutscenes/REQUEST.md. */
#include "skipcut_mod.h"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <thread>

#include "imgui.h"

extern "C" {
extern uint8_t* vm_base;
extern uint32_t ppu_vm_size;
int  cellPad_host_peek(int port, uint16_t* buttons, uint8_t* lx, uint8_t* ly, uint8_t* rx, uint8_t* ry);
void rsx_ui_set_visible(int visible);
}

namespace {

const char* const SEC = "mod.skipcut";

/* BCUS98125 01.00 (rpi/skip-cutscenes/REQUEST.md). Single bytes: no byte order. */
const uint32_t k_skippable = 0xA008A3;   /* script global: cutscenes may be skipped (the pause menu's entry, and
                                            a precondition of a video's abort) */
const uint32_t k_abort     = 0xA08799;   /* the movie player leaves at its next frame when set (and allowed) */
const uint32_t k_playing   = 0xA0879A;   /* 1 while the movie player shows a video */

const uint16_t k_start = 0x0008;          /* CELL_PAD_CTRL_START: pad Start/Options, keyboard Enter */
const int k_poll_ms = 10;
const int k_abort_wait_ms = 5000;         /* a video that will not end (ALLOW_ABORT off): give the flag back */

std::atomic<int> g_on{0}, g_pause_entry{1}, g_hold{1}, g_hold_ms{1000};
/* For the hint: a video plays, how far the hold is (0..1000), the skip is asked. */
std::atomic<int> g_video{0}, g_progress{0}, g_skipping{0};
std::atomic<bool> g_started{false};

int opt(const char* key, int def, int lo, int hi) { return port_mod_opt_int(SEC, key, def, lo, hi); }

void set_opt(const char* key, int v)
{
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    port_mod_opt_set(SEC, key, b);
}

/* Guest memory is mapped: vm_base, or 0 with the guest at its own addresses (runtime/memory/vm.h VM_READY). */
bool vm_ready() { return vm_base != nullptr || ppu_vm_size != 0; }
volatile uint8_t* guest(uint32_t a) { return (volatile uint8_t*)((uintptr_t)vm_base + a); }
uint8_t peek(uint32_t a) { return *guest(a); }
void poke(uint32_t a, uint8_t v) { *guest(a) = v; }

void worker()
{
    using clock = std::chrono::steady_clock;
    bool was_video = false, need_release = false, we_set = false, holding = false;
    clock::time_point hold_t0{}, abort_t0{};
    for (;;) {
        std::this_thread::sleep_for(std::chrono::milliseconds(k_poll_ms));
        if (!vm_ready()) continue;
        if (!g_on.load()) {
            /* Switched off in game: give back a pending abort; the skippable flag stays what it is. */
            if (we_set) { poke(k_abort, 0); we_set = false; }
            g_video = 0; g_progress = 0; g_skipping = 0; was_video = false;
            continue;
        }
        if (g_pause_entry.load() && !peek(k_skippable)) poke(k_skippable, 1);

        const bool video = peek(k_playing) != 0;
        uint16_t b = 0;
        cellPad_host_peek(0, &b, nullptr, nullptr, nullptr, nullptr);
        const bool start = (b & k_start) != 0;
        const auto now = clock::now();

        if (video && !was_video) {
            /* A START already down when the video opens (the press that started it) is not a hold. */
            need_release = start; holding = false; g_progress = 0;
            if (g_hold.load()) rsx_ui_set_visible(1);   /* the hint: the UI pass is off in game otherwise */
            fprintf(stderr, "[skipcut] video playing\n");
        }
        if (!video && was_video) {
            if (we_set) { poke(k_abort, 0); we_set = false; }
            g_progress = 0; g_skipping = 0; holding = false;
        }
        was_video = video;
        g_video = video ? 1 : 0;
        if (!video) continue;

        if (we_set) {
            if (now - abort_t0 > std::chrono::milliseconds(k_abort_wait_ms)) {
                poke(k_abort, 0); we_set = false; g_skipping = 0; g_progress = 0;
                fprintf(stderr, "[skipcut] this video does not allow a skip\n");
            }
            continue;
        }
        if (!g_hold.load()) { g_progress = 0; continue; }
        if (!start) { need_release = false; holding = false; g_progress = 0; continue; }
        if (need_release) continue;
        if (!holding) { holding = true; hold_t0 = now; }
        const long ms = (long)std::chrono::duration_cast<std::chrono::milliseconds>(now - hold_t0).count();
        const int need = g_hold_ms.load();
        g_progress = (int)(ms >= need ? 1000 : ms * 1000 / need);
        if (ms >= need) {
            /* Allowed only with the skippable flag set when the video opened; held on regardless. */
            if (!peek(k_skippable)) poke(k_skippable, 1);
            poke(k_abort, 1); we_set = true; abort_t0 = now; g_skipping = 1; holding = false;
            fprintf(stderr, "[skipcut] video skipped (START held %d ms)\n", need);
        }
    }
}

void load(const port_settings* s)
{
    (void)s;
    g_on = port_mod_opt_int("mods", "skipcut", 1, 0, 1);
    g_pause_entry = opt("pause_entry", 1, 0, 1);
    g_hold = opt("hold_videos", 1, 0, 1);
    g_hold_ms = opt("hold_ms", 1000, 300, 3000);
}

} // namespace

void skipcut_mod_set_on(int on)
{
    port_mod_opt_set("mods", "skipcut", on ? "1" : "0");
    g_on = on ? 1 : 0;
    if (on && !g_started.exchange(true)) std::thread(worker).detach();
}

void skipcut_mod_export(const port_settings* s)
{
    load(s);
    if (!g_on.load()) { fprintf(stderr, "[skipcut] off\n"); return; }
    if (opt("boot_logos", 1, 0, 1))
        port_settings_put("PS3RECOMP_TEST_SKIP_MOVIES", "splash_");   /* the file layer answers "missing": no logo video */
    if (!g_started.exchange(true)) std::thread(worker).detach();
    fprintf(stderr, "[skipcut] on: pause entry %d, hold START %d (%d ms), boot logo %s\n", g_pause_entry.load(),
            g_hold.load(), g_hold_ms.load(), opt("boot_logos", 1, 0, 1) ? "skipped" : "kept");
}

int skipcut_mod_draw(void)
{
    if (!g_on.load() || !g_hold.load() || !g_video.load()) return 0;
    const ImGuiIO& io = ImGui::GetIO();
    const char* t = g_skipping.load() ? "Pulando..." : "Segure START para pular";
    const float fs = ImGui::GetFontSize();
    const ImVec2 sz = ImGui::CalcTextSize(t);
    const float w = sz.x + fs * 1.2f, h = sz.y + fs * 1.0f;
    const ImVec2 p(io.DisplaySize.x - w - fs * 1.5f, io.DisplaySize.y - h - fs * 1.5f);
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    const int pr = g_progress.load();
    const unsigned alpha = pr > 0 ? 210 : 120;
    dl->AddRectFilled(p, ImVec2(p.x + w, p.y + h), IM_COL32(0, 0, 0, alpha * 3 / 4), fs * 0.3f);
    dl->AddText(ImVec2(p.x + fs * 0.6f, p.y + fs * 0.35f), IM_COL32(235, 240, 248, alpha), t);
    if (pr > 0) {
        const float y = p.y + h - fs * 0.25f;
        dl->AddRectFilled(ImVec2(p.x + fs * 0.6f, y), ImVec2(p.x + fs * 0.6f + (w - fs * 1.2f) * pr / 1000.0f, y + fs * 0.12f),
                          IM_COL32(120, 220, 255, 255));
    }
    return 1;
}

void skipcut_mod_ui(port_settings& s, void (*save)())
{
    (void)s;
    bool b = g_pause_entry.load() != 0;
    if (ImGui::Checkbox("\"Pular vídeo\" no menu de pausa das cutscenes", &b)) { g_pause_entry = b; set_opt("pause_entry", b); save(); }
    ImGui::TextDisabled("O jogo tem essa opção, mas a esconde no prólogo de um jogo novo. Vale na hora.");
    b = g_hold.load() != 0;
    if (ImGui::Checkbox("Segurar START pula os vídeos", &b)) { g_hold = b; set_opt("hold_videos", b); save(); }
    int ms = g_hold_ms.load();
    ImGui::BeginDisabled(!b);
    if (ImGui::SliderInt("Tempo segurando", &ms, 300, 3000, "%d ms", ImGuiSliderFlags_AlwaysClamp)) {
        g_hold_ms = ms; set_opt("hold_ms", ms); save();
    }
    ImGui::EndDisabled();
    ImGui::TextDisabled("No controle, Start/Options; no teclado, Enter. Vale na hora.");
    b = opt("boot_logos", 1, 0, 1) != 0;
    if (ImGui::Checkbox("Pular o vídeo de logos ao abrir o jogo", &b)) { set_opt("boot_logos", b); save(); }
    ImGui::TextDisabled("Vale a partir da próxima vez que o jogo abrir.");
}
