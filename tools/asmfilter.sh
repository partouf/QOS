#!/bin/sh
# Filter g++ assembly output (see tools/cpp2asm.sh) down to what QOS needs.
#
# usage: tools/asmfilter.sh [file.s] > out.s
#        tools/asmfilter.sh < file.s > out.s
#
# Reads the given file (or stdin) and writes the result to stdout.
# The file name (without .raw.s / .s) becomes the prefix for file-local
# labels; with stdin the prefix is 'asm'.
#
# Stage 1: remove directives that carry no meaning for QOS
#   .file .ident .intel_syntax  source/compiler bookkeeping
#   .type .size                 ELF symbol metadata
#   .cfi_* .loc                 unwind and debug info
#   .addrsig*                   linker hints
#   .section .note.GNU-stack    ELF "non-executable stack" marker
#   #APP #NO_APP # <n> "file"   markers around inline asm (QOS_ASM_COMMENT)
#
# Stage 2: translate operands to NASM
#   SIZE PTR [...]          SIZE [...]
#   SIZE PTR x              SIZE [x]    a bare symbol or address is a memory
#                                       operand in GAS, an address in NASM
#                                       (e.g. 'DWORD PTR counter', 'BYTE PTR ds:1105')
#   SIZE PTR sym[idx]       SIZE [sym+idx]
#   [SIZE PTR sym[idx]]     SIZE [sym+idx]  (jump tables)
#   sym[idx]                [sym+idx]
#   OFFSET FLAT:x           x           address of x
#   [ds:x]                  [x]         DS is the default segment already
#
# Stage 3: translate labels, sections and data to NASM
#   file-local labels       <prefix>_name  every label defined here but not
#                           (.Lxxx -> <prefix>_Lxxx)  .globl: branch targets and
#                           string literals (.L*), static/anonymous-namespace
#                           symbols, switch tables (CSWTCH.n). All generated
#                           files share one NASM namespace, so these would
#                           clash between files; and NASM would make '.L'
#                           labels local to the previous label, while g++
#                           uses them across functions.
#   sections                SECTION .text / .rodata / .data / .bss
#                           .text, .text.*            -> .text
#                           .rodata, .rodata.*        -> .rodata
#                           .data, .data.*            -> .data
#                           .bss, .bss.*              -> .bss (no bytes in the image)
#                           anything else is an error. The output starts and
#                           ends in SECTION .text, so the NASM code that
#                           %includes it stays in .text. corestg2.asm decides
#                           where each section lives.
#   .local <sym>            dropped
#   .globl <sym>            dropped (no linker; everything is %included)
#   .hidden <sym>           dropped. Hidden (-fvisibility=hidden) symbols stay
#                           global: other C++ files use them by the same name,
#                           because a declaration in a header doesn't carry
#                           the hidden attribute. Exported (QOS_EXPORT) only
#                           documents what NASM code may use.
#   .string "x" / .ascii "x"           DB `x`, 0 / DB `x`
#   .byte .value .short .word .long .int .quad   DB DW DW DW DD DD DQ
#   .zero N                 TIMES N DB 0    (RESB N in .bss)
#   .comm sym,N,A           in .bss: ALIGNB A / sym: / RESB N
#   .align N                ALIGN N, DB 0   (ALIGNB N in .bss)
#   .p2align N              ALIGN 2^N       (ALIGNB in .bss; plain one-argument form only)
set -e

if [ $# -gt 0 ]; then
	PREFIX=$(basename "$1")
	PREFIX=${PREFIX%.s}
	PREFIX=${PREFIX%.raw}
else
	PREFIX=asm
fi
PREFIX=$(printf '%s' "$PREFIX" | tr -c 'A-Za-z0-9_' '_')

SIZE='(BYTE|WORD|DWORD|QWORD|TBYTE)'
SYM='\.?[A-Za-z_][A-Za-z0-9_.]*'
NOSTR='/^[[:space:]]*\.(string|ascii)[[:space:]]/!'

sed -E \
	-e '/^[[:space:]]*\.(file|ident|intel_syntax|type|size|loc|addrsig|addrsig_sym)([[:space:]]|$)/d' \
	-e '/^[[:space:]]*\.cfi_[a-z_]+([[:space:]]|$)/d' \
	-e '/^[[:space:]]*\.section[[:space:]]+\.note\.GNU-stack/d' \
	-e '/^#(APP|NO_APP)[[:space:]]*$/d' \
	-e '/^# [0-9]+ "/d' \
	-e "${NOSTR}s/\\[${SIZE} PTR (${SYM})\\[([^]]*)\\]\\]/\\1 [\\2+\\3]/g" \
	-e "${NOSTR}s/\\b${SIZE} PTR (${SYM})\\[([^]]*)\\]/\\1 [\\2+\\3]/g" \
	-e "${NOSTR}s/\\b${SIZE} PTR \\[/\\1 [/g" \
	-e "${NOSTR}s/\\b${SIZE} PTR ([^],[;[:space:]]+)[[:space:]]*(,|\$)/\\1 [\\2]\\3/g" \
	-e "${NOSTR}s/(^|[[:space:],])(${SYM})\\[([^]]*)\\]/\\1[\\2+\\3]/g" \
	-e "${NOSTR}s/OFFSET FLAT://g" \
	-e "${NOSTR}s/\\[ds:/[/g" \
	"$@" |
awk -v prefix="$PREFIX" '
	BEGIN {
		data[".byte"]  = "DB"
		data[".value"] = "DW"; data[".short"] = "DW"; data[".word"] = "DW"
		data[".long"]  = "DD"; data[".int"]   = "DD"
		data[".quad"]  = "DQ"
		n = 0
		cur = ".text"
		emit("SECTION .text")
	}

	# NASM section for a GAS section name, "" if unsupported
	function section_of(name) {
		if (name ~ /^\.text($|\.)/)   return ".text"
		if (name ~ /^\.rodata($|\.)/) return ".rodata"
		if (name ~ /^\.data($|\.)/)   return ".data"
		if (name ~ /^\.bss($|\.)/)    return ".bss"
		return ""
	}

	function switch_to(sec) {
		if (sec != cur) {
			emit("SECTION " sec)
			cur = sec
		}
	}

	function lead() {
		match($0, /^[[:space:]]*/)
		return substr($0, 1, RLENGTH)
	}

	# contents of the "..." literal; GAS escapes (\n \t \" \\ \NNN) mean
	# the same in a NASM backquote string, only ` itself needs escaping
	function literal(s) {
		s = $0
		sub(/^[^"]*"/, "", s)
		sub(/"[[:space:]]*$/, "", s)
		gsub(/`/, "\\`", s)
		return s
	}

	function emit(line, is_string) { out[++n] = line; str[n] = is_string }

	# rename every file-local symbol in s
	function relabel(s,   res, t) {
		res = ""
		while (match(s, /[A-Za-z_.$][A-Za-z0-9_.$]*/)) {
			t = substr(s, RSTART, RLENGTH)
			if ((t in defined) && !(t in global))
				t = prefix "_" (substr(t, 1, 1) == "." ? substr(t, 2) : t)
			res = res substr(s, 1, RSTART - 1) t
			s = substr(s, RSTART + RLENGTH)
		}
		return res s
	}

	/^[[:space:]]*\.globl[[:space:]]/ { global[$2] = 1; next }
	/^[[:space:]]*\.(local|hidden)([[:space:]]|$)/ { next }

	/^[[:space:]]*\.(text|data|bss)([[:space:]]|$)/ { switch_to($1); next }

	/^[[:space:]]*\.section[[:space:]]/ {
		name = $2
		sub(/,.*/, "", name)
		sec = section_of(name)
		if (sec == "") {
			printf "asmfilter: unsupported section %s\n", name > "/dev/stderr"
			failed = 1
			next
		}
		switch_to(sec)
		next
	}

	/^[A-Za-z_.$][A-Za-z0-9_.$]*:/ { defined[substr($0, 1, index($0, ":") - 1)] = 1 }

	/^[[:space:]]*\.string[[:space:]]/ { emit(sprintf("%sDB `%s`, 0", lead(), literal()), 1); next }
	/^[[:space:]]*\.ascii[[:space:]]/  { emit(sprintf("%sDB `%s`", lead(), literal()), 1); next }

	/^[[:space:]]*\.comm[[:space:]]/ {
		split($2, a, ",")
		defined[a[1]] = 1
		prev = cur
		switch_to(".bss")
		emit(sprintf("%sALIGNB %s", lead(), a[3]))
		emit(a[1] ":")
		emit(sprintf("%sRESB %s", lead(), a[2]))
		switch_to(prev)
		next
	}

	/^[[:space:]]*\.zero[[:space:]]/ {
		emit(sprintf(cur == ".bss" ? "%sRESB %s" : "%sTIMES %s DB 0", lead(), $2))
		next
	}

	/^[[:space:]]*\.align[[:space:]]/ {
		emit(sprintf(cur == ".bss" ? "%sALIGNB %s" : "%sALIGN %s, DB 0", lead(), $2))
		next
	}

	/^[[:space:]]*\.p2align[[:space:]]+[0-9]+[[:space:]]*$/ {
		emit(sprintf(cur == ".bss" ? "%sALIGNB %d" : "%sALIGN %d", lead(), 2 ^ $2))
		next
	}

	($1 in data) {
		i = index($0, $1)
		emit(substr($0, 1, i - 1) data[$1] substr($0, i + length($1)))
		next
	}

	{ emit($0) }

	END {
		if (failed)
			exit 1
		switch_to(".text")
		for (i = 1; i <= n; i++)
			print (str[i] ? out[i] : relabel(out[i]))
	}
'
