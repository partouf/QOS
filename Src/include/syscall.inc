%ifndef _SYSCALL_INC_
%define _SYSCALL_INC_

;---------------------------------
; System call entry (INT 0x80) and module call entry (INT 0x81),
; QKernel only
;
; qos::syscall::init (Src/cpp/kernel/syscall.cpp) points IDT vector 0x80
; here, with DPL 3 so ring 3 may use INT 0x80. The CPU arrives with
; interrupts disabled (interrupt gate); from ring 3 it has already
; switched to the kernel stack from the TSS.
;
; Both save every register and DS/ES, load the kernel data segments, call
;   QOS_C_CALL void syscall_handler(qos::syscall::Frame *frame)
;   QOS_C_CALL void module_call_handler(qos::syscall::Frame *frame)
; and return with IRET. The handler's changes to the frame (EAX: the
; return value) end up in the caller's registers. qos::symbols::init
; (Src/cpp/kernel/symbols.cpp) installs vector 0x81.
;---------------------------------

GLOBAL SYSCALL_ENTRY
GLOBAL MODULE_CALL_ENTRY
EXTERN syscall_handler
EXTERN module_call_handler

%define SYSCALL_DATA_SELECTOR	0x20	; kernel data

; SYSCALL_STUB handler: the common entry code, calling handler
%macro SYSCALL_STUB 1
	PUSHAD				; EAX, ECX, EDX, EBX, ESP, EBP, ESI, EDI
	PUSH DS
	PUSH ES

	MOV AX, SYSCALL_DATA_SELECTOR
	MOV DS, AX
	MOV ES, AX

	CLD				; a program's DF: the kernel's string instructions go up
	MOV EAX, ESP			; qos::syscall::Frame *
	CALL %1

	POP ES
	POP DS
	POPAD
	IRETD
%endmacro

SYSCALL_ENTRY:
	SYSCALL_STUB syscall_handler

MODULE_CALL_ENTRY:
	SYSCALL_STUB module_call_handler
;---------------------------------


%endif
