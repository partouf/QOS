#pragma once

// QOS calling convention for C++ code (GCC regparm(3)):
//   arguments 1..3 in EAX, EDX, ECX, further arguments on the stack
//   caller removes stack arguments
//   result in EAX (EDX:EAX for 64bit)
//   EAX, ECX, EDX may be overwritten; EBX, ESI, EDI, EBP are preserved
//
// From NASM:
//   MOV EAX, 7
//   CALL square		; EAX = 49
#define QOS_C_CALL extern "C" __attribute__((regparm(3)))

#define QOS_CALL __attribute__((regparm(3)))

// Emit a NASM comment into the generated assembly (tools/cpp2asm.sh).
// Works at file scope and inside functions; the text must be a string literal.
//   QOS_ASM_COMMENT("returns x * x");
#define QOS_ASM_COMMENT(text) __asm__("; " text)
