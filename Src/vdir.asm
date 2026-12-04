;------------------------
;------------------------
; VDIR Prefix (S2)
;
; Directory table (FS_VDIR, see fs.inc), empty: compile.sh adds the
; directories afterwards with tools/qosfs (qosfs mkdir), which gives each
; one's file table the first free sector. The root directory has no
; entry: its file table is always sector 3.
;------------------------

%include	"fs.inc"

istruc FS_VDIR
	at FS_VDIR.directory_count,	DB 0
iend

times 512-($-$$)	DB 0
