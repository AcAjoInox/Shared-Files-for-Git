#!/bin/sh
# t0044-gitshared-scrittura.sh - la sezione di .gitshared scritta da set e
# link: andata e ritorno con git config (REQ-F-001, REQ-F-002, REQ-F-021).
#
# Per ogni caso il .gitshared prodotto da git shared si confronta byte per
# byte con quello che git config scrive partendo dallo stesso file (id,
# birth, path, branch, in quest'ordine), e git config deve rileggere
# esattamente il path. Nomi e path difficili: spazi (anche in testa), '#',
# ';', '=', parentesi, apostrofo, non ASCII, cartelle; '"' e '\' solo dove
# il filesystem li ammette (non su Windows: SKIP). File di partenza: assente,
# con altre sezioni, senza a capo finale, con CRLF. Lock gia' presente: il
# comando fallisce e non tocca ne' il file ne' il lock.

. "$(dirname "$0")/lib.sh"

# atteso <prima|-> <nome> <path>: in $TRASH/.atteso il .gitshared che git
# config scrive partendo da <prima> (- = file assente: solo l'intestazione
# del .gitshared prodotto), con id e birth letti da quello prodotto
atteso() {
	_e="$TRASH/.atteso"
	if [ "$1" = - ]; then
		sed -n '/^#/p' .gitshared | sed -n '1,2p' >"$_e"
	else
		cp "$1" "$_e"
	fi
	_id=$(git config -f .gitshared "shared.$2.id")
	_birth=$(git config -f .gitshared "shared.$2.birth")
	git config -f "$_e" "shared.$2.id" "$_id"
	git config -f "$_e" "shared.$2.birth" "$_birth"
	git config -f "$_e" "shared.$2.path" "$3"
	_br=$(git symbolic-ref -q --short HEAD)
	[ -z "$_br" ] || git config -f "$_e" --add "shared.$2.branch" "$_br"
	# D-137: la base, dopo il branch
	git config -f "$_e" "shared.$2.base" "$(git config -f .gitshared "shared.$2.base")"
}

# crea <path>: file tracciato e committato; 1 se il filesystem (o git) non
# ammette il nome
crea() {
	case "$1" in
	*/*) mkdir -p "${1%/*}" 2>/dev/null || return 1 ;;
	esac
	{ printf 'contenuto\n' >"$1"; } 2>/dev/null || return 1
	git add -- "$1" 2>/dev/null || return 1
	[ "$(git -c core.quotePath=false ls-files -- "$1")" = "$1" ] || { git rm -q --cached -- "$1" 2>/dev/null; return 1; }
	git commit -q -m "$1" 2>/dev/null
}

# prova_set <descrizione> <path> [<stato>]: set -c del path, poi i controlli
# (stato atteso in status, default aligned)
prova_set() {
	_d=$1
	_p=$2
	_st=${3:-aligned}
	_n=${_p##*/}
	if [ -f .gitshared ]; then
		cp .gitshared "$TRASH/.prima"
		_prima="$TRASH/.prima"
	else
		_prima=-
	fi
	if ! crea "$_p"; then
		skip "$_d: byte per byte" "il filesystem non ammette '$_p'"
		return
	fi
	run git shared set -c -- "$_p"
	expect_rc "$_d: codice 0" 0
	atteso "$_prima" "$_n" "$_p"
	if cmp -s .gitshared "$TRASH/.atteso"; then
		ok "$_d: byte per byte come git config"
	else
		not_ok "$_d: byte per byte come git config" \
			"prodotto: $(od -c .gitshared | tail -n 6 | tr '\n' '|')" \
			"atteso:   $(od -c "$TRASH/.atteso" | tail -n 6 | tr '\n' '|')"
	fi
	expect_eq "$_d: git config rilegge il path" \
		"$(git config -f .gitshared "shared.$_n.path")" "$_p"
	expect_eq "$_d: nel commit" "$(git show HEAD:.gitshared | cmp -s - .gitshared && echo si)" "si"
	# porcelain: "file <id> <stato> <active|suspended> <path>", path per ultimo
	expect_eq "$_d: stato in status" \
		"$(git shared status --porcelain |
			sed -n 's/^file [^ ]* \([^ ]*\) [^ ]* \(.*\)$/\2|\1/p' |
			grep -cFx "$_p|$_st")" 1
}

# --- file assente: nasce con l'intestazione -------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
put o.txt o
prova_set "nuovo .gitshared" p.h

# --- nomi e path difficili, uno dopo l'altro nello stesso .gitshared -------------
prova_set "spazio" "con spazio.h"
prova_set "due spazi" "due  spazi.h"
prova_set "spazio in testa" " in testa.h"
prova_set "cancelletto" "a#b.h"
prova_set "punto e virgola" "a;b.h"
prova_set "uguale" "a=b.h"
prova_set "parentesi quadre" "a[b].h"
prova_set "apostrofo" "l'altro.h"
prova_set "non ASCII" "perché è così.h"
prova_set "maiuscole" "Maiusc.H"
prova_set "cartelle con spazi e #" "dir con spazi/sotto #1/x.h"
prova_set "virgolette" 'a"b.h'
prova_set "backslash" 'a\b.h'

# --- file senza a capo finale -----------------------------------------------------
printf '%s' "$(cat .gitshared)" >.gitshared
git commit -q -a -m "senza a capo finale"
prova_set "senza a capo finale" "dopo.h"

# --- file con CRLF ----------------------------------------------------------------
sed 's/$/\r/' .gitshared >.gitshared.crlf && mv .gitshared.crlf .gitshared
git -c core.autocrlf=false commit -q -a -m "CRLF"
prova_set "con CRLF" "crlf.h"

# --- HEAD staccato: nessuna riga branch, il file resta scollegato -----------------
git switch -q --detach
prova_set "HEAD staccato" "staccato.h" unlinked
git switch -q main 2>/dev/null || git switch -q -c main

# --- lock gia' presente: niente scritto, il lock resta ---------------------------
make_repo L
cd "$TRASH/L" || exit 1
put o.txt o
put p.h p
git shared set -c p.h >/dev/null
put q.h q
cp .gitshared "$TRASH/.prima"
: >.gitshared.lock
run git shared set -c q.h
expect_rc "lock: codice 1" 1
expect_ok "lock: .gitshared intatto" cmp -s .gitshared "$TRASH/.prima"
expect_ok "lock: il lock di un altro resta" test -f .gitshared.lock
expect_eq "lock: nessun file temporaneo" "$(ls -A | grep -c 'gitshared\.')" "1"
rm -f .gitshared.lock
run git shared set -c q.h
expect_rc "lock tolto: set riesce" 0
expect_eq "lock tolto: q.h dichiarato" "$(git config -f .gitshared shared.q.h.path)" "q.h"

# --- link: la sezione nella destinazione, con il nome della sorgente --------------
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
run git shared link -c ../A/p.h "dest con #;.h"
expect_rc "link: codice 0" 0
atteso - p.h "dest con #;.h"
expect_ok "link: byte per byte come git config" cmp -s .gitshared "$TRASH/.atteso"
expect_eq "link: stesso ID della sorgente" \
	"$(git config -f .gitshared shared.p.h.id)" \
	"$(git -C ../A config -f .gitshared shared.p.h.id)"
cp .gitshared "$TRASH/.prima"
mkdir "sotto dir"
run git shared link -c "../A/con spazio.h" "sotto dir/ è qui.h"
expect_rc "link in una cartella: codice 0" 0
atteso "$TRASH/.prima" "con spazio.h" "sotto dir/ è qui.h"
expect_ok "link in una cartella: byte per byte come git config" cmp -s .gitshared "$TRASH/.atteso"
expect_eq "link in una cartella: path riletto" \
	"$(git config -f .gitshared 'shared.con spazio.h.path')" "sotto dir/ è qui.h"

# --- una chiave riscritta: la nascita del primo push, come git config ------------
# cmd_gitshared_set riscrive la riga della chiave nella sua sezione; il
# riferimento e' git config sulla stessa copia di partenza.
git config --global shared.heir false
git init -q --bare -b main "$TRASH/srv.git"
make_repo P
cd "$TRASH/P" || exit 1
git remote add origin "$TRASH/srv.git"
put o.txt o
for n in uno.h "due con spazi.h" "tre#;.h" quattro.h; do
	crea "$n"
	git shared set -c -- "$n" >/dev/null
done
git config -f .gitshared altro.x "$(printf 'riga')"

# prova_push <descrizione> <path>: primo push del path, poi i controlli
prova_push() {
	cp .gitshared "$TRASH/.prima"
	run git shared push origin -- "$2"
	expect_rc "$1: push, codice 0" 0
	_b=$(git config -f .gitshared "shared.$2.birth")
	expect_ok "$1: nascita scritta" test "$_b" != "$(git config -f "$TRASH/.prima" "shared.$2.birth")"
	cp "$TRASH/.prima" "$TRASH/.atteso"
	git config -f "$TRASH/.atteso" "shared.$2.birth" "$_b"
	if cmp -s .gitshared "$TRASH/.atteso"; then
		ok "$1: byte per byte come git config"
	else
		not_ok "$1: byte per byte come git config" \
			"prodotto: $(od -c .gitshared | tail -n 8 | tr '\n' '|')" \
			"atteso:   $(od -c "$TRASH/.atteso" | tail -n 8 | tr '\n' '|')"
	fi
}

git add .gitshared
git commit -q -m altro
prova_push "chiave nella prima sezione" uno.h

# Un commento nella sezione e tutto il file in CRLF
filtra .gitshared awk '{ print } $0 == "[shared \"due con spazi.h\"]" { print "# una nota" }'
filtra .gitshared awk '{ printf "%s\r\n", $0 }'
git -c core.autocrlf=false commit -q -a -m "commento e CRLF"
prova_push "chiave in mezzo, commento, CRLF" "due con spazi.h"

# La sezione in fondo e il file senza a capo finale
filtra .gitshared awk '{ sub(/\r$/, ""); print }'
filtra .gitshared grep -v -e '^\[altro\]' -e '^	x = '
printf '[altro]\n\tx = riga\n' >"$TRASH/.coda"
printf '%s' "$(cat .gitshared)" >"$TRASH/.senza" && mv "$TRASH/.senza" .gitshared
git commit -q -a -m "senza a capo finale"
grep -q '"quattro.h"' .gitshared && prova_push "chiave nell'ultima sezione, senza a capo finale" quattro.h

# Una riga continuata in un'altra sezione: si ripiega su git config
printf '\n[altro]\n\tx = una \\\n\triga\n' >>.gitshared
git commit -q -a -m "riga continuata"
prova_push "riga continuata altrove: ripiego su git config" "tre#;.h"

done_testing
