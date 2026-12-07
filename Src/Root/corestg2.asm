;---------------------------------
; QCore stage 2: entry code
;
; Assembled as an ELF object (nasm -f elf32) and linked with the C++
; objects by compile.sh, using corestg2.ld. The linked result is
; turned into a flat binary at 0x0A00, where stage 1 jumps to it.
;
; On disk, and as loaded by the boot sector, the sections follow each
; other: .text, .rodata, .data (.bss takes no bytes). .text runs where
; it is loaded; this code copies .rodata/.data to their own addresses
; and clears .bss (all addresses come from corestg2.ld) before anything
; else runs.
;---------------------------------
BITS 32

GLOBAL _start
EXTERN stage2_main			; Src/cpp/stage2/stage2_main.cpp

; from corestg2.ld
EXTERN __rodata_start, __rodata_load, __rodata_size
EXTERN __data_start, __data_load, __data_size
EXTERN __bss_start, __bss_end


SECTION .entry				; placed first in .text by corestg2.ld

_start:
	MOV AX, 0x20		; GDT 4: flat data segment
	MOV DS, AX
	MOV ES, AX
	MOV FS, AX
	MOV GS, AX

	MOV AX, 0x10		; GDT 2: stack segment, base 0, bottom 0x90000
	MOV SS, AX
	MOV ESP, 0x00098000	; well below the EBDA and memdisk (top of conventional memory), which the BIOS calls still need

	; copy .rodata and .data from where they were loaded to their
	; own addresses, clear .bss
	CLD
	MOV ESI, __rodata_load
	MOV EDI, __rodata_start
	MOV ECX, __rodata_size
	REP MOVSB

	MOV ESI, __data_load
	MOV EDI, __data_start
	MOV ECX, __data_size
	REP MOVSB

	MOV EDI, __bss_start
	MOV ECX, __bss_end
	SUB ECX, EDI
	XOR EAX, EAX
	REP STOSB

	MOVZX EAX, DL		; boot drive from stage 1 (nothing above touches EDX)
	CALL stage2_main	; stage2_main(std::uint8_t boot_drive)

END:
	HLT
	JMP END


SECTION .text

%include	"idt.inc"

%include	"bios.inc"


; NASM objects don't get this note by default; without it ld assumes
; an executable stack and warns
SECTION .note.GNU-stack noalloc noexec nowrite progbits
