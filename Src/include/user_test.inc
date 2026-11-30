%ifndef _USER_TEST_INC_
%define _USER_TEST_INC_

;---------------------------------
; TEMPORARY: a tiny ring 3 program for testing (part 3c)
;
; QKernel copies USER_TEST_START .. USER_TEST_END to USER_TEST_ADDRESS
; (a user page) and runs it there. It prints through DEBUG_PRINT and
; exits with 42. Addresses inside it are computed for USER_TEST_ADDRESS.
;---------------------------------

GLOBAL USER_TEST_START
GLOBAL USER_TEST_END

%define USER_TEST_ADDRESS	0x00400000	; must match usermode test in kernel_main.cpp
%define USER_TEST_AT(label)	(USER_TEST_ADDRESS + (label - USER_TEST_START))

USER_TEST_START:
	MOV EAX, 0xDEB00000		; DEBUG_PRINT
	MOV EBX, USER_TEST_AT(USER_TEST_MESSAGE)
	MOV ECX, USER_TEST_MESSAGE_END - USER_TEST_MESSAGE
	INT 0x80

	MOV EAX, 0			; EXIT
	MOV EBX, 42
	INT 0x80

	JMP $				; EXIT doesn't return

USER_TEST_MESSAGE:
	DB 'hello from ring 3', 10
USER_TEST_MESSAGE_END:
USER_TEST_END:
;---------------------------------


%endif
