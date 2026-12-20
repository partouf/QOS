%ifndef _USERMODE_INC_
%define _USERMODE_INC_

;---------------------------------
; Entering ring 3 and coming back (QKernel), used by Src/cpp/kernel/programs/usermode.cpp
;
;   QOS_C_CALL std::uint32_t enter_user(std::uintptr_t entry,       ; EAX
;                                       std::uintptr_t user_stack,  ; EDX
;                                       std::uint32_t *return_esp); ; ECX
;     Saves the kernel's EFLAGS (its interrupt flag) and callee-saved
;     registers on its stack and that ESP in *return_esp, loads the user
;     data segments but GS (usermode::run set it: the program's start
;     value, usermode::set_thread_data) and IRETs to entry in ring 3 with ESP = user_stack and
;     interrupts enabled (an interrupt switches to the TSS's kernel stack;
;     system calls and module calls are interrupt gates, so they run with
;     interrupts off). In 64-bit code also RDI = the word above the
;     "return address" at user_stack (the entry's argument).
;     Returns (with the exit code in EAX) only when the program calls
;     exit_to_kernel through the EXIT system call.
;
;   QOS_C_CALL void exit_to_kernel(std::uint32_t code,              ; EAX
;                                  std::uint32_t return_esp);       ; EDX
;     Switches back to the stack enter_user saved and returns from
;     enter_user with EAX = code and the kernel's EFLAGS again. Called on the kernel stack of the
;     system call (SS is the kernel stack segment there already).
;
; Assembled as 64-bit code (long mode, Docs/LongMode.md) PUSHFD, POPFD and
; IRETD don't exist: PUSHFQ, POPFQ, IRETQ; the arguments come in RDI, RSI,
; RDX (System V), the callee-saved registers are RBX, RBP, R12..R15, and
; *return_esp holds a 64-bit RSP. USER_CODE is a 64-bit segment there:
; the 64-bit image runs only 64-bit programs.
;---------------------------------

GLOBAL enter_user
GLOBAL exit_to_kernel

%define USERMODE_USER_CODE	(0x18 | 3)	; RPL 3
%define USERMODE_USER_DATA	(0x28 | 3)
%define USERMODE_EFLAGS		0x00000202	; bit 1 is always 1; IF = 1: interrupts (timer, keyboard) while a program runs

enter_user:
%if __?BITS?__ == 64
	PUSHFQ
	CLI				; nothing between here and ring 3
	PUSH RBP
	PUSH RBX
	PUSH R12
	PUSH R13
	PUSH R14
	PUSH R15
	MOV [RDX], RSP			; exit_to_kernel comes back here

	MOV CX, USERMODE_USER_DATA
	MOV DS, CX
	MOV ES, CX			; not FS: that would reset FS_BASE, the thread's base

	PUSH QWORD USERMODE_USER_DATA	; SS
	PUSH RSI			; RSP
	PUSH QWORD USERMODE_EFLAGS	; RFLAGS
	PUSH QWORD USERMODE_USER_CODE	; CS
	PUSH RDI			; RIP
	MOV RDI, [RSI + 8]		; the entry's argument, also in RDI (System V): the block, a thread's argument
	IRETQ				; CS has RPL 3: to ring 3, with SS:RSP from the frame

exit_to_kernel:
	MOV RSP, RSI
	POP R15
	POP R14
	POP R13
	POP R12
	POP RBX
	POP RBP
	POPFQ				; the kernel's interrupt flag again
	MOV EAX, EDI			; the code
	RET				; out of enter_user
%else
	PUSHFD
	CLI				; nothing between here and ring 3
	PUSH EBP
	PUSH EBX
	PUSH ESI
	PUSH EDI
	MOV [ECX], ESP			; exit_to_kernel comes back here

	MOV CX, USERMODE_USER_DATA
	MOV DS, CX
	MOV ES, CX
	MOV FS, CX

	PUSH DWORD USERMODE_USER_DATA	; SS
	PUSH EDX			; ESP
	PUSH DWORD USERMODE_EFLAGS	; EFLAGS
	PUSH DWORD USERMODE_USER_CODE	; CS
	PUSH EAX			; EIP
	IRETD				; CS has RPL 3: to ring 3, with SS:ESP from the frame

exit_to_kernel:
	MOV ESP, EDX
	POP EDI
	POP ESI
	POP EBX
	POP EBP
	POPFD				; the kernel's interrupt flag again
	RET				; out of enter_user, EAX = code
%endif
;---------------------------------


%endif
