#!/bin/sh
# Filter g++ assembly output (see tools/cpp2asm.sh) down to what QOS needs.
#
# usage: tools/asmfilter.sh [file.s ...] > out.s
#        tools/cpp2asm.sh ... ; tools/asmfilter.sh < Output/asm/foo.s
#
# Reads the given files (or stdin) and writes the result to stdout.
#
# Stage 1: remove directives that carry no meaning for QOS
#   .file .ident .intel_syntax  source/compiler bookkeeping
#   .type .size                 ELF symbol metadata
#   .cfi_* .loc                 unwind and debug info
#   .addrsig*                   linker hints
#   .section .note.GNU-stack    ELF "non-executable stack" marker
#   #APP #NO_APP # <n> "file"   markers around inline asm (QOS_ASM_COMMENT)
#
# Stage 2: translate to NASM
#   .text           dropped (QOS images are one flat section)
#   .globl <sym>    dropped (no linker; everything is %included)
#   .p2align N      ALIGN 2^N  (only the plain one-argument form)
#   SIZE PTR [...]  SIZE [...] (bracketed operands only; a bare symbol
#                   like 'DWORD PTR counter' still needs brackets added)
#
# Not handled yet: other section switches (.data .bss .section),
# .align, data (.long .string .zero ...), PTR on bare symbols, .L labels.
set -e

sed -E \
	-e '/^[[:space:]]*\.(file|ident|intel_syntax|type|size|loc|addrsig|addrsig_sym)([[:space:]]|$)/d' \
	-e '/^[[:space:]]*\.cfi_[a-z_]+([[:space:]]|$)/d' \
	-e '/^[[:space:]]*\.section[[:space:]]+\.note\.GNU-stack/d' \
	-e '/^#(APP|NO_APP)[[:space:]]*$/d' \
	-e '/^# [0-9]+ "/d' \
	-e '/^[[:space:]]*\.text[[:space:]]*$/d' \
	-e '/^[[:space:]]*\.globl[[:space:]]/d' \
	-e 's/\b(BYTE|WORD|DWORD|QWORD|TBYTE) PTR \[/\1 [/g' \
	"$@" |
awk '
	/^[[:space:]]*\.p2align[[:space:]]+[0-9]+[[:space:]]*$/ {
		match($0, /^[[:space:]]*/)
		printf "%sALIGN %d\n", substr($0, 1, RLENGTH), 2 ^ $2
		next
	}
	{ print }
'
