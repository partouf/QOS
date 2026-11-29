
;------------------------
;------------------------
; ROOT Directory Index Prefix (S3)
;
; QCORE2_SECTOR, QCORE2_SECTORS and QCORE2_SIZE come from compile.sh,
; which measures stage 2 after linking it.
;------------------------

%ifndef QCORE2_SECTORS
%error "QCORE2_* not defined: build with compile.sh"
%endif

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
SEC3:		DW QCORE2_SECTOR
SSP3:		DB QCORE2_SECTORS
BEG3:		DW 0
LEN3:		DW QCORE2_SIZE	; bytes


times 512-($-$$)	DB 0
