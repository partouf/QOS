;------------------------
;------------------------
; File table of a directory (FS_FILE_TABLE, see fs.inc): bin (S4), mods
; (S5) and the ones after the files (etc). compile.sh assembles it once
; per directory with FILE_COUNT and ENTRIES, the generated file with the
; directory's FS_FILE lines (Output/dir_<directory>.inc).
;------------------------

%include	"fs.inc"

%ifndef ENTRIES
%error "FILE_COUNT / ENTRIES not defined: build with compile.sh"
%endif

istruc FS_FILE_TABLE
	at FS_FILE_TABLE.file_count,	DB FILE_COUNT
iend

%include	ENTRIES

times 512-($-$$)	DB 0
