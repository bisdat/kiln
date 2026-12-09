// SPDX-License-Identifier: MIT
// Entry stubs for Vulkan functions hooked or returned by kiln.ui on Windows x64.
//
// RTSS (RTSSHooks64.dll) High detection inline-hooks Vulkan pointers returned by
// vkGetInstanceProcAddr / vkGetDeviceProcAddr using a 5-byte relative JMP (E9 rel32).
// Observed in KR-G8BX (enshrouded.exe.17872.dmp, RTSSHooks64.dll): when a target starts
// with 0x55 (push rbp), RTSS skips byte +0 and patches bytes +1..+5 while stealing 5
// raw bytes without decoding REX prefixes. On clang-cl x64 prologues such as
// `55 41 57 41 56 41 55` (push rbp; push r15; push r14; push r13), that leaves `55`
// active (shifting RSP by 8 bytes before RTSS enters) and splits `41 55` in half,
// crashing in vkCreateDevice with 0xc0000005 at RIP = 0x2.
//
// In the same dump, RTSS cleanly hooks MSVC-style `48 89 5c 24 10/18` (`mov [rsp+disp8], rbx`)
// at offset +0 (flags 0x42, stolen size 5). Each stub below starts 16-byte aligned with
// three 5-byte Windows x64 shadow-space home stores followed by a 5-byte tail JMP to the
// C++ detour:
//   +0x00: 48 89 4c 24 08   mov [rsp + 0x08], rcx
//   +0x05: 48 89 54 24 10   mov [rsp + 0x10], rdx
//   +0x0a: 4c 89 44 24 18   mov [rsp + 0x18], r8
//   +0x0f: e9 <rel32>       jmp target_fn
// Bytes [0..15) have clean 5-byte instruction boundaries at 5, 10, and 15, contain no
// RIP-relative displacements, branches, or RSP mutations, preserve all argument registers
// and Win64 16-byte stack alignment across the tail jump, and safely accommodate both
// 5-byte E9 hooks (RTSS) and 14-byte far jumps without touching the tail JMP at +15.
#pragma once

#if defined(_WIN32) && (defined(__x86_64__) || defined(_M_X64))
#define KUI_VK_RTSS_STUB(stub_name, ret_type, args_decl, target_fn) \
    __attribute__((naked, noinline, aligned(16))) ret_type VKAPI_CALL stub_name args_decl { \
        __asm__ volatile(                                                                  \
            "mov %%rcx, 8(%%rsp)\n\t"                                                      \
            "mov %%rdx, 16(%%rsp)\n\t"                                                     \
            "mov %%r8, 24(%%rsp)\n\t"                                                      \
            "jmp %P0\n\t"                                                                  \
            :                                                                              \
            : "s"(target_fn));                                                             \
    }
#define KUI_VK_NOINLINE __declspec(noinline)
#define KUI_VK_ENTRY(fn) (&rtss_##fn)
#else
#define KUI_VK_NOINLINE
#define KUI_VK_ENTRY(fn) (&fn)
#endif
