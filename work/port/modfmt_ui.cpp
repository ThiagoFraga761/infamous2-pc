/* The Mods tab's community-mods block: the mods folder's mods (the Mod
 * Manager's format and plain files/ mods), their options, load order,
 * enable/disable, uninstall, and "Add a mod from a zip". See modfmt.h and
 * docs/MODS.md. The list of zips in Downloads and the install-from-a-zip page
 * follow the layout of SamiEnazi/infamous2-port's F2 > Mods page (MIT,
 * Copyright (c) 2026 Sami Enazi), in this port's own ImGui. */
#include "modfmt_ui.h"
#include "modfmt.h"
#include "settings.h"

#include <imgui.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

struct Entry {
    port_mod pm;
    modfmt::Info info;
    modfmt::Counts counts;
    bool enabled = false;
};
struct ZipRow { std::string path, file, label; bool ok = false, exists = false; };

std::vector<Entry> g_list;
bool g_dirty = true;
std::vector<ZipRow> g_zips;
int g_zips_hidden = -1;
char g_path[768] = "";
std::string g_uninstall_armed;

/* The install runs on a worker: a zip can be a few hundred MB. */
std::mutex g_mx;
std::atomic<bool> g_busy{false};
std::string g_result, g_pending;
bool g_result_ok = false;
std::atomic<int> g_installed{0};   /* bumped when an install finished: the list is rescanned */

void hint(const char* t, bool warn = false)
{
    ImGui::PushStyleColor(ImGuiCol_Text, warn ? ImVec4(1.0f, 0.78f, 0.35f, 1.0f) : ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);
    ImGui::TextWrapped("%s", t);
    ImGui::PopStyleColor();
}

void rescan(const port_settings& s)
{
    static port_mod mods[128];
    const int n = port_mods_scan(mods, 128);
    std::vector<Entry> out;
    for (int i = 0; i < n; i++) {
        Entry e;
        e.pm = mods[i];
        modfmt::read_info(port_mods_dir(), mods[i].dir, e.info);
        if (e.info.manager) {
            e.pm.version[0] = 0;
            snprintf(e.pm.name, sizeof e.pm.name, "%s", e.info.name.c_str());
            snprintf(e.pm.author, sizeof e.pm.author, "%s", e.info.author.c_str());
            snprintf(e.pm.version, sizeof e.pm.version, "%s", e.info.version.c_str());
            snprintf(e.pm.description, sizeof e.pm.description, "%s", e.info.description.c_str());
            std::set<std::string> all;
            for (const auto& g : e.info.groups) for (const auto& o : g.opts) all.insert(o.id);
            for (const std::string& r : modfmt::roots(port_mods_dir(), e.info, all)) {
                const modfmt::Counts c = modfmt::count(r);
                e.counts.whole += c.whole; e.counts.tex += c.tex; e.counts.xpps += c.xpps;
            }
            if (e.info.err.empty() && !e.counts.whole && !e.counts.tex && !e.counts.xpps)
                e.info.err = "não tem arquivos .xpps, patches de textura nem patches xpps";
        }
        e.enabled = port_mod_enabled(&s, mods[i].dir) != 0;
        out.push_back(std::move(e));
    }
    /* enabled mods first, in load order (mods_on), then the rest by folder */
    std::vector<std::string> order;
    const std::string list = s.mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        std::string d = list.substr(p, q - p);
        while (!d.empty() && d.front() == ' ') d.erase(0, 1);
        while (!d.empty() && d.back() == ' ') d.pop_back();
        if (!d.empty()) order.push_back(d);
        p = q + 1;
    }
    auto rank = [&](const Entry& e) {
        for (size_t i = 0; i < order.size(); i++) if (order[i] == e.pm.dir) return (int)i;
        return 1 << 20;
    };
    std::stable_sort(out.begin(), out.end(), [&](const Entry& a, const Entry& b) { return rank(a) < rank(b); });
    g_list.swap(out);
    g_dirty = false;
    /* one line per scan, for the logs of tests that open the tab by themselves (PS3_UI_MENU) */
    std::string names;
    for (const Entry& e : g_list)
        names += (names.empty() ? "" : ", ") + std::string(e.pm.dir) + (e.enabled ? " (on" : " (off") +
                 (e.info.err.empty() ? ")" : ": " + e.info.err + ")");
    fprintf(stderr, "[mods] tab: %d mod(s) in %s: %s\n", (int)g_list.size(), port_mods_dir(), names.c_str());
}

void scan_zips()
{
    g_zips.clear();
    g_zips_hidden = 0;
    std::vector<std::string> dirs;
    if (const char* h = getenv("HOME")) dirs.push_back(std::string(h) + "/Downloads");
    if (const char* d = getenv("PS3_MODS_ZIP_DIRS"))   /* more folders, ':'-separated (tests) */
        for (const char* p = d; *p;) {
            const char* q = strchr(p, ':');
            const size_t n = q ? (size_t)(q - p) : strlen(p);
            if (n) dirs.emplace_back(p, n);
            p = q ? q + 1 : p + n;
        }
    dirs.push_back(port_mods_dir());
    if (g_path[0]) { std::error_code ec; if (fs::is_directory(g_path, ec)) dirs.push_back(g_path); }
    struct Row { ZipRow r; fs::file_time_type t; };
    std::vector<Row> rows;
    for (const std::string& d : dirs) {
        std::error_code ec;
        for (fs::directory_iterator it(d, ec), end; !ec && it != end; it.increment(ec)) {
            if (!it->is_regular_file(ec) || it->is_symlink(ec)) continue;
            std::string n = it->path().filename().string(), l = n;
            for (char& c : l) c = (char)tolower((unsigned char)c);
            if (l.size() < 5 || l.compare(l.size() - 4, 4, ".zip")) continue;
            const modfmt::ZipResult z = modfmt::zip_check(it->path().string());
            if (!z.ok && z.err.find("no mod.json") != std::string::npos) { g_zips_hidden++; continue; }   /* not a mod at all */
            Row r;
            r.r.path = it->path().string(); r.r.file = n; r.r.ok = z.ok;
            if (z.ok) {
                std::error_code e2;
                r.r.exists = fs::exists(fs::path(port_mods_dir()) / z.folder, e2);
                r.r.label = z.name + "  ->  mods/" + z.folder + "  (" + std::to_string(z.files) + " arquivos" +
                            (z.left_out ? ", " + std::to_string(z.left_out) + " deixados de fora" : std::string()) + ")";
            } else r.r.label = z.err;
            r.t = it->last_write_time(ec);
            rows.push_back(std::move(r));
        }
    }
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.t > b.t; });
    for (size_t i = 0; i < rows.size() && i < 30; i++) g_zips.push_back(rows[i].r);
}

void start_install(const std::string& zip, bool replace)
{
    if (g_busy.exchange(true)) return;
    std::thread([zip, replace] {
        const modfmt::ZipResult r = modfmt::zip_install(zip, port_mods_dir(), replace);
        {
            std::lock_guard<std::mutex> lk(g_mx);
            g_result_ok = r.ok;
            g_result = r.ok ? "Instalado: " + r.name + " em mods/" + r.folder + " (" + std::to_string(r.files) + " arquivos). Ligado; vale na próxima vez que o jogo abrir."
                            : "Não instalou: " + r.err;
            if (r.ok) g_pending = r.folder;   /* new mods are on, as in the Manager: the UI thread turns it on */
        }
        g_installed++;
        g_busy = false;
    }).detach();
}

void move_in_order(port_settings& s, const char* dir, int delta)
{
    std::vector<std::string> v;
    const std::string list = s.mods_on;
    for (size_t p = 0; p < list.size();) {
        size_t q = list.find(',', p);
        if (q == std::string::npos) q = list.size();
        std::string d = list.substr(p, q - p);
        while (!d.empty() && d.front() == ' ') d.erase(0, 1);
        while (!d.empty() && d.back() == ' ') d.pop_back();
        if (!d.empty()) v.push_back(d);
        p = q + 1;
    }
    auto it = std::find(v.begin(), v.end(), dir);
    if (it == v.end()) return;
    const long i = it - v.begin(), j = i + delta;
    if (j < 0 || j >= (long)v.size()) return;
    std::swap(v[(size_t)i], v[(size_t)j]);
    std::string out;
    for (const std::string& d : v) out += (out.empty() ? "" : ",") + d;
    snprintf(s.mods_on, sizeof s.mods_on, "%s", out.c_str());
}

}  // namespace

void community_mods_ui(port_settings& s, void (*save)())
{
    if (g_installed.exchange(0)) {
        std::string f;
        { std::lock_guard<std::mutex> lk(g_mx); f.swap(g_pending); }
        if (!f.empty() && !port_mod_enabled(&s, f.c_str())) port_mod_set(&s, f.c_str(), 1);
        g_dirty = true; save();
    }
    if (g_dirty) rescan(s);

    ImGui::TextUnformatted("Mods da comunidade");
    hint("Formato do inFAMOUS Mod Manager (tiffsomniac): arquivos .xpps inteiros, patches de textura e patches xpps, "
         "com opções. Também vale uma pasta com files/ espelhando o USRDIR do jogo. Tudo vale na próxima vez que o jogo abrir.");

    /* ---- Add a mod from a zip ---- */
    if (ImGui::TreeNodeEx("Adicionar um mod de um zip", ImGuiTreeNodeFlags_DefaultOpen)) {
        ImGui::SetNextItemWidth(-ImGui::GetFontSize() * 9.0f);
        ImGui::InputTextWithHint("##zippath", "caminho do .zip (ex.: ~/Downloads/mod.zip)", g_path, sizeof g_path);
        ImGui::SameLine();
        ImGui::BeginDisabled(g_busy.load() || !g_path[0]);
        if (ImGui::Button("Instalar##path")) {
            std::string p = g_path;
            if (p.compare(0, 2, "~/") == 0 && getenv("HOME")) p = std::string(getenv("HOME")) + p.substr(1);
            start_install(p, false);
        }
        ImGui::SameLine();
        if (ImGui::Button("Substituir##path")) {
            std::string p = g_path;
            if (p.compare(0, 2, "~/") == 0 && getenv("HOME")) p = std::string(getenv("HOME")) + p.substr(1);
            start_install(p, true);
        }
        ImGui::EndDisabled();
        if (ImGui::Button("Procurar zips em Downloads e na pasta mods/") || g_zips_hidden < 0) scan_zips();
        if (g_zips_hidden > 0) { ImGui::SameLine(); ImGui::TextDisabled("%d zip(s) sem mod.json ignorado(s)", g_zips_hidden); }
        for (size_t i = 0; i < g_zips.size(); i++) {
            const ZipRow& z = g_zips[i];
            ImGui::PushID((int)i);
            ImGui::BeginDisabled(!z.ok || g_busy.load());
            if (ImGui::SmallButton(z.exists ? "Substituir" : "Instalar")) start_install(z.path, z.exists);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextUnformatted(z.file.c_str());
            ImGui::TextDisabled("   %s", z.label.c_str());
            ImGui::PopID();
        }
        {
            std::lock_guard<std::mutex> lk(g_mx);
            if (!g_result.empty()) hint(g_result.c_str(), !g_result_ok);
        }
        hint("O zip é conferido inteiro antes de gravar: nada de caminho absoluto ou '..', nenhum programa dentro, "
             "no máximo 20.000 arquivos, 512 MB por arquivo e 2 GB no total; só arquivos de mod são extraídos "
             "(json, xpps, xpp, dds, bin, png, jpg, txt, md).");
        ImGui::TreePop();
    }
    ImGui::Separator();

    /* ---- installed mods ---- */
    ImGui::Text("Instalados (%d)", (int)g_list.size());
    ImGui::SameLine();
    if (ImGui::SmallButton("Procurar de novo")) g_dirty = true;
    if (g_list.empty())
        hint("Nenhum mod na pasta mods/. Cada mod é uma pasta com mod.json (formato do Mod Manager) ou com files/ "
             "espelhando o USRDIR do jogo. Detalhes em docs/MODS.md.");
    int n_on = 0;
    for (const Entry& e : g_list) n_on += e.enabled;
    int pos = 0;
    for (size_t i = 0; i < g_list.size(); i++) {
        Entry& e = g_list[i];
        ImGui::PushID(e.pm.dir);
        bool on = e.enabled;
        char label[256];
        snprintf(label, sizeof label, "%s%s%s", e.pm.name, e.pm.version[0] ? "  v" : "", e.pm.version);
        ImGui::BeginDisabled(!e.info.err.empty() && !e.enabled);
        if (ImGui::Checkbox(label, &on)) { port_mod_set(&s, e.pm.dir, on); save(); g_dirty = true; }
        ImGui::EndDisabled();
        if (e.enabled) {
            pos++;
            ImGui::SameLine();
            ImGui::BeginDisabled(pos <= 1);
            if (ImGui::SmallButton("Subir")) { move_in_order(s, e.pm.dir, -1); save(); g_dirty = true; }
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::BeginDisabled(pos >= n_on);
            if (ImGui::SmallButton("Descer")) { move_in_order(s, e.pm.dir, 1); save(); g_dirty = true; }
            ImGui::EndDisabled();
        }
        ImGui::SameLine();
        const bool armed = g_uninstall_armed == e.pm.dir;
        if (ImGui::SmallButton(armed ? "Apagar mesmo?" : "Desinstalar")) {
            if (armed) {
                std::string err;
                port_mod_set(&s, e.pm.dir, 0);
                if (modfmt::uninstall(port_mods_dir(), e.pm.dir, err)) { std::lock_guard<std::mutex> lk(g_mx); g_result = std::string("Removido: ") + e.pm.dir; g_result_ok = true; }
                else { std::lock_guard<std::mutex> lk(g_mx); g_result = "Não removeu: " + err; g_result_ok = false; }
                save(); g_uninstall_armed.clear(); g_dirty = true;
                ImGui::PopID();
                break;
            }
            g_uninstall_armed = e.pm.dir;
        }
        std::string line;
        if (e.pm.author[0]) line += std::string("por ") + e.pm.author;
        if (e.pm.description[0]) line += (line.empty() ? "" : "  --  ") + std::string(e.pm.description);
        if (e.info.manager) {
            char c[96];
            snprintf(c, sizeof c, "%s%d arquivo(s) .xpps, %d textura(s), %d patch(es) xpps", line.empty() ? "" : "  |  ", e.counts.whole, e.counts.tex, e.counts.xpps);
            line += c;
        }
        if (!line.empty()) hint(line.c_str());
        if (!e.info.err.empty()) hint(("Não usado: " + e.info.err).c_str(), true);
        /* the Manager's options */
        if (e.info.manager && e.info.err.empty() && !e.info.groups.empty()) {
            const std::string sec = modfmt::section_of(e.pm.dir);
            const char* saved = port_mod_opt(sec.c_str(), "pick");
            std::set<std::string> pick = modfmt::picks(e.info, saved ? saved : "", saved != nullptr);
            bool changed = false;
            ImGui::Indent();
            for (const modfmt::Group& g : e.info.groups) {
                if (!g.name.empty()) ImGui::TextDisabled("%s", g.name.c_str());
                for (const modfmt::Opt& o : g.opts) {
                    ImGui::PushID(o.id.c_str());
                    if (g.dropdown) {
                        const bool sel = pick.count(o.id) != 0;
                        if (ImGui::RadioButton(o.name.c_str(), sel) && !sel) {
                            for (const modfmt::Opt& q : g.opts) pick.erase(q.id);
                            pick.insert(o.id);
                            changed = true;
                        }
                    } else {
                        bool b = pick.count(o.id) != 0;
                        if (ImGui::Checkbox(o.name.c_str(), &b)) { if (b) pick.insert(o.id); else pick.erase(o.id); changed = true; }
                    }
                    ImGui::PopID();
                }
            }
            ImGui::Unindent();
            if (changed) {
                /* an empty pick text means "the defaults" to the reader, so "none" is spelled out */
                port_mod_opt_set(sec.c_str(), "pick", pick.empty() ? "-" : modfmt::picks_text(pick).c_str());
                save();
            }
        }
        ImGui::PopID();
        ImGui::Spacing();
    }
    hint("A ordem importa: o mod mais abaixo na lista vence quando dois mexem na mesma coisa (o mesmo arquivo, "
         "ou a mesma textura). Subir/Descer mudam a ordem dos ligados.");
}
