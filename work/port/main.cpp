/*
 * ps3recomp game project -- entry point template.
 *
 * This is the runner. It boots a lifted title through the toolkit's PPU
 * scaffold: allocate the flat guest VM, load the PPU ELF named on the command
 * line, register the lifted function table and the HLE NID handlers, start a
 * frame clock, and dispatch the entry OPD.
 *
 * The scaffold does the work; nothing below reimplements it. ppu_load_elf,
 * ppu_recomp_register, ppu_hle_init, ppu_sysprx_register, ppu_fs_register,
 * lv2_init_syscalls and ppu_run all come from the toolkit, compiled into this
 * project from PS3RECOMP_DIR (see CMakeLists.txt). What is left here is the
 * part a port owns: which backend to present through, how the frame clock is
 * paced, and whatever diagnostics the title turns out to need.
 *
 * runtime/ppu/tests/boot_main.cpp in the toolkit is the same boot in its
 * fully-instrumented form -- crash filter, hang watchdog, guest-PC sampling
 * profiler. Read it when a boot goes wrong; copy from it what the title
 * needs. It is deliberately not what a fresh project starts with.
 *
 * The one part that IS duplicated from it is the frame clock below, because a
 * port is expected to change its pacing and a shared one would be the wrong
 * shape for that. It was copied faithfully, comments and all. If a pacing bug
 * is fixed in one of the two, look at the other.
 *
 * This builds on Windows, macOS and Linux. CI builds and runs it against the
 * boot smoke title on the last two, and compile-checks it against clang-cl on
 * the first (tools/check_ppu_scaffold.py).
 */

/* The lifter's generated header, which declares ppu_context and the function
 * table. It comes first: everything below is written against that struct. */
#include "settings.h"
#include "ui.h"
#include "modfmt.h"
#include "modpatch.h"
#ifdef INFAMOUS_MOD_UPSCALE
#include "mods/upscale/upscale_mod.h"
#endif
#include "ppu_recomp.h"

/* The Win32 names -- Sleep, GetTickCount64, CreateThread, InterlockedIncrement,
 * VirtualAlloc, the scalar typedefs -- from one place. On Windows this is a
 * passthrough to <windows.h>; off Windows the toolkit's shim supplies the same
 * names over pthreads and mmap, so the call sites below are written once. */
#include "win32_compat.h"

#include "guest_vm.h"
#include "rsx_hitch.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <string>
#include <spawn.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
/* Names the calling thread. macOS has only the one-argument form. */
static inline void port_thread_name(const char* n)
{
#ifdef __APPLE__
    pthread_setname_np(n);
#else
    pthread_setname_np(pthread_self(), n);
#endif
}
#else
#include <direct.h>     /* _mkdir */
#include <errno.h>
#include <string>
#endif

#ifdef _WIN32
/* timeBeginPeriod: <windows.h> arrives with WIN32_LEAN_AND_MEAN set, which
 * excludes the multimedia timer API, so it is asked for by name -- and after
 * windows.h, since timeapi.h uses UINT. No shim exists off Windows because
 * there is nothing to shim: the 15.6 ms default timer granularity this works
 * around is a Windows problem. */
#include <timeapi.h>
#endif

/* ---------------------------------------------------------------------------
 * What the scaffold gives this file
 * -----------------------------------------------------------------------*/
extern "C" {
uint32_t ppu_load_elf(const char* path);      /* ELF -> guest RAM, returns entry OPD */
void     ppu_recomp_register(void);           /* generated: lifted table -> address map */
void     ppu_hle_init(void);                  /* firmware import NID -> HLE handler */
void     ppu_sysprx_register(void);           /* boot-critical CRT (sys_initialize_tls, ...) */
void     ppu_fs_register(void);               /* cellFs over the real game directory */
void     lv2_init_syscalls(void);             /* the lv2 syscall table */
int      ppu_run(uint32_t entry_opd, uint32_t stack_top);

/* This project's own: load whatever real system PRX modules the title needs
 * into guest RAM and register their exports. stubs.cpp has the empty version
 * a game with no lifted PRX wants. */
void     ps3_load_prx_modules(void);

extern const char* ppu_vfs_root;              /* host dir the PS3 mount points map into */
extern char        g_sys_fs_root[512];        /* the same, for the raw sys_fs syscalls */
void     cellGame_init_from_paramsfo(const char* sfo_path);   /* title id, name, version */

/* The status the guest handed to sys_process_exit. A title that exits that way
 * never returns through ppu_run, so this is only read on the path where the
 * entry function unwound instead. */
extern int     g_sys_process_exit_called;
extern int32_t g_sys_process_exit_code;

/* Host-provided symbols the runtime and the HLE libraries link against. */
uint8_t* vm_base = nullptr;
#ifdef INFAMOUS_COOP
/* The co-op mod (CMake -DINFAMOUS_COOP=ON, port/coop*.c, docs/coop/MOD_BUILD.md):
 * coop_start, and the lifted functions its hooks call, which only this TU can
 * name -- the lift's symbols have C++ linkage. */
extern "C" void coop_start(void);
/* a lifted function that ends in a tail jump leaves it in g_trampoline_fn for its caller to run */
#if defined(__MINGW32__)   /* the slot lives in ppu_trampoline_tls.cpp (lifted code's compiler: clang's TLS, not GCC's emulated one) */
extern "C" __attribute__((const)) void (**ppu_trampoline_slot(void))(void*);
#  define g_trampoline_fn (*ppu_trampoline_slot())
#else
extern "C" PPU_THREAD_LOCAL void (*g_trampoline_fn)(void*);
#endif
#define COOP_DRAIN(c) do { while (g_trampoline_fn) { void (*tf_)(void*) = g_trampoline_fn; g_trampoline_fn = 0; tf_((void*)(c)); } } while (0)
extern "C" void coop_call_set_pos(struct ppu_context* c) { func_0046C884(c); COOP_DRAIN(c); }
extern "C" void coop_call_set_heading(struct ppu_context* c) { func_0046EE28(c); COOP_DRAIN(c); }
/* the hero clone: CProxySite-style spawn from an existing record, and the weak-list slot pair */
extern "C" void coop_call_spawn(struct ppu_context* c) { func_001B2494(c); COOP_DRAIN(c); }
extern "C" void coop_call_weak_remove(struct ppu_context* c) { func_004A38E0(c); COOP_DRAIN(c); }
extern "C" void coop_call_weak_add(struct ppu_context* c) { func_004A3770(c); COOP_DRAIN(c); }
extern "C" void coop_call_set_root_skill(struct ppu_context* c) { func_002F6C38(c); COOP_DRAIN(c); }
extern "C" void coop_call_claim_pad(struct ppu_context* c) { func_00290054(c); COOP_DRAIN(c); }
extern "C" void coop_call_wake(struct ppu_context* c) { func_0030D880(c); COOP_DRAIN(c); }
extern "C" void coop_call_zone_update(struct ppu_context* c) { func_00140C28(c); COOP_DRAIN(c); }
extern "C" void coop_call_unfreeze(struct ppu_context* c) { func_00342A78(c); COOP_DRAIN(c); }
extern "C" void coop_call_step_reset(struct ppu_context* c) { func_0034B918(c); COOP_DRAIN(c); }
extern "C" void coop_call_snap_ground(struct ppu_context* c) { func_004DC1C4(c); COOP_DRAIN(c); }
extern "C" void coop_call_script_init(struct ppu_context* c) { func_001B0BCC(c); COOP_DRAIN(c); }
/* the lifted function at a guest address, for coop.c's hooks that run the body themselves */
extern "C" int coop_call_addr(struct ppu_context* c, uint32_t addr)
{
    switch (addr) {
    case 0x00158998u: func_00158998(c); break;   /* CHeroSite spawn: (out, site) */
    case 0x001B023Cu: func_001B023C(c); break;   /* x belongs to h */
    case 0x004C223Cu: func_004C223C(c); break;   /* script native 0x9AF: the hero */
    case 0x001B1AC8u: func_001B1AC8(c); break;   /* UNSPAWN */
    case 0x0022A174u: func_0022A174(c); break;   /* CBarSkill::vf5 */
    case 0x00228A68u: func_00228A68(c); break;   /* CBarSkill::vf8 */
    case 0x00221DC0u: func_00221DC0(c); break;   /* CPoleSkill::vf5 */
    case 0x002218E0u: func_002218E0(c); break;   /* CPoleSkill::vf6 */
    case 0x002218D8u: func_002218D8(c); break;
    /* split screen E1 (docs/coop/SPLIT_SCREEN.md A1..A4) */
    case 0x006A4D74u: func_006A4D74(c); break;   /* spawn block for func_002CFF24 (desc 0x9634E0), no args -> r3 */
    case 0x006A6B50u: func_006A6B50(c); break;   /* spawn block for CPo::vf75 (desc 0x9637A0), no args -> r3 */
    case 0x001B2614u: func_001B2614(c); break;   /* block ref++ (+0xC) */
    case 0x001B2624u: func_001B2624(c); break;   /* block release */
    case 0x0043E250u: func_0043E250(c); break;   /* CView::set_joyid(view, joyid) */
    case 0x0035EA8Cu: func_0035EA8C(c); break;   /* take view out of the render list (mgr, view) */
    case 0x00076D14u: func_00076D14(c); break;   /* CCmStandard subject: stw r4,0x11C(r3) */
    case 0x00086B20u: func_00086B20(c); break;   /* bind camera to view (cam, view) */
    /* split screen M2 (A-alt): the frame's render driver, run by coop.c's wrap with v2 swapped in */
    case 0x002D07CCu: func_002D07CC(c); break;   /* render driver (mgr 0xA26C80) */
    case 0x00440808u: func_00440808(c); break;   /* CView::vf21: the view's per-frame snapshot (view) */
    case 0x0043E370u: func_0043E370(c); break;   /* CView::SetFov(view, f1), through ppu_native's wrap */
    /* the power menu per player (docs/coop/SPLIT_MENU.md) */
    case 0x001768B8u: func_001768B8(c); break;   /* CHeroGunSkill::vf8 (gun) */
    case 0x001BADB8u: func_001BADB8(c); break;   /* open menu (record, joyid) */
    case 0x001B873Cu: func_001B873C(c); break;   /* find the CMenu of a record (record) -> r3 */
    /* the pause per player and the HUD per player (docs/coop/SPLIT_UI.md) */
    case 0x00084A90u: func_00084A90(c); break;   /* world clock factor (clock, slot, f1) */
    case 0x00316C78u: func_00316C78(c); break;   /* sound pause (mgr 0xA251E0, 7) */
    case 0x00316A9Cu: func_00316A9C(c); break;   /* sound resume (mgr 0xA251E0, 7) */
    case 0x0042A090u: func_0042A090(c); break;   /* CDamageMeter update (meter, snap) */
    case 0x004299ECu: func_004299EC(c); break;   /* CMagicMeter::vf80 (meter) */
    case 0x00429CDCu: func_00429CDC(c); break;   /* CMeleeComboMeter update (meter, snap) */
    /* P2's death as a co-op respawn (BUG_HUNT.md H1) */
    case 0x0014BB94u: func_0014BB94(c); break;   /* CHero::vf49 damage taken */
    /* a stale menu focus on a pad (coop.c focus_sweep) */
    case 0x0018A1C0u: func_0018A1C0(c); break;   /* pad focus slot (pad, priority, holder) + recompute */
    case 0x0028A380u: func_0028A380(c); break;   /* ping targets' distances (sys) */
    /* P2 as an ally (coop_ally.c, docs/coop/ALLIES.md): the character-pack slot queue and the proxy registry */
    case 0x0007F154u: func_0007F154(c); break;   /* catalog index (char mgr 0x9BF8B0, symbol) -> r3 */
    case 0x00307D6Cu: func_00307D6C(c); break;   /* slot spec ctor (spec, kind) */
    case 0x00307FFCu: func_00307FFC(c); break;   /* slot spec character list (spec, n, int* idx) */
    case 0x003087CCu: func_003087CC(c); break;   /* submit (queue 0xA250F8, spec) */
    case 0x003086C4u: func_003086C4(c); break;   /* withdraw (queue, spec) */
    case 0x003082A4u: func_003082A4(c); break;   /* spec fully loaded (spec) -> r3 */
    case 0x000AAFB4u: func_000AAFB4(c); break;   /* proxy file by id (0x9C0100, preferred pack, id) -> holder */
    case 0x00158A3Cu: func_00158A3C(c); break;   /* CHeroSite: set skin by file id and reload (site, id) */
    case 0x00422AA0u: func_00422AA0(c); break;   /* unlock check (0xABB170, id) -> r3 byte */
    /* P2's ally body as a CDoppelganger on the hidden Cole clone (coop_ally.c BODY_DOP, ALLIES.md 10) */
    case 0x001B2494u: func_001B2494(c); break;   /* spawn (record, proxy file, parent) -> r3 */
    case 0x004E2B48u: func_004E2B48(c); break;   /* CDoppelganger::ADD_JOINT_MAP (this, args, mask) */
    case 0x004E42B8u: func_004E42B8(c); break;   /* CDoppelganger::WRAP (this, args, mask) */
    case 0x0030BA6Cu: func_0030BA6C(c); break;   /* REMOVE_GEOM (obj, group) */
    case 0x0030BAA4u: func_0030BAA4(c); break;   /* ADD_GEOM (obj, group) */
    case 0x0030BF40u: func_0030BF40(c); break;   /* make an animation (owner, 0x324, key, dictionary) -> r3 */
    case 0x006AC0A4u: func_006AC0A4(c); break;   /* CAnimation::set_ALPHA (anim, f1) */
    /* P2's own power set (docs/coop/P2_POWERS.md) */
    case 0x0012591Cu: func_0012591C(c); break;   /* save serializer (S+0x20, writer) */
    case 0x00127EDCu: func_00127EDC(c); break;   /* ask for an autosave (S, 1), the test's */
    case 0x00125804u: func_00125804(c); break;   /* may a save start now (S) -> r3 */
    case 0x001261A8u: func_001261A8(c); break;   /* serialize S into the save thread's buffer (T, S+0x20) */
    case 0x00124B38u: func_00124B38(c); break;   /* power flags with the karma range cut (S, p) -> r3 */
    case 0x00125074u: func_00125074(c); break;   /* power's karma side against the karma now (S, p) -> r3 */
    case 0x00128C74u: func_00128C74(c); break;   /* set a loadout slot (S, slot, powerk) */
    case 0x00105E30u: func_00105E30(c); break;   /* blend the active screen fills into the post state (0x9D67A0) */
    case 0x00104DB0u: func_00104DB0(c); break;   /* trigger a screen fill (fill) */
    case 0x0001FE34u: func_0001FE34(c); break;   /* CAnimation::set_MASTER_SPEED (anim, f1) */
    /* P2 possessing an ally NPC (coop_ally.c, docs/coop/POSSESS.md) */
    case 0x002A2B78u: func_002A2B78(c); break;   /* spawn a proxy file (out, site, file id, 0, -1) */
    case 0x002F6FF8u: func_002F6FF8(c); break;   /* skill of a class (skill manager, class id) -> r3 */
    case 0x0046C884u: func_0046C884(c); break;   /* CXo::set_pos (obj, v2) */
    case 0x002F6C24u: func_002F6C24(c); break;   /* push a child skill (skill, class id, arg) */
    case 0x002FBF60u: func_002FBF60(c); break;   /* move skill goal (skill, obj, f1 slack, v2 position) */
    case 0x00381B88u: func_00381B88(c); break;   /* CCustomStrategy add tactic (strategy, class id) -> r3 */
    case 0x0006C87Cu: func_0006C87C(c); break;   /* CAngelIceAttackTactic force attack (tactic, id, target, flag) */
    case 0x001DC2F4u: func_001DC2F4(c); break;   /* CNpc::get_IS_DEAD (npc) -> r3 */
    case 0x004E58A4u: func_004E58A4(c); break;   /* CAngelIceAttackTactic::SET_ATTACK_PARAMS (tactic, args, mask) */
    case 0x0036E42Cu: func_0036E42C(c); break;   /* CTactic::get_IS_ACTIVE (tactic) -> r3 */
    case 0x0006C810u: func_0006C810(c); break;   /* CAngelIceAttackTactic end forced attack (tactic) */
    case 0x0046B568u: func_0046B568(c); break;   /* CXo::get_pos (obj) -> v2 */
    case 0x006ABD84u: func_006ABD84(c); break;   /* CStep::set_CURRENT_HIT_POINTS (step, f1) */
    case 0x001DF148u: func_001DF148(c); break;   /* CNpc::set_ENEMY_OVERRIDE (npc, obj) */
    case 0x0036F1CCu: func_0036F1CC(c); break;   /* CStrategy enable all tactics (strategy, on) */
    case 0x001B0BCCu: func_001B0BCC(c); break;   /* an object's init script (obj) */
    case 0x002F6C38u: func_002F6C38(c); break;   /* apply the pending root skill (mgr, id, arg) */
    case 0x004E4C9Cu: func_004E4C9C(c); break;   /* CNpcSkill::SET_ASSAULT_ORDER (skill, args, mask) */
    case 0x003441A8u: func_003441A8(c); break;   /* relation of a step to another (step, other) -> r3 */
    case 0x00346DBCu: func_00346DBC(c); break;   /* set hostile faction (step, kind, relation) */
    case 0x006B413Cu: func_006B413C(c); break;   /* CNpcSkill::set_gun (skill, gun) */
    default: return 0;
    }
    COOP_DRAIN(c);
    return 1;
}
#endif /* INFAMOUS_COOP */
extern uint32_t ppu_vm_size;                  /* ppu_loader.cpp: the OOB guard */

/* Guest-callback dispatch. g_ps3_guest_caller is the hook the HLE runtime
 * calls back into recompiled code through -- cellSysutil events and the GCM
 * vblank/flip handlers. ppu_guest_call does the OPD -> dispatch. */
typedef void (*ps3_guest_caller_fn)(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                                    uint64_t, uint64_t, uint64_t, uint64_t);
extern ps3_guest_caller_fn g_ps3_guest_caller;
uint64_t ppu_guest_call(uint32_t, uint64_t, uint64_t, uint64_t, uint64_t,
                        uint64_t, uint64_t, uint64_t, uint64_t);

/* The GCM half of the frame clock. */
void     cellGcmTickVBlank(void);
void     cellGcmTickFlip(void);
int      cellGcm_take_flip_pending(void);
void     cellGcm_rsx_process_fifo(void);      /* drain get -> put */
unsigned cellGcm_flip_request_count(void);
int      cellGcm_fifo_busy(void);              /* why the last pass stopped short of put: 1 sem, 2 park, 4 behind */
void     cellGcm_fifo_kick_wait(unsigned ms);  /* idle wait, woken by a dry fence poll */
unsigned long long ps3_qpc_us(void);          /* monotonic microseconds */
}

/* ---------------------------------------------------------------------------
 * RSX present backend
 * -----------------------------------------------------------------------*/
/* Vulkan when built with it (Linux, and the MinGW build on Windows), else
 * D3D12 on Windows, Metal on Apple, and
 * the null backend's headless software path anywhere else -- the same
 * selection runtime/host/host_posix.c and the toolkit's boot harness make. All
 * four expose the same three entry points, so the frame clock below is
 * backend-agnostic. */
extern "C" int  spu_workload_replay_stuck(const char* path);   /* runtime/spu */
#if defined(PS3RECOMP_RSX_VULKAN) && !defined(__APPLE__)
/* Opt-in (-DPS3RECOMP_RSX_VULKAN=ON), ahead of D3D12: the launcher and the
 * menu (ui.cpp) draw through it. rsx_vulkan_backend.h lists the
 * PS3RECOMP_VK_* switches -- PS3RECOMP_VK_WINDOW=1 to see the frames,
 * PS3RECOMP_VK_GUEST_PROGRAMS=1 to run the title's own shaders. */
extern "C" int  rsx_vulkan_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_vulkan_backend_present(void);
extern "C" int  rsx_vulkan_backend_pump_messages(void);
#  define rsx_backend_init    rsx_vulkan_backend_init
#  define rsx_backend_present rsx_vulkan_backend_present
#  define rsx_backend_pump    rsx_vulkan_backend_pump_messages
#  define RSX_BACKEND_NAME    "Vulkan"
#elif defined(_WIN32)
extern "C" int  rsx_d3d12_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_d3d12_backend_present(void);
extern "C" int  rsx_d3d12_backend_pump_messages(void);
#  define rsx_backend_init    rsx_d3d12_backend_init
#  define rsx_backend_present rsx_d3d12_backend_present
#  define rsx_backend_pump    rsx_d3d12_backend_pump_messages
#  define RSX_BACKEND_NAME    "D3D12"
#elif defined(__APPLE__)
extern "C" int  rsx_metal_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_metal_backend_present(void);
extern "C" int  rsx_metal_backend_pump_messages(void);
#  define rsx_backend_init    rsx_metal_backend_init
#  define rsx_backend_present rsx_metal_backend_present
#  define rsx_backend_pump    rsx_metal_backend_pump_messages
#  define RSX_BACKEND_NAME    "Metal"
#else
extern "C" int  rsx_null_backend_init(uint32_t w, uint32_t h, const char* title);
extern "C" void rsx_null_backend_present(void);
extern "C" int  rsx_null_backend_pump_messages(void);
#  define rsx_backend_init    rsx_null_backend_init
#  define rsx_backend_present rsx_null_backend_present
#  define rsx_backend_pump    rsx_null_backend_pump_messages
#  define RSX_BACKEND_NAME    "null (headless software)"
#endif
extern "C" int  rsx_be_thread_presents_queued(void);   /* libs/video/rsx_be_thread.c */

/* ---------------------------------------------------------------------------
 * Configuration
 * -----------------------------------------------------------------------*/
/* The flat VM must span every region the PS3 memory map uses, not just the
 * game image: sys_ppu_thread_create puts thread stacks at 0xD0000000, so a
 * smaller arena makes every spawned thread's stack access out of bounds. */
#define VM_SIZE       0x100010000ull   /* the full 32-bit guest space + a 64K guard */
#define STACK_TOP     0x0FF00000u      /* main-thread stack, below the 0x10000000 segment */
#define WINDOW_WIDTH  1280
#define WINDOW_HEIGHT 720

/* ---------------------------------------------------------------------------
 * Frame clock
 * -----------------------------------------------------------------------*/
/* On real hardware the RSX raises a vblank interrupt about 60 times a second
 * and that is what drives the game's frame loop. With no RSX it is synthesized
 * here: a host thread calls cellGcmTickVBlank/TickFlip, which invoke the
 * handlers the guest registered, and drains the GCM FIFO. Without this the
 * title initialises, registers its handlers and then waits forever.
 *
 * The ticks are driven off real elapsed time rather than off how long present()
 * took. A hidden or occluded window makes present block hard, and pacing the
 * ticks behind it paces the whole game behind it.
 *
 * PS3_VBLANK_HZ sets the rate (default 60; the hardware's is 59.94). A title
 * that flips on vblank intervals runs at a fraction of it, so this is also the
 * knob for running one faster than it was shipped -- whether its game logic
 * keeps real time when it does is the title's business, not the clock's. The
 * period is kept in microseconds: the old 16 ms tick was 62.5 Hz. */
static volatile LONG g_frames_presented = 0;

/* Frames handed to the backend at a guest FLIP boundary -- one per frame the
 * guest actually finished. The presents made before the guest's first flip, so
 * a fresh window is not left blank through a long boot, carry no guest frame
 * and are deliberately not counted. */
extern "C" unsigned ppu_boot_frames_presented(void)
{
    return (unsigned)g_frames_presented;
}

#ifndef _WIN32
extern "C" void port_log_drain(void);   /* below, with the log pump */
/* libs/debug/freeze_dump.c in the fork: the runtime's own state as text. */
extern "C" int ps3_freeze_dump_to(const char* path, const char* why);

/* mkdir -p, for the freeze folder: made only when a freeze comes, so a run
 * without one leaves nothing behind. */
static void stall_mkdirs(const char* dir)
{
    char p[1024];
    snprintf(p, sizeof p, "%s", dir);
    for (char* c = p + 1; *c; c++)
        if (*c == '/') { *c = 0; mkdir(p, 0755); *c = '/'; }
    mkdir(p, 0755);
}

/* The last 512 KB of the run's log beside the state (PS3_FREEZE_LOG, which
 * play.sh points at its log): the logs of a freeze session tend to be gone by
 * the time anyone looks, and the freeze folder is kept out of the clean-ups.
 * Read from the file, never through the log pump, which may be what is stuck. */
static void stall_copy_log_tail(const char* dir, int id)
{
    const char* log = getenv("PS3_FREEZE_LOG");
    if (!log || !*log) return;
    const int in = open(log, O_RDONLY | O_CLOEXEC);
    if (in < 0) return;
    char path[1024];
    snprintf(path, sizeof path, "%s/stall-%d.log-tail", dir, id);
    const int out = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (out >= 0) {
        const off_t end = lseek(in, 0, SEEK_END);
        lseek(in, end > (512 << 10) ? end - (512 << 10) : 0, SEEK_SET);
        char b[65536];
        ssize_t n;
        while ((n = read(in, b, sizeof b)) > 0)
            if (write(out, b, (size_t)n) != n) break;
        close(out);
    }
    close(in);
}

/* PS3_FREEZE_DUMP (on unless =0): the runtime's state (ps3_freeze_dump) into
 * <PS3_FREEZE_DIR or PS3_STALL_DIR>/stall-<n>.state as the stall is seen, and
 * stall-<n>.15s.state if it is still on 15 s in. The stacks say where the
 * main thread spins; the state says which fence, guard credit or event never
 * came -- the two freezes left after 19/10 had only the stacks. Written before
 * the stacks, while every thread still runs: eu-stack stops them all. */
static void stall_dump_state(const char* dir, int id, const char* when, long gap_ms)
{
    static int on = -1;
    if (on < 0) { const char* e = getenv("PS3_FREEZE_DUMP"); on = !e || e[0] != '0'; }
    if (!on) return;
    stall_mkdirs(dir);
    char path[1024], why[96];
    snprintf(path, sizeof path, "%s/stall-%d%s.state", dir, id, when);
    snprintf(why, sizeof why, "no frame for %ld ms (stall %d)", gap_ms, id);
    const int rc = ps3_freeze_dump_to(path, why);
    stall_copy_log_tail(dir, id);
    fprintf(stderr, "[stall] runtime state: %s%s\n", path, rc ? " (could not write)" : "");
    fflush(stderr);
}

/* PS3_STALL_MS=<ms>, with PS3_STALL_DIR=<dir>: once the game has drawn frames,
 * a gap of that long with none sends every thread's stack (eu-stack) to
 * <dir>/stall-<n>.stacks, once per gap and at most 8 a run. The play.sh
 * watcher only acts after 15 s of nothing; the stalls of a few seconds that a
 * player calls a freeze are over by then, and they leave no trace.
 * PS3_FREEZE_DIR=<dir>: the runtime state (above) and the log tail go there,
 * with a hard link to the stacks, instead of beside them. */
static void* stall_watch(void*)
{
    const char* e = getenv("PS3_STALL_MS");
    const char* dir = getenv("PS3_STALL_DIR");
    const long ms = e ? atol(e) : 0;
    if (ms <= 0 || !dir || !*dir) return NULL;
    const char* fdir = getenv("PS3_FREEZE_DIR");
    if (!fdir || !*fdir) fdir = dir;
    port_thread_name("stall-watch");
    unsigned last = 0;
    unsigned long long since = ps3_qpc_us();
    int armed = 1, n = 0, late_due = 0;
    unsigned long long mem_at = since;
    long mem_first = -1, mem_peak = 0;
    for (;;) {
        usleep(50000);
        const unsigned f = (unsigned)g_frames_presented;
        const unsigned long long now = ps3_qpc_us();
        /* Every 60 s, the resident set: a leak is a number that only climbs
         * over a long session, and no log said it before (12/11). One read of
         * /proc/self/statm a minute. */
        if (now - mem_at >= 60000000ull) {
            mem_at = now;
            long pages_total = 0, pages_res = 0;
            FILE* sm = fopen("/proc/self/statm", "r");
            if (sm) {
                if (fscanf(sm, "%ld %ld", &pages_total, &pages_res) == 2) {
                    const long mb = pages_res * (sysconf(_SC_PAGESIZE) / 1024) / 1024;
                    if (mem_first < 0) mem_first = mb;
                    if (mb > mem_peak) mem_peak = mb;
                    fprintf(stderr, "[mem] rss %ld MB (first %ld, peak %ld) at frame %u\n",
                            mb, mem_first, mem_peak, f);
                }
                fclose(sm);
            }
        }
        if (f != last) { last = f; since = now; armed = 1; late_due = 0; continue; }
        /* Still no frame 15 s in: the second look tells a slow stretch from a
         * freeze, and shows what moved in between. */
        if (late_due && now - since >= 15000000ull) {
            late_due = 0;
            stall_dump_state(fdir, n, ".15s", (long)((now - since) / 1000u));
        }
        if (f < 100 || !armed || now - since < (unsigned long long)ms * 1000ull) continue;
        armed = 0;
        if (n >= 8) continue;
        const int id = ++n;
        stall_dump_state(fdir, id, "", ms);
        late_due = 15000ll > ms;
        /* PS3_STALL_PERF=<perf binary>: 2 s of samples of every thread instead
         * (perf record), which barely touches the process. eu-stack stops every
         * thread while it unwinds -- seconds on this binary -- and so made the
         * stall it was looking at longer. */
        /* posix_spawn, not system(): system() forks, and a fork of this
         * process -- tens of gigabytes mapped -- copies its page tables and
         * turns every later write into a copy-on-write fault until the child
         * execs. That alone stalled the game for seconds, longer than the
         * stall being looked at. posix_spawn shares the address space. */
        char path[1024], pid[16];
        const char* perf = getenv("PS3_STALL_PERF");
        snprintf(pid, sizeof pid, "%d", (int)getpid());
        posix_spawn_file_actions_t fa;
        posix_spawn_file_actions_init(&fa);
        pid_t child = -1;
        int rc;
        if (perf && *perf) {
            snprintf(path, sizeof path, "%s/stall-%d.perf.data", dir, id);
            posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
            char* const av[] = { (char*)perf, (char*)"record", (char*)"-q", (char*)"-F", (char*)"999",
                                 (char*)"-p", pid, (char*)"-o", path, (char*)"--", (char*)"sleep", (char*)"2", NULL };
            rc = posix_spawn(&child, perf, &fa, NULL, av, environ);
        } else {
            snprintf(path, sizeof path, "%s/stall-%d.stacks", dir, id);
            posix_spawn_file_actions_addopen(&fa, 1, path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            posix_spawn_file_actions_adddup2(&fa, 1, 2);
            char* const av[] = { (char*)"eu-stack", (char*)"-p", pid, (char*)"-n", (char*)"40", NULL };
            rc = posix_spawnp(&child, "eu-stack", &fa, NULL, av, environ);
        }
        posix_spawn_file_actions_destroy(&fa);
        fprintf(stderr, "[stall] no frame for %ld ms: %s%s\n", ms, path, rc ? " (could not start)" : "");
        fflush(stderr);
        if (!rc) waitpid(child, NULL, 0);
        if (!rc && strcmp(fdir, dir) != 0) {
            char lpath[1024];
            const char* base = strrchr(path, '/');
            snprintf(lpath, sizeof lpath, "%s%s", fdir, base ? base : "/stall.stacks");
            if (link(path, lpath) != 0 && errno != EEXIST && symlink(path, lpath) != 0) {}
        }
    }
    return NULL;
}
#endif

static void present_guest_frame(void)
{
    rsx_backend_present();
    /* This thread increments and guest threads read, so interlocked rather
     * than a volatile ++, which on arm64 is neither atomic nor a fence. */
    InterlockedIncrement(&g_frames_presented);
}

static DWORD WINAPI frame_clock(LPVOID)
{
    SetThreadDescription(GetCurrentThread(), L"rsx");
    const char* title = getenv("PS3_TITLE");
    if (!title || !*title) title = "ps3recomp";

    int rsx_ok = (rsx_backend_init(WINDOW_WIDTH, WINDOW_HEIGHT, title) == 0);
    fprintf(stderr, "[rsx] %s backend init %s\n", RSX_BACKEND_NAME,
            rsx_ok ? "OK -- window open" : "FAILED");
    port_ui_backend_ready();   /* the start screen, if any: the boot waits on its "Play" */

    double hz = 60.0;
    { const char* e = getenv("PS3_VBLANK_HZ");
      if (e && *e) hz = atof(e);
      if (!(hz >= 1.0 && hz <= 1000.0)) {
          fprintf(stderr, "[rsx] PS3_VBLANK_HZ=%s out of range, using 60\n", e);
          hz = 60.0;
      } }
    const unsigned long long period_us = (unsigned long long)(1000000.0 / hz + 0.5);
    /* Between passes: while the FIFO walker is stopped short of `put` -- at a
     * semaphore or a park that an SPU will release by writing guest memory,
     * which wakes nobody -- poll again after PS3_DRAIN_NAP_US (default 200 us).
     * Otherwise wait up to 1 ms, woken early by a guest thread that polls a
     * fence the queue has run out of (cellGcm_fifo_kick_wait). This loop used
     * to Sleep(4) at every pass, and inFAMOUS 2's frame, which waits on SPU
     * labels several times, ran at two thirds of its rate. */
    long nap_us = 200;
    { const char* e = getenv("PS3_DRAIN_NAP_US"); if (e && *e) nap_us = atol(e); }
    if (nap_us < 0) nap_us = 0;
    if (nap_us > 999999) nap_us = 999999;
    if (hz != 60.0) fprintf(stderr, "[rsx] vblank at %.2f Hz\n", hz);
    unsigned long long next_tick = ps3_qpc_us();
    /* PS3_CLOCK_STATS=1: every 5 s, where this thread's time went -- waiting
     * at a semaphore (an SPU label), at a park, behind `put`, idle (nothing
     * queued: the PPU is the one behind), draining, presenting. */
    const int stats = getenv("PS3_CLOCK_STATS") != NULL;
    /* PS3RECOMP_VK_HITCH: the same split for every gap between two presents. */
    const int hs = rsx_hs_on();
    rsx_hs_thread("rsx");
    unsigned long long st_t0 = next_tick, st_wait[4] = {0, 0, 0, 0}, st_drain = 0, st_present = 0;
    unsigned long long last_boot_present = 0;
#define CLOCK_TIMED(acc, stmt) do { const unsigned long long _a = (stats || hs) ? ps3_qpc_us() : 0; stmt; \
                                    const unsigned long long _d = (stats || hs) ? ps3_qpc_us() - _a : 0; \
                                    if (stats) (acc) += _d; \
                                    if (hs) rsx_hs_add(&(acc) == &st_drain ? HS_RSX_DRAIN : HS_RSX_PRESENT, _d * 1000ull); \
                                } while (0)

    for (;;) {
        const int busy = rsx_ok ? cellGcm_fifo_busy() : 0;
        const unsigned long long w0 = (stats || hs) ? ps3_qpc_us() : 0;
        if (busy) {
#ifdef _WIN32
            Sleep(nap_us >= 1000 ? (DWORD)(nap_us / 1000) : 0);
#else
            struct timespec ts = { 0, nap_us * 1000L }; nanosleep(&ts, NULL);
#endif
        } else cellGcm_fifo_kick_wait(1);
        unsigned long long now = ps3_qpc_us();
        if (hs) rsx_hs_add((busy & 1) ? HS_RSX_SEMA : (busy & 2) ? HS_RSX_PARK : (busy & 4) ? HS_RSX_BEHIND
                                                                                : HS_RSX_IDLE,
                           (now - w0) * 1000ull);
        if (stats) {
            st_wait[(busy & 1) ? 0 : (busy & 2) ? 1 : (busy & 4) ? 2 : 3] += now - w0;
            if (now - st_t0 >= 5000000ull) {
                const double T = (double)(now - st_t0) / 100.0;
                fprintf(stderr, "[clock] semaphore %.0f%%  park %.0f%%  behind-put %.0f%%  idle %.0f%%  "
                        "drain %.0f%%  present %.0f%%\n", st_wait[0] / T, st_wait[1] / T, st_wait[2] / T,
                        st_wait[3] / T, st_drain / T, st_present / T);
                st_t0 = now; st_wait[0] = st_wait[1] = st_wait[2] = st_wait[3] = st_drain = st_present = 0;
            }
        }

        int fired = 0;
        while ((long long)(now - next_tick) >= 0 && fired < 240) {
            cellGcmTickVBlank();
            cellGcmTickFlip();
            /* Present a pending flip BEFORE draining any further. The flip
             * fires at a get==put frame boundary on the guest thread, so the
             * batch held right now is exactly the completed frame; presenting
             * after the drain races the guest's next-frame writes and shows a
             * mixed one. */
            if (rsx_ok && cellGcm_take_flip_pending()) {
                CLOCK_TIMED(st_present, present_guest_frame());
            }
            /* Drain the FIFO every tick. This is what writes the RSX sync-fence
             * labels the game's per-frame logic blocks on, so it has to keep
             * advancing at 60 Hz even while present() throttles. */
            if (rsx_ok) CLOCK_TIMED(st_drain, cellGcm_rsx_process_fifo());
            next_tick += period_us;
            fired++;
        }
        if (fired >= 240) next_tick = now;   /* fell too far behind -- resync */

        /* Drain at the outer cadence too, not only on the 16 ms tick: titles
         * fence every render pass on a label the drain writes, and one wave of
         * those at 16 ms apiece paces the guest into single-figure frame rates.
         * The real RSX writes them in microseconds. */
        if (rsx_ok) {
            if (cellGcm_take_flip_pending()) {
                CLOCK_TIMED(st_present, present_guest_frame());
            }
            CLOCK_TIMED(st_drain, cellGcm_rsx_process_fifo());

            if (rsx_backend_pump() != 0) {
                /* The window was closed: that is the player quitting. Running
                 * on without it left a headless process behind. _Exit, not
                 * exit: the guest threads are still running, and destructors
                 * and atexit handlers would race them. */
                fprintf(stderr, "[rsx] window closed -- exiting\n");
                fflush(stderr);
#ifndef _WIN32
                port_log_drain();
#endif
                _Exit(0);
            }
            /* Present a flip the drain just reached, now: the drain stops at
             * the flip, so the batch is exactly the finished frame, and the
             * guest is waiting on this flip before it starts the next one.
             * Consuming the pending flag here matters -- this used to present
             * on the flip count changing and leave the flag set, so the check
             * above re-showed the same frame on the next pass with no draws:
             * every frame was presented twice. Before the first flip present
             * freely, so the window is not blank during boot. */
            if (cellGcm_take_flip_pending())
                CLOCK_TIMED(st_present, present_guest_frame());
            else if (cellGcm_flip_request_count() == 0 &&
                     now - last_boot_present >= (port_ui_start_screen() ? 16000ull : 4000ull) &&
                     rsx_be_thread_presents_queued() == 0) {
                /* Before the first flip: keep the window fresh, at the old 4 ms
                 * pace; about 60 a second under the start screen, which only
                 * needs the menu to follow the mouse. Never behind a present
                 * still queued: with VSync that wait would hold up the drain. */
                last_boot_present = now;
                CLOCK_TIMED(st_present, rsx_backend_present());
            }
        }
    }
#undef CLOCK_TIMED
    return 0;
}

/* ---------------------------------------------------------------------------
 * VFS root
 * -----------------------------------------------------------------------*/
/* Derive the directory holding PS3_GAME from the EBOOT path
 * <root>/PS3_GAME/USRDIR/EBOOT.elf -> <root>. $PS3_VFS_ROOT overrides. */
static char s_vfs_root[1024];

static void derive_vfs_root(const char* eboot)
{
    const char* env = getenv("PS3_VFS_ROOT");
    if (env && *env) { ppu_vfs_root = env; return; }

    strncpy(s_vfs_root, eboot, sizeof s_vfs_root - 1);
    for (char* p = s_vfs_root; *p; p++) if (*p == '\\') *p = '/';
    /* strip EBOOT.elf, USRDIR and PS3_GAME */
    for (int i = 0; i < 3; i++) { char* s = strrchr(s_vfs_root, '/'); if (s) *s = 0; }
    if (!s_vfs_root[0]) strcpy(s_vfs_root, ".");
    ppu_vfs_root = s_vfs_root;
}

/* The raw sys_fs syscalls translate on their own and default to the working
 * directory, which play.sh puts one level above the disc tree. The title opens
 * its save icon, ./USRDIR/ui/xmb/savedata/icon.png, that way: it missed, the
 * title handed cellSaveData an ICON0 with no buffer, and every save stopped
 * after PARAM.SFO. Point both layers at the same tree. */
static void sync_sys_fs_root(void)
{
    if ((size_t)snprintf(g_sys_fs_root, sizeof g_sys_fs_root, "%s", ppu_vfs_root)
            >= sizeof g_sys_fs_root)
        fprintf(stderr, "[boot] WARNING: VFS root longer than %zu characters; raw sys_fs "
                        "opens will miss\n", sizeof g_sys_fs_root - 1);
}

/* ---------------------------------------------------------------------------
 * Guest VM
 * -----------------------------------------------------------------------*/
#ifdef _WIN32
/* Demand-paging for the flat VM: reserve the whole 4 GB guest space, which
 * costs no commit, and commit each 64 KB page on first access. Every 32-bit
 * guest offset is then valid, so a garbage guest pointer reads zero instead of
 * killing the process. Faults outside the arena fall through untouched. */
static LONG WINAPI vm_commit_veh(EXCEPTION_POINTERS* ep)
{
    if (ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION) {
        ULONG_PTR fault = ep->ExceptionRecord->ExceptionInformation[1];
        uintptr_t base  = (uintptr_t)vm_base;
        if (vm_base && fault >= base && fault < base + VM_SIZE) {
            void* page = (void*)(fault & ~(uintptr_t)0xFFFF);
            if (VirtualAlloc(page, 0x10000, MEM_COMMIT, PAGE_READWRITE))
                return EXCEPTION_CONTINUE_EXECUTION;
        }
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

static bool alloc_guest_vm(void)
{
#ifdef _WIN32
    AddVectoredExceptionHandler(1, vm_commit_veh);
#endif
    /* 4 GB aligned and backed throughout -- demand-committed by the VEH on
     * Windows, lazily by the OS elsewhere (see guest_vm.h) -- so every 32-bit
     * guest offset is valid and no OOB guard is needed. */
    vm_base = guest_vm_map_flat((size_t)VM_SIZE);
    ppu_vm_size = 0;
    return vm_base != nullptr;
}

/* ---------------------------------------------------------------------------
 * Main
 * -----------------------------------------------------------------------*/
static void harness_guest_caller(uint32_t opd, uint64_t a0, uint64_t a1,
                                 uint64_t a2, uint64_t a3, uint64_t a4,
                                 uint64_t a5, uint64_t a6, uint64_t a7)
{
    ppu_guest_call(opd, a0, a1, a2, a3, a4, a5, a6, a7);
}

extern "C" void port_native_passes_init(void);
extern "C" void re_trace_init(void);   /* re_trace.c: PS3RECOMP_RE_TRACE / _WATCH */

#ifndef _WIN32
/* The log off the game's threads. stdout and stderr become a pipe that one
 * thread empties into memory and another writes out, so a log write never
 * waits on the disk. It did: with the log on a nearly full btrfs (or behind
 * play.sh's tee), a 10-second fps line sat in write() for 10-16 s inside
 * eng_present, on the thread that presents every frame -- a freeze that
 * undid itself. PS3_LOG_DIRECT=1 writes straight through as before. */
struct log_pump {
    int in = -1, out = -1;
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    pthread_cond_t  cond = PTHREAD_COND_INITIALIZER;
    std::string buf;                  /* read, not yet written */
    size_t dropped = 0;
    int writing = 0;                  /* a chunk is out of buf, still being written */
};
static log_pump s_logs[2];            /* stdout, stderr */
static void* log_reader(void* arg)
{
    log_pump* L = (log_pump*)arg;
    port_thread_name("log-read");
    char b[65536];
    for (;;) {
        const ssize_t n = read(L->in, b, sizeof b);
        if (n <= 0) { if (n < 0 && errno == EINTR) continue; break; }
        pthread_mutex_lock(&L->lock);
        if (L->buf.size() < (64u << 20)) L->buf.append(b, (size_t)n);
        else L->dropped += (size_t)n;    /* the output stopped for good: lose lines, not frames */
        pthread_cond_broadcast(&L->cond);
        pthread_mutex_unlock(&L->lock);
    }
    return NULL;
}
static void* log_writer(void* arg)
{
    log_pump* L = (log_pump*)arg;
    port_thread_name("log-write");
    std::string out;
    for (;;) {
        pthread_mutex_lock(&L->lock);
        while (L->buf.empty()) pthread_cond_wait(&L->cond, &L->lock);
        out.swap(L->buf);
        const size_t dropped = L->dropped; L->dropped = 0;
        L->writing = 1;
        pthread_mutex_unlock(&L->lock);
        if (dropped) {
            char m[96];
            const int k = snprintf(m, sizeof m, "\n[log] %zu bytes of log lost: the output did not keep up\n", dropped);
            out.append(m, (size_t)k);
        }
        for (size_t off = 0; off < out.size();) {
            const ssize_t w = write(L->out, out.data() + off, out.size() - off);
            if (w < 0) { if (errno == EINTR) continue; break; }
            off += (size_t)w;
        }
        out.clear();
        pthread_mutex_lock(&L->lock);
        L->writing = 0;
        pthread_cond_broadcast(&L->cond);
        pthread_mutex_unlock(&L->lock);
    }
    return NULL;
}
/* Before the process ends: what was logged reaches the file, for up to a
 * second (the last lines are the ones a crash report needs). */
extern "C" void port_log_drain(void)
{
    fflush(stdout); fflush(stderr);
    usleep(20000);                    /* the reader picks up what is in the pipe */
    for (log_pump& L : s_logs) {
        if (L.in < 0) continue;
        struct timespec until; clock_gettime(CLOCK_REALTIME, &until); until.tv_sec += 1;
        pthread_mutex_lock(&L.lock);
        while ((!L.buf.empty() || L.writing) &&
               pthread_cond_timedwait(&L.cond, &L.lock, &until) == 0) {}
        pthread_mutex_unlock(&L.lock);
    }
}
/* Before an execve: the log drained, and stdout and stderr back on what they
 * were at start, for the next process to pump again. */
/* crash_report.cpp, from a fatal signal: port_log_drain without its locks (the
 * dying thread may hold one). Up to 1 s for the pump threads to empty the
 * pipes and their buffers -- racy reads, of a process that is about to end.
 * stdout's own buffer is left alone: its lock is recursive, so a thread that
 * died inside a printf would get it and flush a half-written buffer. */
extern "C" void port_log_drain_for_crash(void)
{
    for (int t = 0; t < 100; t++) {
        int pending = 0;
        for (log_pump& L : s_logs) {
            if (L.in < 0) continue;
            int n = 0;
            if (ioctl(L.in, FIONREAD, &n) == 0 && n > 0) pending = 1;
            if (!L.buf.empty() || L.writing) pending = 1;
        }
        if (!pending) break;
        struct timespec ts = { 0, 10000000 };
        nanosleep(&ts, NULL);
    }
}
/* The stderr the process started with (the terminal, or play.sh's tee),
 * around the pump. */
extern "C" int port_log_raw_stderr(void)
{
    return s_logs[1].out >= 0 ? s_logs[1].out : STDERR_FILENO;
}
extern "C" void port_log_restore(void)
{
    port_log_drain();
    for (int i = 0; i < 2; i++)
        if (s_logs[i].out >= 0) dup2(s_logs[i].out, i ? STDERR_FILENO : STDOUT_FILENO);
}
static void log_pump_start(void)
{
    const char* e = getenv("PS3_LOG_DIRECT");
    if (e && e[0] == '1') return;
    fflush(stdout); fflush(stderr);
    for (int i = 0; i < 2; i++) {
        const int fd = i ? STDERR_FILENO : STDOUT_FILENO;
        /* Close-on-exec: the restart for new settings (ui.cpp) execs this
         * binary again, and the pipe would outlive the threads that empty it --
         * the new process logged into a pipe nobody read. */
        int fds[2];
#ifdef __APPLE__   /* no pipe2, no pipe sizing */
        if (pipe(fds) != 0) return;
        fcntl(fds[0], F_SETFD, FD_CLOEXEC);
        fcntl(fds[1], F_SETFD, FD_CLOEXEC);
#else
        if (pipe2(fds, O_CLOEXEC) != 0) return;
        fcntl(fds[1], F_SETPIPE_SZ, 1 << 20);
#endif
        s_logs[i].out = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        s_logs[i].in = fds[0];
        dup2(fds[1], fd);
        close(fds[1]);
        pthread_t a, b;
        if (pthread_create(&a, NULL, log_reader, &s_logs[i]) == 0) pthread_detach(a);
        if (pthread_create(&b, NULL, log_writer, &s_logs[i]) == 0) pthread_detach(b);
    }
    atexit(port_log_drain);
}
#else
/* Windows has no log pump: stdout and stderr go straight to their target, so
 * draining them is a flush. */
extern "C" void port_log_drain(void)
{
    fflush(stdout); fflush(stderr);
}
extern "C" void port_log_restore(void)
{
    port_log_drain();
}
#endif

/* A default the environment can override. */
static void env_default(const char* name, const char* value)
{
#ifdef _WIN32
    if (!getenv(name)) _putenv_s(name, value);
#else
    setenv(name, value, 0);
#endif
}

extern "C" void port_crash_report_install(void);   /* crash_report.cpp */
extern "C" void port_crash_report_ready(void);
extern "C" void port_watch_emutls_start(void);   /* watch_emutls.c, PS3_WATCH_EMUTLS */
extern "C" void port_prof_main_start(void);     /* prof_main.c, PS3_PROF_MAIN */

int main(int argc, char** argv)
{
#ifndef _WIN32
    /* Before any SDL init: no libusb HIDAPI backend. SDL re-enumerates its
     * devices every ~2 s from the event pump, reading every USB device's
     * config descriptor from sysfs (~450 ms here) with the joystick lock
     * held, and cellPadGetInfo2 on the main PPU thread waits on that lock:
     * a ~470 ms frame every 2.5 s (26/11, eu-stack of both threads). Pads
     * still come through hidraw/evdev. SDL_HIDAPI_LIBUSB=1 restores it. */
    setenv("SDL_HIDAPI_LIBUSB", "0", 0);
    log_pump_start();
#else
    /* Before any window: per-monitor DPI aware, or at 150% scaling SDL sees a
     * 1920x1080 screen as 1280x720 and Windows stretches the picture. */
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    /* No EcoQoS: the hot threads spin rather than sleep, and on a hybrid CPU
     * (Ryzen Z2: Zen 5 + Zen 5c) a throttled process lands them on the small
     * cores at low clocks. */
    { PROCESS_POWER_THROTTLING_STATE pt = { PROCESS_POWER_THROTTLING_CURRENT_VERSION,
                                            PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0 };
      SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof pt); }
#endif
    /* First of all the signal handlers, so it is the last in their chains. */
    port_crash_report_install();
    port_watch_emutls_start();
#ifdef INFAMOUS_COOP
    /* JOIN mode (online co-op in the host's world, docs/coop/REMOTE_SESSION.md): a thin client,
     * no ELF, no game. --join ip[:port], --join=..., or PS3RECOMP_COOP_JOIN (the panel's
     * "Conectar" starts the process again with it). */
    { const char* join = getenv("PS3RECOMP_COOP_JOIN");
      for (int i = 1; i < argc; i++) {
          if (!strcmp(argv[i], "--join")) join = i + 1 < argc ? argv[i + 1] : "";
          else if (!strncmp(argv[i], "--join=", 7)) join = argv[i] + 7;
      }
      if (join) return port_coop_join_main(argc, argv, join); }
#endif
    if (argc < 2) {
#ifdef INFAMOUS_COOP
        printf("usage: %s <PPU ELF>   |   %s --join <host ip[:port]>\n", argv[0], argv[0]);
#else
        printf("usage: %s <PPU ELF>\n", argv[0]);
#endif
        return 2;
    }

    /* The player's settings (user/settings.ini) become the environment the
     * port reads, below anything already set there (settings.h). First, so
     * that every getenv after this sees them. Only with a window: a headless
     * run (the tests, the benchmarks) stays what its own environment says,
     * whatever the player chose. */
    const char* vk_window = getenv("PS3RECOMP_VK_WINDOW");
    if (vk_window && vk_window[0] && vk_window[0] != '0') { port_settings* ps = port_settings_get();
      const int had = port_settings_load(ps, port_settings_path());
      port_settings_from_env(ps);
      port_settings_export(ps);
      modfmt::export_env(ps);   /* the Mod Manager mods' folders for the file layer (modfmt.cpp) */
      printf("[settings] %s %s: scale %d, voices %s, text %s, VSync %s\n",
             had ? "read" : "defaults, no", port_settings_path(), ps->scale, ps->voice, ps->text,
             ps->vsync ? "on" : "off");
      port_ui_init(argc, argv); }
    /* RT_ASPECT=auto and ASPECT=auto (the Ultrawide option, or play.sh) as
     * the monitor's shape, while no thread but the log pump runs. */
    port_resolve_aspect_auto();
#ifdef INFAMOUS_MOD_UPSCALE
    /* The temporal upscaler mod's renderer hooks, when [mods] upscale = 1
     * (or PS3RECOMP_MOD_UPSCALE=1), before the rsx and guest threads. */
    upscale_mod_init();
#endif

    /* inFAMOUS 2: the audio sync the main thread waits on comes from its Wwise
     * jobs' own throw_event, so a job must not also get a synthetic "job done"
     * from the chain -- lifted (SPURS_JOB_LIFTED_RAN) or, for one with no lift,
     * on the interpreter (SPU_JOB_INTERP). An environment override still wins. */
    env_default("SPU_JOB_INTERP", "1");
    env_default("SPURS_JOB_LIFTED_RAN", "1");
    /* The Wwise audio thread notifies its chain's job guard in bursts; a
     * notify on an open guard must be lost, as on hardware, or the chain runs
     * laps over descriptors the title is still writing (libs/spurs/cellSpurs.c). */
    env_default("SPURS_GUARD_CAP", "1");
    /* An idle SPU polls for work 200 us before it sleeps: the title hands
     * work over with its own atomics, which wake nobody, and a sleeping SPU
     * saw them only at its 1 ms timeout (libs/spurs/spurs_kernel.c). */
    env_default("SPURS_IDLE_SPIN_US", "200");
    /* Workload 0 (General: the job lists the main thread waits on in the
     * frame) first on every SPU, ahead of the title's 1 and 2. A quarter of
     * the main thread's job-list wait was its jobs queued while all five SPUs
     * ran other workloads. City soak, two alternating pairs: p99 33.6 ->
     * 27.7 ms, p99.9 63.8 -> 47.0 ms, frames over 40 ms 166 -> 56 a run, 1%
     * low 21.9 -> 28.9 fps (libs/spurs/spurs_kernel.c, SPURS_PRIO). */
    env_default("SPURS_PRIO", "0:1");
    /* The main PPU thread, rsx, rsx-record and the five SPURS SPUs each on a
     * physical core of their own, everything else on the other siblings
     * (runtime/platform/ps3_hot_pin.c; needs SMT and 8+ cores). Heavy area,
     * three alternating pairs: 87.6 -> 90.4 fps, job-list waits 12.9% ->
     * 9.7% of the main thread. PS3_HOT_PIN=0 turns it off. */
    env_default("PS3_HOT_PIN", "1");
    /* A Wwise job that ran and did not finish (the title had already refilled
     * its descriptor) gets no synthetic completion either: the WWS handlers
     * read one as a message and call through NULL. */
    env_default("SPURS_JC_NO_SYNTH", "1");
    /* The Edge vertex decompression (0x4448) and compression (0x99E8) kernels
     * in C (edge_kernels_native.c): in compare mode they matched the lifted
     * SPU code on ~2.5 million calls in the heavy area and New Marais, at
     * ~1.15 us a call against ~4.9. On now that the SPUs are one of the four
     * threads near their limit there. =0 runs the lifted code. The index
     * decompression kernel (0xC7B8) stays opt-in until it is compared in game. */
    env_default("PS3RECOMP_NATIVE_EDGE_DEC", "1");
    env_default("PS3RECOMP_NATIVE_EDGE_ENC", "1");
    /* New textures are built on the RSX thread beside the recording thread,
     * which gets only their first barrier: the GPU sees the same commands in
     * the same order. With it off (the 07/11 mission session), every new
     * texture waited for the whole queue: the 157 ms frame that streamed in
     * 727 textures spent 23 ms in 818 such waits, and the 62-105 ms frames
     * waited 26-43 ms behind pipeline builds on the recording thread
     * (sync_top=t_texture_create). Set explicitly so the log says which. */
    env_default("PS3RECOMP_BQ_TEXBUILD", "1");
    /* Its frames are built on the SPU: the FIFO parks at the end of what is
     * ready and the title patches the park with the rest. Wait at a park the
     * way the RSX does instead of following the write head. */
    env_default("GCM_PARK_PATIENCE_MS", "-1");
    /* The lighting composite waits on label 0x890, the frame number the SPU
     * lighting job writes when it is done: without the wait the RSX read
     * half-lit tiles. Bounded (GCM_SEMA_TIMEOUT_MS, 1 s) so a label nothing
     * writes cannot wedge the drain. */
    env_default("GCM_SEMA_ACQUIRE", "1");
    /* The GPU does the work of two SPU jobs, the ambient occlusion and the
     * lighting (native_passes.c); each falls back to the SPU on any frame the
     * GPU cannot do. =0 turns one off, =2 compares the GPU's result with the
     * SPU's instead. */
    /* RSX local memory write tracking (runtime/memory/guest_wtrack.h): a
     * texture whose pages nobody wrote is not hashed again. =2 verifies it
     * (hashes anyway and logs "[wtrack] MISSED"), =0 turns it off. Linux:
     * mprotect and SIGSEGV; Windows: VirtualProtect and a vectored handler. */
    env_default("PS3RECOMP_WTRACK", "1");
    env_default("PS3RECOMP_NATIVE_SSAO", "1");
    env_default("PS3RECOMP_NATIVE_LIGHTING", "1");
    /* Before any SPU runs: it may gate lifted SPU functions. */
    port_native_passes_init();

#ifdef _WIN32
#pragma comment(lib, "winmm.lib")
    /* 1 ms timer resolution. The default granularity is about 15.6 ms, which
     * inflates every shorter wait the title makes and throttles the whole
     * thing. POSIX timers are already fine-grained. */
    timeBeginPeriod(1);
    setvbuf(stdout, NULL, _IONBF, 0);   /* unbuffered: do not lose prints on a kill */
    setvbuf(stderr, NULL, _IONBF, 0);   /* the freeze of 25/11 left its cause in a stderr buffer */
#endif

    printf("=== ps3recomp game runner ===\n");

    if (!alloc_guest_vm()) {
        fprintf(stderr, "ERROR: could not allocate the guest address space\n");
        return 1;
    }

    /* PS3RECOMP_SPU_REPLAY=<file>: run a stuck SPURS job dumped by
     * SPU_DUMP_STUCK (work/play.sh sets it) with its lift and on the
     * interpreter, report both, and exit. Guest memory is empty here: a job
     * that DMAs more than its staged inputs reads zeros. */
    if (const char* replay = getenv("PS3RECOMP_SPU_REPLAY")) {
        return spu_workload_replay_stuck(replay) == 0 ? 0 : 1;
    }

    /* Paths first, before anything that may start a thread: setenv racing a
     * getenv on another thread is undefined in glibc. derive_vfs_root needs only
     * the path. */
    derive_vfs_root(argv[1]);
    sync_sys_fs_root();
    printf("[boot] VFS root: %s\n", ppu_vfs_root);
    /* Without it cellGame reports the placeholder title id BLES00000. */
    {
        char sfo[1100];
        snprintf(sfo, sizeof sfo, "%s/PS3_GAME/PARAM.SFO", ppu_vfs_root);
        cellGame_init_from_paramsfo(sfo);
    }

    /* inFAMOUS 2 installs to /dev_hdd0 on its first boot: keep that beside the
     * disc tree, not inside it (the parent taken lexically -- "../" would
     * resolve through a symlinked disc dir). Firmware reads (/dev_flash) come
     * from RPCS3's install of the user's own PUP, Flatpak or native; on
     * Windows, where RPCS3 keeps it beside rpcs3.exe, from a dev_flash beside
     * the disc tree. The environment wins for both. */
    if (!getenv("PS3_HDD0_ROOT")) {
        static char hdd0[1024];
        snprintf(hdd0, sizeof hdd0, "%s", ppu_vfs_root);
        char* slash = strrchr(hdd0, '/');
        if (slash && slash != hdd0) *slash = 0; else snprintf(hdd0, sizeof hdd0, ".");
        strncat(hdd0, "/hdd0", sizeof hdd0 - strlen(hdd0) - 1);
#ifdef _WIN32
        if (_mkdir(hdd0) != 0 && errno != EEXIST)
            fprintf(stderr, "[boot] WARNING: cannot create %s (%s)\n", hdd0, strerror(errno));
        _putenv_s("PS3_HDD0_ROOT", hdd0);
#else
        if (mkdir(hdd0, 0755) != 0 && errno != EEXIST)
            fprintf(stderr, "[boot] WARNING: cannot create %s (%s)\n", hdd0, strerror(errno));
        setenv("PS3_HDD0_ROOT", hdd0, 1);
#endif
    }
#ifdef _WIN32
    if (!getenv("PS3_DEV_FLASH")) {
        static char flash[1024];
        snprintf(flash, sizeof flash, "%s", ppu_vfs_root);
        char* slash = strrchr(flash, '/');
        if (slash && slash != flash) *slash = 0; else snprintf(flash, sizeof flash, ".");
        strncat(flash, "/dev_flash", sizeof flash - strlen(flash) - 1);
        const DWORD at = GetFileAttributesA(flash);
        if (at != INVALID_FILE_ATTRIBUTES && (at & FILE_ATTRIBUTE_DIRECTORY))
            _putenv_s("PS3_DEV_FLASH", flash);
    }
#else
    if (!getenv("PS3_DEV_FLASH") && getenv("HOME")) {
        static const char* rel[] = { ".var/app/net.rpcs3.RPCS3/config/rpcs3/dev_flash",
                                     ".config/rpcs3/dev_flash" };
        static char flash[1024];
        for (unsigned i = 0; i < sizeof rel / sizeof rel[0]; i++) {
            struct stat st;
            snprintf(flash, sizeof flash, "%s/%s", getenv("HOME"), rel[i]);
            if (stat(flash, &st) == 0 && S_ISDIR(st.st_mode)) {
                setenv("PS3_DEV_FLASH", flash, 1);
                break;
            }
        }
    }
#endif
    printf("[boot] /dev_hdd0 -> %s, /dev_flash -> %s\n",
           getenv("PS3_HDD0_ROOT"), getenv("PS3_DEV_FLASH") ? getenv("PS3_DEV_FLASH") : "(runtime default)");

    uint32_t entry = ppu_load_elf(argv[1]);
    if (!entry) {
        fprintf(stderr, "ERROR: could not load %s\n", argv[1]);
        return 1;
    }

    modpatch::on_elf_loaded(argv[1]);   /* mods' data patches (modpatch.cpp): the ELF is in memory, no guest code ran yet */

    ppu_recomp_register();   /* lifted function table -> address map */
    ps3_load_prx_modules();  /* this game's lifted system PRX, if it has any */
    ppu_hle_init();          /* firmware import NID -> HLE handlers */
    ppu_sysprx_register();   /* boot-critical CRT */
    ppu_fs_register();       /* cellFs over the game directory */
    lv2_init_syscalls();     /* the lv2 syscall table */
    re_trace_init();         /* after every registration, so its hooks win */
    port_crash_report_ready();   /* the crash report can name guest functions */

    /* Install the guest-callback hook, then start the frame clock. It no-ops
     * until the title registers its vblank and flip handlers during init. */
    g_ps3_guest_caller = harness_guest_caller;
    /* SDL's pad and audio up on this thread, before the rsx and guest
     * threads -- and after every setenv above: the init starts SDL's own
     * hotplug threads. */
    port_sdl_preinit();
    CreateThread(NULL, 4u * 1024 * 1024, frame_clock, NULL, 0, NULL);
#ifdef INFAMOUS_COOP
    port_split_wait_shape();   /* co-op split screen: the halves' shape from the real window */
    coop_start();
    port_coop_boot();          /* online co-op: the friend's pad on port 1; PS3RECOMP_COOP_HOST hosts */
#else
    if (const char* m = getenv("PS3RECOMP_COOP_MODE"))
        if (*m) fprintf(stderr, "[coop] PS3RECOMP_COOP_MODE=%s, but this build has no co-op mod "
                                "(configure with -DINFAMOUS_COOP=ON)\n", m);
#endif
#ifndef _WIN32
    { pthread_t sw; if (pthread_create(&sw, NULL, stall_watch, NULL) == 0) pthread_detach(sw); }
#endif
    port_ui_wait_start();

    printf("\n[boot] dispatching entry OPD 0x%08X (stack top 0x%08X)\n\n",
           entry, STACK_TOP);

    port_prof_main_start();   /* this thread runs the guest main thread */
    int rc = ppu_run(entry, STACK_TOP);
    printf("\n[boot] ppu_run returned %d (entry function unwound)\n", rc);

    /* A title that called sys_process_exit never reaches this line: that path
     * ends in the host exit(). Getting here means the entry function returned
     * instead, so hand back the status the guest published if it published
     * one. Returning a hardcoded 0 would report success for a run that never
     * got anywhere. */
    return g_sys_process_exit_called ? (int)g_sys_process_exit_code : 0;
}

