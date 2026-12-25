%ifndef _PAGE_FAULT_INC_
%define _PAGE_FAULT_INC_

;---------------------------------
; Page fault entry, QKernel only, 64-bit only
;
; qos::writable_code::init points vector 14 here. Unlike the other
; exceptions' stubs (idt.inc) this one can return: it saves every register
; and asks
;   QOS_C_CALL bool page_fault_handler(std::uint64_t error, std::uint64_t cs)
; (Src/cpp/kernel/memory/writable_code.cpp). True: the instruction runs
; again. False: the exception's stub goes on, everything as the CPU left it.
;---------------------------------
%if __?BITS?__ == 64

GLOBAL PAGE_FAULT_ENTRY
EXTERN page_fault_handler

%define PAGE_FAULT_VECTOR	14

; Stack on entry: [RSP] error code, RIP, CS, RFLAGS, RSP, SS
PAGE_FAULT_ENTRY:
	PUSH RAX
	PUSH RCX
	PUSH RDX
	PUSH RBX
	PUSH RBP
	PUSH RSI
	PUSH RDI
	PUSH R8
	PUSH R9
	PUSH R10
	PUSH R11
	PUSH R12
	PUSH R13
	PUSH R14
	PUSH R15
	SUB RSP, 8			; 16-byte aligned for the call: the CPU's 6, 15 registers

	CLD				; a program's DF: the kernel's string instructions go up
	MOV RDI, [RSP + 8 + 120]	; the error code
	MOV RSI, [RSP + 8 + 120 + 16]	; the interrupted CS
	CALL page_fault_handler

	ADD RSP, 8
	TEST AL, AL			; POP leaves the flags alone
	POP R15
	POP R14
	POP R13
	POP R12
	POP R11
	POP R10
	POP R9
	POP R8
	POP RDI
	POP RSI
	POP RBP
	POP RBX
	POP RDX
	POP RCX
	POP RAX
	JZ .exception
	ADD RSP, 8			; the error code
	IRETQ
.exception:
	JMP NEAR ISR_STUBS + PAGE_FAULT_VECTOR * ISR_STUB_SIZE

%endif

%endif
