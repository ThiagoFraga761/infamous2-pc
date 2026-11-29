/* Community mods in the inFAMOUS Mod Manager's format (tiffsomniac's inFAMOUS
 * Mod Manager 0.2): mod.json, modular.json options, whole .xpps files, texture
 * patches and packed-file (xpps) patches, installed from a zip.
 *
 * ADAPTED from SamiEnazi/infamous2-port (MIT, Copyright (c) 2026 Sami Enazi):
 * engine/runtime/ppu/ppu_fs_mods.h (modular.json, option picks, the folders a
 * mod's files come from) and ppu_fs_mods_zip.h (the zip checks and the
 * install). Docs: docs/MODS.md.
 *
 * This file reads and installs; the patches themselves are applied by the
 * file layer (ps3recomp's runtime/ppu/ppu_fs_modfmt.h), which the port tells
 * which folders to apply through PS3_MODFMT_ROOTS (modfmt_export). */
#ifndef PORT_MODFMT_H
#define PORT_MODFMT_H

#include <cstdint>
#include <set>
#include <string>
#include <vector>

struct port_settings;

namespace modfmt {

struct Opt { std::string id, name; std::vector<std::string> paths; };
/* A group of options. Toggles are check boxes, a dropdown is one at a time.
 * modular.json's top-level "modules" are toggles in a group with an empty id. */
struct Group { std::string id, name; bool dropdown = false; std::vector<Opt> opts; };

struct Info {
    std::string dir;                  /* folder name under the mods folder */
    std::string name, author, version, description, game;
    std::string err;                  /* "" = usable */
    bool manager = false;             /* has a mod.json (else: a plain files/ mod) */
    std::vector<Group> groups;
};

/* mods_dir/<dir>/mod.json (+ modular.json). false: no mod.json (a plain mod). */
bool read_info(const std::string& mods_dir, const std::string& dir, Info& out);

/* The chosen option ids: no saved choice = every toggle and each dropdown's
 * first option (the Manager's default). `saved` is the "pick" text of
 * settings.ini ([mod.pack.<dir>] pick = a,b), `have` whether it was there. */
std::set<std::string> picks(const Info& m, const std::string& saved, bool have);
std::string picks_text(const std::set<std::string>& p);

/* The folders to apply, in order: the mod's files/ (or the mod folder), or the
 * folders of the chosen options when it has options. Only folders inside the mod. */
std::vector<std::string> roots(const std::string& mods_dir, const Info& m, const std::set<std::string>& picked);

/* What a folder holds: whole .xpps/.xpp files, texture patches, packed-file patches. */
struct Counts { int whole = 0, tex = 0, xpps = 0; };
Counts count(const std::string& root);

/* A file name the layer takes for a mod's own (no path parts, printable ASCII). */
bool safe_name(const std::string& n);
/* A relative path that stays inside its folder; '\' read as '/'. */
bool safe_rel(const std::string& in, std::string& out, std::string* why);

/* ---- zips ---- */
struct ZipResult {
    bool ok = false;
    std::string err;       /* why not, for the menu */
    std::string folder;    /* mods/<folder> */
    std::string name;      /* mod.json's name */
    int files = 0;         /* extracted */
    int left_out = 0;      /* entries that are not mod files */
    uint64_t bytes = 0;
    bool exists = false;   /* mods/<folder> is there already: only replace installs it */
};
/* Checks the zip whole (names, programs, sizes, CRCs, mod.json naming
 * inFAMOUS 2); install: then extracts into a hidden folder and renames it to
 * mods/<folder> (replace: the old one is kept until the new one is in place). */
ZipResult zip_check(const std::string& zip);
ZipResult zip_install(const std::string& zip, const std::string& mods_dir, bool replace);

/* Takes mods/<dir> away, only a real folder directly inside the mods folder. */
bool uninstall(const std::string& mods_dir, const std::string& dir, std::string& err);

/* PS3_MODFMT_ROOTS / PS3_MODFMT_CACHE from the enabled mods (settings.mods_on,
 * load order) and their picks; called by main() after port_settings_export. */
void export_env(const port_settings* s);
/* The enabled Manager mods' folders as export_env would hand them over. */
std::string roots_env(const port_settings* s);

/* settings.ini keys of a mod's options. */
std::string section_of(const std::string& dir);


/* ---- the creator's kit: one mod folder carries everything ----
 *   textures/   <16 hex>[_..].png|.dds  replaces a texture by hash (same names and rules as user/texpack)
 *   shaders/    vs_<16 hex>.hlsl|.patch, ps_<16 hex>...  (same as user/shaders)
 *   patches/    <name>.ini               data patches (modpatch.h)
 *   files/      loose files mirroring USRDIR (a mod.json mod with no modular.json too)
 * They are enabled and ordered with the mod; user/texpack and user/shaders keep
 * working and win over every mod. */

/* The names the game's loaders take (toolkit libs/video/rsx_remaster_texpack.c, rsx_remaster_shader.c). */
bool tex_pack_key(const std::string& name, uint64_t* key);
bool shader_file_name(const std::string& name, uint64_t* hash, bool* ps, bool* patch);
/* The Mod Manager's patch file names (toolkit runtime/ppu/ppu_fs_modfmt.h). */
bool parse_tex_patch_name(const std::string& name, uint32_t& off, int& w, int& h, std::string& fmt, int& mips);
bool parse_xpps_patch_name(const std::string& name, int& index, uint32_t& abs, bool& chunk, uint32_t& choff);

/* An enabled mod, as the loaders get it. */
struct Use {
    std::string dir, name;
    bool manager = false;
    std::vector<std::string> roots;          /* Manager folders (xpps, texture_patches, xpps_patches) */
    std::string files_dir;                   /* loose-file overlay (files/), "" if none */
    std::vector<std::string> tex_dirs, shader_dirs;   /* base first, then the chosen options' */
};
/* settings.mods_on, in load order; mods that cannot be used (wrong game) left out. */
std::vector<Use> enabled_uses(const port_settings* s);

/* PS3RECOMP_TEXPACK_DIR / PS3RECOMP_SHADER_MODS: `existing` (the player's folders, the remaster's) plus the mods' kit folders. */
std::string kit_env_value(const std::vector<std::string>& existing, const std::vector<Use>& uses, bool shaders);

struct SdkCounts { int textures = 0, shaders = 0, patches = 0, patches_bad = 0, loose = 0; };
/* What a mod folder holds of the kit (all its options' folders counted). */
SdkCounts sdk_counts(const std::string& mods_dir, const Info& m, bool manager);

/* Two or more enabled mods changing the same thing. `mods` is in load order;
 * `winner` is the one the game ends up with. */
struct Conflict { std::string kind, what, winner; std::vector<std::string> mods; };
std::vector<Conflict> conflicts(const port_settings* s);
std::string conflict_line(const Conflict& c);   /* "texture 0123456789abcdef: A, B -> B wins" */

}  // namespace modfmt

#endif
