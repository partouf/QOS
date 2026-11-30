;------------------------
;------------------------
; VDIR Prefix (S2)
;
; Directory table (FS_VDIR, see fs.inc). The root directory has no
; entry: its file table is always sector 3. compile.sh generates the
; FS_DIR lines (VDIR_ENTRIES, Output/vdir.inc, DIRECTORY_COUNT of them):
; bin (table in sector 4), mods (5), and etc, whose table follows the files.
;------------------------

%include	"fs.inc"

%ifndef VDIR_ENTRIES
%error "DIRECTORY_COUNT / VDIR_ENTRIES not defined: build with compile.sh"
%endif

istruc FS_VDIR
	at FS_VDIR.directory_count,	DB DIRECTORY_COUNT
iend

%include	VDIR_ENTRIES

times 512-($-$$)	DB 0
