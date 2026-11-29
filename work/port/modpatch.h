/* Data patches for mods: `mods/<mod>/patches/<name>.ini`, text writes into the
 * game's memory without compiling anything. Modelled on RPCS3's patch.yml
 * (be8/be16/be32/be64/bef32/bef64 at guest addresses, "apply only when the
 * bytes there equal..." guards), in a small INI-like format. Docs:
 * docs/MODDING.md ("Patches de dados" / "Data patches") and docs/MODS.md.
 *
 * The game's CODE is recompiled ahead of time, so a write into the
 * executable's text segment changes nothing: such a patch is refused (the
 * segment table is read from the ELF at load). Data, read-only data past the
 * code (opt-in, `rodata = yes`) and heap addresses are allowed.
 *
 * Three stages, all in this file's namespace:
 *   parse_text / load_mod   the text -> Patch (pure, no game needed)
 *   check / apply_patch     a Patch against a segment layout and a Mem
 *   configure / on_elf_loaded / status   the port's wiring (main.cpp calls
 *                           on_elf_loaded right after the ELF is in memory) */
#ifndef PORT_MODPATCH_H
#define PORT_MODPATCH_H

#include <cstdint>
#include <string>
#include <vector>

struct port_settings;

namespace modpatch {

enum Op { BE8, BE16, BE32, BE64, BEF32, BEF64, BYTES };
enum When { LOAD, AFTER, FRAME };

/* One write: `bytes` is the big-endian image of the value, as the guest stores it. */
struct Write { Op op = BE8; uint32_t addr = 0; std::vector<uint8_t> bytes; int line = 0; };
/* A guard: the bytes at addr must equal `bytes` for the patch to be applied. */
struct Guard { uint32_t addr = 0; std::vector<uint8_t> bytes; int line = 0; };

struct Patch {
    std::string id, name, description, author;
    bool def_on = true;          /* the state before the player picks one */
    When when = LOAD;            /* LOAD: once, right after the ELF is in memory; AFTER: once, delay_ms later; FRAME: every ~16 ms */
    uint32_t delay_ms = 0;
    bool rodata = false;         /* `rodata = yes`: writes may land in the executable segment (read-only data) */
    std::vector<Write> writes;
    std::vector<Guard> guards;
    std::string file;            /* the .ini it came from (file name only) */
    int line = 0;                /* its [section] line */
    std::string err;             /* "" = usable; else why the whole patch is refused */
};

/* Limits (a mod's text is untrusted). */
static const size_t kMaxFileBytes = 1u << 20;
static const size_t kMaxPatches = 512, kMaxWrites = 1024, kMaxBytesOp = 4096;
/* Main memory: the only addresses a patch may name. */
static const uint32_t kMemLo = 0x00010000u, kMemHi = 0x10000000u;

/* The patches in `text`; `file` is only a label. Problems outside a patch go
 * to `notes` ("file:line: ..."); a problem inside one marks that patch (err)
 * and the patch is never applied, not applied in part. */
std::vector<Patch> parse_text(const std::string& text, const std::string& file, std::vector<std::string>* notes);
/* Every *.ini in mods_dir/<dir>/patches/, by file name. */
std::vector<Patch> load_mod(const std::string& mods_dir, const std::string& dir, std::vector<std::string>* notes);

/* "be32", "bef32", ... */
const char* op_name(Op op);
std::string describe(const Write& w);                 /* "be32 0x00A008A0 = 3F800000" */

/* ---- where a patch may write ---- */
struct Seg { uint32_t addr = 0, size = 0; bool exec = false; };
struct Layout { std::vector<Seg> segs; bool from_elf = false; };
/* PT_LOAD entries of a big-endian ELF64 (flags: PF_X marks the code segment). */
bool read_elf_layout(const std::string& path, Layout& out, std::string* err);
/* BCUS98125 01.00's: code 0x10000-0x8C96E8, data 0x8D0000-0xB2DF88. For tools
 * and the tab when no ELF is at hand; the running game reads its own ELF. */
Layout default_layout();
/* "" when a patch with these writes (and `rodata`) may touch memory, else why not. */
std::string check(const Patch& p, const Layout& l);
/* The text-segment reason only, for validators: first write inside an executable segment. */
const Write* first_in_exec(const Patch& p, const Layout& l);

/* ---- applying ---- */
struct Mem {
    virtual ~Mem() {}
    virtual bool read(uint32_t addr, uint8_t* out, size_t n) = 0;
    virtual bool write(uint32_t addr, const uint8_t* in, size_t n) = 0;
};
enum Result { APPLIED, GUARD_FAILED, REFUSED, MEM_ERROR };
/* Guards first (all must hold, evaluated before any byte is written), then
 * the writes in order. `was` (optional) gets the bytes the first write replaced. */
Result apply_patch(const Patch& p, Mem& m, std::string* why, std::vector<uint8_t>* was = nullptr);

/* ---- the port's wiring ---- */
struct Enabled { std::string mod_dir, mod_name; Patch patch; };
/* The patches of every enabled mod, in load order, with the player's toggles
 * ([mod.patches.<mod>] <id> = 0|1) applied; patches switched off are left out. */
std::vector<Enabled> enabled_patches(const port_settings* s);
/* settings.ini: the player's choice for one patch, and its default. */
bool is_on(const std::string& mod_dir, const Patch& p);
void set_on(const std::string& mod_dir, const Patch& p, bool on);
std::string section_of(const std::string& mod_dir);

/* Called by export_env (settings stage): reads the enabled mods' patches and
 * logs them ("[modpatch] ..."). Nothing is written to the game here. */
void configure(const port_settings* s);
/* Called by main() right after the ELF is in memory, before any guest code
 * runs: reads the ELF's segment table, refuses what it must, applies the LOAD
 * patches and starts the thread for AFTER/FRAME ones. */
void on_elf_loaded(const char* elf_path);

struct Status { std::string mod, id, state; };   /* state: "applied", "pending", "refused: ...", ... */
std::vector<Status> status();

}  // namespace modpatch

#endif
