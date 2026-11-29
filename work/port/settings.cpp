/* user/settings.ini -- see settings.h. */
#include "settings.h"
#ifdef INFAMOUS_MOD_REMASTER
#include "mods/remaster/remaster_mod.h"
#endif
#ifdef INFAMOUS_MOD_UPSCALE
#include "mods/upscale/upscale_mod.h"
#endif
#ifdef INFAMOUS_MOD_SKIPCUT
#include "mods/skipcut/skipcut_mod.h"
#endif

#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <sys/stat.h>
#include <dirent.h>
#include <algorithm>
#include <utility>
#include <vector>
#ifdef _WIN32
#include <direct.h>
#include <windows.h>
#endif

static const char* const k_langs[] = {
    "brazilian", "english", "latino", "spanish", "french", "german", "italian",
    "portuguese", "russian", "polish", "dutch", "turkish", "japanese",
    "british", "korean", "chinese",
};

static int lang_known(const char* v)
{
    for (const char* l : k_langs)
        if (!strcmp(v, l)) return 1;
    return 0;
}

/* The last three have text and no voices. */
static int voice_known(const char* v)
{
    return lang_known(v) && strcmp(v, "british") && strcmp(v, "korean") && strcmp(v, "chinese");
}

static port_settings s_file;    /* as read, for the pinned fields when saving */
static unsigned s_pinned;

/* What a mod keeps in the file without the base port knowing its keys: the
 * [mods] switches other than the ones above ("remaster = 1"), and every
 * [mod.<name>] section whole, in the order read. Written back as read, so a
 * build without a mod keeps that mod's settings (docs/MODS.md). */
typedef std::vector<std::pair<std::string, std::string>> mod_kv;
static std::vector<std::pair<std::string, mod_kv>> s_mod_extra;

static mod_kv* mod_section(const std::string& sec, bool add)
{
    for (auto& p : s_mod_extra) if (p.first == sec) return &p.second;
    if (!add) return nullptr;
    s_mod_extra.emplace_back(sec, mod_kv());
    return &s_mod_extra.back().second;
}

/* A value a mod can keep: no line ends, no comment starts. */
static bool mod_value_ok(const std::string& v)
{
    for (char ch : v) if (ch == '\n' || ch == '\r' || ch == ';' || ch == '#') return false;
    return true;
}

const char* port_mod_opt(const char* section, const char* key)
{
    const mod_kv* kv = section && key ? mod_section(section, false) : nullptr;
    if (kv) for (const auto& p : *kv) if (p.first == key) return p.second.c_str();
    return nullptr;
}

int port_mod_opt_int(const char* section, const char* key, int def, int lo, int hi)
{
    const char* v = port_mod_opt(section, key);
    if (!v || !*v) return def;
    char* end = nullptr;
    errno = 0;
    const long n = strtol(v, &end, 10);
    if (errno || end == v || *end || n < lo || n > hi) return def;
    return (int)n;
}

void port_mod_opt_set(const char* section, const char* key, const char* value)
{
    if (!section || !key || !value || !mod_value_ok(value) || !mod_value_ok(key)) return;
    mod_kv* kv = mod_section(section, true);
    for (auto& p : *kv) if (p.first == key) { p.second = value; return; }
    kv->emplace_back(key, value);
}

void port_settings_defaults(port_settings* s)
{
    memset(s, 0, sizeof *s);
    s->scale = 1;
    s->fullscreen = 0;
    s->vsync = 0;
    s->stretch = 0;
    s->display = 0;
    s->post_aa = 0;
    s->upscale = 0;
    s->downscale = 0;
    s->sharpen = -1;
    snprintf(s->voice, sizeof s->voice, "brazilian");
    snprintf(s->text, sizeof s->text, "brazilian");
    s->fps_limit = 60;
    s->fps_counter = 0;
    s->record_thread = 1;
    s->async_effects = 0;
    s->skip_launcher = 0;
    s->fullres_particles = 1;
    s->aniso = 16;
    s->kbm = 1;
    s->kbm_sens = 100;
    s->kbm_invert_y = 0;
    s->kbm_deadzone = 20;
    s->kbm_prompts = 0;
    s->coop_port = 47100;
    s->coop_quality = 1;
    s->coop_split = 0;
    s->coop_icon = 1;
    s->coop_overlay_video = 0;
    s->coop_volume = 100;
    s->coop_mute = 0;
    s->coop_mouse = 1;
    s->coop_mouse_sens = 100;
    s->coop_skins_all = 1;
    s->coop_skin_previews = 1;
    snprintf(s->coop_p2_char, sizeof s->coop_p2_char, "cole");
    snprintf(s->coop_p2_powers, sizeof s->coop_p2_powers, "auto");
}

/* a pairing code as typed ("K7QX-M2PD"): letters, digits, dashes; nothing that ends a field */
static void set_code(char* dst, size_t cap, const std::string& v)
{
    bool ok = v.size() < cap;
    for (char ch : v) if (!((ch >= '0' && ch <= '9') || (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || ch == '-')) ok = false;
    if (ok) snprintf(dst, cap, "%s", v.c_str());
}

static std::string trim(const std::string& t)
{
    size_t a = t.find_first_not_of(" \t\r\n"), b = t.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : t.substr(a, b - a + 1);
}

static const char* const k_aa_names[] = { "off", "fxaa", "smaa" };
static const char* const k_up_names[] = { "bilinear", "fsr1" };
static const char* const k_down_names[] = { "bilinear", "area" };

/* One of `names` (its index), else the old value. */
static void set_name(int* dst, const std::string& v, const char* const* names, int n)
{
    for (int i = 0; i < n; i++)
        if (v == names[i]) { *dst = i; return; }
}

/* "auto" (-1) or a fraction in [0, 1] (thousandths), else the old value. */
static void set_sharpen(int* dst, const std::string& v)
{
    if (v == "auto") { *dst = -1; return; }
    char* end = nullptr;
    errno = 0;
    const double d = strtod(v.c_str(), &end);
    if (errno || end == v.c_str() || *end || d < 0.0 || d > 1.0) return;
    *dst = (int)(d * 1000.0 + 0.5);
}

static std::string sharpen_text(int v)
{
    if (v < 0) return "auto";
    char b[16];
    snprintf(b, sizeof b, "%.2f", v / 1000.0);
    return b;
}

/* A decimal in [lo, hi] as hundredths ("1.25" is 125), else the old value. */
static void set_hundredths(int* dst, const std::string& v, int lo, int hi)
{
    char* end = nullptr;
    errno = 0;
    const double d = strtod(v.c_str(), &end);
    if (errno || end == v.c_str() || *end) return;
    const long n = lround(d * 100.0);
    if (n < lo || n > hi) return;
    *dst = (int)n;
}

/* An integer in [lo, hi], else the old value. */
static const char* const k_prompt_names[] = { "auto", "pad", "kbm" };
static int prompts_from_text(const char* v)
{
    const int c = v ? tolower((unsigned char)v[0]) : 0;   /* pad, kbm; anything else is auto */
    return c == 'p' ? 1 : c == 'k' ? 2 : 0;
}

static void set_int(int* dst, const std::string& v, int lo, int hi)
{
    char* end = nullptr;
    errno = 0;
    const long n = strtol(v.c_str(), &end, 10);
    if (errno || end == v.c_str() || *end || n < lo || n > hi) return;
    *dst = (int)n;
}

int port_settings_load(port_settings* s, const char* path)
{
    port_settings_defaults(s);
    s_mod_extra.clear();
    FILE* f = path ? fopen(path, "r") : nullptr;
    if (!f) return 0;
    std::string section;
    char line[2048];            /* longer than [keyboard] map and its comment */
    bool first = true;
    while (fgets(line, sizeof line, f)) {
        std::string l = trim(line);
        /* A byte order mark, from an editor that saves UTF-8 that way. */
        if (first && l.compare(0, 3, "\xEF\xBB\xBF") == 0) l = trim(l.substr(3));
        first = false;
        if (l.empty() || l[0] == ';' || l[0] == '#') continue;
        if (l[0] == '[') {
            const size_t e = l.find(']');
            section = e == std::string::npos ? std::string() : trim(l.substr(1, e - 1));
            continue;
        }
        const size_t eq = l.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = trim(l.substr(0, eq));
        std::string v = trim(l.substr(eq + 1));
        const size_t c = v.find_first_of(";#");
        if (c != std::string::npos) v = trim(v.substr(0, c));
        /* A mod's: [mod.<name>], and the [mods] switches this file does not know. */
        if (section.compare(0, 4, "mod.") == 0 ||
            (section == "mods" && k != "fullres_particles" && k != "aniso" && k != "enabled" &&
             k != "coop_characters")) {
            if (!k.empty() && mod_value_ok(v)) port_mod_opt_set(section.c_str(), k.c_str(), v.c_str());
            continue;
        }
        if (section == "video") {
            if (k == "scale") set_int(&s->scale, v, 1, 4);
            else if (k == "fullscreen") set_int(&s->fullscreen, v, 0, 1);
            else if (k == "vsync") set_int(&s->vsync, v, 0, 1);
            else if (k == "stretch") set_int(&s->stretch, v, 0, 1);
            else if (k == "display") set_int(&s->display, v, 0, 15);
            else if (k == "display_name") {
                bool ok = v.size() < sizeof s->display_name;
                for (char ch : v) if (!isalnum((unsigned char)ch) && ch != '-' && ch != '_') ok = false;
                if (ok) snprintf(s->display_name, sizeof s->display_name, "%s", v.c_str());
            }
            else if (k == "aa") set_name(&s->post_aa, v, k_aa_names, 3);
            else if (k == "upscale") set_name(&s->upscale, v, k_up_names, 2);
            else if (k == "downscale") set_name(&s->downscale, v, k_down_names, 2);
            else if (k == "sharpen") set_sharpen(&s->sharpen, v);
            else if (k == "fov") set_int(&s->fov, v, 0, 30);
            else if (k == "ultrawide") set_int(&s->ultrawide, v, 0, 1);
        } else if (section == "language") {
            if (k == "voice" && voice_known(v.c_str())) snprintf(s->voice, sizeof s->voice, "%s", v.c_str());
            else if (k == "text" && lang_known(v.c_str())) snprintf(s->text, sizeof s->text, "%s", v.c_str());
        } else if (section == "performance") {
            if (k == "fps_limit") set_int(&s->fps_limit, v, 0, 1000);
            else if (k == "fps_counter") set_int(&s->fps_counter, v, 0, 1);
            else if (k == "record_thread") set_int(&s->record_thread, v, 0, 1);
            else if (k == "async_effects") set_int(&s->async_effects, v, 0, 1);
        } else if (section == "launcher") {
            if (k == "skip") set_int(&s->skip_launcher, v, 0, 1);
        } else if (section == "mods") {
            if (k == "fullres_particles") set_int(&s->fullres_particles, v, 0, 1);
            else if (k == "aniso") set_int(&s->aniso, v, 0, 16);
            else if (k == "enabled") snprintf(s->mods_on, sizeof s->mods_on, "%s", v.c_str());
            else if (k == "coop_characters") set_int(&s->mod_coop_chars, v, 0, 1);
        } else if (section == "keyboard") {
            if (k == "enabled") set_int(&s->kbm, v, 0, 1);
            else if (k == "sensitivity") set_hundredths(&s->kbm_sens, v, 10, 500);
            else if (k == "invert_y") set_int(&s->kbm_invert_y, v, 0, 1);
            else if (k == "deadzone") set_hundredths(&s->kbm_deadzone, v, 0, 60);
            else if (k == "map") snprintf(s->kbm_map, sizeof s->kbm_map, "%s", v.c_str());
            else if (k == "prompts") s->kbm_prompts = prompts_from_text(v.c_str());
        } else if (section == "coop") {
            if (k == "port") set_int(&s->coop_port, v, 1024, 65534);
            else if (k == "peer") {
                /* an address, never anything that could end the line or the field */
                bool ok = v.size() < sizeof s->coop_peer;
                for (char ch : v) if ((unsigned char)ch < 0x21 || ch == ';' || ch == '#') ok = false;
                if (ok) snprintf(s->coop_peer, sizeof s->coop_peer, "%s", v.c_str());
            }
            else if (k == "quality") set_int(&s->coop_quality, v, 0, 2);
            else if (k == "split") set_int(&s->coop_split, v, 0, 1);
            else if (k == "icon") set_int(&s->coop_icon, v, 0, 1);
            else if (k == "overlay_in_video") set_int(&s->coop_overlay_video, v, 0, 1);
            else if (k == "code") set_code(s->coop_code, sizeof s->coop_code, v);
            else if (k == "peer_code") set_code(s->coop_peer_code, sizeof s->coop_peer_code, v);
            else if (k == "volume") set_int(&s->coop_volume, v, 0, 100);
            else if (k == "mute") set_int(&s->coop_mute, v, 0, 1);
            else if (k == "mouse") set_int(&s->coop_mouse, v, 0, 1);
            else if (k == "mouse_sensitivity") set_hundredths(&s->coop_mouse_sens, v, 10, 500);
            else if (k == "skins_all") set_int(&s->coop_skins_all, v, 0, 1);
            else if (k == "skin_previews") set_int(&s->coop_skin_previews, v, 0, 1);
            else if (k == "p2_skin" || k == "p1_skin") {
                char* dst = k == "p2_skin" ? s->coop_p2_skin : s->coop_p1_skin;
                bool ok = v.size() < sizeof s->coop_p2_skin;
                for (char ch : v) if (!((ch >= 'a' && ch <= 'z') || ch == '_')) ok = false;
                if (ok) snprintf(dst, sizeof s->coop_p2_skin, "%s", v.c_str());
            }
            else if (k == "p2_powers") {
                if (v == "auto" || v == "cole" || v == "ice" || v == "fire") snprintf(s->coop_p2_powers, sizeof s->coop_p2_powers, "%s", v.c_str());
            }
            else if (k == "p2_char") {
                /* a name from coop_ally.c's table: lower-case letters and '_' only */
                bool ok = !v.empty() && v.size() < sizeof s->coop_p2_char;
                for (char ch : v) if (!((ch >= 'a' && ch <= 'z') || ch == '_')) ok = false;
                if (ok) snprintf(s->coop_p2_char, sizeof s->coop_p2_char, "%s", v.c_str());
            }
        }
    }
    fclose(f);
    return 1;
}

int port_settings_save(const port_settings* in, const char* path)
{
    if (!path) return -1;
    port_settings out = *in;
    const port_settings* s = &out;
    if (s_pinned & PORT_PIN_SCALE)         out.scale = s_file.scale;
    if (s_pinned & PORT_PIN_FULLSCREEN)    out.fullscreen = s_file.fullscreen;
    if (s_pinned & PORT_PIN_VSYNC)         out.vsync = s_file.vsync;
    if (s_pinned & PORT_PIN_STRETCH)       out.stretch = s_file.stretch;
    if (s_pinned & PORT_PIN_DISPLAY)       out.display = s_file.display;
    if (s_pinned & PORT_PIN_FOV)           out.fov = s_file.fov;
    if (s_pinned & PORT_PIN_ULTRAWIDE)     out.ultrawide = s_file.ultrawide;
    if (s_pinned & PORT_PIN_VOICE)         memcpy(out.voice, s_file.voice, sizeof out.voice);
    if (s_pinned & PORT_PIN_TEXT)          memcpy(out.text, s_file.text, sizeof out.text);
    if (s_pinned & PORT_PIN_FPS_LIMIT)     out.fps_limit = s_file.fps_limit;
    if (s_pinned & PORT_PIN_RECORD_THREAD) out.record_thread = s_file.record_thread;
    if (s_pinned & PORT_PIN_ASYNC_EFFECTS) out.async_effects = s_file.async_effects;
    if (s_pinned & PORT_PIN_PARTICLES)     out.fullres_particles = s_file.fullres_particles;
    if (s_pinned & PORT_PIN_ANISO)         out.aniso = s_file.aniso;
    if (s_pinned & PORT_PIN_POST_AA)       out.post_aa = s_file.post_aa;
    if (s_pinned & PORT_PIN_UPSCALE)       out.upscale = s_file.upscale;
    if (s_pinned & PORT_PIN_DOWNSCALE)     out.downscale = s_file.downscale;
    if (s_pinned & PORT_PIN_SHARPEN)       out.sharpen = s_file.sharpen;
    if (s_pinned & PORT_PIN_KBM)           out.kbm = s_file.kbm;
    if (s_pinned & PORT_PIN_KBM_SENS)      out.kbm_sens = s_file.kbm_sens;
    if (s_pinned & PORT_PIN_KBM_INVERT_Y)  out.kbm_invert_y = s_file.kbm_invert_y;
    if (s_pinned & PORT_PIN_KBM_DEADZONE)  out.kbm_deadzone = s_file.kbm_deadzone;
    if (s_pinned & PORT_PIN_KBM_MAP)       memcpy(out.kbm_map, s_file.kbm_map, sizeof out.kbm_map);
    if (s_pinned & PORT_PIN_KBM_PROMPTS)   out.kbm_prompts = s_file.kbm_prompts;
    std::string dir = path;
    const size_t slash = dir.find_last_of("/\\");
    if (slash != std::string::npos) {
        dir.resize(slash);
#ifdef _WIN32
        if (!dir.empty()) _mkdir(dir.c_str());
#else
        if (!dir.empty()) mkdir(dir.c_str(), 0755);
#endif
    }
    /* Written beside and renamed into place: a crash mid-write leaves the
     * old file, not half of a new one. */
    const std::string tmp = std::string(path) + ".tmp";
    FILE* f = fopen(tmp.c_str(), "w");
    if (!f) return -1;
    fprintf(f,
            "; inFAMOUS 2 port settings. A variable set in the environment wins over\n"
            "; this file. The launcher and the in-game menu (F1) write it.\n"
            "\n[video]\n"
            "scale = %d          ; 1 = 720p, 2 = 1440p, 3 = 4K, 4 = 5K\n"
            "fullscreen = %d\n"
            "vsync = %d\n"
            "stretch = %d        ; 0 = black bars, 1 = stretch\n"
            "display = %d\n"
            "display_name = %s ; the monitor by its connector (DP-2, HDMI-A-1); empty = the largest\n"
            "aa = %s             ; off, fxaa, smaa\n"
            "upscale = %s        ; picture smaller than the window: bilinear, fsr1\n"
            "downscale = %s      ; picture larger than the window: bilinear, area\n"
            "sharpen = %s        ; auto (0.8 after fsr1), or 0 (off) to 1\n"
            "fov = %d            ; field of view, %% wider than the game's (0..30)\n"
            "ultrawide = %d      ; 1 = the picture in the monitor's shape, HUD and videos in the middle 16:9\n"
            "\n[language]\n"
            "voice = %s\n"
            "text = %s\n"
            "\n[performance]\n"
            "fps_limit = %d      ; 0 = none\n"
            "fps_counter = %d\n"
            "record_thread = %d\n"
            "async_effects = %d  ; 1 = new effects compiled in the background: one may be missing\n"
            "                    ;     for a few frames instead of the frame stalling\n"
            "\n[launcher]\n"
            "skip = %d\n"
            "\n[mods]\n"
            "fullres_particles = %d ; fire, sparks, smoke at the picture's resolution\n"
            "aniso = %d             ; 0 = the game's own, 2..16\n"
            "enabled = %s ; mod folders under mods/, in load order (later wins)\n"
            "coop_characters = %d ; co-op mod: P2/P1 skins and P2 as an ally ([coop] p2_skin, p1_skin, p2_char, p2_powers)\n"
            "\n[keyboard]\n"
            "enabled = %d     ; keyboard and mouse play the game (WASD, mouse = camera)\n"
            "sensitivity = %.2f ; mouse, 0.10..5.00\n"
            "invert_y = %d\n"
            "deadzone = %.2f    ; where the stick starts on the smallest motion, 0..0.60\n"
            "map = %s ; Key=BUTTON over the default layout, e.g. F=SQUARE Q=NONE\n"
            "prompts = %s ; button icons on screen: auto (the device in use), pad (PlayStation), kbm (the keys above)\n"
            "\n[coop]\n"
            "port = %d          ; UDP port to host on / join at (the video uses this + 1)\n"
            "peer = %s ; the friend's address last joined\n"
            "quality = %d       ; friend's video: 0 = light (540p30), 1 = balanced (720p60), 2 = high (1080p60)\n"
            "split = %d         ; host: split screen on this window too\n"
            "icon = %d          ; the Wi-Fi icon always (0: only during a session)\n"
            "overlay_in_video = %d ; host: the icon and panel also in the friend's picture\n"
            "code = %s ; host: the pairing code the friend types (the panel makes a new one)\n"
            "peer_code = %s ; the code of the host in peer\n"
            "volume = %d        ; friend: the host's sound, 0..100\n"
            "mute = %d\n"
            "mouse = %d         ; friend: the mouse turns the camera in the co-op window\n"
            "mouse_sensitivity = %.2f\n"
            "skins_all = %d    ; every skin of Cole can be worn (Skins tab), whatever the save has unlocked; RAM only, the save is not touched\n"
            "skin_previews = %d ; the Skins tab's pictures: a frame of Cole is kept in user/skin_previews/ when a skin is put on\n"
            "p2_skin = %s      ; P2's Cole skin: default, kessler, gold_amp, jbintro (empty: P1's)\n"
            "p1_skin = %s      ; P1's skin, through the game's own change (saved, reloads the world)\n"
            "p2_char = %s      ; who P2 plays: cole, zeke, kuo, nix (zeke_classic, kuo_fbi, kuo_prisoner, nix_militia, police, militia, john, ... docs/coop/ALLIES.md 11.3)\n"
            "p2_powers = %s    ; P2's powers: auto (Kuo = ice, Nix = fire, else P1's), cole (P1's), ice, fire; never saved\n",
            s->scale, s->fullscreen, s->vsync, s->stretch, s->display, s->display_name,
            k_aa_names[s->post_aa], k_up_names[s->upscale], k_down_names[s->downscale],
            sharpen_text(s->sharpen).c_str(), s->fov, s->ultrawide,
            s->voice, s->text, s->fps_limit, s->fps_counter, s->record_thread, s->async_effects,
            s->skip_launcher, s->fullres_particles, s->aniso, s->mods_on, s->mod_coop_chars,
            s->kbm, s->kbm_sens / 100.0, s->kbm_invert_y, s->kbm_deadzone / 100.0, s->kbm_map,
            k_prompt_names[s->kbm_prompts >= 0 && s->kbm_prompts <= 2 ? s->kbm_prompts : 0],
            s->coop_port, s->coop_peer, s->coop_quality, s->coop_split, s->coop_icon, s->coop_overlay_video,
            s->coop_code, s->coop_peer_code, s->coop_volume, s->coop_mute, s->coop_mouse, s->coop_mouse_sens / 100.0, s->coop_skins_all, s->coop_skin_previews, s->coop_p2_skin, s->coop_p1_skin, s->coop_p2_char, s->coop_p2_powers);
    /* The mods' keys (s_mod_extra): the [mods] switches again under their
     * own header, then each [mod.<name>]. */
    for (const auto& sec : s_mod_extra) {
        if (sec.second.empty()) continue;
        fprintf(f, "\n[%s]%s\n", sec.first.c_str(), sec.first == "mods" ? " ; switches of the built-in mods: name = 0|1" : "");
        for (const auto& kv : sec.second) fprintf(f, "%s = %s\n", kv.first.c_str(), kv.second.c_str());
    }
    const int ok = fclose(f) == 0;
#ifdef _WIN32
    /* The CRT's rename() refuses an existing target. */
    if (!ok || !MoveFileExA(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING)) { remove(tmp.c_str()); return -1; }
#else
    if (!ok || rename(tmp.c_str(), path)) { remove(tmp.c_str()); return -1; }
#endif
    return 0;
}

static std::string s_exported[64];
static int s_nexported;

static void put(const char* name, const char* value)
{
    if (getenv(name)) return;
#ifdef _WIN32
    _putenv_s(name, value);
#else
    setenv(name, value, 1);
#endif
    if (s_nexported < 64) s_exported[s_nexported++] = name;
}

void port_settings_put(const char* name, const char* value) { put(name, value); }

/* The backend's reading of a switch: set, not empty, not "0". */
static int env_on(const char* v) { return v[0] && v[0] != '0'; }

/* "auto", or a shape wider than 16:9 in any of the forms rsx_res_axis.h
 * takes (3440x1440, 21:9, 3440/1440, 2.389). */
static int aspect_wider(const char* v)
{
    if (!strcmp(v, "auto")) return 1;
    char* e;
    double a = strtod(v, &e);
    if (e != v && (*e == '/' || *e == 'x' || *e == 'X' || *e == ':')) {
        const double b = strtod(e + 1, nullptr);
        a = b > 0.0 ? a / b : 0.0;
    }
    return a > 16.0 / 9.0 * 1.01;
}

unsigned port_settings_from_env(port_settings* s)
{
    s_file = *s;
    unsigned pin = 0;
    const char* v;
    if ((v = getenv("PS3RECOMP_RES_SCALE"))) {
        const int n = atoi(v);
        if (n >= 1 && n <= 4) { s->scale = n; pin |= PORT_PIN_SCALE; }
    }
    if ((v = getenv("PS3RECOMP_POST_AA")))   { set_name(&s->post_aa, v, k_aa_names, 3); pin |= PORT_PIN_POST_AA; }
    if ((v = getenv("PS3RECOMP_UPSCALE")))   { set_name(&s->upscale, v, k_up_names, 2); pin |= PORT_PIN_UPSCALE; }
    if ((v = getenv("PS3RECOMP_DOWNSCALE"))) { set_name(&s->downscale, v, k_down_names, 2); pin |= PORT_PIN_DOWNSCALE; }
    if ((v = getenv("PS3RECOMP_SHARPEN")))   { set_sharpen(&s->sharpen, v); pin |= PORT_PIN_SHARPEN; }
    if ((v = getenv("PS3RECOMP_VK_FULLSCREEN"))) { s->fullscreen = env_on(v); pin |= PORT_PIN_FULLSCREEN; }
    if ((v = getenv("PS3RECOMP_VK_PRESENT")))    { s->vsync = !strcmp(v, "fifo"); pin |= PORT_PIN_VSYNC; }
    if ((v = getenv("PS3RECOMP_VK_STRETCH")))    { s->stretch = env_on(v); pin |= PORT_PIN_STRETCH; }
    if ((v = getenv("PS3RECOMP_VK_DISPLAY")))    { s->display = atoi(v) < 0 ? 0 : atoi(v); pin |= PORT_PIN_DISPLAY; }
    if ((v = getenv("PS3RECOMP_FOV_SCALE"))) {
        const long p = lround((strtod(v, nullptr) - 1.0) * 100.0);
        s->fov = p < 0 ? 0 : p > 30 ? 30 : (int)p;
        pin |= PORT_PIN_FOV;
    }
    if ((v = getenv("PS3RECOMP_RT_ASPECT"))) {
        s->ultrawide = aspect_wider(v);
        pin |= PORT_PIN_ULTRAWIDE;
    }
    if ((v = getenv("PS3_VOICE_LANG")) && voice_known(v)) {
        snprintf(s->voice, sizeof s->voice, "%s", v); pin |= PORT_PIN_VOICE;
    }
    if ((v = getenv("PS3_TEXT_LANG")) && lang_known(v)) {
        snprintf(s->text, sizeof s->text, "%s", v); pin |= PORT_PIN_TEXT;
    }
    if ((v = getenv("PS3RECOMP_FPS_LIMIT")))     { s->fps_limit = atoi(v) < 0 ? 0 : atoi(v); pin |= PORT_PIN_FPS_LIMIT; }
    if ((v = getenv("PS3RECOMP_BE_THREAD")))     { s->record_thread = env_on(v); pin |= PORT_PIN_RECORD_THREAD; }
    /* The backend's reading: a number above 0 is on. */
    if ((v = getenv("PS3RECOMP_VK_PIPE_SKIP")))  { s->async_effects = atoi(v) > 0; pin |= PORT_PIN_ASYNC_EFFECTS; }
    if ((v = getenv("PS3RECOMP_FULLRES_PARTICLES"))) { s->fullres_particles = env_on(v); pin |= PORT_PIN_PARTICLES; }
    if ((v = getenv("PS3RECOMP_ANISO")))         { s->aniso = atoi(v) < 0 ? 0 : atoi(v) > 16 ? 16 : atoi(v); pin |= PORT_PIN_ANISO; }
    /* cellPad's reading of PS3RECOMP_KBM: anything but a leading '0' is on. */
    if ((v = getenv("PS3RECOMP_KBM")))           { s->kbm = v[0] != '0'; pin |= PORT_PIN_KBM; }
    if ((v = getenv("PS3RECOMP_KBM_SENS")))      { set_hundredths(&s->kbm_sens, v, 10, 500); pin |= PORT_PIN_KBM_SENS; }
    if ((v = getenv("PS3RECOMP_KBM_INVERT_Y")))  { s->kbm_invert_y = env_on(v); pin |= PORT_PIN_KBM_INVERT_Y; }
    if ((v = getenv("PS3RECOMP_KBM_DEADZONE")))  { set_hundredths(&s->kbm_deadzone, v, 0, 60); pin |= PORT_PIN_KBM_DEADZONE; }
    if ((v = getenv("PS3RECOMP_KBM_MAP")))       { snprintf(s->kbm_map, sizeof s->kbm_map, "%s", v); pin |= PORT_PIN_KBM_MAP; }
    if ((v = getenv("PS3RECOMP_KBM_PROMPTS")))   { s->kbm_prompts = prompts_from_text(v); pin |= PORT_PIN_KBM_PROMPTS; }
    s_pinned = pin;
    return pin;
}

unsigned port_settings_pinned(void) { return s_pinned; }

extern char** environ;

char** port_settings_restart_env(const char* extra)
{
    size_t n = 0;
    while (environ[n]) n++;
    char** env = (char**)calloc(n + 3, sizeof *env);
    if (!env) return nullptr;
    size_t k = 0;
    for (size_t i = 0; i < n; i++) {
        const char* e = environ[i];
        const char* eq = strchr(e, '=');
        const size_t len = eq ? (size_t)(eq - e) : strlen(e);
        bool drop = len == 17 && !strncmp(e, "PS3_SKIP_LAUNCHER", 17);
        for (int j = 0; j < s_nexported && !drop; j++)
            drop = s_exported[j].size() == len && !strncmp(e, s_exported[j].c_str(), len);
        if (!drop) env[k++] = (char*)e;
    }
    env[k++] = (char*)"PS3_SKIP_LAUNCHER=1";
    if (extra) env[k++] = (char*)extra;
    env[k] = nullptr;
    return env;
}

void port_settings_export(const port_settings* s)
{
    char b[32];
    snprintf(b, sizeof b, "%d", s->scale);         put("PS3RECOMP_RES_SCALE", b);
    put("PS3RECOMP_VK_FULLSCREEN", s->fullscreen ? "1" : "0");
    put("PS3RECOMP_VK_PRESENT", s->vsync ? "fifo" : "mailbox");
    put("PS3RECOMP_VK_STRETCH", s->stretch ? "1" : "0");
    put("PS3RECOMP_POST_AA", k_aa_names[s->post_aa]);
    put("PS3RECOMP_UPSCALE", k_up_names[s->upscale]);
    put("PS3RECOMP_DOWNSCALE", k_down_names[s->downscale]);
    put("PS3RECOMP_SHARPEN", sharpen_text(s->sharpen).c_str());
    /* By connector: SDL's numbers move with the focus under XWayland on niri,
     * so a saved number names a different monitor from one start to the next
     * (libs/video/rsx_display_pick.h). Without a name, the largest monitor. */
    if (s->display_name[0]) put("PS3RECOMP_VK_DISPLAY_NAME", s->display_name);
    /* Unset at 0: the SetFov wrap (ppu_native.cpp) then stays off. */
    if (s->fov) { snprintf(b, sizeof b, "%.2f", 1.0 + s->fov / 100.0); put("PS3RECOMP_FOV_SCALE", b); }
    /* The wide targets and the game's own aspect go together, or the picture
     * is stretched (the backend's targets) or squeezed (the camera alone).
     * "auto" becomes the monitor's shape in main (port_resolve_aspect_auto),
     * before any thread reads it. Unset when off: 16:9, as before. */
    if (s->ultrawide) { put("PS3RECOMP_RT_ASPECT", "auto"); put("PS3RECOMP_ASPECT", "auto"); }
    put("PS3_VOICE_LANG", s->voice);
    put("PS3_TEXT_LANG", s->text);
    /* The console language the game picks its pair by: the text's where the
     * North American list has it (english, french, latino, brazilian, through
     * cellSysutil's numbers -- docs/NOTES.md, "Language"), so the game's own
     * logic matches the text; Portuguese otherwise. The packs themselves come
     * from the redirect above whatever the game picks. */
    const char* t = s->text;
    put("PS3_SYS_LANG", !strcmp(t, "english") || !strcmp(t, "british") ? "en"
                      : !strcmp(t, "french") ? "fr"
                      : !strcmp(t, "latino") || !strcmp(t, "spanish") ? "es" : "pt");
    snprintf(b, sizeof b, "%d", s->fps_limit);     put("PS3RECOMP_FPS_LIMIT", b);
    put("PS3RECOMP_BE_THREAD", s->record_thread ? "1" : "0");
    put("PS3RECOMP_VK_PIPE_SKIP", s->async_effects ? "1" : "0");
    /* The GPU reads the guest's vertex bytes itself: the CPU fetch it
     * replaces was what made turning the camera drop to ~40 fps in the city,
     * where most geometry is rebuilt by the SPUs every frame. */
    put("PS3RECOMP_ENG_VPULL", "1");
    /* aniso and fullres_particles are the remaster mod's now
     * (mods/remaster/remaster_mod.cpp): without it, the PS3's own picture. */
    if (s->skip_launcher) put("PS3_SKIP_LAUNCHER", "1");
    put("PS3RECOMP_KBM", s->kbm ? "1" : "0");
    snprintf(b, sizeof b, "%.2f", s->kbm_sens / 100.0);     put("PS3RECOMP_KBM_SENS", b);
    put("PS3RECOMP_KBM_INVERT_Y", s->kbm_invert_y ? "1" : "0");
    snprintf(b, sizeof b, "%.2f", s->kbm_deadzone / 100.0); put("PS3RECOMP_KBM_DEADZONE", b);
    if (s->kbm_map[0]) put("PS3RECOMP_KBM_MAP", s->kbm_map);
    put("PS3RECOMP_KBM_PROMPTS", k_prompt_names[s->kbm_prompts >= 0 && s->kbm_prompts <= 2 ? s->kbm_prompts : 0]);
    /* The Skins tab (co-op build): every skin, and its pictures. The pictures are frames the video backend keeps while
     * a gate file exists (PS3RECOMP_VK_POST_SHOT_GATE): nothing is written without it, and a shot someone else asked
     * for (the variable already set) is left alone: the tab then has no picture-taking. */
#ifdef INFAMOUS_COOP
    put("PS3RECOMP_COOP_SKINS_ALL", s->coop_skins_all ? "1" : "0");
    if (s->coop_skin_previews && !getenv("PS3RECOMP_VK_POST_SHOT")) {
        const char* ud = getenv("PS3_USER_DIR");
        const std::string dir = std::string(ud && *ud ? ud : "user") + "/skin_previews/.shots";
        const std::string up = std::string(ud && *ud ? ud : "user") + "/skin_previews";
#ifdef _WIN32
        _mkdir(std::string(ud && *ud ? ud : "user").c_str()); _mkdir(up.c_str()); _mkdir(dir.c_str());
#else
        mkdir(std::string(ud && *ud ? ud : "user").c_str(), 0755); mkdir(up.c_str(), 0755); mkdir(dir.c_str(), 0755);
#endif
        put("PS3RECOMP_VK_POST_SHOT", dir.c_str());
        put("PS3RECOMP_VK_POST_SHOT_EVERY", "1");
        put("PS3RECOMP_VK_POST_SHOT_GATE", (dir + "/gate").c_str());
    }
#endif
    if (s->mod_coop_chars) {   /* docs/MODS.md: off = the game's own Cole for both players */
        if (s->coop_p2_char[0] && strcmp(s->coop_p2_char, "cole")) put("PS3RECOMP_COOP_P2_CHAR", s->coop_p2_char);
        if (s->coop_p2_skin[0]) put("PS3RECOMP_COOP_P2_SKIN", s->coop_p2_skin);
        if (s->coop_p1_skin[0]) put("PS3RECOMP_COOP_P1_SKIN", s->coop_p1_skin);
        if (s->coop_p2_powers[0] && strcmp(s->coop_p2_powers, "auto")) put("PS3RECOMP_COOP_P2_POWERS", s->coop_p2_powers);
    }
    /* The enabled mods that are there, as the paths the filesystem overlays
     * (runtime/ppu/ppu_fs.cpp, mod_overlay). */
    std::string mods;
    const std::string list = s->mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        const std::string d = trim(list.substr(p, q - p));
        p = q + 1;
        if (d.empty() || d.find('/') != std::string::npos || d.find('\\') != std::string::npos || d[0] == '.') continue;
        const std::string full = std::string(port_mods_dir()) + "/" + d;
        struct stat st;
        /* A mod with a mod.json is the Mod Manager's format: its files and options go through
         * PS3_MODFMT_ROOTS (modfmt.cpp), not this whole-file overlay. */
        if (stat((full + "/mod.json").c_str(), &st) == 0) continue;
        if (stat((full + "/files").c_str(), &st) != 0) continue;
        if (!mods.empty()) mods += "|";
        mods += full;
    }
    if (!mods.empty()) {
        static std::string keep;
        keep = mods;
        put("PS3_MODS", keep.c_str());
    }
#ifdef INFAMOUS_MOD_REMASTER
    remaster_mod_export(s);
#endif
#ifdef INFAMOUS_MOD_UPSCALE
    upscale_mod_export(s);
#endif
#ifdef INFAMOUS_MOD_SKIPCUT
    skipcut_mod_export(s);
#endif
}

const char* port_mods_dir(void)
{
    static std::string p;
    if (p.empty()) {
        const char* d = getenv("PS3_MODS_DIR");
        p = d && *d ? d : "mods";
    }
    return p.c_str();
}

int port_mods_scan(port_mod* out, int cap)
{
    int n = 0;
    DIR* d = opendir(port_mods_dir());
    if (!d) return 0;
    while (struct dirent* e = readdir(d)) {
        if (e->d_name[0] == '.' || n >= cap) continue;
        const std::string base = std::string(port_mods_dir()) + "/" + e->d_name;
        struct stat st;
        if (stat(base.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;
        port_mod* m = &out[n++];
        memset(m, 0, sizeof *m);
        snprintf(m->dir, sizeof m->dir, "%s", e->d_name);
        snprintf(m->name, sizeof m->name, "%s", e->d_name);
        if (FILE* f = fopen((base + "/mod.ini").c_str(), "r")) {
            char line[512];
            while (fgets(line, sizeof line, f)) {
                std::string l = line;
                const size_t eq = l.find('=');
                if (eq == std::string::npos) continue;
                const std::string k = trim(l.substr(0, eq)), v = trim(l.substr(eq + 1));
                if (k == "name" && !v.empty()) snprintf(m->name, sizeof m->name, "%s", v.c_str());
                else if (k == "author") snprintf(m->author, sizeof m->author, "%s", v.c_str());
                else if (k == "version") snprintf(m->version, sizeof m->version, "%s", v.c_str());
                else if (k == "description") snprintf(m->description, sizeof m->description, "%s", v.c_str());
            }
            fclose(f);
        }
    }
    closedir(d);
    std::sort(out, out + n, [](const port_mod& a, const port_mod& b) { return strcmp(a.dir, b.dir) < 0; });
    return n;
}

int port_mod_enabled(const port_settings* s, const char* dir)
{
    /* entries are comma-separated and trimmed; a space inside a name ("Red Jacket") is part of it */
    const std::string list = s->mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        if (trim(list.substr(p, q - p)) == dir) return 1;
        p = q + 1;
    }
    return 0;
}

void port_mod_set(port_settings* s, const char* dir, int on)
{
    std::string out;
    const std::string list = s->mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        const std::string d = trim(list.substr(p, q - p));
        p = q + 1;
        if (d.empty() || d == dir) continue;
        if (!out.empty()) out += ",";
        out += d;
    }
    if (on) { if (!out.empty()) out += ","; out += dir; }
    snprintf(s->mods_on, sizeof s->mods_on, "%s", out.c_str());
}

const char* port_settings_path(void)
{
    static std::string p;
    if (p.empty()) {
        const char* d = getenv("PS3_USER_DIR");
        p = std::string(d && *d ? d : "user") + "/settings.ini";
    }
    return p.c_str();
}

port_settings* port_settings_get(void)
{
    static port_settings s;
    static int loaded;
    if (!loaded) { loaded = 1; port_settings_defaults(&s); }
    return &s;
}
