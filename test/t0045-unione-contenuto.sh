#!/bin/sh
# t0045-unione-contenuto.sh - il contenuto dell'unione a 3 vie (REQ-F-011,
# D-078, D-029).
#
# Il riferimento e' git merge-file lanciato a mano sulle tre versioni
# (base, nostra = la repo che fa update, loro = la versione ricevuta), con
# le etichette "ours" e "theirs": e' il motore che l'unione di git shared
# deve usare, qualunque strada prenda. Per ogni caso: unione pulita con il
# file e il commit uguali al riferimento byte per byte, oppure conflitto
# con i marker uguali al riferimento e gli stage 1/2/3 nell'index. Forme
# diverse di modifiche, conflitti multipli, merge.conflictStyle=diff3,
# file senza a capo finale, file lungo, unione senza base, path con spazi
# e accenti, core.autocrlf, e mai file temporanei .merge_file_* lasciati
# nella repo. I binari sono in t0022.

. "$(dirname "$0")/lib.sh"

# scrivi <file> <testo>: "|" al posto degli a capo; un "%" in fondo vuol
# dire senza a capo finale
scrivi() {
	case "$2" in
	*%) printf '%s' "${2%\%}" | tr '|' '\n' >"$1" ;;
	*) printf '%s\n' "$2" | tr '|' '\n' >"$1" ;;
	esac
}

# coppia <A> <B> <path in A> <path in B>: A condivide il file, B lo collega
coppia() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	case "$3" in */*) mkdir -p "${3%/*}" ;; esac
	scrivi "$3" "a|b|c|d|e"
	git add -- "$3"
	git commit -q -m init
	git shared set -c -- "$3" >/dev/null
	make_repo "$2"
	cd "$TRASH/$2" || exit 1
	put o.txt o
	case "$4" in */*) mkdir -p "${4%/*}" ;; esac
	git shared link -c "../$1/$3" "$4" >/dev/null
}

# Repo e path dei casi: RA pubblica, RB unisce
RA=A
RB=B
PA=f.h
PB=f.h
STILE=

# riallinea <base>: A scrive la base e pubblica, B la applica
riallinea() {
	cd "$TRASH/$RA" || exit 1
	scrivi "$PA" "$1"
	git commit -q -a -m base
	git shared publish >/dev/null 2>&1
	cd "$TRASH/$RB" || exit 1
	git shared update -c >/dev/null 2>&1
}

# riferimento <base> <nostra> <loro>: in $TRASH/m.exp il risultato di git
# merge-file; RIF = numero di conflitti (0 = pulita)
riferimento() {
	scrivi "$TRASH/m.base" "$1"
	scrivi "$TRASH/m.ours" "$2"
	scrivi "$TRASH/m.theirs" "$3"
	# shellcheck disable=SC2086 # STILE vuoto o un'opzione
	git merge-file -p $STILE -L ours -L base -L theirs \
		"$TRASH/m.ours" "$TRASH/m.base" "$TRASH/m.theirs" >"$TRASH/m.exp"
	RIF=$?
}

# controlla <descrizione>: l'esito di update -c (in $RC) contro il
# riferimento; poi A e B tornano allineate
controlla() {
	if [ "$RIF" -eq 0 ]; then
		expect_rc "$1: unione pulita" 0
		expect_ok "$1: file come git merge-file" cmp -s "$PB" "$TRASH/m.exp"
		git show "HEAD:$PB" >"$TRASH/m.head" 2>/dev/null
		expect_ok "$1: commit come git merge-file" cmp -s "$TRASH/m.head" "$TRASH/m.exp"
		git shared publish >/dev/null 2>&1
		(cd "$TRASH/$RA" && git shared update -c) >/dev/null 2>&1
	else
		expect_rc "$1: conflitto" 1
		expect_ok "$1: marker come git merge-file" cmp -s "$PB" "$TRASH/m.exp"
		expect_eq "$1: stage 1 = base" "$(git rev-parse -q --verify ":1:$PB")" \
			"$(git hash-object "$TRASH/m.base")"
		expect_eq "$1: stage 2 = nostra" "$(git rev-parse -q --verify ":2:$PB")" \
			"$(git hash-object "$TRASH/m.ours")"
		expect_eq "$1: stage 3 = loro" "$(git rev-parse -q --verify ":3:$PB")" \
			"$(git hash-object "$TRASH/m.theirs")"
		git shared update --theirs -c >/dev/null 2>&1
	fi
	expect_eq "$1: nessun file temporaneo" \
		"$(ls -A "$TRASH/$RB" | grep -c '^\.merge_file_')" 0
}

# caso <descrizione> <base> <nostra (B)> <loro (A)>. Una prima riga
# "caso N", uguale nelle tre versioni, rende ogni base unica: un contenuto
# gia' comparso nella storia non entra nella ricerca della base (si prova
# l'unione, non quella).
NCASO=0
caso() {
	NCASO=$((NCASO + 1))
	_c="caso $NCASO|"
	riallinea "$_c$2"
	cd "$TRASH/$RA" || exit 1
	scrivi "$PA" "$_c$4"
	git commit -q -a -m loro
	git shared publish >/dev/null 2>&1
	cd "$TRASH/$RB" || exit 1
	scrivi "$PB" "$_c$3"
	git commit -q -a -m nostra
	riferimento "$_c$2" "$_c$3" "$_c$4"
	run git shared update -c
	controlla "$1"
}

coppia A B f.h f.h

# --- unioni pulite ---------------------------------------------------------------
caso "righe lontane" "a|b|c|d|e" "a|b|c|d|E" "A|b|c|d|e"
caso "stessa modifica e una diversa" "a|b|c|d|e" "A|b|c|d|E" "A|b|c|d|e"
caso "aggiunta in testa e in fondo" "a|b|c|d|e" "z|a|b|c|d|e" "a|b|c|d|e|f"
caso "righe tolte e modifica lontana" "a|b|c|d|e|f|g" "a|b|c|d|e" "A|b|c|d|e|f|g"
caso "spazi, tab e accenti nelle righe" "a|b c|d|e	x|è" "a|b c|d|e	x|È" "à|b c|d|e	x|è"
caso "senza a capo finale" "a|b|c%" "A|b|c%" "a|b|C%"
LUNGO=$(seq 1 300 | tr '\n' '|')
caso "file lungo" "${LUNGO%|}" \
	"$(seq 1 300 | sed 's/^20$/venti/' | tr '\n' '|' | sed 's/|$//')" \
	"$(seq 1 300 | sed 's/^250$/duecentocinquanta/; s/^100$/100|cento bis/' | tr '\n' '|' | sed 's/|$//')"

# --- conflitti -------------------------------------------------------------------
caso "stessa riga" "a|b|c|d|e" "a|b|X|d|e" "a|b|Y|d|e"
caso "righe vicine" "a|b|c|d|e" "a|B|c|d|e" "a|b|C|d|e"
caso "aggiunte diverse in fondo" "a|b|c|d|e" "a|b|c|d|e|f" "a|b|c|d|e|g"
caso "conflitti multipli" "a|b|c|d|e|f|g|h|i" "A1|b|c|d|E1|f|g|h|I1" "A2|b|c|d|E2|f|g|h|I2"
caso "conflitto e unione pulita insieme" "a|b|c|d|e|f|g|h|i" "X|b|c|d|e|f|g|h|i" "Y|b|c|d|e|f|g|h|I"
caso "senza a capo finale, in conflitto" "a|b|c%" "a|b|X%" "a|b|Y%"

# --- merge.conflictStyle=diff3: i marker con la base ------------------------------
git -C "$TRASH/B" config merge.conflictStyle diff3
STILE=--diff3
caso "diff3" "a|b|c|d|e" "a|b|X|d|e" "a|b|Y|d|e"
git -C "$TRASH/B" config --unset merge.conflictStyle
STILE=

# --- unione senza base (D-029, D-102): link --merge su un file che esiste ---------
# Il file di N non e' nessuna versione: link --merge scrive base = none
# (D-137) e update unisce senza base.
riallinea "senza base|a|b|c|d|e"
make_repo N
cd "$TRASH/N" || exit 1
put o.txt o
scrivi f.h "mio|senza base|a|b"
git add f.h
git commit -q -m "f.h di N"
git shared link -c --merge ../A/f.h >/dev/null
expect_eq "senza base: base none in .gitshared" \
	"$(git config -f .gitshared shared.f.h.base)" none
: >"$TRASH/m.vuoto"
scrivi "$TRASH/m.ours" "mio|senza base|a|b"
scrivi "$TRASH/m.theirs" "senza base|a|b|c|d|e"
git merge-file -p -L ours -L base -L theirs \
	"$TRASH/m.ours" "$TRASH/m.vuoto" "$TRASH/m.theirs" >"$TRASH/m.exp"
run git shared update
expect_rc "senza base: conflitto" 1
expect_ok "senza base: marker come git merge-file" cmp -s f.h "$TRASH/m.exp"
expect_eq "senza base: stage 1 vuoto" "$(git rev-parse -q --verify :1:f.h)" \
	"$(git hash-object "$TRASH/m.vuoto")"
expect_eq "senza base: nessun file temporaneo" "$(ls -A | grep -c '^\.merge_file_')" 0

# --- path con spazi e accenti ------------------------------------------------------
coppia C D "dir con spazi/è uno.h" "sotto dir/è due.h"
RA=C
RB=D
PA="dir con spazi/è uno.h"
PB="sotto dir/è due.h"
caso "path con spazi e accenti, pulita" "a|b|c|d|e" "a|b|c|d|E" "A|b|c|d|e"
caso "path con spazi e accenti, conflitto" "a|b|c|d|e" "a|b|X|d|e" "a|b|Y|d|e"

# --- core.autocrlf=true: il file unito come lo scriverebbe un checkout -----------
# L'index ha il risultato con LF; nel working tree le righe sono CRLF come
# per ogni file scritto da git con autocrlf (git merge fa lo stesso).
coppia E F f.h f.h
RA=E
RB=F
PA=f.h
PB=f.h
git -C "$TRASH/F" config core.autocrlf true
riallinea "a|b|c|d|e"
cd "$TRASH/E" || exit 1
scrivi f.h "A|b|c|d|e"
git commit -q -a -m loro
git shared publish >/dev/null 2>&1
cd "$TRASH/F" || exit 1
scrivi f.h "a|b|c|d|E"
git commit -q -a -m nostra
riferimento "a|b|c|d|e" "a|b|c|d|E" "A|b|c|d|e"
run git shared update -c
expect_rc "autocrlf: unione pulita" 0
git show HEAD:f.h >"$TRASH/m.head"
expect_ok "autocrlf: commit come git merge-file (LF)" cmp -s "$TRASH/m.head" "$TRASH/m.exp"
sed 's/$/\r/' "$TRASH/m.exp" >"$TRASH/m.crlf"
expect_ok "autocrlf: file nel working tree con CRLF" cmp -s f.h "$TRASH/m.crlf"
expect_eq "autocrlf: niente da committare" "$(git status --porcelain -- f.h)" ""

done_testing
