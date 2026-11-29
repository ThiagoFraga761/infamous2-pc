/* The upscaler mod's settings: `[mods] upscale = 0|1` and `[mod.upscale]`
 * in user/settings.ini (settings.h's port_mod_opt), turned into the variables
 * upscale_mod_init reads, and its block in the Mods tab. docs/UPSCALERS.md. */
#include "upscale_mod.h"

#include "imgui.h"
#if __has_include(<SDL.h>)
#include <SDL.h>
#define UPS_HAVE_SDL 1
#include "rsx_display_pick.h"
#elif __has_include(<SDL2/SDL.h>)
#include <SDL2/SDL.h>
#define UPS_HAVE_SDL 1
#include "rsx_display_pick.h"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {

const char* const SEC = "mod.upscale";

/* In UPSCALE_M_* order (upscale_mod.h). */
const char* const k_methods[] = { "fsr2", "fsr3", "fsr4", "dlss", "xess" };
const char* const k_method_names[] = { "AMD FSR 2.2", "AMD FSR 3.1", "AMD FSR 4 (ML)", "NVIDIA DLSS", "Intel XeSS" };
const int k_n_methods = UPSCALE_M_N;
const char* const k_quality[] = { "native", "quality", "balanced", "performance", "ultra_performance" };
const char* const k_quality_names[] = { "Nativo (só AA, 1x)", "Qualidade (1.5x)", "Equilibrado (1.7x)",
                                        "Desempenho (2x)", "Ultra desempenho (3x)" };
/* FSR 4's network: AMD's choice for the GPU, or FSR 4 Lite (Linux bridge; smaller, faster, its own picture). */
const char* const k_fsr4_model[] = { "auto", "lite" };
const char* const k_fsr4_model_names[] = { "Automático (o da AMD para a placa)", "FSR 4 Lite (mais leve)" };
const char* const k_debug_names[] = { "Desligada", "Vetores de movimento", "Erro de reprojeção", "Profundidade",
                                      "Máscara do HUD" };

struct Opts {
    int method = UPSCALE_M_FSR2;   /* index into k_methods */
    int quality = 1;      /* index into k_quality */
    int sharpness = 50;   /* percent */
    int debug = 0;
    int jitter = 1;
    int fsr4_model = 0;   /* index into k_fsr4_model */
};

int on() { return port_mod_opt_int("mods", "upscale", 0, 0, 1); }

int find(const char* v, const char* const* list, int n, int def)
{
    for (int i = 0; v && i < n; i++) if (!strcmp(v, list[i])) return i;
    return def;
}

Opts read()
{
    Opts o;
    o.method = find(port_mod_opt(SEC, "method"), k_methods, k_n_methods, UPSCALE_M_FSR2);
    o.quality = find(port_mod_opt(SEC, "quality"), k_quality, 5, 1);
    o.sharpness = port_mod_opt_int(SEC, "sharpness", 50, 0, 100);
    o.debug = port_mod_opt_int(SEC, "mv_debug", 0, 0, 4);
    o.jitter = port_mod_opt_int(SEC, "jitter", 1, 0, 1);
    o.fsr4_model = find(port_mod_opt(SEC, "fsr4_model"), k_fsr4_model, 2, 0);
    return o;
}

void write(const Opts& o)
{
    char b[16];
    port_mod_opt_set(SEC, "method", k_methods[o.method]);
    port_mod_opt_set(SEC, "quality", k_quality[o.quality]);
    snprintf(b, sizeof b, "%d", o.sharpness); port_mod_opt_set(SEC, "sharpness", b);
    snprintf(b, sizeof b, "%d", o.debug); port_mod_opt_set(SEC, "mv_debug", b);
    snprintf(b, sizeof b, "%d", o.jitter); port_mod_opt_set(SEC, "jitter", b);
    port_mod_opt_set(SEC, "fsr4_model", k_fsr4_model[o.fsr4_model]);
}

} // namespace

extern "C" void upscale_mod_export(const port_settings* s)
{
    if (!on()) return;   /* off: nothing set, the base port's picture */
    const Opts o = read();
    port_settings_put("PS3RECOMP_MOD_UPSCALE", "1");
    port_settings_put("PS3RECOMP_TU", k_methods[o.method]);
    port_settings_put("PS3RECOMP_TU_QUALITY", k_quality[o.quality]);
    char b[32];
    snprintf(b, sizeof b, "%.2f", o.sharpness / 100.0); port_settings_put("PS3RECOMP_TU_SHARPNESS", b);
    if (o.debug) { snprintf(b, sizeof b, "%d", o.debug); port_settings_put("PS3RECOMP_VK_MV_DEBUG", b); }
    if (!o.jitter) port_settings_put("PS3RECOMP_TU_JITTER", "0");
    if (o.fsr4_model) port_settings_put("PS3RECOMP_TU_FSR4_MODEL", k_fsr4_model[o.fsr4_model]);
    /* Where AMD's FSR SDK DLLs are, when not in <game>/fsr4 (docs/UPSCALERS.md). */
    const char* dir = port_mod_opt(SEC, "fsr4_dir");
    if (dir && *dir) port_settings_put("PS3RECOMP_FSR4_DIR", dir);
    /* The rows the window gives the picture, for the quality preset: the
     * monitor's in full screen, else what the scale opens the window at. */
    int out_h = 720 * (s->scale > 0 ? s->scale : 1);
#ifdef UPS_HAVE_SDL
    if (s->fullscreen && SDL_InitSubSystem(SDL_INIT_VIDEO) == 0) {
        const int disp = rsx_display_pick();   /* the monitor the window will open on */
        SDL_DisplayMode dm;
        if (SDL_GetDesktopDisplayMode(disp, &dm) == 0 && dm.h > 0) out_h = dm.h;
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
#endif
    snprintf(b, sizeof b, "%d", out_h);
    port_settings_put("PS3RECOMP_TU_OUTPUT_H", b);
}

void upscale_mod_ui(port_settings& s, void (*save)())
{
    (void)s;
    ImGui::TextUnformatted("Upscaler temporal (mod)");
    bool enabled = on() != 0;
    if (ImGui::Checkbox("Ligado##ups", &enabled)) { port_mod_opt_set("mods", "upscale", enabled ? "1" : "0"); save(); }
    ImGui::SameLine();
    ImGui::TextDisabled(enabled ? "vetores de movimento + jitter + upscaler" : "desligado: a cadeia de sempre (FSR 1, SMAA...)");
    upscale_mod_caps caps;
    upscale_mod_get_caps(&caps);
    Opts o = read();
    bool changed = false;
    ImGui::BeginDisabled(!enabled);
    /* What can be picked: built in, and not known to fail here. A method that
     * cannot run falls back on its own at start (FSR 3.1, else FSR 2.2). */
    const int* built = caps.built;
    const int* runs = caps.run;
    if (ImGui::BeginCombo("Método##ups", k_method_names[o.method])) {
        for (int i = 0; i < k_n_methods; i++) {
            char label[200];
            const char* why = caps.why[i];
            snprintf(label, sizeof label, "%s%s%s%s", k_method_names[i],
                     !built[i] ? " (não incluído nesta build)" : runs[i] == 0 ? " (indisponível: " : "",
                     built[i] && runs[i] == 0 ? why : "", built[i] && runs[i] == 0 ? ")" : "");
            ImGui::BeginDisabled(!built[i] || runs[i] == 0);
            if (ImGui::Selectable(label, o.method == i)) { o.method = i; changed = true; }
            ImGui::EndDisabled();
        }
        ImGui::EndCombo();
    }
#ifndef _WIN32 /* the Windows DLL picks the model itself: the choice does nothing there */
    if (o.method == UPSCALE_M_FSR4) {
        int fm = o.fsr4_model;
        if (ImGui::Combo("Modelo do FSR 4##ups", &fm, k_fsr4_model_names, 2)) { o.fsr4_model = fm; changed = true; }
    }
#endif
    int q = o.quality;
    if (ImGui::Combo("Qualidade##ups", &q, k_quality_names, 5)) { o.quality = q; changed = true; }
    int sh = o.sharpness;
    if (ImGui::SliderInt("Nitidez##ups", &sh, 0, 100, sh ? "%d%%" : "Sem", ImGuiSliderFlags_AlwaysClamp)) o.sharpness = sh;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    int d = o.debug;
    if (ImGui::Combo("Visão de depuração##ups", &d, k_debug_names, 5)) { o.debug = d; changed = true; }
    ImGui::EndDisabled();
    if (changed) { write(o); save(); }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("Vale na próxima vez que o jogo abrir. A qualidade escolhe a resolução em que o jogo "
                       "desenha (a janela dividida por 1.5x, 1.7x...), e o upscaler reconstrói a imagem da janela "
                       "juntando os quadros. FSR 4 só roda em placa AMD (RDNA 2 ou mais nova) e carrega as DLLs do "
                       "FSR SDK 2.4 da pasta fsr4/ ao lado do jogo (no Linux, pela ponte ffx-vk-linux); sem elas "
                       "cai pro FSR 3.1. DLSS só roda em placa NVIDIA RTX e XeSS precisa da biblioteca da "
                       "Intel; os dois só entram numa build feita com o SDK de cada um (docs/UPSCALERS.md).");
    ImGui::PopStyleColor();
}
