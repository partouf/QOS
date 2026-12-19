#pragma once

// Visibility: C++ is compiled with -fvisibility=hidden (tools/cxxflags.sh), so
// every symbol is internal to the C++ code unless exported. Exported symbols
// are the interface NASM code may use, like a PE export table. QOS_C_CALL
// (callable from NASM) exports; use QOS_EXPORT for anything else NASM needs.
#define QOS_EXPORT __attribute__((visibility("default")))

// QOS calling convention for C++ code (GCC regparm(3)):
//   arguments 1..3 in EAX, EDX, ECX, further arguments on the stack
//   caller removes stack arguments
//   result in EAX (EDX:EAX for 64bit)
//   EAX, ECX, EDX may be overwritten; EBX, ESI, EDI, EBP are preserved
//
// From NASM (qkernel.asm):
//   MOV EAX, <BootInfo pointer>
//   CALL kernel_main	; kernel_main(const BootInfo *)
//
// In 64-bit code (QKernel in the 64-bit image, Docs/LongMode.md) the
// System V convention, which already passes arguments in registers:
// RDI, RSI, RDX, RCX, R8, R9, the result in RAX; RBX, RBP, R12..R15 preserved.
#if defined(__x86_64__)
#define QOS_C_CALL extern "C" QOS_EXPORT
#define QOS_CALL
#else
#define QOS_C_CALL extern "C" QOS_EXPORT __attribute__((regparm(3)))

#define QOS_CALL __attribute__((regparm(3)))
#endif

// Emit a NASM comment into the generated assembly (tools/cpp2asm.sh).
// Works at file scope and inside functions; the text must be a string literal.
//   QOS_ASM_COMMENT("returns x * x");
#define QOS_ASM_COMMENT(text) __asm__("; " text)
