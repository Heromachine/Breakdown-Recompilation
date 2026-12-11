/**
 * Manual function overrides and ICALL diagnostics
 *
 * This file provides:
 *   - recomp_lookup_manual()  : intercept specific Xbox VAs with hand-written code
 *   - recomp_icall_fail_log() : log when an indirect call target can't be resolved
 *   - ICALL trace ring buffer  : globals used by the RECOMP_ICALL macro
 *
 * The recomp pipeline generates an auto-dispatch table (recomp_lookup) that
 * resolves most function addresses. recomp_lookup_manual() is called FIRST,
 * giving you a chance to override any function with a custom implementation.
 *
 * Common reasons to add manual overrides:
 *   - Trace a function to understand call flow (wrap the generated version)
 *   - Fix a function the lifter translated incorrectly
 *   - Stub out a function that crashes (return early, set eax to a safe value)
 *   - Redirect a function to a native implementation (e.g., skip CRT init)
 *   - Intercept D3D/audio calls for custom rendering or sound
 */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
/* The host controller layer (xboxrecomp src/input) behind the XInput
 * overrides below. Included before recomp_funcs.h: it pulls in windows.h, and
 * the register-alias macros that header defines (eax, esp, ...) must not be in
 * force while the Windows headers are parsed. */
#include "xinput_xbox.h"
#include "d3d8_mods.h"
#include "mouse_keyboard.h"
/* Needed for the eax/ecx/esi/... -> g_eax/g_ecx/g_esi/... register-alias
 * macros in recomp_types.h, which are gated behind this define (same as
 * every generated recomp_NNNN.c chunk file) -- required for the
 * sub_001DA7DB override below to use the same register names as the
 * translation it replaces. */
#define RECOMP_GENERATED_CODE
#include "recomp/gen/recomp_funcs.h"

/* ── ICALL trace ring buffer ───────────────────────────────── */

/*
 * These globals are written by the RECOMP_ICALL macro (defined in
 * recomp_types.h) every time an indirect call is dispatched. When a
 * crash occurs, the VEH handler or recomp_icall_fail_log() can dump
 * the last 16 call targets to help you trace what happened.
 *
 * The runtime owns them: xbox_kernel defines all three in
 * src/kernel/xbox_memory_layout.c, and recomp_types.h declares them extern.
 * Declare, do not define -- a definition here as well is a duplicate symbol,
 * and a project copied from this template failed to link on all three:
 *
 *   xbox_memory_layout.obj : error LNK2005: g_icall_count already defined
 *                            in recomp_manual.obj
 */
extern volatile uint32_t g_icall_trace[16];
extern volatile uint32_t g_icall_trace_idx;
extern volatile uint64_t g_icall_count;

typedef void (*recomp_func_t)(void);

/* ── Register state (defined in xbox_memory_layout.c) ──────── */
/* g_eax, g_esp, g_xbox_mem_offset, recomp_func_t all come from the
 * recomp_funcs.h/recomp_types.h include above -- redeclaring g_eax/g_esp
 * without RECOMP_TLS here used to conflict with that (storage-class
 * mismatch), so those two are gone; keep using them exactly as before,
 * they're still in scope. */

/* ── Manual function overrides ─────────────────────────────── */

/*
 * sub_001A81DA override -- REVERTED (2026-09-02).
 *
 * Was: a hand-written body that added 24 to g_esp and returned normally,
 * to suppress the reboot this function performs so boot could be observed
 * further. Verified wrong: xbox_HalReturnToFirmware (src/kernel/kernel_hal.c,
 * xboxrecomp-fork) already calls ExitProcess(0) and never returns -- that
 * is correct emulation of real hardware, not a bug. The override made a
 * genuinely no-return function return into a caller chain that was never
 * written expecting control back, and that produced a WORSE failure than
 * the clean exit it replaced: ordinals 277/294 (RtlEnterCriticalSection /
 * RtlLeaveCriticalSection) ping-ponged on stale return addresses
 * (0x1A9B43 / 0x1AA0F4) until Wine reported a stack overflow.
 *
 * Root cause of the reboot itself (still real, still open, tracked on
 * HeroLab): sub_001A80B7 (asm at 0x001A80B7) scans a one-entry function-
 * pointer table at guest VA 0x00227724 -- if [0x227724] is non-zero it
 * calls that pointer directly (0x001A80EA: `call dword ptr [ecx]`), else
 * it falls through to sub_001ADCD7 with path=NULL, which lands in this
 * function, which unconditionally calls HalReturnToFirmware(2). Full-binary
 * grep of tools/disasm/output/asm/text.asm (both the address literal and
 * its raw LE bytes `24 77 22 00`) shows nothing in Breakdown's own code
 * ever writes that slot -- so on any run through our recomp it is always
 * empty and this path is always taken. Whatever registers a device there
 * on real hardware (kernel-side driver init, or an XDK CRT-startup routine
 * not yet recovered by disasm) is not implemented in xboxrecomp's kernel
 * bridge. That's a real emulation gap, but implementing a fake device
 * registration to force a specific outcome would be worse than this
 * revert -- it would need to be correct, not a guess, and no evidence
 * currently points at what device or from where. Left as a stub-free
 * generated function; do not re-add an override without new evidence.
 */

/*
 * sub_001DA7DB override -- direct replacement (2026-09-04), not a
 * recomp_lookup_manual() redirect: this function is defined here under its
 * real name, and --exclude-manual (regenerate.sh) skips generating the
 * auto-translated version, so every existing call site and vtable/dispatch
 * entry that already references sub_001DA7DB links straight to this one.
 *
 * WHY: the original guest code (0x001DA7DB-0x001DA84D) is an APU per-voice
 * "kick and wait for hardware to acknowledge" handshake:
 *
 *   eax = MEM32(esi);  eax = MEM32(eax*4 + 0x1DB440);   // per-voice-type
 *                                                        // register address,
 *                                                        // via a lookup table
 *   MEM8(eax - 0x13FFEF5) = 2;                           // kick: set busy bit
 *   ecx = MEM8(eax - 0x13FFEF5) & 2;                     // read it back
 *   while (ecx) ;                 // <-- THE BUG: re-tests the REGISTER
 *                                  //     captured by the read above, never
 *                                  //     re-reading memory. This can only
 *                                  //     ever execute 0 or 1 extra
 *                                  //     iterations on real hardware,
 *                                  //     because the MMIO write is
 *                                  //     synchronously acknowledged by the
 *                                  //     APU before software's very next
 *                                  //     instruction reads it back.
 *
 * This runtime has no such latency: the write and the read-back are two
 * back-to-back MEM8 macro calls with nothing in between, so no background
 * "hardware" thread (see MCPX_ACK / MCPX_IDLE, xboxrecomp-fork's
 * xbox_memory_layout.c) can ever win the race to clear the bit first --
 * every single call captures the bit as freshly-set-2, and `while(ecx)`
 * spins on that stale captured value forever. Confirmed live: gdb RIP
 * sampling on the actually-stuck thread pointed straight at this loop
 * (0x140996398, addr2line -> sub_001DA7DB, recomp_0011.c:46939), and every
 * one of the candidate hardware-register addresses read back 0x00 moments
 * later -- the MCPX_ACK background thread WAS clearing them, just never
 * fast enough to matter, because there was never a real window for it to
 * act in. HeroLab, Xbox Recompiler project, task tracked 2026-09-04.
 *
 * This override is the SAME translation the lifter already produces
 * (copied verbatim from a clean regen of recomp_0011.c to guarantee ABI
 * fidelity -- same PUSH32/POP32 simulated-stack sequence, same callee
 * calling conventions), with exactly one change: the dead self-loop
 * (`if (TEST_NZ(_fa, _fb)) goto loc_001DA811;`) is removed. Proceeding
 * unconditionally after the read-back is the correct emulation of what
 * real hardware actually guarantees at this point, not a guess -- the
 * loop could never do anything else useful even if left in, since it does
 * not re-read memory on any iteration.
 */
void sub_001DA7DB(void)
{
    uint32_t ebp;
    int _flags = 0; /* fallback flag var */
    uint32_t _fa = 0, _fb = 0;
    int32_t _fas = 0, _fbs = 0;
    (void)_flags; (void)_fa; (void)_fb; (void)_fas; (void)_fbs;

    PUSH32(esp, ebp);
    ebp = esp;
    g_ebp = ebp; /* publish frame for frameless callees */
    PUSH32(esp, ecx);
    PUSH32(esp, ecx);
    MEM32(ebp + -4) = MEM32(ebp + -4) & 0;
    PUSH32(esp, esi);
    esi = ecx;
    ecx = ebp + -8;
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001DA7EFu); sub_001D12F0(); /* call 0x001D12F0 */

    eax = MEM32(esi);
    eax = MEM32(eax * 4 + 0x1DB440);
    MEM8(eax + -20971253) = 2;
    eax = MEM32(esi);
    eax = MEM32(eax * 4 + 0x1DB440);
    SET_LO8(ecx, MEM8(eax + -20971253));
    SET_LO8(ecx, LO8(ecx) & 2);

    /* Original self-loop removed here -- see comment above. */

    ecx = MEM32(esi + 0x1C);
    MEM32(eax + -20971264) = ecx;
    _fa = (uint32_t)(MEM32(esi)) & 0xFFFFFFFFu; _fb = (uint32_t)(1) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb);
    if (CMP_NE(_fa, _fb)) goto loc_001DA82B;

    eax = MEM32(esi + 0x28);
    MEM32(0xFEC0017Cu) = eax;

loc_001DA82B: ;
    eax = 0; /* xor self */
    SET_LO8(eax, MEM8(esi + 0x24));
    PUSH32(esp, 1);
    PUSH32(esp, 1);
    ecx = esi;
    PUSH32(esp, eax);
    eax = 0; /* xor self */
    SET_LO8(eax, MEM8(esi + 0x25));
    PUSH32(esp, eax);
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001DA842u); sub_001DA5E5(); /* call 0x001DA5E5 */

    ecx = ebp + -8;
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001DA84Au); sub_001D1312(); /* call 0x001D1312 */

    POP32(esp, esi);
    esp = ebp;
    POP32(esp, ebp); /* leave */
    esp += 4; return; /* ret */
}

/*
 * sub_001D3FD9 override -- direct replacement (2026-09-04), same pattern
 * and precedent as sub_001DA7DB above: defined here under its real name,
 * and --exclude-manual (regenerate.sh) skips generating the auto-translated
 * version, so every call site and vtable/dispatch entry that references
 * sub_001D3FD9 links straight to this one (also re-registered in
 * recomp_lookup_manual() below for the ICALL/indirect-dispatch path --
 * see the comment there).
 *
 * WHY: this is the hot-spin blocker found while boot investigation got
 * past NuSoundStream init (~28k kernel calls in, no crashes, most worker
 * threads genuinely asleep). Live gdb RIP sampling on the one thread
 * pinned at ~100% CPU pointed at the loop at guest 0x001D4140-0x001D4143
 * (asm: tools/disasm/output/asm/DSOUND.asm, DSOUND section):
 *
 *   0x001D4136  add  ebx, 0x810
 *   0x001D413E  mov  dword ptr [ebx], eax     ; eax == 3 here (push 3; pop eax
 *                                              ;   earlier in this function)
 *   0x001D4140  cmp  dword ptr [ebx], 0
 *   0x001D4143  jne  0x1d4140                 ; spin until hardware zeroes it
 *
 * This is an APU DMA "kick and wait for hardware to consume the command"
 * handshake, structurally the same idea as sub_001DA7DB's per-voice kick,
 * but NOT the same fix category as MCPX_ACK/MCPX_IDLE/NV2A_ACK (xboxrecomp-
 * fork's xbox_memory_layout.c): those tables cover fixed MMIO addresses.
 * Here the polled address is dynamic guest HEAP memory -- a live register
 * dump of the stuck thread showed the polled address around guest VA
 * 0x010E8810 (heap range 0x00F80000-0x04000000), with rax holding
 * g_xbox_mem_offset (0x10000) confirming it's a heap access, not MMIO. The
 * static offset tables cannot address a per-allocation dynamic location
 * like this, so option A (a manual override removing the dead loop) is
 * used instead of trying to extend those tables -- option B, an actual
 * APU/DMA command-queue model reacting to the write and clearing the word
 * asynchronously, is the correct long-term fix but out of scope here.
 *
 * Unlike sub_001DA7DB's loop, this one DOES re-read memory every
 * iteration (`cmp dword ptr [ebx], 0` reads fresh each time, it is not
 * testing a stale captured register) -- so this is not the same bug
 * pattern of a translation artifact. It is real: the guest wrote a
 * command word (3) into what would be an APU DMA command ring/mailbox
 * slot and is legitimately waiting for the audio hardware to consume and
 * clear it. This runtime has no APU model, so nothing will ever clear
 * that word, and the wait never terminates. Real hardware clears it
 * (analogous to the MCPX kick/ack cases already documented above) --
 * proceeding unconditionally past this point is standing in for that
 * hardware behavior, not skipping something guest software depends on
 * seeing loop.
 *
 * This override is the SAME translation the lifter already produces
 * (copied verbatim from a clean regen of recomp_0011.c, sub_001D3FD9, to
 * guarantee ABI fidelity -- same PUSH32/POP32 simulated-stack sequence,
 * same callee calling conventions), with exactly one change: the dead
 * self-loop at loc_001D4140 (`if (CMP_NE(_fa, _fb)) goto loc_001D4140;`)
 * is removed, falling through to loc_001D4145 unconditionally.
 */
void sub_001D3FD9(void)
{
    uint32_t ebp;
    int _flags = 0; /* fallback flag var */
    uint32_t _fa = 0, _fb = 0;
    int32_t _fas = 0, _fbs = 0;
    (void)_fa; (void)_fb; (void)_fas; (void)_fbs;

loc_001D3FD9: ;
    PUSH32(esp, ebp);
    ebp = esp;
    g_ebp = ebp; /* publish frame for frameless callees */
    esp = esp - 0x1C;
    PUSH32(esp, ebx);
    PUSH32(esp, esi);
    PUSH32(esp, edi);
    edi = ecx;
    eax = MEM32(edi + 8);
    eax = MEM32(eax + 0x10);
    ebx = MEM32(eax);
    eax = MEM32(ebx + 0x80C);
    eax = eax + MEM32(ebx + 0x804);
    ecx = MEM32(edi + 0x20);
    esi = ebx + eax * 4 + 0x818;
    eax = MEM32(esi);
    eax--;
    eax = eax << 5;
    eax = eax + 0x28;
    _fa = (uint32_t)(ecx) & 0xFFFFFFFFu; _fb = (uint32_t)(ecx) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test ecx, ecx (32-bit) */
    MEM32(ebp + -20) = edi;
    MEM32(ebp + -16) = eax;
    if (TEST_Z(_fa, _fb)) goto loc_001D4022; /* je: equal / zero */

loc_001D4015: ;
    PUSH32(esp, ecx);
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001D401Bu); sub_001D3DE2(); /* call 0x001D3DE2 */

loc_001D401B: ;
    MEM32(edi + 0x20) = MEM32(edi + 0x20) & 0;
    eax = MEM32(ebp + -16);

loc_001D4022: ;
    PUSH32(esp, 1);
    PUSH32(esp, eax);
    PUSH32(esp, 0x626F5344);
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001D402Fu); sub_001D3D7A(); /* call 0x001D3D7A */

loc_001D402F: ;
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(eax) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test eax, eax (32-bit) */
    MEM32(edi + 0x20) = eax;
    if (TEST_NZ(_fa, _fb)) goto loc_001D4040; /* jne: not equal / not zero */

loc_001D4036: ;
    eax = 0x8007000Eu;
    goto loc_001D4147;

loc_001D4040: ;
    PUSH32(esp, MEM32(esi + 4));
    ecx = MEM32(edi + 8);
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001D404Bu); sub_001D9672(); /* call 0x001D9672 */

loc_001D404B: ;
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(eax) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test eax, eax (32-bit) */
    if (TEST_S(_fas, _fbs)) goto loc_001D4147; /* jl: less (signed <) */

loc_001D4053: ;
    eax = ebx + 0x818;
    MEM32(ebp + -4) = eax;
    eax = MEM32(ebp + -16);
    eax = eax + esi;
    MEM32(ebp + -8) = eax;
    eax = ebp + -28;
    PUSH32(esp, eax);
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001D406Du); sub_001D97C3(); /* call 0x001D97C3 */

loc_001D406D: ;
    eax = MEM32(esi);
    PUSH32(esp, 0);
    PUSH32(esp, MEM32(ebp + -8));
    eax = eax << 3;
    PUSH32(esp, eax);
    PUSH32(esp, MEM32(ebp + -8));
    eax = ebp + -28;
    PUSH32(esp, eax);
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001D4084u); sub_001D97F0(); /* call 0x001D97F0 */

loc_001D4084: ;
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(eax) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test eax, eax (32-bit) */
    if (CMP_LE(_fas & _fbs, 0)) goto loc_001D4094; /* jle: less or equal (signed <=) */

loc_001D4088: ;
    eax = eax & 0xFFFF;
    eax = eax | 0x80070000u;
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(eax) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test eax, eax (32-bit) */

loc_001D4094: ;
    if (TEST_S(_fas, _fbs)) goto loc_001D4147; /* jl: less (signed <) */

loc_001D409A: ;
    MEM32(ebp + -12) = MEM32(ebp + -12) & 0;
    _fa = (uint32_t)(MEM32(esi)) & 0xFFFFFFFFu; _fb = (uint32_t)(0) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* cmp MEM32(esi), 0 (32-bit) */
    if (CMP_BE(_fa, _fb)) goto loc_001D4122; /* jbe: below or equal (unsigned <=) */

loc_001D40A3: ;
    eax = MEM32(ebp + -8);
    MEM32(ebp + -8) = eax;
    edi = esi + 8;

loc_001D40AC: ;
    PUSH32(esp, 0);
    PUSH32(esp, MEM32(ebp + -4));
    PUSH32(esp, MEM32(edi + 4));
    PUSH32(esp, MEM32(ebp + -4));
    PUSH32(esp, MEM32(ebp + -8));
    g_ebp = ebp; /* frame stays current across calls */
    PUSH32(esp, 0x001D40BFu); sub_001D97F0(); /* call 0x001D97F0 */

loc_001D40BF: ;
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(eax) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test eax, eax (32-bit) */
    if (CMP_LE(_fas & _fbs, 0)) goto loc_001D40CF; /* jle: less or equal (signed <=) */

loc_001D40C3: ;
    eax = eax & 0xFFFF;
    eax = eax | 0x80070000u;
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(eax) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* test eax, eax (32-bit) */

loc_001D40CF: ;
    if (TEST_S(_fas, _fbs)) goto loc_001D4147; /* jl: less (signed <) */

loc_001D40D1: ;
    eax = MEM32(edi + 4);
    MEM32(ebp + -4) = MEM32(ebp + -4) + eax;
    eax = MEM32(ebp + -20);
    ecx = MEM32(eax + 0xC);
    ecx = MEM32(ecx + 4);
    MEM32(edi + 0x10) = MEM32(edi + 0x10) + 0xFE836000u;
    MEM32(ebp + -8) = MEM32(ebp + -8) + 8;
    ecx = ecx - 0x17C6818;
    MEM32(edi) = MEM32(edi) + ecx;
    ecx = 0xFFA0BE7Au;
    ecx = ecx - MEM32(ebx + 0x804);
    edi = edi + 0x20;
    ecx = ecx << 2;
    MEM32(edi + -24) = MEM32(edi + -24) + ecx;
    eax = MEM32(eax + 8);
    eax = MEM32(eax + 0x14);
    eax = eax - 0xC000;
    MEM32(edi + -8) = MEM32(edi + -8) + eax;
    MEM32(ebp + -12) = MEM32(ebp + -12) + 1;
    eax = MEM32(ebp + -12);
    _fa = (uint32_t)(eax) & 0xFFFFFFFFu; _fb = (uint32_t)(MEM32(esi)) & 0xFFFFFFFFu;
    _fas = (int32_t)(int32_t)(_fa); _fbs = (int32_t)(int32_t)(_fb); /* cmp eax, MEM32(esi) (32-bit) */
    if (CMP_B(_fa, _fb)) goto loc_001D40AC; /* jb: below (unsigned <) */

loc_001D411F: ;
    edi = MEM32(ebp + -20);

loc_001D4122: ;
    ecx = MEM32(ebp + -16);
    edi = MEM32(edi + 0x20);
    eax = ecx;
    ecx = ecx >> 2;
    memcpy((void*)XBOX_PTR(edi), (void*)XBOX_PTR(esi), ecx * 4);
    esi += ecx * 4; edi += ecx * 4; ecx = 0; /* rep movsd */
    ecx = eax;
    PUSH32(esp, 3);
    POP32(esp, eax);
    ecx = ecx & eax;
    ebx = ebx + 0x810;
    memcpy((void*)XBOX_PTR(edi), (void*)XBOX_PTR(esi), ecx);
    esi += ecx; edi += ecx; ecx = 0; /* rep movsb */
    MEM32(ebx) = eax;

    /* Original self-loop removed here -- see comment above. */

loc_001D4145: ;
    eax = 0; /* xor self */

loc_001D4147: ;
    POP32(esp, edi);
    POP32(esp, esi);
    POP32(esp, ebx);
    esp = ebp;
    POP32(esp, ebp); /* leave */
    esp += 8; return; /* ret 4 */

}

/* ── Controller input: the XDK XInput API, on the host controller ───────
 *
 * XInput on the Xbox is not a kernel export. It is XDK library code linked
 * into the XPP section, and it talks to the USB host controller, which this
 * runtime does not emulate. The device-type tables it maintains never
 * change, so the title's XGetDeviceChanges never reports a pad and the title
 * screen waits for a Start press forever.
 *
 * These replace the six entry points Breakdown's pad layer calls
 * (sub_0018C5A0, once a frame) with the host controller layer in xboxrecomp's
 * src/input: a real controller through XInput, or on port 0 the keyboard
 * stand-in or an XBOXRECOMP_PAD_SCRIPT when none is attached. The addresses
 * and the stdcall argument sizes (from each original's `ret`) were read from
 * the retail XBE. XInitDevices is left alone: the title never sees what it sets
 * up, since every call that would read it is replaced here. The memory-unit
 * path (sub_0019D180) goes through XGetDeviceChanges too and simply never sees
 * a unit, so XMountMU/XUnmountMU are never reached.
 *
 * Layouts (XDK), confirmed against the offsets the pad layer itself reads:
 *   XINPUT_STATE        DWORD dwPacketNumber; XINPUT_GAMEPAD Gamepad (18 bytes:
 *                       WORD wButtons, BYTE bAnalogButtons[8], SHORT sThumbLX,
 *                       sThumbLY, sThumbRX, sThumbRY)
 *   XINPUT_CAPABILITIES BYTE SubType; WORD Reserved; XINPUT_GAMEPAD In at +4;
 *                       XINPUT_RUMBLE Out at +22
 *   XINPUT_FEEDBACK     DWORD dwStatus; HANDLE hEvent; BYTE Reserved[58];
 *                       XINPUT_RUMBLE at +66 (the pad layer zeroes +0xD2/+0xD4
 *                       of a record whose feedback starts at +0x90)
 */

#define BD_XDEVICE_TYPE_GAMEPAD  0x00203DD4u    /* XPP device-type table */
#define BD_PAD_HANDLE_BASE       0x58490000u    /* handle = base + port; only
                                                 * these overrides look inside */
#define BD_ERROR_INVALID_HANDLE        6u
#define BD_ERROR_DEVICE_NOT_CONNECTED  0x48Fu
#define BD_ERROR_IO_PENDING            0x3E5u

static int bd_pad_port(uint32_t handle)
{
    uint32_t port = handle - BD_PAD_HANDLE_BASE;
    return port < XBOX_MAX_CONTROLLERS ? (int)port : -1;
}

/* BOOL XGetDeviceChanges(PXPP_DEVICE_TYPE, PDWORD pdwInsertions,
 *                        PDWORD pdwRemovals) -- ret 0xC */
void sub_00204CDD(void)
{
    uint32_t type = MEM32(esp + 4), p_ins = MEM32(esp + 8), p_rem = MEM32(esp + 12);
    uint32_t ins = 0, rem = 0;

    if (type == BD_XDEVICE_TYPE_GAMEPAD) {
        /* Ports already reported present. A pad attached at boot is an
         * insertion on the first call, as on the console. */
        static uint32_t reported;
        uint32_t now = (uint32_t)xbox_InputConnectedMask() & 0xF;
        ins = now & ~reported;
        rem = reported & ~now;
        reported = now;
        if (ins | rem)
            fprintf(stderr, "[INPUT] XGetDeviceChanges: gamepad ports inserted 0x%X "
                    "removed 0x%X\n", ins, rem);
    }
    MEM32(p_ins) = ins;
    MEM32(p_rem) = rem;
    eax = (ins | rem) != 0;
    esp += 4 + 12;
}

/* HANDLE XInputOpen(PXPP_DEVICE_TYPE, DWORD dwPort, DWORD dwSlot,
 *                   PXINPUT_POLLING_PARAMETERS) -- ret 0x10 */
void sub_002051FF(void)
{
    uint32_t type = MEM32(esp + 4), port = MEM32(esp + 8), slot = MEM32(esp + 12);

    eax = 0;   /* NULL: no device there */
    if (type == BD_XDEVICE_TYPE_GAMEPAD && port < XBOX_MAX_CONTROLLERS
            && slot == 0 /* XDEVICE_NO_SLOT */
            && ((xbox_InputConnectedMask() >> port) & 1))
        eax = BD_PAD_HANDLE_BASE + port;
    fprintf(stderr, "[INPUT] XInputOpen(port %u) -> 0x%08X\n", port, eax);
    esp += 4 + 16;
}

/* VOID XInputClose(HANDLE) -- ret 4 */
void sub_00205255(void)
{
    esp += 4 + 4;
}

/* DWORD XInputGetCapabilities(HANDLE, PXINPUT_CAPABILITIES) -- ret 8 */
void sub_00205261(void)
{
    uint32_t handle = MEM32(esp + 4), p = MEM32(esp + 8), i;
    int port = bd_pad_port(handle);

    if (port < 0) {
        eax = BD_ERROR_INVALID_HANDLE;
    } else if (!((xbox_InputConnectedMask() >> port) & 1)) {
        eax = BD_ERROR_DEVICE_NOT_CONNECTED;
    } else {
        for (i = 0; i < 26; i++)
            MEM8(p + i) = 0;
        MEM8(p) = 1;                       /* XINPUT_DEVSUBTYPE_GC_GAMEPAD */
        MEM16(p + 4) = 0x00FF;             /* all eight digital buttons */
        for (i = 0; i < 8; i++)
            MEM8(p + 6 + i) = 0xFF;        /* 8-bit analog buttons */
        for (i = 0; i < 4; i++)
            MEM16(p + 14 + 2 * i) = 0xFFFF;  /* full-resolution sticks */
        MEM16(p + 22) = 0xFFFF;            /* both rumble motors */
        MEM16(p + 24) = 0xFFFF;
        eax = 0;
    }
    esp += 4 + 8;
}

/* ── Pickup trace ──
 *
 * XBOXRECOMP_PICKUP_TRACE=1 logs, under [PICKUP], what the title's scripts do
 * while a character uses an object: every behaviour state change by routine
 * name, each distinct native call and its arguments while the state is an
 * Access or mis routine, changes in the item table, and face button presses.
 * Native arguments are raw script stack words. Called from anchored inserts in
 * front of the behaviour controller 0x0005EDE0 and the native dispatch
 * 0x00096CE0: see apply_spin_fixes.py. */
#define TRACE_GUEST_OK(a) ((a) >= 0x1000u && (a) < 0x4000000u)
#define TRACE_CTX_MAX 128
static void ram_snapshot_on_respawn(uint32_t ctx, const char *name);
#define TRACE_ITEMS 350
#define TRACE_ITEM_BASE 0x003827C0u
#define TRACE_ITEM_STRIDE 0x488u
#define TRACE_SEEN_MAX 512

static struct { uint32_t ctx; int state; int access; int scene; } g_trace_ctx[TRACE_CTX_MAX];
static uint32_t g_trace_items[TRACE_ITEMS][3];
static uint32_t g_trace_seen[TRACE_SEEN_MAX];
static int g_trace_nseen;

static volatile DWORD g_behaviour_ms;   /* the last time any behaviour script ran */
static volatile DWORD g_camera_ms;      /* the last time the character camera ran */
static volatile DWORD g_game_over_ms;   /* the last time the GAME OVER menu's update ran */
static volatile uint32_t g_player_ctx;  /* the controller last seen in Access_Start */

/* Fast pickups (Mods menu). The player's use of an object is one behaviour state
 * per object. An item it holds goes 1, 2, then 3, where the script polls for X;
 * X makes it 4. Only states seen used for a pickup are listed, because buttons
 * and keypads pass through the same item states, and routine names don't say
 * what an object is: soda runs "cannedjuice_gasmask2", rations "..._juice", an
 * MP5 and its ammo "shutter_switch0", later MP5 ammo "controllpanel_body", the
 * pistol "hand_granade0" and its ammo "airlock0". MP5 ammo under 530 goes 1, 5, 6,
 * 7 with a timed hold in 6, so only the time step shortens it; it never waits in 3.
 */
static volatile uint32_t g_fast_ctx;

static int fast_pickup_state(int state)
{
    return state == 530 || state == 532 || state == 538 || state == 539
        || state == 542 || state == 547;
}

static int fast_pickup_percent(void)
{
    return d3d8_mods_get(D3D8_MOD_FAST_PICKUPS);
}

/* Native 0x1A4 turned out not to change any timing, so the speed comes from the
 * title's frame time step, 0x00059960, which motions and behaviour timers read.
 * It is shared, so everything that reads it runs fast during a listed pickup. */
double breakdown_time_scale(void)
{
    return g_fast_ctx ? (double)fast_pickup_percent() / 100.0 : 1.0;
}

static int pickup_trace_on(void)
{
    static int state;   /* 0 unread, 1 on, 2 off */
    if (!state) {
        const char *e = getenv("XBOXRECOMP_PICKUP_TRACE");
        state = e && *e == '1' ? 1 : 2;
    }
    return state == 1;
}

/* The nearest NAME chunk before a script's AAS2 block names its routine. */
static const char *trace_routine_name(uint32_t prog)
{
    static struct { uint32_t prog; char name[64]; } cache[1024];
    static int count;
    uint32_t a, len;
    int i, j;
    for (i = 0; i < count; i++)
        if (cache[i].prog == prog)
            return cache[i].name;
    if (count == 1024)
        return "?";
    i = count++;
    cache[i].prog = prog;
    strcpy(cache[i].name, "?");
    if (!TRACE_GUEST_OK(prog) || prog < 0x8000u)
        return cache[i].name;
    for (a = prog; a > prog - 0x8000u; a--) {
        if (MEM8(a) != 'N' || MEM8(a + 1) != 'A' || MEM8(a + 2) != 'M' || MEM8(a + 3) != 'E')
            continue;
        len = MEM32(a + 4);
        if (len == 0 || len > 0x80u)
            continue;
        for (j = 0; j < 63 && j < (int)len && MEM8(a + 8 + j); j++)
            cache[i].name[j] = (char)MEM8(a + 8 + j);
        cache[i].name[j] = 0;
        break;
    }
    return cache[i].name;
}

static void trace_item_changes(void)
{
    int i;
    for (i = 0; i < TRACE_ITEMS; i++) {
        uint32_t it = TRACE_ITEM_BASE + (uint32_t)i * TRACE_ITEM_STRIDE;
        uint32_t flags = MEM32(it), state = MEM32(it + 0x20), holder = MEM32(it + 0x24);
        if (flags == g_trace_items[i][0] && state == g_trace_items[i][1] && holder == g_trace_items[i][2])
            continue;
        fprintf(stderr, "[PICKUP] %lu item %d flags %08X>%08X state %X>%X holder %08X>%08X\n",
                (unsigned long)GetTickCount(), i, g_trace_items[i][0], flags,
                g_trace_items[i][1], state, g_trace_items[i][2], holder);
        g_trace_items[i][0] = flags;
        g_trace_items[i][1] = state;
        g_trace_items[i][2] = holder;
    }
}

/* In front of 0x0005EDE0(controller, script base, ...). */
void breakdown_trace_behaviour(void)
{
    uint32_t ctx, base, table, prog;
    int state, i, free_slot = -1, tracing = pickup_trace_on();
    const char *name;
    g_behaviour_ms = GetTickCount();
    if (MEM32(esp + 4) && TRACE_GUEST_OK(MEM32(esp + 4)) && (int16_t)MEM16(MEM32(esp + 4) + 4) == 522)
        g_player_ctx = MEM32(esp + 4);
    if (!tracing && fast_pickup_percent() <= 100) {
        g_fast_ctx = 0;
        return;
    }
    ctx = MEM32(esp + 4);
    base = MEM32(esp + 8);
    if (!TRACE_GUEST_OK(ctx) || !TRACE_GUEST_OK(base))
        return;
    state = (int16_t)MEM16(ctx + 4);
    table = MEM32(ctx + 0x38);
    if (MEM16(ctx + 0x24) == 0 || !TRACE_GUEST_OK(table) || state < 0 || state >= (int)MEM32(ctx + 0x2C))
        return;
    for (i = 0; i < TRACE_CTX_MAX; i++) {
        if (g_trace_ctx[i].ctx == ctx)
            break;
        if (!g_trace_ctx[i].ctx && free_slot < 0)
            free_slot = i;
    }
    if (i == TRACE_CTX_MAX) {
        if (free_slot < 0)
            return;
        i = free_slot;
        g_trace_ctx[i].ctx = ctx;
        g_trace_ctx[i].state = -1;
    }
    if (tracing && g_trace_ctx[i].access)
        trace_item_changes();
    if (fast_pickup_state(state))
        g_fast_ctx = ctx;
    else if (g_fast_ctx == ctx)
        g_fast_ctx = 0;
    if (g_trace_ctx[i].state == state)
        return;
    g_trace_ctx[i].state = state;
    if (!tracing)
        return;
    prog = MEM32(table + (uint32_t)state * 16);
    if (!prog) prog = MEM32(table + (uint32_t)state * 16 + 4);
    if (!prog) prog = MEM32(table + (uint32_t)state * 16 + 8);
    name = prog ? trace_routine_name(base + prog) : "?";
    g_trace_ctx[i].access = !strncmp(name, "Access", 6) || !strncmp(name, "mis", 3);
    if (!strncmp(name, "ai_s04a01", 9))  /* the courtyard scene: later states have their own names */
        g_trace_ctx[i].scene = 1;
    g_trace_nseen = 0;
    fprintf(stderr, "[PICKUP] %lu ctx %08X state %d %s\n", (unsigned long)GetTickCount(), ctx, state, name);
    ram_snapshot_on_respawn(ctx, name);
}

/* XBOXRECOMP_RAMDUMP=1: write guest RAM to ram_<n>_<tag>.bin in the working
 * directory around the first two enemy respawns (a script restarting as
 * ai_dummy), where Alex's hair stops being drawn on the s03e01 roof: "before"
 * as ai_dummy starts, "after" when that enemy reaches GE_SX_GoRouteX (the
 * level script has placed it by then) and "late" on the first state change
 * 2 s after that. Runs from the state log, so it needs XBOXRECOMP_PICKUP_TRACE=1
 * as well. */
static void ram_snapshot(int n, const char *tag)
{
    char path[64];
    FILE *f;
    snprintf(path, sizeof path, "ram_%d_%s.bin", n, tag);
    f = fopen(path, "wb");
    if (!f)
        return;
    fwrite((const void *)XBOX_PTR(0), 1, 0x4000000u, f);
    fclose(f);
    fprintf(stderr, "[PICKUP] %lu wrote %s\n", (unsigned long)GetTickCount(), path);
}

static void ram_snapshot_on_respawn(uint32_t ctx, const char *name)
{
    static int on = -1, count;
    static uint32_t spawn_ctx;
    static DWORD late_after;
    if (on < 0) {
        const char *e = getenv("XBOXRECOMP_RAMDUMP");
        on = e && *e == '1';
    }
    if (!on)
        return;
    if (late_after && GetTickCount() >= late_after) {
        late_after = 0;
        ram_snapshot(count, "late");
    }
    /* The hair goes as an enemy dies, two seconds before the respawn: also
     * snapshot the first two deaths, as the death state starts. */
    {
        static int deaths;
        if (strstr(name, "SiniYarare") && ctx != 0x01F6C218u && ctx != g_player_ctx && deaths < 2)
            ram_snapshot(++deaths, "death");
    }
    /* And on request: XBOXRECOMP_RAMDUMP_REQUEST=<file>; creating the file
     * takes one snapshot (checked every half second) and removes it. */
    {
        static const char *request = (const char *)-1;
        static DWORD next_check;
        static int asked;
        if (request == (const char *)-1)
            request = getenv("XBOXRECOMP_RAMDUMP_REQUEST");
        if (request && GetTickCount() >= next_check) {
            FILE *rf = fopen(request, "r");
            next_check = GetTickCount() + 500;
            if (rf) {
                fclose(rf);
                remove(request);
                ram_snapshot(++asked, "asked");
            }
        }
    }
    if (!strcmp(name, "ai_dummy") && !spawn_ctx && count < 2) {
        spawn_ctx = ctx;
        ram_snapshot(++count, "before");
    } else if (ctx == spawn_ctx && !strcmp(name, "GE_SX_GoRouteX")) {
        spawn_ctx = 0;
        ram_snapshot(count, "after");
        late_after = GetTickCount() + 2000;
    }
}

/* XBOXRECOMP_HAIR_TRACE=1, further down: the mesh group draw for group 7
 * (the hair model's group on the s03e01 roof). Probe 0 after sub_0018D400
 * in sub_0018DF60 (eax = the group, 0 skips), 1 after sub_00186470 in
 * sub_0018D5A0 (al 0 skips), 2 after sub_00199870 (al 0 skips), 3 each mesh
 * of the plain loop, 4 the other loop (eax = mode at +0x3c). */
static unsigned g_probe_count[6];
static uint32_t g_probe_last[6];
static uint32_t g_probe_mesh_ok, g_probe_mesh_seen;

void breakdown_hair_probe(int k, uint32_t ebp)
{
    /* sub_0018D5A0 gets the group's data, not its number: remember group
     * 7's data at probe 0 and match it in esi (sub_0018D5A0's param_2). */
    static uint32_t hair_data;
    (void)ebp;
    if (k == 0) {
        if (MEM32(esp + 8) != 7)
            return;
        if (eax && TRACE_GUEST_OK(eax))
            hair_data = MEM32(eax + 0x18);
    } else if (k == 5) {
        /* sub_0019AA20: esi is one mesh of the group, 0xA0 apart from +0x20 */
        uint32_t m = esi - hair_data - 0x20;
        if (!hair_data || esi < hair_data + 0x20 || m % 0xA0 || m / 0xA0 >= 32)
            return;
        g_probe_mesh_seen |= 1u << (m / 0xA0);
        if (eax)
            g_probe_mesh_ok |= 1u << (m / 0xA0);
    } else if (!hair_data || esi != hair_data) {
        return;
    }
    g_probe_count[k]++;
    g_probe_last[k] = k == 1 || k == 2 ? (eax & 0xFF) : eax;
}

/* XBOXRECOMP_HAIR_TRACE=1: each step of the attached-model draw that draws
 * Alex's hair, counted per second with the values it decides on, so the
 * step that stops when the hair vanishes shows. Steps: 0 sub_0004CA20
 * (character in esi, attachment index +0x7942), 1 sub_00073200,
 * 2 sub_000719B0 (two float compares), 3 sub_000718F0, 4 sub_0001FBE0;
 * 5 counts hair texture binds from the SetTexture trace. */
static unsigned g_hair_count[6];
static void hair_slot_watch(uint32_t at);
static void hair_fresh_add(uint32_t c);

void breakdown_trace_hairdraw(int step)
{
    static int on = -1;
    static DWORD next;
    static uint32_t last[5][6];
    uint32_t *l;
    int i;
    if (on < 0) {
        const char *e = getenv("XBOXRECOMP_HAIR_TRACE");
        on = e && *e == '1';
    }
    if (!on)
        return;
    l = last[step];
    switch (step) {
    case 0:
        hair_slot_watch(0x0004CA20);
        if (!TRACE_GUEST_OK(esi) || (int16_t)MEM16(esi + 0x7942) < 0)
            return;
        l[0] = esi; l[1] = MEM16(esi + 0x7942); l[2] = MEM16(esi + 0x5AAE);
        l[3] = MEM32(esi + 0x6048); l[4] = MEM32(esp + 4); l[5] = MEM32(esp + 8);
        break;
    case 2:
        l[0] = ecx; l[1] = edx;
        for (i = 2; i < 6; i++) l[i] = MEM32(esp + (uint32_t)(i - 1) * 4);
        break;
    case 3:
        l[0] = eax; l[1] = esi;
        for (i = 2; i < 6; i++) l[i] = MEM32(esp + (uint32_t)(i - 1) * 4);
        break;
    default:
        for (i = 0; i < 6; i++) l[i] = MEM32(esp + (uint32_t)(i + 1) * 4);
        break;
    }
    g_hair_count[step]++;
    if (GetTickCount() < next)
        return;
    next = GetTickCount() + 1000;
    fprintf(stderr, "[HAIR] %lu n %u %u %u %u %u tex %u", (unsigned long)GetTickCount(),
            g_hair_count[0], g_hair_count[1], g_hair_count[2], g_hair_count[3],
            g_hair_count[4], g_hair_count[5]);
    fprintf(stderr, " | group7");
    for (i = 0; i < 6; i++)
        fprintf(stderr, " p%d %u/%08X", i, g_probe_count[i], g_probe_last[i]);
    fprintf(stderr, " meshes seen %X drawn %X", g_probe_mesh_seen, g_probe_mesh_ok);
    g_probe_mesh_seen = g_probe_mesh_ok = 0;
    for (step = 0; step < 4; step++) {
        fprintf(stderr, " | s%d", step);
        for (i = 0; i < 6; i++)
            fprintf(stderr, " %08X", last[step][i]);
    }
    fputc('\n', stderr);
    memset(g_hair_count, 0, sizeof g_hair_count);
    memset(g_probe_count, 0, sizeof g_probe_count);
}

/* XBOXRECOMP_HAIR_TRACE=1: the hair slot pool at 0x2A97B8 (short flag,
 * short used count, short capacity, +8 unit size, +0x10 -> used flags,
 * +0x14 -> units). sub_0004C280 gives a character a slot in +0x7942 when
 * its type +0x5AAE is 1, 6, 0xC or 0xF; sub_0004E250 frees it. Logs each
 * alloc (0x00049320) and free (0x000493A0) of that pool with the caller,
 * each slot handed out by sub_0004C280 (0x0004C2B7), and any character
 * whose +0x7942 changes (characters 0x79A0 apart from 0x01F64700). */
static int hair_trace_on(void)
{
    static int on = -1;
    if (on < 0) {
        const char *e = getenv("XBOXRECOMP_HAIR_TRACE");
        on = e && *e == '1';
    }
    return on;
}

static void hair_pool_state(char *buf, size_t n)
{
    uint32_t used = MEM32(0x2A97B8 + 0x10), flags;
    int cap = (int16_t)MEM16(0x2A97B8 + 4), i;
    size_t o = (size_t)snprintf(buf, n, "count %d cap %d flags",
                                (int16_t)MEM16(0x2A97B8 + 2), cap);
    flags = used && TRACE_GUEST_OK(used) ? MEM32(used) : 0;
    for (i = 0; i < cap && i < 8 && o < n; i++)
        o += (size_t)snprintf(buf + o, n - o, " %u",
                              flags && TRACE_GUEST_OK(flags) ? MEM16(flags + (uint32_t)i * 2) : 9u);
}

void breakdown_hair_slot(int k)
{
    char st[96];
    if (!hair_trace_on())
        return;
    if (k == 2) {
        /* after sub_00049320 in sub_0004C280: edi = character, eax = slot */
        hair_pool_state(st, sizeof st);
        fprintf(stderr, "[HAIRSLOT] %lu give char %08X type %d slot %d | %s\n",
                (unsigned long)GetTickCount(), edi, (int16_t)MEM16(edi + 0x5AAE),
                (int)(int16_t)eax, st);
        return;
    }
    if (MEM32(esp + 4) != 0x2A97B8)
        return;
    hair_pool_state(st, sizeof st);
    fprintf(stderr, "[HAIRSLOT] %lu %s ret %08X idx %d esi %08X edi %08X | %s\n",
            (unsigned long)GetTickCount(), k ? "free" : "alloc", MEM32(esp),
            k ? (int)MEM32(esp + 8) : -1, esi, edi, st);
}

/* XBOXRECOMP_HAIR_TRACE=1 with tools/hair-trace/rep_watch_insert.py run on
 * the lift: every rep stos/movs calls this first. Logs, once per site and
 * character, a fill or copy that covers a character's hair slot +0x7942
 * (characters 0x79A0 apart from 0x01F64700), with the bytes it writes. */
void breakdown_rep_watch(uint32_t dst, uint32_t count, uint32_t unit, uint32_t va)
{
    static int left = 300;
    uint32_t lo, hi, i, k, bytes = count * unit;
    if (!bytes || left <= 0 || !hair_trace_on())
        return;
    lo = g_df ? dst - bytes + unit : dst;
    hi = lo + bytes;
    if (hi <= 0x01F64700u || lo >= 0x01F64700u + 16u * 0x79A0u)
        return;
    for (i = 0; i < 16; i++) {
        uint32_t c = 0x01F64700u + i * 0x79A0u, slot = c + 0x7942u;
        if (slot < lo || slot >= hi)
            continue;
        fprintf(stderr, "[HAIRSLOT] %lu rep at %08X char %u %08X writes %08X+%X unit %u esi %08X eax %08X df %d slot was %d | stack",
                (unsigned long)GetTickCount(), va, i, c, lo, bytes, unit, esi, eax, g_df,
                (int16_t)MEM16(slot));
        for (k = 0; k < 12; k++)
            fprintf(stderr, " %08X", MEM32(esp + k * 4));
        fputc('\n', stderr);
        left--;
    }
}

/* XBOXRECOMP_HAIR_TRACE=1: character create and destroy. k 0 sub_0004DB20
 * entry (eax entity, ecx model name, edx character), 1 its return (0x4FED5),
 * 2 sub_0004C280 entry (eax character), 3 sub_0004FEF0 destroy (index on
 * the stack), 4 sub_0004E250 (eax character). */
void breakdown_char_life(int k)
{
    static const char *what[] = { "create", "created", "hair-init", "destroy", "teardown" };
    uint32_t c = k == 0 ? edx : k == 1 ? esi : k == 3 ? 0x01F64700u + MEM32(esp + 4) * 0x79A0u : eax;
    if (!hair_trace_on())
        return;
    fprintf(stderr, "[HAIRSLOT] %lu %s char %08X eax %08X ecx %08X ret %08X", (unsigned long)GetTickCount(),
            what[k], c, eax, ecx, MEM32(esp));
    if (TRACE_GUEST_OK(c))
        fprintf(stderr, " | type %d slot %d model %08X 6018 %08X 168 %08X",
                (int16_t)MEM16(c + 0x5AAE), (int16_t)MEM16(c + 0x7942), MEM32(c + 0x5FFC),
                MEM32(c + 0x6018), MEM32(c + 0x168));
    fputc('\n', stderr);
    if (k == 1) {
        hair_slot_watch(0x0004FED5);
        hair_fresh_add(c);
    }
}

/* The last script native the hair slot watch passed (id, script context),
 * so a change seen at the next one names the native before it. */
static uint32_t g_hair_last_native, g_hair_last_native_ctx;

/* Characters created in the last 10 s, the only ones the frequent
 * checkpoints (each native, each behaviour change) look at. */
static uint32_t g_hair_fresh[4];
static DWORD g_hair_fresh_until[4];

static void hair_fresh_watch(uint32_t at)
{
    static uint16_t seen[4];
    DWORD now = GetTickCount();
    int i;
    for (i = 0; i < 4; i++) {
        uint32_t c = g_hair_fresh[i];
        uint16_t v;
        if (!c || now > g_hair_fresh_until[i])
            continue;
        v = MEM16(c + 0x7942);
        if (v != seen[i]) {
            uint32_t k;
            fprintf(stderr, "[HAIRSLOT] %lu fresh char %08X slot %d -> %d seen at %08X (last native %03X ctx %08X) | stack",
                    (unsigned long)now, c, (int16_t)seen[i], (int16_t)v, at,
                    g_hair_last_native, g_hair_last_native_ctx);
            for (k = 0; k < 8; k++)
                fprintf(stderr, " %08X", MEM32(esp + k * 4));
            fputc('\n', stderr);
            seen[i] = v;
        }
    }
}

static void hair_fresh_add(uint32_t c)
{
    static int next;
    g_hair_fresh[next] = c;
    g_hair_fresh_until[next] = GetTickCount() + 10000;
    next = (next + 1) & 3;
    hair_fresh_watch(0x0004FED5);
}

void breakdown_hair_native(void)
{
    if (!hair_trace_on())
        return;
    hair_fresh_watch(0x00096CE0);
    g_hair_last_native = MEM32(esp + 4);
    g_hair_last_native_ctx = MEM32(0x002A9F28);
}

/* XBOXRECOMP_HAIR_TRACE=1: run the slot watch at a hooked address too, so a
 * change shows at the first checkpoint after the code that made it. */
void breakdown_hair_checkpoint(uint32_t at)
{
    if (!hair_trace_on())
        return;
    if (at == 0x0005EDE0 || (at >= 0x0004E350 && at <= 0x0004E625))
        hair_fresh_watch(at);
    else
        hair_slot_watch(at);
}

static void hair_slot_watch(uint32_t at)
{
    static uint16_t seen[24];
    static int init;
    int i;
    uint32_t k;
    for (i = 0; i < 24; i++) {
        uint32_t c = 0x01F64700u + (uint32_t)i * 0x79A0u;
        uint16_t v;
        if (!TRACE_GUEST_OK(c + 0x7942))
            break;
        v = MEM16(c + 0x7942);
        if (init && v != seen[i]) {
            fprintf(stderr, "[HAIRSLOT] %lu char %d %08X type %d slot %d -> %d seen at %08X (last native %03X ctx %08X) | stack",
                    (unsigned long)GetTickCount(), i, c, (int16_t)MEM16(c + 0x5AAE),
                    (int16_t)seen[i], (int16_t)v, at, g_hair_last_native, g_hair_last_native_ctx);
            for (k = 0; k < 8; k++)
                fprintf(stderr, " %08X", MEM32(esp + k * 4));
            fputc('\n', stderr);
        }
        seen[i] = v;
    }
    init = 1;
}

/* XBOXRECOMP_SETTEX_TRACE=<data>[,<data>...]: in front of
 * D3DDevice_SetTexture 0x001BE1C0(stage, texture), log once per caller each
 * time a texture whose data lives at one of those addresses is bound, with
 * the return address and the stack words above it. Alex's hair textures are
 * 0x02293000 and 0x0228B000 on the s03e01 roof. */
void breakdown_trace_settex(void)
{
    static int n = -1;
    static uint32_t want[4], seen[64];
    static int nseen;
    uint32_t tex, data, ret;
    int i;
    if (n < 0) {
        const char *e = getenv("XBOXRECOMP_SETTEX_TRACE");
        n = 0;
        while (e && *e && n < 4) {
            char *end;
            want[n++] = (uint32_t)strtoul(e, &end, 0);
            e = *end == ',' ? end + 1 : NULL;
        }
    }
    if (!n)
        return;
    tex = MEM32(esp + 8);
    if (!TRACE_GUEST_OK(tex))
        return;
    data = MEM32(tex + 4);
    for (i = 0; i < n && want[i] != data; i++)
        ;
    if (i == n)
        return;
    g_hair_count[5]++;
    ret = MEM32(esp);
    for (i = 0; i < nseen && seen[i] != (ret ^ data); i++)
        ;
    if (i < nseen)
        return;
    if (nseen < 64)
        seen[nseen++] = ret ^ data;
    fprintf(stderr, "[SETTEX] %lu stage %u tex %08X data %08X ret %08X stack",
            (unsigned long)GetTickCount(), MEM32(esp + 4), tex, data, ret);
    for (i = 3; i < 19; i++)
        fprintf(stderr, " %08X", MEM32(esp + (uint32_t)i * 4));
    /* Words further up that look like return addresses into .text: the
     * callers above, for a call chain without frame pointers. */
    fprintf(stderr, " chain");
    for (i = 1; i < 160; i++) {
        uint32_t w = MEM32(esp + (uint32_t)i * 4);
        if (w >= 0x00011000u && w < 0x001BD840u)
            fprintf(stderr, " +%X:%08X", i * 4, w);
    }
    fprintf(stderr, " ecx-chain %08X %08X\n", ecx, esi);
}

/* In front of the native dispatch 0x00096CE0(id). */
void breakdown_trace_native(void)
{
    uint32_t id, cur, vm, sp, a[4], hash;
    int i;
    cur = MEM32(0x002A9F28);
    vm = MEM32(0x00382788);
    if (!cur || !TRACE_GUEST_OK(vm))
        return;
    if (!pickup_trace_on())
        return;
    for (i = 0; i < TRACE_CTX_MAX && g_trace_ctx[i].ctx != cur; i++)
        ;
    if (i == TRACE_CTX_MAX || (!g_trace_ctx[i].access && !g_trace_ctx[i].scene))
        return;
    id = MEM32(esp + 4);
    sp = MEM32(vm + 0x800);
    for (i = 0; i < 4; i++)
        a[i] = sp + (uint32_t)i < 0x200u ? MEM32(vm + (sp + (uint32_t)i) * 4) : 0;
    hash = id ^ (a[0] * 31u) ^ (a[1] * 131u) ^ (a[2] * 1031u) ^ (a[3] * 10037u);
    for (i = 0; i < g_trace_nseen; i++)
        if (g_trace_seen[i] == hash)
            return;
    if (g_trace_nseen < TRACE_SEEN_MAX)
        g_trace_seen[g_trace_nseen++] = hash;
    fprintf(stderr, "[PICKUP] %lu native %03X ret %08X args %08X %08X %08X %08X\n",
            (unsigned long)GetTickCount(), id, MEM32(esp), a[0], a[1], a[2], a[3]);
}

/* Press X, every other read so it is a fresh press each time, while the item
 * the player holds waits in state 3. */
static void fast_pickup_accept(XBOX_INPUT_STATE *state)
{
    static int pulse;
    int i;
    if (!g_fast_ctx || fast_pickup_percent() <= 100)
        return;
    for (i = 0; i < TRACE_ITEMS; i++) {
        uint32_t it = TRACE_ITEM_BASE + (uint32_t)i * TRACE_ITEM_STRIDE;
        if (MEM32(it + 0x20) == 3 && MEM32(it + 0x24) != 0 && MEM32(it) == 1) {
            pulse = !pulse;
            state->Gamepad.bAnalogButtons[XBOX_BUTTON_X] = pulse ? 255 : 0;
            return;
        }
    }
}

/* Health hunt. Every 100 ms, compare the player's controller and object and the
 * 16 character records (r2.. = char 0..) with the last look and log any dword
 * that had held still for 2 s, so clocks and positions stay out. A hit should
 * show as one value falling, and food as the same value rising.
 * XBOXRECOMP_LIFE_TRACE=1, with XBOXRECOMP_PICKUP_TRACE=1. */
#define LIFE_WORDS 0x2000u
#define LIFE_CHARS 16
#define LIFE_REGIONS (2 + LIFE_CHARS)
#define LIFE_MAX_LINES 40000
#define LIFE_BULK 64u

static void life_trace(uint32_t holder)
{
    static int state, lines;
    static DWORD last_look, last_types;
    static uint32_t base[LIFE_REGIONS];
    static uint32_t value[LIFE_REGIONS][LIFE_WORDS];
    static DWORD changed[LIFE_REGIONS][LIFE_WORDS];
    uint32_t bases[LIFE_REGIONS];
    DWORD now = GetTickCount();
    int r;
    uint32_t i;

    if (!state) {
        const char *e = getenv("XBOXRECOMP_LIFE_TRACE");
        state = e && *e == '1' ? 1 : 2;
    }
    if (state != 1 || now - last_look < 100)
        return;
    last_look = now;
    bases[0] = g_player_ctx;
    bases[1] = holder;
    for (r = 2; r < LIFE_REGIONS; r++)
        bases[r] = 0x01F64700u + (uint32_t)(r - 2) * 0x79A0u;
    for (r = 0; r < LIFE_REGIONS; r++) {
        uint32_t words = r < 2 ? LIFE_WORDS : 0x79A0u / 4;
        if (!bases[r] || !TRACE_GUEST_OK(bases[r]) || !TRACE_GUEST_OK(bases[r] + words * 4))
            continue;
        if (base[r] != bases[r]) {
            base[r] = bases[r];
            for (i = 0; i < words; i++) {
                value[r][i] = MEM32(bases[r] + i * 4);
                changed[r][i] = now;
            }
            fprintf(stderr, "[LIFE] %lu region %d at %08X\n", (unsigned long)now, r, bases[r]);
            continue;
        }
        if (r >= 2 && now - last_types >= 5000) {
            /* Which slot is which: the character type, as the hair traces print it. */
            fprintf(stderr, "[LIFE] %lu char %d type %d\n", (unsigned long)now, r - 2,
                    (int16_t)MEM16(bases[r] + 0x5AAE));
            if (r == LIFE_REGIONS - 1)
                last_types = now;
        }
        /* A load or a respawn rewrites most of a record at once; take those as
         * the new baseline, or they use up the line budget before the first hit. */
        {
            uint32_t moved = 0;
            for (i = 0; i < words && moved <= LIFE_BULK; i++)
                if (MEM32(bases[r] + i * 4) != value[r][i] && now - changed[r][i] >= 2000)
                    moved++;
            if (moved > LIFE_BULK) {
                for (i = 0; i < words; i++)
                    if (MEM32(bases[r] + i * 4) != value[r][i]) {
                        value[r][i] = MEM32(bases[r] + i * 4);
                        changed[r][i] = now;
                    }
                fprintf(stderr, "[LIFE] %lu r%d rewritten, new baseline\n", (unsigned long)now, r);
                continue;
            }
        }
        for (i = 0; i < words; i++) {
            uint32_t v = MEM32(bases[r] + i * 4);
            if (v == value[r][i])
                continue;
            if (now - changed[r][i] >= 2000 && lines < LIFE_MAX_LINES) {
                float was, is;
                memcpy(&was, &value[r][i], 4);
                memcpy(&is, &v, 4);
                lines++;
                fprintf(stderr, "[LIFE] %lu r%d +%X %08X>%08X %g>%g\n", (unsigned long)now, r, i * 4,
                        value[r][i], v, was, is);
            }
            value[r][i] = v;
            changed[r][i] = now;
        }
    }
}

/* An item the player can use has flags 00010101 and a holder. Log its record
 * when that starts, to find what tells a weapon from a switch before any X. */
static void trace_targets(void)
{
    static uint8_t on[TRACE_ITEMS];
    static uint32_t holder;
    int i;
    life_trace(holder);
    for (i = 0; i < TRACE_ITEMS; i++) {
        uint32_t it = TRACE_ITEM_BASE + (uint32_t)i * TRACE_ITEM_STRIDE;
        int now = MEM32(it) == 0x00010101u && MEM32(it + 0x24) != 0;
        if (now)
            holder = MEM32(it + 0x24);
        if (now && !on[i]) {
            uint32_t off;
            fprintf(stderr, "[PICKUP] %lu target item %d:", (unsigned long)GetTickCount(), i);
            for (off = 0; off < TRACE_ITEM_STRIDE; off += 4)
                if (MEM32(it + off))
                    fprintf(stderr, " %X=%X", off, MEM32(it + off));
            fprintf(stderr, "\n");
        }
        on[i] = (uint8_t)now;
    }
}

static void trace_pad(const uint8_t *analog)
{
    static const char names[4] = { 'A', 'B', 'X', 'Y' };
    static int down[4];
    int i;
    if (!pickup_trace_on())
        return;
    trace_targets();
    for (i = 0; i < 4; i++) {
        int now = analog[i] > 30;
        if (now != down[i] && now)
            fprintf(stderr, "[PICKUP] %lu pad %c\n", (unsigned long)GetTickCount(), names[i]);
        down[i] = now;
    }
}

/* Button layouts (Mods menu). Each physical input sends a set of the title's
 * inputs, so one button can stand for a stick click pair or both triggers. The
 * first eight match XBOX_BUTTON_*. */
enum {
    PAD_A, PAD_B, PAD_X, PAD_Y, PAD_BLACK, PAD_WHITE, PAD_LT, PAD_RT,
    PAD_LCLICK, PAD_RCLICK, PAD_UP, PAD_DOWN, PAD_LEFT, PAD_RIGHT, PAD_INPUTS
};
#define SEND(in) (1u << PAD_##in)

static const uint16_t k_pad_bits[PAD_INPUTS - PAD_LCLICK] = {
    XBOX_GAMEPAD_LEFT_THUMB, XBOX_GAMEPAD_RIGHT_THUMB, XBOX_GAMEPAD_DPAD_UP,
    XBOX_GAMEPAD_DPAD_DOWN, XBOX_GAMEPAD_DPAD_LEFT, XBOX_GAMEPAD_DPAD_RIGHT,
};

/* In the title's terms: A locks on, B centers the camera, Black jumps, White
 * throws a grenade, the left click blocks, the right click crouches, both clicks
 * are Boost, and both triggers are Shockwave. Tidy and Shooter lose the
 * grenade and Shooter the crouch; the others keep both. */
static const uint16_t k_layouts[6][PAD_INPUTS] = {
    { /* Tidy */
        [PAD_A] = SEND(A), [PAD_B] = SEND(LCLICK), [PAD_X] = SEND(X), [PAD_Y] = SEND(Y),
        [PAD_BLACK] = SEND(BLACK), [PAD_WHITE] = SEND(LCLICK) | SEND(RCLICK),
        [PAD_LT] = SEND(LT), [PAD_RT] = SEND(RT),
        [PAD_LCLICK] = SEND(LCLICK), [PAD_RCLICK] = SEND(RCLICK),
        [PAD_UP] = SEND(UP), [PAD_DOWN] = SEND(B), [PAD_LEFT] = SEND(LEFT), [PAD_RIGHT] = SEND(RIGHT),
    },
    { /* Shooter */
        [PAD_A] = SEND(BLACK), [PAD_B] = SEND(LCLICK), [PAD_X] = SEND(X), [PAD_Y] = SEND(Y),
        [PAD_BLACK] = SEND(LCLICK) | SEND(RCLICK), [PAD_WHITE] = SEND(A),
        [PAD_LT] = SEND(LT), [PAD_RT] = SEND(RT),
        [PAD_LCLICK] = 0, [PAD_RCLICK] = SEND(B),
        [PAD_UP] = 0, [PAD_DOWN] = 0, [PAD_LEFT] = SEND(LEFT), [PAD_RIGHT] = SEND(RIGHT),
    },
    { /* Brawler 3: the left click crouches, or slides on the run, and LB
       * reloads only with a gun out (see apply_button_layout). No center camera. */
        [PAD_A] = SEND(BLACK), [PAD_B] = SEND(LCLICK), [PAD_X] = SEND(X), [PAD_Y] = SEND(LCLICK) | SEND(RCLICK),
        [PAD_BLACK] = SEND(LT), [PAD_WHITE] = SEND(WHITE),
        [PAD_LT] = SEND(LT), [PAD_RT] = SEND(RT),
        [PAD_LCLICK] = SEND(RCLICK), [PAD_RCLICK] = SEND(A),
        [PAD_UP] = SEND(UP), [PAD_DOWN] = SEND(DOWN), [PAD_LEFT] = SEND(LEFT), [PAD_RIGHT] = SEND(RIGHT),
    },
    { /* Tidy 2 */
        [PAD_A] = SEND(A), [PAD_B] = SEND(LCLICK), [PAD_X] = SEND(X), [PAD_Y] = SEND(Y),
        [PAD_BLACK] = SEND(BLACK), [PAD_WHITE] = SEND(WHITE),
        [PAD_LT] = SEND(LT), [PAD_RT] = SEND(RT),
        [PAD_LCLICK] = SEND(LCLICK), [PAD_RCLICK] = SEND(RCLICK),
        [PAD_UP] = SEND(LCLICK) | SEND(RCLICK), [PAD_DOWN] = SEND(B), [PAD_LEFT] = SEND(LEFT), [PAD_RIGHT] = SEND(RIGHT),
    },
    { /* Shooter 2 */
        [PAD_A] = SEND(BLACK), [PAD_B] = SEND(LCLICK), [PAD_X] = SEND(X), [PAD_Y] = SEND(Y),
        [PAD_BLACK] = SEND(WHITE), [PAD_WHITE] = SEND(A),
        [PAD_LT] = SEND(LT), [PAD_RT] = SEND(RT),
        [PAD_LCLICK] = 0, [PAD_RCLICK] = SEND(RCLICK),
        [PAD_UP] = SEND(LCLICK) | SEND(RCLICK), [PAD_DOWN] = SEND(B), [PAD_LEFT] = SEND(LEFT), [PAD_RIGHT] = SEND(RIGHT),
    },
    { /* Brawler 2: B crouches, or slides on the run (see apply_button_layout) */
        [PAD_A] = SEND(A), [PAD_B] = SEND(RCLICK), [PAD_X] = SEND(X), [PAD_Y] = SEND(Y),
        [PAD_BLACK] = SEND(BLACK), [PAD_WHITE] = SEND(LCLICK),
        [PAD_LT] = SEND(LT), [PAD_RT] = SEND(RT),
        [PAD_LCLICK] = SEND(LCLICK) | SEND(RCLICK), [PAD_RCLICK] = SEND(RCLICK),
        [PAD_UP] = SEND(WHITE), [PAD_DOWN] = SEND(B), [PAD_LEFT] = SEND(LEFT), [PAD_RIGHT] = SEND(RIGHT),
    },
};

#define LAYOUT_GAMEPLAY_GRACE_MS 300

/* ── The GAME OVER menu ──
 *
 * After a death the world can keep running behind GAME OVER (RETRY, QUIT
 * GAME), so behaviour scripts and the character camera still tick and the
 * checks above would call it play: Space jumped there instead of choosing
 * (operator, 2026-12-05; the log showed the mouse kept until Retry was
 * chosen), and a button layout would remap the menu. 0x001139D0 is the
 * update of the task that runs from the death until Retry or Quit is chosen:
 * its one constructor, 0x00113E20, puts it at +0x20 with the draw at +0x28,
 * and it plays the menu's sounds. Found on the laptop by zeroing the player's
 * health and logging the indirect calls first seen after: it ran 30 times a
 * second from the death until Retry was chosen, about 5 s of it before the
 * menu showed, and never before the death or after the choice. It is called
 * indirectly, so this wrapper stands in front of it the way the Options list
 * wrapper does, and while it runs it is a menu. */
#define GAME_OVER_STATE 0x001139D0u
extern void sub_001139D0(void);

static void game_over_state(void)
{
    g_game_over_ms = GetTickCount();
    sub_001139D0();
}

static int game_over_up(DWORD now)
{
    return now - g_game_over_ms < LAYOUT_GAMEPLAY_GRACE_MS;
}

/* The crouch button of Brawler 3 (the left click) and Brawler 2 (B) slides
 * instead when it goes down with the left stick well forward, because a slide
 * is both triggers from a run. The choice holds until the button is let go, so
 * easing off the stick mid-slide doesn't crouch. */
#define LAYOUT_BRAWLER_3 3
#define LAYOUT_BRAWLER_2 6
#define LAYOUT_RUN_STICK 16384   /* half of full tilt forward */

/* Brawler 3's LB is the game's LT, which reloads a gun but jabs with fists, so it
 * goes only while the player (character 0) has a gun out. This word is 0 with
 * fists and 1 or 2 with a gun (+0x5A44 and +0x5FC0 move with it); found with
 * XBOXRECOMP_LIFE_TRACE over D-pad switches, and XBOXRECOMP_LAYOUT_TRACE=1 logs
 * it as [GUN] on each LB press. */
#define LAYOUT_GUN_OUT 0x01F69D38u   /* character 0 (0x01F64700) + 0x5638 */

static void layout_trace(int behaviour, int camera)
{
    static int state = 0, last = -1;
    if (!state) {
        const char *e = getenv("XBOXRECOMP_LAYOUT_TRACE");
        state = e && *e == '1' ? 1 : 2;
    }
    if (state == 1 && last != (behaviour | camera << 1)) {
        last = behaviour | camera << 1;
        fprintf(stderr, "[LAYOUT] %lu behaviour %d camera %d\n", (unsigned long)GetTickCount(), behaviour, camera);
    }
}

static void apply_button_layout(XBOX_INPUT_STATE *state)
{
    int layout = d3d8_mods_get(D3D8_MOD_BUTTON_LAYOUT);
    DWORD now = GetTickCount();
    int over = game_over_up(now);
    int behaviour = !over && now - g_behaviour_ms < LAYOUT_GAMEPLAY_GRACE_MS;
    int camera = !over && now - g_camera_ms < LAYOUT_GAMEPLAY_GRACE_MS;
    static int crouch_down, slides;
    uint8_t in[PAD_INPUTS], out[PAD_INPUTS] = { 0 };
    uint16_t map[PAD_INPUTS];
    int i, j, crouch;

    layout_trace(behaviour, camera);
    if (layout <= 0 || !behaviour)
        return;
    for (i = 0; i < PAD_INPUTS; i++)
        in[i] = i < PAD_LCLICK ? state->Gamepad.bAnalogButtons[i]
                               : (state->Gamepad.wButtons & k_pad_bits[i - PAD_LCLICK]) ? 255 : 0;
    memcpy(map, k_layouts[layout - 1], sizeof map);
    crouch = layout == LAYOUT_BRAWLER_3 ? PAD_LCLICK : layout == LAYOUT_BRAWLER_2 ? PAD_B : -1;
    if (crouch >= 0) {
        if (in[crouch] && !crouch_down)
            slides = state->Gamepad.sThumbLY > LAYOUT_RUN_STICK;
        crouch_down = in[crouch] != 0;
        if (slides)
            map[crouch] = SEND(LT) | SEND(RT);
    }
    if (layout == LAYOUT_BRAWLER_3) {
        static int lb_down;
        if (in[PAD_BLACK] && !lb_down && getenv("XBOXRECOMP_LAYOUT_TRACE")) {
            /* The gun-out candidates, as they read when LB goes down. */
            static const uint32_t at[] = { 0x5638, 0x5A44, 0x5FC0, 0x5DC0, 0x5DDC, 0x4A00, 0x608, 0x4F0, 0x614 };
            fprintf(stderr, "[GUN] %lu", (unsigned long)now);
            for (i = 0; i < (int)(sizeof at / sizeof at[0]); i++)
                fprintf(stderr, " +%X=%08X", at[i], MEM32(0x01F64700u + at[i]));
            fprintf(stderr, "\n");
        }
        lb_down = in[PAD_BLACK] != 0;
        if (!(TRACE_GUEST_OK(LAYOUT_GUN_OUT) && MEM32(LAYOUT_GUN_OUT) != 0))
            map[PAD_BLACK] = 0;
    }
    for (i = 0; i < PAD_INPUTS; i++)
        for (j = 0; j < PAD_INPUTS; j++)
            if ((map[i] >> j & 1) && in[i] > out[j])
                out[j] = in[i];
    for (i = 0; i < PAD_LCLICK; i++)
        state->Gamepad.bAnalogButtons[i] = out[i];
    for (i = PAD_LCLICK; i < PAD_INPUTS; i++) {
        uint16_t bit = k_pad_bits[i - PAD_LCLICK];
        state->Gamepad.wButtons = out[i] ? (state->Gamepad.wButtons | bit) : (state->Gamepad.wButtons & ~bit);
    }
}

/* The courtyard speech in ai_s04a01_011_HE waits on script natives 0x08 and 0x09
 * (the right stick's size and direction): above 0.7, between 40 and 320 degrees.
 * Logs the same sums from the pad, twice a second while the stick is off centre. */
static void trace_right_stick(short rx, short ry)
{
    static DWORD last;
    DWORD now = GetTickCount();
    double x = rx / 32768.0, y = ry / 32768.0, size = sqrt(x * x + y * y), degrees;
    if (!pickup_trace_on() || size < 0.25 || now - last < 500)
        return;
    last = now;
    degrees = ((-(long)lrint(atan2(x, -y) * 65536.0 / (2.0 * M_PI))) & 0xFFFF) * 360.0 / 65536.0;
    fprintf(stderr, "[PICKUP] %lu rstick %.2f %.2f size %.2f angle %.0f\n", (unsigned long)now, x, y, size, degrees);
}

/* God mode (Mods menu). The player is character 0. Its health is a gauge at
 * +0x5AAC: the current value is the float at +0x5AB0 and the most at +0x5AB4
 * (found with XBOXRECOMP_LIFE_TRACE: 140 at a checkpoint, 8 off per hit, 175
 * after a soda). Each pad read puts back the highest value seen since health
 * was last zero. A hit that empties the bar in one go still kills: health is
 * already zero at the next read. A hand-written gauge adder (0x00048D50)
 * that refused the losses outright never caught one in play, and it ran for
 * every player, so it was dropped before 0.3.0. */
#define GOD_PLAYER_LIFE 0x01F6A1ACu   /* character 0 (0x01F64700) + 0x5AAC */

static void god_mode(void)
{
    static float kept;
    const uint32_t life_at = GOD_PLAYER_LIFE + 4;
    float life;
    if (!d3d8_mods_get(D3D8_MOD_GOD_MODE) || !TRACE_GUEST_OK(life_at)) {
        kept = 0.0f;
        return;
    }
    life = MEMF(life_at);
    if (!(life > 0.0f) || life > 100000.0f) {
        kept = 0.0f;
        return;
    }
    if (life < kept) {
        static int logged;
        if (logged < 50) {
            logged++;
            fprintf(stderr, "[GOD] %lu health %g back to %g\n", (unsigned long)GetTickCount(), life, kept);
        }
        MEMF(life_at) = kept;
    } else
        kept = life;
}

/* The packet number the game sees changes exactly when what it reads does.
 * The engine numbers its own reads; the layout, the pickup accept and the
 * keyboard and mouse change the state after that, so it is numbered again
 * here, or a key pressed with the pad untouched could read as nothing new. */
static DWORD bd_packet(int port, const XBOX_INPUT_STATE *state)
{
    static XBOX_GAMEPAD last[XBOX_MAX_CONTROLLERS];
    static DWORD packet[XBOX_MAX_CONTROLLERS];
    if (packet[port] == 0 || memcmp(&last[port], &state->Gamepad, sizeof(XBOX_GAMEPAD)) != 0) {
        last[port] = state->Gamepad;
        packet[port]++;
    }
    return packet[port];
}

/* DWORD XInputGetState(HANDLE, PXINPUT_STATE) -- ret 8 */
void sub_00205439(void)
{
    uint32_t handle = MEM32(esp + 4), p = MEM32(esp + 8), i;
    int port = bd_pad_port(handle);
    XBOX_INPUT_STATE state;

    if (port < 0) {
        eax = BD_ERROR_INVALID_HANDLE;
    } else if (xbox_InputGetState((DWORD)port, &state) != 0) {
        eax = BD_ERROR_DEVICE_NOT_CONNECTED;
    } else {
        apply_button_layout(&state);
        fast_pickup_accept(&state);
        if (port == 0) {
            /* In control: a behaviour script or the character camera ran just
             * now, and GAME OVER is not up. */
            DWORD now = GetTickCount();
            mk_apply(&state, !game_over_up(now) &&
                             (now - g_behaviour_ms < LAYOUT_GAMEPLAY_GRACE_MS ||
                              now - g_camera_ms < LAYOUT_GAMEPLAY_GRACE_MS));
        }
        state.dwPacketNumber = bd_packet(port, &state);
        god_mode();
        MEM32(p) = state.dwPacketNumber;
        MEM16(p + 4) = state.Gamepad.wButtons;
        for (i = 0; i < 8; i++)
            MEM8(p + 6 + i) = state.Gamepad.bAnalogButtons[i];
        trace_pad(state.Gamepad.bAnalogButtons);
        trace_right_stick(state.Gamepad.sThumbRX, state.Gamepad.sThumbRY);
        MEM16(p + 14) = (uint16_t)state.Gamepad.sThumbLX;
        MEM16(p + 16) = (uint16_t)state.Gamepad.sThumbLY;
        MEM16(p + 18) = (uint16_t)state.Gamepad.sThumbRX;
        MEM16(p + 20) = (uint16_t)state.Gamepad.sThumbRY;
        eax = 0;
    }
    esp += 4 + 8;
}

/* DWORD XInputSetState(HANDLE, PXINPUT_FEEDBACK) -- ret 8
 *
 * Asynchronous on the console: it returns ERROR_IO_PENDING and fills
 * Header.dwStatus in when the motors have been set. Here the motors are set at
 * once, so dwStatus reads done straight away; the pad layer only waits while
 * it reads ERROR_IO_PENDING. A caller waiting on Header.hEvent would need that
 * event signalled, and nothing here does -- Breakdown passes none. */
void sub_002054AC(void)
{
    uint32_t handle = MEM32(esp + 4), p = MEM32(esp + 8);
    int port = bd_pad_port(handle);

    if (port < 0) {
        eax = BD_ERROR_INVALID_HANDLE;
    } else {
        XBOX_VIBRATION vibration;
        static int warned_event;
        vibration.wLeftMotorSpeed = MEM16(p + 66);
        vibration.wRightMotorSpeed = MEM16(p + 68);
        xbox_InputSetState((DWORD)port, &vibration);   /* no-op without a pad */
        if (MEM32(p + 4) && !warned_event) {
            warned_event = 1;
            fprintf(stderr, "[INPUT] XInputSetState: feedback carries an event "
                    "handle this override never signals\n");
        }
        MEM32(p) = 0;                      /* Header.dwStatus = ERROR_SUCCESS */
        eax = BD_ERROR_IO_PENDING;
    }
    esp += 4 + 8;
}

/*
 * Return a function pointer to override the given Xbox VA, or NULL
 * to fall through to the auto-generated dispatch table.
 *
 * This is called on every indirect call (RECOMP_ICALL) and every
 * direct call through the dispatch table, so keep it fast. A chain
 * of if-statements on uint32_t compiles to a simple comparison
 * sequence; for large override tables, consider a sorted array
 * with binary search.
 *
 * Examples of common override patterns:
 *
 *   // Trace wrapper: log entry/exit around the generated function
 *   extern void sub_00012345(void);
 *   static void traced_sub_00012345(void) {
 *       fprintf(stderr, "[TRACE] sub_00012345 entered, eax=0x%08X\n", g_eax);
 *       sub_00012345();
 *       fprintf(stderr, "[TRACE] sub_00012345 returned, eax=0x%08X\n", g_eax);
 *   }
 *
 *   // Stub: skip a function entirely (return 0 in eax)
 *   static void stub_00067890(void) {
 *       g_eax = 0;
 *   }
 *
 *   // Fix: replace a broken lifted function with correct C
 *   static void fixed_sub_000ABCDE(void) {
 *       // Read arguments from stack/registers per calling convention
 *       uint32_t arg1 = g_ecx;
 *       uint32_t arg2 = MEM32(g_esp + 4);
 *       // ... correct implementation ...
 *       g_eax = result;
 *   }
 */
/* Guest stack guard, checked on every indirect call.
 *
 * Play-test freezes (2026-09-15) came from the XAPI thread-notify list node
 * at 0x451778 in .data being overwritten with a stack frame: return address
 * 0x000219D0 (inside sub_000219A0), its argument, and a saved esi of 0x48 in
 * the routine slot. Some thread was running with esp inside .data. Every
 * guest stack lives in [XBOX_STACK_BASE, +XBOX_STACK_SIZE), so the first
 * call made from outside it is logged once with the frames pushed since. */
#define BD_GUEST_STACK_LO 0x00780000u
#define BD_GUEST_STACK_HI 0x00F80000u

static void bd_esp_guard(uint32_t va)
{
    static volatile LONG reported;
    /* esp 0: a host thread with no guest stack (the kernel bridge looking up
     * an ISR), not a guest call. */
    if (g_esp == 0 || (g_esp >= BD_GUEST_STACK_LO && g_esp < BD_GUEST_STACK_HI))
        return;
    if (InterlockedExchange(&reported, 1))
        return;
    fprintf(stderr, "[ESPGUARD] indirect call to 0x%08X with esp=%08X outside the guest "
            "stacks (tid %lu)\n", va, g_esp, (unsigned long)GetCurrentThreadId());
    fprintf(stderr, "  eax=%08X ebx=%08X ecx=%08X edx=%08X esi=%08X edi=%08X ebp(g)=%08X\n",
            g_eax, g_ebx, g_ecx, g_edx, g_esi, g_edi, g_ebp);
    for (int i = 0; i < 32; i += 8) {
        fprintf(stderr, "  [esp+%02X]", 4 * i);
        for (int j = 0; j < 8; j++)
            fprintf(stderr, " %08X", MEM32(g_esp + 4 * (i + j)));
        fputc('\n', stderr);
    }
    fprintf(stderr, "  recent ICALL targets (newest first):");
    for (int i = 1; i <= 16; i++)
        fprintf(stderr, " %08X", g_icall_trace[(g_icall_trace_idx - i) & (ICALL_TRACE_SIZE - 1)]);
    fputc('\n', stderr);
    fflush(stderr);
}

/* ── Mods row in the pause menu's Options list ──────────────────────
 *
 * 0x001262C0 is the state function of that list; each state returns the next
 * one in eax and they are called indirectly, so the wrapper below can stand in
 * front of it without touching the lifted code. The title's four rows and the
 * cursor at [obj+0x75] stay as they are. The Mods row exists only on the host:
 * while it has the focus the wrapper keeps returning this state and the title
 * sees no input. d3d8_mods.c draws the row and the page.
 */
extern void sub_001262C0(void);
extern void sub_0011FFB0(void);   /* eax = row: drop that row's highlight */
extern void sub_00023FF0(void);   /* (bank, tone): menu sound */

#define OPTIONS_STATE     0x001262C0u
#define OPTIONS_REFOCUS   0x00126890u  /* highlights [obj+0x75], back to OPTIONS_STATE */
#define OPTIONS_CURSOR(o) MEM8((o) + 0x75)
#define OPTIONS_LAST_ROW  3

static void options_sound(uint32_t tone)
{
    PUSH32(esp, tone);
    PUSH32(esp, 0xB3);
    PUSH32(esp, OPTIONS_STATE);
    sub_00023FF0();
    esp = esp + 8;
}

/* Returns the next state, or 0 to let the title's own code run this tick. */
static uint32_t mods_options_tick(uint32_t obj)
{
    uint32_t pad = MEM32(0x3EA6F4);
    uint32_t dir = MEM8(0x3EA6FC);
    int accept = (pad & 0x100) || (MEM32(obj + 0x3C) == 1 && (pad & 0x10));
    int back = (pad & 0x200) || (pad & 0x20);
    static int focused;

    d3d8_mods_set_row_place(NULL);
    d3d8_mods_list_seen();
    mk_escape_backs();

    if (d3d8_mods_page_open()) {
        unsigned buttons = ((dir & 1) ? D3D8_MODS_UP : 0) | ((dir & 2) ? D3D8_MODS_DOWN : 0) |
                           ((dir & 4) ? D3D8_MODS_LEFT : 0) | ((dir & 8) ? D3D8_MODS_RIGHT : 0) |
                           (accept ? D3D8_MODS_ACCEPT : 0) | (back ? D3D8_MODS_BACK : 0);
        switch (d3d8_mods_input(buttons)) {
        case D3D8_MODS_SOUND_MOVE:   options_sound(0xE);  break;
        case D3D8_MODS_SOUND_ACCEPT: options_sound(0x10); break;
        case D3D8_MODS_SOUND_BACK:   options_sound(0x11); break;
        default: break;
        }
        return OPTIONS_STATE;
    }

    if (focused) {
        if (back) {                  /* the title's own Back path takes it from here */
            focused = 0;
            d3d8_mods_set_row_focus(0);
            return 0;
        }
        if (accept) {
            options_sound(0x10);
            d3d8_mods_open_page();
            return OPTIONS_STATE;
        }
        if (dir & 3) {
            OPTIONS_CURSOR(obj) = (dir & 1) ? OPTIONS_LAST_ROW : 0;
            focused = 0;
            d3d8_mods_set_row_focus(0);
            options_sound(0xE);
            return OPTIONS_REFOCUS;
        }
        return OPTIONS_STATE;
    }

    if (!accept && !back &&
        (((dir & 2) && OPTIONS_CURSOR(obj) == OPTIONS_LAST_ROW) ||
         ((dir & 1) && OPTIONS_CURSOR(obj) == 0))) {
        eax = (uint32_t)(int32_t)(int8_t)OPTIONS_CURSOR(obj);
        PUSH32(esp, obj);
        PUSH32(esp, OPTIONS_STATE);
        sub_0011FFB0();
        esp = esp + 4;
        options_sound(0xE);
        focused = 1;
        d3d8_mods_set_row_focus(1);
        return OPTIONS_STATE;
    }
    return 0;
}

static void mods_options_state(void)
{
    uint32_t saved_ebp = g_ebp;
    uint32_t next = mods_options_tick(MEM32(esp + 4));
    g_ebp = saved_ebp;
    if (next) {
        eax = next;
        esp += 4;
        return;
    }
    sub_001262C0();
}

/* ── Mods row in the title screen's Options list ──
 *
 * Main menu, OPTIONS: the same four rows as the pause menu's list, but its
 * own code. 0x0011C140 is its state function (found on the laptop by logging
 * the indirect calls first seen after opening it: it ran every tick while the
 * list was up, and 0x0011C330 once per cursor move). It keeps its cursor and
 * input in globals, not in the list object: the cursor at 0x3EA597 (0-3,
 * wrapping), buttons at 0x3EA574 (A 0x100 or Start 0x10 chooses, B 0x200 or
 * Back 0x20 leaves), directions at 0x3EA57C (1 up, 2 down). 0x00115F60 drops
 * the highlight of row eax, the list object in esi; 0x0011C330 highlights the
 * cursor's row and returns to the list. Its sounds are bank 0xB3: 0 to move,
 * 1 to choose, 2 to go back. The rows are right-aligned beside the hexagons, 37 apart from y 142, so the
 * Mods row takes the fifth place, under SOUND SETTINGS (operator, 2026-12-05:
 * players looked for Mods under Options on the title screen). */
extern void sub_0011C140(void);
extern void sub_00115F60(void);   /* eax = row: drop that row's highlight */

#define TITLE_OPTIONS_STATE   0x0011C140u
#define TITLE_OPTIONS_REFOCUS 0x0011C330u
#define TITLE_OPTIONS_PAD     MEM32(0x3EA574)
#define TITLE_OPTIONS_DIR     MEM8(0x3EA57C)
#define TITLE_OPTIONS_CURSOR  MEM8(0x3EA597)
#define TITLE_OPTIONS_LAST_ROW 3

static const D3D8ModsRowPlace k_title_mods_place = {
    279, 456,             /* under SOUND SETTINGS, ending where GAME OPTIONS and ADJUST
                           * SCREEN do, the hexagons alternating as theirs */
    48, 389,              /* the line goes where the title's own does, bottom left */
    { 40, 376, 600, 420 },
    { 0, 0, 0, 0 },
    1,                    /* the title menu's look: serif capitals, a hexagon */
};

static void title_options_sound(uint32_t tone)
{
    PUSH32(esp, tone);
    PUSH32(esp, 0xB3);
    PUSH32(esp, TITLE_OPTIONS_STATE);
    sub_00023FF0();
    esp = esp + 8;
}

static uint32_t title_mods_options_tick(uint32_t obj)
{
    uint32_t pad = TITLE_OPTIONS_PAD;
    uint32_t dir = TITLE_OPTIONS_DIR;
    int accept = (pad & 0x100) || (pad & 0x10);
    int back = (pad & 0x200) || (pad & 0x20);
    static int focused;

    d3d8_mods_set_row_place(&k_title_mods_place);
    d3d8_mods_list_seen();
    mk_escape_backs();

    if (d3d8_mods_page_open()) {
        unsigned buttons = ((dir & 1) ? D3D8_MODS_UP : 0) | ((dir & 2) ? D3D8_MODS_DOWN : 0) |
                           ((dir & 4) ? D3D8_MODS_LEFT : 0) | ((dir & 8) ? D3D8_MODS_RIGHT : 0) |
                           (accept ? D3D8_MODS_ACCEPT : 0) | (back ? D3D8_MODS_BACK : 0);
        switch (d3d8_mods_input(buttons)) {
        case D3D8_MODS_SOUND_MOVE:   title_options_sound(0); break;
        case D3D8_MODS_SOUND_ACCEPT: title_options_sound(1); break;
        case D3D8_MODS_SOUND_BACK:   title_options_sound(2); break;
        default: break;
        }
        return TITLE_OPTIONS_STATE;
    }

    if (focused) {
        if (back) {                  /* the title's own Back path takes it from here */
            focused = 0;
            d3d8_mods_set_row_focus(0);
            return 0;
        }
        if (accept) {
            title_options_sound(1);
            d3d8_mods_open_page();
            return TITLE_OPTIONS_STATE;
        }
        if (dir & 3) {
            TITLE_OPTIONS_CURSOR = (dir & 1) ? TITLE_OPTIONS_LAST_ROW : 0;
            focused = 0;
            d3d8_mods_set_row_focus(0);
            title_options_sound(0);
            return TITLE_OPTIONS_REFOCUS;
        }
        return TITLE_OPTIONS_STATE;
    }

    if (!accept && !back &&
        (((dir & 2) && TITLE_OPTIONS_CURSOR == TITLE_OPTIONS_LAST_ROW) ||
         ((dir & 1) && TITLE_OPTIONS_CURSOR == 0))) {
        uint32_t saved_esi = esi;
        esi = obj;                   /* 0x00115F60 reads the list from esi */
        eax = (uint32_t)(int32_t)(int8_t)TITLE_OPTIONS_CURSOR;
        PUSH32(esp, TITLE_OPTIONS_STATE);
        sub_00115F60();
        esi = saved_esi;
        title_options_sound(0);
        focused = 1;
        d3d8_mods_set_row_focus(1);
        return TITLE_OPTIONS_STATE;
    }
    return 0;
}

static void title_mods_options_state(void)
{
    uint32_t saved_ebp = g_ebp;
    uint32_t next = title_mods_options_tick(MEM32(esp + 4));
    g_ebp = saved_ebp;
    if (next) {
        eax = next;
        esp += 4;
        return;
    }
    sub_0011C140();
}

/* ── Field of view (Mods menu) ──
 *
 * 0x0001BE60 returns the character camera's default FOV, in 65536ths of a turn,
 * and everything downstream (blend, scripted delta, projection, the frustum
 * derived from it) takes it from there. Other cameras pass their own literals.
 * Called from anchored inserts: see apply_spin_fixes.py. */
#define FOV_ORIGINAL_ANGLE 0x2E38u
#define FOV_CAMERA_ASPECT  1.2987f   /* the narrower of the two the camera uses */

uint32_t breakdown_fov_value(void)
{
    int degrees = d3d8_mods_get(D3D8_MOD_FOV);
    g_camera_ms = GetTickCount();
    d3d8_mods_note_gameplay_camera();
    if (degrees <= 65)
        return FOV_ORIGINAL_ANGLE;   /* 65 degrees rounds to 11833; the game's is 11832 */
    return (uint32_t)((double)degrees * 65536.0 / 360.0 + 0.5) & ~1u;   /* the builder halves it */
}

/* Widescreen: the same vertical view, 4/3 as wide. Halved FOV tangent times
 * that, and aspect times that, is what makes the matrix's x term 3/4 of what it
 * was and leaves y alone. */
#define FOV_WIDE_FACTOR (4.0 / 3.0)

static double fov_widened_degrees(double degrees)
{
    return 2.0 * atan(tan(degrees * 3.14159265358979 / 360.0) * FOV_WIDE_FACTOR) * 180.0 / 3.14159265358979;
}

/* 0x00024880(matrix, fov, aspect, far) builds a second frustum, for deciding
 * what characters, objects and particles to draw, from literal 65 and 4/3
 * whatever the camera really is. Its vertical half-angle is fov / (2 * aspect),
 * which is linear rather than a tangent: picking the aspect that gives the
 * camera's true vertical angle keeps anything on screen from being dropped.
 * At the original FOV or narrower, the title's numbers stand. */
void breakdown_fov_cull(void)
{
    static int checked, disabled;
    uint32_t angle = MEM32(0x29C5D8);
    double degrees, half_v;
    if (!checked) {
        const char *e = getenv("XBOXRECOMP_FOV_NOCULLFIX");
        disabled = e && *e == '1';
        checked = 1;
    }
    if (disabled || (angle <= FOV_ORIGINAL_ANGLE && !d3d8_mods_wide_view()))
        return;
    degrees = (double)angle * 360.0 / 65536.0;
    half_v = atan(tan(degrees * 3.14159265358979 / 360.0) / FOV_CAMERA_ASPECT) * 180.0 / 3.14159265358979;
    if (d3d8_mods_wide_view())
        degrees = fov_widened_degrees(degrees);
    MEMF(esp + 8) = (float)degrees;
    MEMF(esp + 12) = (float)(degrees / (2.0 * half_v));
}

/* In front of the projection builder 0x00191E00(fov, aspect, near, far).
 * XBOXRECOMP_FOV_TRACE=1: log each distinct caller and FOV, as the title asked.
 * Widescreen then widens every camera shown on the 4:3 screen; render-to-texture
 * and cube faces pass aspect 1 and stay as they are. */
void breakdown_projection(void)
{
    static int state;   /* 0 unread, 1 on, 2 off */
    static uint64_t seen[128];
    static int nseen;
    uint64_t key;
    int i;
    if (!state) {
        const char *e = getenv("XBOXRECOMP_FOV_TRACE");
        state = e && *e == '1' ? 1 : 2;
    }
    if (state == 1) {
        key = ((uint64_t)MEM32(esp) << 32) | MEM32(esp + 4);
        for (i = 0; i < nseen && seen[i] != key; i++)
            ;
        if (i == nseen) {
            if (nseen < 128)
                seen[nseen++] = key;
            fprintf(stderr, "[FOV] builder caller=0x%08X fov=0x%X (%.2f deg) aspect=%.5f near=%g far=%g\n",
                    MEM32(esp), MEM32(esp + 4), MEM32(esp + 4) * 360.0 / 65536.0,
                    MEMF(esp + 8), MEMF(esp + 12), MEMF(esp + 16));
        }
    }
    if (MEMF(esp + 8) <= 1.1f)
        return;
    d3d8_mods_note_camera_built();
    if (d3d8_mods_wide_view()) {
        double wide = fov_widened_degrees(MEM32(esp + 4) * 360.0 / 65536.0);
        MEM32(esp + 4) = (uint32_t)(wide * 65536.0 / 360.0 + 0.5) & ~1u;
        MEMF(esp + 8) = (float)(MEMF(esp + 8) * FOV_WIDE_FACTOR);
    }
}

recomp_func_t recomp_lookup_manual(uint32_t xbox_va)
{
    bd_esp_guard(xbox_va);
    /*
     * Defining a sub_XXXXXXXX here is only half of an override.
     * --exclude-manual keeps the lifter from emitting its own copy, which
     * also means the VA disappears from the GENERATED DISPATCH TABLE
     * (recomp_dispatch.c). Direct calls still link fine -- the linker
     * resolves the symbol -- but every INDIRECT call (RECOMP_ICALL, i.e.
     * vtable dispatch) goes through recomp_lookup(), which no longer knows
     * the address, and fails with "[ICALL] Failed to resolve VA ...",
     * silently returning eax = 0 instead of running the function.
     *
     * That bit us immediately: sub_001DA7DB is called both directly AND
     * through a vtable, and the first build of its override below fixed
     * the direct path while quietly breaking the indirect one. Anything
     * overridden here has to be re-registered in this function too.
     */
    if (xbox_va == OPTIONS_STATE) return mods_options_state;
    if (xbox_va == TITLE_OPTIONS_STATE) return title_mods_options_state;
    if (xbox_va == GAME_OVER_STATE) return game_over_state;
    if (xbox_va == 0x001DA7DB) return sub_001DA7DB;
    if (xbox_va == 0x001D3FD9) return sub_001D3FD9;
    /* XInput, above. The title calls these directly, but a dispatch entry
     * costs nothing and keeps an indirect call from failing silently. */
    if (xbox_va == 0x00204CDD) return sub_00204CDD;
    if (xbox_va == 0x002051FF) return sub_002051FF;
    if (xbox_va == 0x00205255) return sub_00205255;
    if (xbox_va == 0x00205261) return sub_00205261;
    if (xbox_va == 0x00205439) return sub_00205439;
    if (xbox_va == 0x002054AC) return sub_002054AC;

    return (recomp_func_t)0;
}

/* ── ICALL failure logging ─────────────────────────────────── */

/*
 * Called when RECOMP_ICALL cannot resolve a target address.
 * This usually means one of:
 *   - A vtable dispatch to an address not in the dispatch table
 *   - A function pointer loaded from uninitialized or corrupt memory
 *   - A kernel thunk address that the bridge doesn't handle
 *
 * During early bring-up you will see many of these. Most are harmless
 * (the ICALL macro pops the dummy return address and continues).
 * Focus on the ones that cause crashes or incorrect behavior.
 */
void recomp_icall_fail_log(uint32_t va)
{
    static uint64_t fails;
    fails++;
    /* A null or garbage function pointer tends to be called in a loop; log
     * the first 20 in full, then every 100000th. */
    if (fails > 20 && (fails % 100000) != 0)
        return;
    fprintf(stderr, "[ICALL] Failed to resolve VA 0x%08X (total calls: %llu, failure #%llu)\n",
            va, (unsigned long long)g_icall_count, (unsigned long long)fails);
    /* Who called: RECOMP_ICALL has pushed the guest return address, so the
     * top of the guest stack names the call site; ecx is usually `this` for
     * a vtable call. */
    fprintf(stderr, "  eax=%08X ecx=%08X edx=%08X esi=%08X edi=%08X esp=%08X\n",
            g_eax, g_ecx, g_edx, g_esi, g_edi, g_esp);
    fprintf(stderr, "  guest stack:");
    for (int i = 0; i < 8; i++)
        fprintf(stderr, " %08X", MEM32(g_esp + 4 * i));
    fputc('\n', stderr);

    /* Dump last 16 call targets from the ring buffer */
    fprintf(stderr, "  Recent ICALL targets:\n");
    for (int i = 0; i < 16; i++) {
        int idx = (g_icall_trace_idx - 16 + i) & 15;
        if (g_icall_trace[idx])
            fprintf(stderr, "    [%2d] 0x%08X\n", i, g_icall_trace[idx]);
    }
    fflush(stderr);
}

/* ── Frame rate (Mods: FRAME_RATE, 30 or 60) ──
 *
 * Breakdown asks for a frame every N vblanks through 0x00021C50(n), which
 * clamps n to 1..4 and stores it at 0x434F60. Menus ask for 1 (60 fps), levels
 * for 2 (30 fps, the original rate). With 1 the main loop no longer waits on
 * its own vblank counter (0x0018EAAF) but on the title's wait-for-vblank call
 * (0x0018EBCC), which is how menus already run. The time step 0x434F68 comes
 * from the measured time since the last frame (sub_000113B0), so the game's
 * speed does not change with the rate.
 *
 * That call is D3DDevice_BlockUntilVerticalBlank, a KeWaitForSingleObject on
 * a guest KEVENT. Breakdown is built without XBOXRECOMP_GUEST_KEVENTS (turning
 * it on stalls the opening movie), so the wait fails at once and the loop runs
 * unpaced, with frames of 3-4 vblanks about twice a second. So where the rate
 * was overridden, the loop takes the title's own counter wait (loc_0018EAC4)
 * with a target of 1 instead: the wait that keeps 30 fps steady.
 *
 * The Mods row FRAME_RATE at 60 turns any request above 1 into 1 (the old test
 * switch XBOXRECOMP_FPS60=1 sets its default). It is read live: a change on
 * the Mods page in the pause menu takes effect on the next frame (see
 * breakdown_frame_tick), not only when the title next asks. Measured on
 * HeroGame: 60.0 fps median in levels, 98% of frames at 1 vblank (HeroLab
 * 9a9e7fdb). XBOXRECOMP_FPS_TRACE=1 logs each request and, every 5 s, the main
 * loop rate and the range of the time step. Called from anchored inserts: see
 * apply_spin_fixes.py. */
static int fps_trace_on(void)
{
    static int state;
    if (!state) {
        const char *e = getenv("XBOXRECOMP_FPS_TRACE");
        state = e && *e == '1' ? 1 : 2;
    }
    return state == 1;
}

static int fps60_on(void)
{
    return d3d8_mods_get(D3D8_MOD_FRAME_RATE) >= 60;
}

/* All on the title's main-loop thread. */
static uint32_t g_fps_asked;            /* what the title last asked for */
static int g_fps_was_on = -1;           /* the setting that request was answered with */
static volatile int g_fps_overridden;   /* the title asked for more than 1 and got 1 */

uint32_t breakdown_frame_vblanks(uint32_t asked)
{
    int on = fps60_on();
    uint32_t used = (on && asked > 1) ? 1 : asked;
    g_fps_overridden = used != asked;
    if (fps_trace_on() && asked != g_fps_asked) {
        fprintf(stderr, "[FPS] title asks for %u vblank(s) per frame, using %u\n", asked, used);
        fflush(stderr);
    }
    g_fps_asked = asked;
    g_fps_was_on = on;
    return used;
}

/* At loc_0018EAB8, the branch for 1 vblank per frame: nonzero sends it into
 * the counter wait at loc_0018EAC4, where eax (1) is the target. */
int breakdown_frame_wait(void)
{
    return g_fps_overridden;
}

/* The setting changed since the title last asked (the Mods page in the pause
 * menu): answer that request again, as the title's setter would have. */
static void frame_rate_follow_setting(void)
{
    int on = fps60_on();
    uint32_t used;
    if (g_fps_was_on < 0 || on == g_fps_was_on)
        return;
    g_fps_was_on = on;
    if (g_fps_asked <= 1)
        return;   /* a menu already runs at 60 */
    used = on ? 1 : g_fps_asked;
    MEM32(0x434F60) = used;
    g_fps_overridden = used != g_fps_asked;
    fprintf(stderr, "[FPS] Mods: frame rate %d, now %u vblank(s) per frame\n", on ? 60 : 30, used);
    fflush(stderr);
}

void breakdown_frame_tick(void)
{
    static DWORD start_ms;
    static unsigned loops;
    static float step_min, step_max;
    static unsigned hist[5];   /* frames by vblanks of time step: 1, 2, 3, 4, more */
    DWORD now;
    float step;
    int v;
    frame_rate_follow_setting();
    if (!fps_trace_on())
        return;
    now = GetTickCount();
    step = MEMF(0x434F68);
    if (!loops) {
        step_min = step_max = step;
        if (!start_ms)
            start_ms = now;
    }
    if (step < step_min) step_min = step;
    if (step > step_max) step_max = step;
    v = (int)(step * 60.0f + 0.5f);
    hist[v <= 1 ? 0 : v >= 5 ? 4 : v - 1]++;
    loops++;
    if (now - start_ms >= 5000) {
        fprintf(stderr, "[FPS] loop %.1f/s, vblanks/frame %u, step %.4f..%.4f s, frames by step 1/2/3/4/5+ vblanks: %u/%u/%u/%u/%u\n",
                loops * 1000.0 / (double)(now - start_ms), MEM32(0x434F60), step_min, step_max,
                hist[0], hist[1], hist[2], hist[3], hist[4]);
        fflush(stderr);
        memset(hist, 0, sizeof hist);
        loops = 0;
        start_ms = now;
    }
}
