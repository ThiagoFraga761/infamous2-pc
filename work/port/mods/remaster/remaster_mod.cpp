/* The remaster mod -- see remaster_mod.h and docs/REMASTER.md. */
#include "remaster_mod.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

#include "imgui.h"

namespace {

const char* const SEC = "mod.remaster";

/* The options, their keys and what the "Remaster" button sets. Every value
 * here is the measured one in docs/REMASTER.md. */
struct Opts {
    int aniso;            /* 0 (the game's), 2..16                       PS3RECOMP_ANISO */
    int particles;        /* 0/1                               PS3RECOMP_FULLRES_PARTICLES */
    int shadow_scale;     /* 1..4: 1024x1024 map at S x the resolution scale  PS3RECOMP_SHADOW_SCALE */
    int shadow_pcf;       /* 2 (the RSX's 2x2), 3, 5                     PS3RECOMP_SHADOW_PCF */
    int reflect_scale;    /* 1..2: 256x256 water reflection             PS3RECOMP_REFLECT_SCALE */
    int lod_pct;          /* draw distance, percent of the game's, 25..400  PS3RECOMP_LOD_SCALE */
    int texpack;          /* load user/texpack/                          PS3RECOMP_TEXPACK_DIR */
    int texdump;          /* write user/texdump/                         PS3RECOMP_TEXPACK_DUMP */
    int shaders;          /* the shader patches (user/shaders, then the mod's)  PS3RECOMP_SHADER_MODS */
    int shader_dump;      /* write user/shader_dump/                     PS3RECOMP_SHADER_DUMPDIR */
    int ssao;             /* the game's SSAO at full size, 24 samples   PS3RECOMP_REMASTER_AO */
    int grade;            /* 0 original, 1 remaster (shaders/ps_5436b45c32b0505f.patch, RM_GRADE) */
    int sharpen;          /* 0..100: CAS on the scene before the HUD (RM_SHARPEN); 0 with the upscaler mod */
    int dither;           /* 0/1: one 8-bit level of dither in the composite (RM_DITHER) */
    int water;            /* 0 original, 1 remaster (shaders/ps_2401e875b4809c52.patch + ps_5ee9dc0970b7367b.patch, RM_WATER) */
};

/* draw_distance stays the game's: 150% cost 26% of the frame in the heavy area for no change
 * on screen there (docs/REMASTER.md). */
const Opts k_recommended = { 16, 1, 2, 5, 2, 100, 1, 0, 1, 0, 1, 1, 30, 1, 1 };

int on(const port_settings* s)
{
    (void)s;
    /* Default on when the mod is in the build: aniso 16x and full-resolution
     * particles were the port's defaults before they moved here. */
    return port_mod_opt_int("mods", "remaster", 1, 0, 1);
}

Opts read(const port_settings* s)
{
    Opts o;
    /* The two options that used to be [mods] keys of the base keep the old
     * values until the mod's own keys are written. */
    o.aniso = port_mod_opt_int(SEC, "aniso", s->aniso, 0, 16);
    o.particles = port_mod_opt_int(SEC, "fullres_particles", s->fullres_particles, 0, 1);
    o.shadow_scale = port_mod_opt_int(SEC, "shadow_scale", k_recommended.shadow_scale, 1, 4);
    o.shadow_pcf = port_mod_opt_int(SEC, "shadow_pcf", k_recommended.shadow_pcf, 2, 5);
    if (o.shadow_pcf == 4) o.shadow_pcf = 5;
    o.reflect_scale = port_mod_opt_int(SEC, "reflect_scale", k_recommended.reflect_scale, 1, 2);
    o.lod_pct = port_mod_opt_int(SEC, "draw_distance", k_recommended.lod_pct, 25, 400);
    o.texpack = port_mod_opt_int(SEC, "texture_pack", k_recommended.texpack, 0, 1);
    o.texdump = port_mod_opt_int(SEC, "texture_dump", k_recommended.texdump, 0, 1);
    o.shaders = port_mod_opt_int(SEC, "shader_mods", k_recommended.shaders, 0, 1);
    o.shader_dump = port_mod_opt_int(SEC, "shader_dump", k_recommended.shader_dump, 0, 1);
    o.ssao = port_mod_opt_int(SEC, "ssao", k_recommended.ssao, 0, 1);
    const char* g = port_mod_opt(SEC, "grade");
    o.grade = g ? (strcmp(g, "remaster") == 0 || strcmp(g, "1") == 0) : k_recommended.grade;
    o.sharpen = port_mod_opt_int(SEC, "sharpen", k_recommended.sharpen, 0, 100);
    o.dither = port_mod_opt_int(SEC, "dither", k_recommended.dither, 0, 1);
    const char* w = port_mod_opt(SEC, "water");
    o.water = w ? (strcmp(w, "remaster") == 0 || strcmp(w, "1") == 0) : k_recommended.water;
    return o;
}

void set_int(const char* key, int v)
{
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    port_mod_opt_set(SEC, key, b);
}

void write(const Opts& o)
{
    set_int("aniso", o.aniso);
    set_int("fullres_particles", o.particles);
    set_int("shadow_scale", o.shadow_scale);
    set_int("shadow_pcf", o.shadow_pcf);
    set_int("reflect_scale", o.reflect_scale);
    set_int("draw_distance", o.lod_pct);
    set_int("texture_pack", o.texpack);
    set_int("texture_dump", o.texdump);
    set_int("shader_mods", o.shaders);
    set_int("shader_dump", o.shader_dump);
    set_int("ssao", o.ssao);
    port_mod_opt_set(SEC, "grade", o.grade ? "remaster" : "original");
    set_int("sharpen", o.sharpen);
    set_int("dither", o.dither);
    port_mod_opt_set(SEC, "water", o.water ? "remaster" : "original");
}

std::string user_dir()
{
    const char* u = getenv("PS3_USER_DIR");
    return u && *u ? u : "user";
}

/* The shader patches that come with the mod: mods/remaster/shaders beside
 * the port's sources, found from the executable (two folders up), or
 * $PS3RECOMP_REMASTER_SHADERS. */
std::string shipped_shaders()
{
    if (const char* e = getenv("PS3RECOMP_REMASTER_SHADERS")) return e;
    char self[4096] = {};
#ifdef _WIN32
    const DWORD n = GetModuleFileNameA(NULL, self, sizeof self - 1);
    if (!n || n >= sizeof self - 1) return std::string();
#else
    const ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    if (n <= 0) return std::string();
    self[n] = 0;
#endif
    std::string d = self;
    for (int up = 0; up < 2; up++) {          /* drop the file, then its build folder */
        const size_t sl = d.find_last_of("/\\");
        if (sl == std::string::npos) return std::string();
        d.resize(sl);
    }
    d += "/mods/remaster/shaders";
    struct stat st;
    return stat(d.c_str(), &st) == 0 ? d : std::string();
}

void put_int(const char* name, int v)
{
    char b[16];
    snprintf(b, sizeof b, "%d", v);
    port_settings_put(name, b);
}

} // namespace

extern "C" void remaster_mod_export(const port_settings* s)
{
    if (!on(s)) {
        fprintf(stderr, "[remaster] off: the PS3's picture\n");
        return;
    }
    const Opts o = read(s);
    put_int("PS3RECOMP_ANISO", o.aniso);
    port_settings_put("PS3RECOMP_FULLRES_PARTICLES", o.particles ? "1" : "0");
    if (o.shadow_scale > 1) put_int("PS3RECOMP_SHADOW_SCALE", o.shadow_scale);
    if (o.shadow_pcf != 2) put_int("PS3RECOMP_SHADOW_PCF", o.shadow_pcf);
    if (o.reflect_scale > 1) put_int("PS3RECOMP_REFLECT_SCALE", o.reflect_scale);
    if (o.lod_pct != 100) {
        char b[16];
        snprintf(b, sizeof b, "%.2f", o.lod_pct / 100.0);
        port_settings_put("PS3RECOMP_LOD_SCALE", b);
    }
    /* Kept for the life of the process: setenv copies on glibc, but not
     * every C library's putenv does. */
    if (o.ssao) port_settings_put("PS3RECOMP_REMASTER_AO", "1");
    /* The composite patch's options. Sharpening only when nothing else
     * sharpens: the upscaler mod's RCAS, or the base chain's own RCAS asked
     * for explicitly ([video] sharpen above 0). */
    const int upscaler = port_mod_opt_int("mods", "upscale", 0, 0, 1) || getenv("PS3RECOMP_MOD_UPSCALE");
    const int sharp = (upscaler || s->sharpen > 0) ? 0 : o.sharpen;
    if (o.sharpen && !sharp)
        fprintf(stderr, "[remaster] sharpening left to %s\n", upscaler ? "the upscaler's RCAS" : "[video] sharpen");
    static std::string defines;
    char d[256];
    snprintf(d, sizeof d, "RM_GRADE=%d,RM_SHARPEN=%.2f,RM_DITHER=%d,RM_WATER=%d", o.grade, sharp / 100.0, o.dither, o.water);
    defines = d;
    const int composite = o.grade || sharp || o.dither || o.water;
    if (composite) port_settings_put("PS3RECOMP_SHADER_DEFINES", defines.c_str());
    static std::string texdir, dumpdir, shdirs, shdump;
    if (o.texpack) { texdir = user_dir() + "/texpack"; port_settings_put("PS3RECOMP_TEXPACK_DIR", texdir.c_str()); }
    if (o.texdump) { dumpdir = user_dir() + "/texdump"; port_settings_put("PS3RECOMP_TEXPACK_DUMP", dumpdir.c_str()); }
    if (o.shaders || composite) {
        /* the player's folder first: a file there wins over the mod's. The
         * mod's folder holds the composite patch, so it is there whenever
         * one of its options is on. */
        const std::string mine = shipped_shaders();
        shdirs = o.shaders ? user_dir() + "/shaders" : std::string();
        if (!mine.empty()) shdirs += (shdirs.empty() ? "" : "|") + mine;
        if (!shdirs.empty()) port_settings_put("PS3RECOMP_SHADER_MODS", shdirs.c_str());
    }
    if (o.shader_dump) { shdump = user_dir() + "/shader_dump"; port_settings_put("PS3RECOMP_SHADER_DUMPDIR", shdump.c_str()); }
    fprintf(stderr, "[remaster] on: aniso %d, particles %d, shadow x%d pcf %d, reflection x%d, "
                    "draw distance %d%%, texture pack %d (dump %d), shader mods %d (dump %d), ssao %d, "
                    "grade %s, sharpen %d, dither %d, water %s\n",
            o.aniso, o.particles, o.shadow_scale, o.shadow_pcf, o.reflect_scale, o.lod_pct,
            o.texpack, o.texdump, o.shaders, o.shader_dump, o.ssao, o.grade ? "remaster" : "original",
            sharp, o.dither, o.water ? "remaster" : "original");
}

void remaster_mod_ui(port_settings& s, void (*save)())
{
    ImGui::TextUnformatted("Remaster (mod)");
    bool enabled = on(&s) != 0;
    if (ImGui::Checkbox("Ligado", &enabled)) { port_mod_opt_set("mods", "remaster", enabled ? "1" : "0"); save(); }
    ImGui::SameLine();
    ImGui::TextDisabled(enabled ? "imagem melhorada" : "desligado: a imagem do PS3");
    Opts o = read(&s);
    ImGui::BeginDisabled(!enabled);
    bool changed = false;
    if (ImGui::Button("Valores recomendados")) { o = k_recommended; changed = true; }

    bool b = o.particles != 0;
    if (ImGui::Checkbox("Partículas em resolução cheia", &b)) { o.particles = b; changed = true; }
    static const char* const k_aniso_names[] = { "Do jogo", "2x", "4x", "8x", "16x" };
    static const int k_aniso[] = { 0, 2, 4, 8, 16 };
    int ai = 0;
    for (int i = 0; i < 5; i++) if (k_aniso[i] == o.aniso) ai = i;
    if (ImGui::Combo("Filtro anisotrópico", &ai, k_aniso_names, 5)) { o.aniso = k_aniso[ai]; changed = true; }

    static const char* const k_sh_names[] = { "Do jogo (1024)", "2x", "3x", "4x" };
    int si = o.shadow_scale - 1;
    if (ImGui::Combo("Resolução das sombras", &si, k_sh_names, 4)) { o.shadow_scale = si + 1; changed = true; }
    static const char* const k_pcf_names[] = { "Do jogo (2x2)", "Suave (3x3)", "Mais suave (5x5)" };
    int pi = o.shadow_pcf == 5 ? 2 : o.shadow_pcf == 3 ? 1 : 0;
    if (ImGui::Combo("Borda das sombras", &pi, k_pcf_names, 3)) { o.shadow_pcf = pi == 2 ? 5 : pi == 1 ? 3 : 2; changed = true; }
    static const char* const k_rf_names[] = { "Do jogo (256)", "2x" };
    int ri = o.reflect_scale - 1;
    if (ImGui::Combo("Reflexo da água", &ri, k_rf_names, 2)) { o.reflect_scale = ri + 1; changed = true; }
    int lod = o.lod_pct;
    if (ImGui::SliderInt("Distância de detalhe", &lod, 25, 400, lod == 100 ? "Do jogo" : "%d%%", ImGuiSliderFlags_AlwaysClamp))
        o.lod_pct = lod;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;

    b = o.ssao != 0;
    if (ImGui::Checkbox("Oclusão ambiente em resolução cheia", &b)) { o.ssao = b; changed = true; }
    static const char* const k_grade_names[] = { "Original", "Remaster" };
    int gi = o.grade ? 1 : 0;
    if (ImGui::Combo("Cor", &gi, k_grade_names, 2)) { o.grade = gi; changed = true; }
    int sh = o.sharpen;
    if (ImGui::SliderInt("Nitidez da cena", &sh, 0, 100, sh ? "%d%%" : "Desligada", ImGuiSliderFlags_AlwaysClamp))
        o.sharpen = sh;
    if (ImGui::IsItemDeactivatedAfterEdit()) changed = true;
    b = o.dither != 0;
    if (ImGui::Checkbox("Dither contra faixas no céu e na névoa", &b)) { o.dither = b; changed = true; }
    static const char* const k_water_names[] = { "Original", "Remaster" };
    int wi = o.water ? 1 : 0;
    if (ImGui::Combo("Água (ondas finas e reflexo suave)", &wi, k_water_names, 2)) { o.water = wi; changed = true; }

    b = o.texpack != 0;
    if (ImGui::Checkbox("Pacote de texturas (user/texpack)", &b)) { o.texpack = b; changed = true; }
    ImGui::SameLine();
    b = o.texdump != 0;
    if (ImGui::Checkbox("Exportar texturas (user/texdump)", &b)) { o.texdump = b; changed = true; }
    b = o.shaders != 0;
    if (ImGui::Checkbox("Shaders do remaster e do usuário (F7 recarrega)", &b)) { o.shaders = b; changed = true; }
    ImGui::SameLine();
    b = o.shader_dump != 0;
    if (ImGui::Checkbox("Exportar shaders", &b)) { o.shader_dump = b; changed = true; }
    ImGui::EndDisabled();
    if (changed) { write(o); save(); }
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("Vale na próxima vez que o jogo abrir. Desligado, o jogo desenha exatamente o que o PS3 "
                       "desenhava. Sombras e reflexo em mais resolução, borda de sombra suave, filtro "
                       "anisotrópico e distância de detalhe maior pesam na GPU e na CPU: os números estão em "
                       "docs/REMASTER.md. O pacote de texturas lê PNGs com o nome que a exportação dá "
                       "(o mesmo nome em qualquer tamanho, por exemplo a saída do Real-ESRGAN); a pasta é sua.");
    ImGui::PopStyleColor();
}
