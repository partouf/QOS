
;------------------------
;------------------------
; ROOT Directory Index Prefix (S3)
;------------------------

TOTALFILES:	DB 3
OTHER:		DB 0,0,0, 0,0,0,0, 0,0,0,0


FIL2:		DB 'LNK_BootSct_'
ATT2:		DB 255
SEC2:		DW 6
SSP2:		DB 4
BEG2:		DW 0
LEN2:		DW 2048

FIL1:		DB 'QCore',0,0,0, 0,0,0,0
ATT1:		DB 255
SEC1:		DW 6
SSP1:		DB 2		; stage 1 (corefile)
BEG1:		DW 0
LEN1:		DW 1024

FIL3:		DB 'QCore2',0,0, 0,0,0,0	; stage 2 (corestg2), loaded by stage 1
ATT3:		DB 255
SEC3:		DW 8
SSP3:		DB 4		; see STAGE2_SIZE in compile.sh
BEG3:		DW 0
LEN3:		DW 2048


times 512-($-$$)	DB 0
