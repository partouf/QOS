%ifndef _USERMODE_INC_
%define _USERMODE_INC_

;---------------------------------
; Entering ring 3 and coming back (QKernel), used by Src/cpp/kernel/usermode.cpp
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
;     interrupts off).
;     Returns (with the exit code in EAX) only when the program calls
;     exit_to_kernel through the EXIT system call.
;
;   QOS_C_CALL void exit_to_kernel(std::uint32_t code,              ; EAX
;                                  std::uint32_t return_esp);       ; EDX
;     Switches back to the stack enter_user saved and returns from
;     enter_user with EAX = code and the kernel's EFLAGS again. Called on the kernel stack of the
;     system call (SS is the kernel stack segment there already).
;---------------------------------

GLOBAL enter_user
GLOBAL exit_to_kernel

%define USERMODE_USER_CODE	(0x18 | 3)	; RPL 3
%define USERMODE_USER_DATA	(0x28 | 3)
%define USERMODE_EFLAGS		0x00000202	; bit 1 is always 1; IF = 1: interrupts (timer, keyboard) while a program runs

enter_user:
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
;---------------------------------


%endif
