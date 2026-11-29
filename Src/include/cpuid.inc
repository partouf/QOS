%ifndef _CPUID_INC_
%define _CPUID_INC_

;---------------------------------
; CPUID feature detection (32bit code)
;
; CPUID_DETECT fills the CPUID_* variables below once; after that
; test a feature with e.g.
;
;   TEST DWORD [CPUID_FEAT_EDX], CPUID_EDX_PAE
;   JZ   no_pae
;
; Variables stay 0 when CPUID or a leaf is not available, so every
; feature test simply reports "not present" on older CPUs.
;
; Requires: DS = flat data segment (base 0)
;---------------------------------

; Leaf 1, EDX
%define CPUID_EDX_FPU		(1 << 0)
%define CPUID_EDX_PSE		(1 << 3)	; 4MB pages
%define CPUID_EDX_TSC		(1 << 4)
%define CPUID_EDX_MSR		(1 << 5)	; RDMSR / WRMSR
%define CPUID_EDX_PAE		(1 << 6)	; physical address extension (64bit page entries)
%define CPUID_EDX_APIC		(1 << 9)
%define CPUID_EDX_PGE		(1 << 13)	; global pages
%define CPUID_EDX_PAT		(1 << 16)
%define CPUID_EDX_PSE36		(1 << 17)

; Extended leaf 0x80000001, EDX
%define CPUID_EXT_EDX_NX	(1 << 20)	; no-execute page bit (needs PAE + EFER.NXE)
%define CPUID_EXT_EDX_LM	(1 << 29)	; long mode (64bit)

; NX is enabled in EFER (MSR 0xC0000080) bit 11
%define MSR_EFER		0xC0000080
%define EFER_NXE		(1 << 11)


CPUID_AVAILABLE:	DB 0		; 1 when the CPUID instruction exists
CPUID_MAX_LEAF:		DD 0		; highest basic leaf
CPUID_MAX_EXT_LEAF:	DD 0		; highest extended leaf (0x8000xxxx)
CPUID_FEAT_EDX:		DD 0		; leaf 1 EDX
CPUID_FEAT_ECX:		DD 0		; leaf 1 ECX
CPUID_EXT_FEAT_EDX:	DD 0		; leaf 0x80000001 EDX
CPUID_EXT_FEAT_ECX:	DD 0		; leaf 0x80000001 ECX


;---------------------------------
; CPUID_DETECT()
;---------------------------------
CPUID_DETECT:
	PUSH EAX
	PUSH EBX
	PUSH ECX
	PUSH EDX

CPUID_DETECT_BEGIN:
	; CPUID exists when EFLAGS.ID (bit 21) can be toggled
	PUSHFD
	POP EAX
	MOV ECX, EAX
	XOR EAX, (1 << 21)
	PUSH EAX
	POPFD
	PUSHFD
	POP EAX
	PUSH ECX
	POPFD				; restore original EFLAGS
	XOR EAX, ECX
	TEST EAX, (1 << 21)
	JZ CPUID_DETECT_END

	MOV BYTE [CPUID_AVAILABLE], 1

	XOR EAX, EAX
	CPUID
	MOV [CPUID_MAX_LEAF], EAX

	CMP EAX, 1
	JB CPUID_DETECT_EXT

	MOV EAX, 1
	CPUID
	MOV [CPUID_FEAT_EDX], EDX
	MOV [CPUID_FEAT_ECX], ECX

CPUID_DETECT_EXT:
	MOV EAX, 0x80000000
	CPUID
	CMP EAX, 0x80000000		; no extended leaves: EAX <= 0x80000000
	JBE CPUID_DETECT_END
	MOV [CPUID_MAX_EXT_LEAF], EAX

	MOV EAX, 0x80000001
	CPUID
	MOV [CPUID_EXT_FEAT_EDX], EDX
	MOV [CPUID_EXT_FEAT_ECX], ECX

CPUID_DETECT_END:
	POP EDX
	POP ECX
	POP EBX
	POP EAX
	RET
;---------------------------------


%endif
