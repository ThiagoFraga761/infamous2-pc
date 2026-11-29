/* Cover pictures for the Mods tab's cards (ui.cpp, modfmt_ui.cpp).
 *
 * A card asks for its cover by a key and, when it has one, a PNG path: a
 * built-in mod's `user/covers/<id>.png` (the player's own print), a community
 * mod's cover.png / preview.png / thumbnail.png / icon.png. The first time the
 * Mods tab is drawn, every PNG asked for (and every community mod's, drawn yet
 * or not) is decoded on a thread of its own, fitted to 16:9 (cropped, box
 * filtered) into one atlas and handed to the UI as one picture
 * (rsx_ui_set_image_slot: one picture per slot per run). A card without a PNG,
 * or asked for after the atlas was made, gets a cover drawn here instead: a
 * gradient in the mod's own colours, a lightning bolt and its initials.
 *
 * Header-only (C++17 inline state) so both screens share it without a build
 * change; the PNG decoder comes from ui.cpp, the one source built with libpng. */
#ifndef PORT_UI_COVERS_H
#define PORT_UI_COVERS_H

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>
#include <sys/stat.h>
#include <vector>

#include "settings.h"
#include "ui_kit.h"

extern "C" {
void  rsx_ui_set_image_slot(int slot, const void* rgba, int w, int h);
void* rsx_ui_image_slot(int slot, int* w, int* h);
}

namespace covers {

const int k_slot = 2;                      /* the UI's picture slot the atlas takes */
const int k_cw = 384, k_ch = 216;          /* one cover in the atlas */
const int k_cols = 4, k_max = 16;          /* 1536 x 864 at most */

/* Decodes a PNG to RGBA8 (ui.cpp sets it when built with libpng). */
using decode_fn = bool (*)(const char* path, std::vector<unsigned char>& rgba, int& w, int& h);
inline decode_fn& decoder() { static decode_fn f = nullptr; return f; }

struct Req { std::string key, path; };
inline std::vector<Req>& wanted() { static std::vector<Req> v; return v; }
inline std::vector<std::string>& cells() { static std::vector<std::string> v; return v; }   /* key per atlas cell */
inline int& state() { static int s = 0; return s; }   /* 0 collecting, 1 atlas handed over (or nothing to hand) */

inline bool file_exists(const std::string& p)
{
    struct stat st;
    return !p.empty() && stat(p.c_str(), &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG;
}

/* The first picture a mod folder carries, or "". */
inline std::string find_in(const std::string& dir)
{
    for (const char* n : { "cover.png", "preview.png", "thumbnail.png", "icon.png", "Cover.png", "Preview.png" }) {
        const std::string p = dir + "/" + n;
        if (file_exists(p)) return p;
    }
    return std::string();
}

/* A built-in mod's cover: user/covers/<id>.png. */
inline std::string user_cover(const char* id)
{
    const char* u = getenv("PS3_USER_DIR");
    const std::string p = std::string(u && *u ? u : "user") + "/covers/" + id + ".png";
    return file_exists(p) ? p : std::string();
}

/* Fit src (any size) into a k_cw x k_ch cell: crop to 16:9 around the centre, then box filter. */
inline void blit_cell(const std::vector<unsigned char>& src, int sw, int sh, std::vector<unsigned char>& atlas, int aw, int cell)
{
    const float want = (float)k_cw / k_ch;
    float cx0 = 0, cy0 = 0, cwid = (float)sw, chei = (float)sh;
    if ((float)sw / sh > want) { cwid = sh * want; cx0 = (sw - cwid) * 0.5f; }
    else { chei = sw / want; cy0 = (sh - chei) * 0.5f; }
    const int ox = (cell % k_cols) * k_cw, oy = (cell / k_cols) * k_ch;
    const float fx = cwid / k_cw, fy = chei / k_ch;
    for (int y = 0; y < k_ch; y++) {
        const int y0 = (int)(cy0 + y * fy), y1 = std::max(y0 + 1, std::min(sh, (int)(cy0 + (y + 1) * fy)));
        for (int x = 0; x < k_cw; x++) {
            const int x0 = (int)(cx0 + x * fx), x1 = std::max(x0 + 1, std::min(sw, (int)(cx0 + (x + 1) * fx)));
            unsigned acc[4] = { 0, 0, 0, 0 }, n = 0;
            for (int yy = y0; yy < y1 && yy < sh; yy++)
                for (int xx = x0; xx < x1 && xx < sw; xx++) {
                    const unsigned char* p = &src[((size_t)yy * sw + xx) * 4];
                    acc[0] += p[0]; acc[1] += p[1]; acc[2] += p[2]; acc[3] += p[3]; n++;
                }
            unsigned char* d = &atlas[((size_t)(oy + y) * aw + ox + x) * 4];
            for (int c = 0; c < 4; c++) d[c] = (unsigned char)(n ? acc[c] / n : 0);
            d[3] = 255;   /* covers are opaque: a transparent icon sits on black */
        }
    }
}

/* The cells' keys are published once the atlas is handed over; read by the draw callback. */
inline std::atomic<bool>& published() { static std::atomic<bool> b{false}; return b; }

/* Decode, fit and hand over, on a thread of its own: the UI's draw callback runs under the UI's lock,
 * which rsx_ui_set_image_slot takes too, and a few PNGs are not work for the frame. */
inline void build_atlas(std::vector<Req> reqs, decode_fn dec, std::string mods_dir)
{
    /* Every community mod with a picture, drawn yet or not (the other tab may come later). */
    try {
        std::error_code ec;
        for (const auto& de : std::filesystem::directory_iterator(mods_dir, ec)) {
            if (!de.is_directory(ec)) continue;
            const std::string key = "comm:" + de.path().filename().string();
            bool have = false;
            for (const Req& q : reqs) if (q.key == key) { have = true; break; }
            if (!have) reqs.push_back({ key, find_in(de.path().string()) });
        }
    } catch (...) {}
    std::vector<std::pair<std::string, std::vector<unsigned char>>> got;
    std::vector<std::pair<int, int>> dims;
    for (const Req& r : reqs) {
        if ((int)got.size() >= k_max) break;
        std::vector<unsigned char> px; int w = 0, h = 0;
        if (r.path.empty() || !dec(r.path.c_str(), px, w, h) || w < 8 || h < 8) continue;
        got.push_back({ r.key, std::move(px) }); dims.push_back({ w, h });
    }
    fprintf(stderr, "[ui] mod covers: %d picture(s) of %d asked for\n", (int)got.size(), (int)reqs.size());
    if (got.empty()) return;
    const int n = (int)got.size(), cols = std::min(n, k_cols), rows = (n + k_cols - 1) / k_cols;
    const int aw = cols * k_cw, ah = rows * k_ch;
    std::vector<unsigned char> atlas((size_t)aw * ah * 4, 0);
    for (int i = 0; i < n; i++) {
        blit_cell(got[i].second, dims[i].first, dims[i].second, atlas, aw, i);
        cells().push_back(got[i].first);
    }
    rsx_ui_set_image_slot(k_slot, atlas.data(), aw, ah);
    published() = true;
}

/* After the first frame that drew the Mods tab: start the atlas, once. */
inline void build_once()
{
    if (state() != 0 || wanted().empty()) return;
    state() = 1;
    if (decode_fn dec = decoder()) std::thread(build_atlas, wanted(), dec, std::string(port_mods_dir())).detach();
}

/* A colour from a name, the same every run. */
inline ImU32 hue_of(const char* key, float s, float v, float shift = 0.0f)
{
    unsigned h = 2166136261u;
    for (const char* p = key; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    float r, g, b;
    ImGui::ColorConvertHSVtoRGB(std::fmod(((h ^ (h >> 13)) * 0x9E3779B1u >> 20) % 360 / 360.0f + shift + 1.0f, 1.0f), s, v, r, g, b);
    return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, 1.0f));
}

/* The drawn cover: a two-tone gradient, a soft glow, a lightning bolt and the initials. */
inline void draw_art(ImDrawList* d, ImVec2 a, ImVec2 b, const char* key, const char* title, ImU32 tint, bool lit)
{
    const float w = b.x - a.x, h = b.y - a.y;
    const ImU32 c0 = tint ? tint : hue_of(key, 0.75f, 0.55f);
    const ImU32 c1 = uik::mix(c0, IM_COL32(8, 10, 20, 255), 0.75f);
    d->AddRectFilledMultiColor(a, b, c0, uik::mix(c0, c1, 0.5f), c1, uik::mix(c0, c1, 0.6f));
    /* a glow behind the bolt */
    const ImVec2 g(a.x + w * 0.70f, a.y + h * 0.40f);
    for (int i = 6; i >= 1; i--)
        d->AddCircleFilled(g, h * 0.12f * i, uik::alpha(IM_COL32(150, 225, 255, 255), lit ? 0.05f : 0.03f), 32);
    /* the bolt */
    const ImVec2 bolt[] = {
        { a.x + w * 0.76f, a.y + h * 0.06f }, { a.x + w * 0.62f, a.y + h * 0.46f }, { a.x + w * 0.72f, a.y + h * 0.46f },
        { a.x + w * 0.58f, a.y + h * 0.94f }, { a.x + w * 0.86f, a.y + h * 0.36f }, { a.x + w * 0.75f, a.y + h * 0.36f },
        { a.x + w * 0.88f, a.y + h * 0.06f } };
    d->AddConcavePolyFilled(bolt, 7, uik::alpha(IM_COL32(235, 248, 255, 255), lit ? 0.92f : 0.55f));
    d->AddPolyline(bolt, 7, uik::alpha(IM_COL32(150, 225, 255, 255), lit ? 0.9f : 0.5f), ImDrawFlags_Closed, h * 0.02f);
    /* diagonal streaks */
    for (int i = 0; i < 4; i++) {
        const float x = a.x + w * (0.05f + 0.13f * i);
        d->AddLine(ImVec2(x, b.y), ImVec2(x + h * 0.55f, a.y), uik::alpha(IM_COL32(255, 255, 255, 255), 0.05f), h * 0.04f);
    }
    /* initials, in the big face */
    char ini[4] = { 0 };
    int k = 0;
    for (const char* p = title; *p && k < 2; p++)
        if ((p == title || p[-1] == ' ' || p[-1] == ':') && ((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9')))
            ini[k++] = (char)((*p >= 'a' && *p <= 'z') ? *p - 32 : *p);
    ImFont* f = uik::title_font() ? uik::title_font() : ImGui::GetFont();
    const float fsz = h * 0.42f;
    d->AddText(f, fsz, ImVec2(a.x + w * 0.07f + 2, a.y + h * 0.50f + 2), IM_COL32(0, 0, 0, 110), ini);
    d->AddText(f, fsz, ImVec2(a.x + w * 0.07f, a.y + h * 0.50f), IM_COL32(250, 252, 255, 240), ini);
}

/* Draws the cover at the cursor, w wide (16:9), and moves the cursor past it.
 * `png` "" = no picture of its own. */
inline void draw(const char* key, const std::string& png, const char* title, bool lit, float w, ImU32 tint = 0)
{
    if (state() == 0) {
        bool have = false;
        for (const Req& q : wanted()) if (q.key == key) { have = true; break; }
        if (!have) wanted().push_back({ key, png });
    }
    const float h = w * k_ch / k_cw, r = h * 0.09f;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* d = ImGui::GetWindowDrawList();
    int idx = -1;
    if (published())
        for (int i = 0; i < (int)cells().size(); i++) if (cells()[i] == key) { idx = i; break; }
    int aw = 0, ah = 0;
    void* tex = idx >= 0 ? rsx_ui_image_slot(k_slot, &aw, &ah) : nullptr;
    if (tex && aw > 0 && ah > 0) {
        const float u0 = (float)((idx % k_cols) * k_cw) / aw, v0 = (float)((idx / k_cols) * k_ch) / ah;
        const ImVec2 uv0(u0, v0), uv1(u0 + (float)k_cw / aw, v0 + (float)k_ch / ah);
        d->AddImageRounded((ImTextureID)tex, a, b, uv0, uv1, lit ? IM_COL32_WHITE : IM_COL32(170, 175, 185, 255), r);
        /* a dark fade at the bottom, so the picture sits in the card */
        d->AddRectFilledMultiColor(ImVec2(a.x, b.y - h * 0.35f), b, IM_COL32(0, 0, 0, 0), IM_COL32(0, 0, 0, 0),
                                   IM_COL32(0, 0, 0, 120), IM_COL32(0, 0, 0, 120));
    } else {
        d->PushClipRect(a, b, true);
        draw_art(d, a, b, key, title, tint, lit);
        d->PopClipRect();
    }
    d->AddRect(a, b, lit ? uik::alpha(uik::k_accent, 0.75f) : IM_COL32(255, 255, 255, 40), r, 0, lit ? 2.0f : 1.0f);
    ImGui::Dummy(ImVec2(w, h));
}

}  // namespace covers

#endif
