%ifndef _SYSCALL_INC_
%define _SYSCALL_INC_

;---------------------------------
; System call entry (INT 0x80), QKernel only
;
; qos::syscall::init (Src/cpp/kernel/syscall.cpp) points IDT vector 0x80
; here, with DPL 3 so ring 3 may use INT 0x80. The CPU arrives with
; interrupts disabled (interrupt gate); from ring 3 it has already
; switched to the kernel stack from the TSS.
;
; Saves every register and DS/ES, loads the kernel data segments, calls
;   QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame)
; and returns with IRET. The handler's changes to the frame (EAX: the
; return value) end up in the caller's registers.
;---------------------------------

GLOBAL SYSCALL_ENTRY
EXTERN syscall_handler

%define SYSCALL_DATA_SELECTOR	0x20	; kernel data

SYSCALL_ENTRY:
	PUSHAD				; EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI
	PUSH DS
	PUSH ES

	MOV AX, SYSCALL_DATA_SELECTOR
	MOV DS, AX
	MOV ES, AX

	MOV EAX, ESP			; qos::syscall::Frame *
	CALL syscall_handler

	POP ES
	POP DS
	POPAD
	IRETD
;---------------------------------


%endif
