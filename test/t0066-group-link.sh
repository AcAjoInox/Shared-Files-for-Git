#!/bin/sh
# t0066-group-link.sh - git shared group link (D-162): il file del gruppo e
# tutti i membri, ognuno alla versione dichiarata, tutti o nessuno; e group
# update che collega da solo i membri nuovi.

. "$(dirname "$0")/lib.sh"

G=can.group
git config --global shared.heir false

# stato <repo> <path>: lo stato del file in status --porcelain
stato() {
	git -C "$TRASH/$1" shared status --porcelain 2>/dev/null |
		sed -n "s|^file [^ ]* \([^ ]*\) [^ ]* $2\$|\1|p"
}
# gruppo <repo>: lo stato del gruppo e dei membri, su una riga
gruppo() {
	git -C "$TRASH/$1" shared group status --porcelain 2>/dev/null |
		sed -n 's/^group [0-9a-f]* \([^ ]*\) .*/\1/p; s/^member [0-9a-f]* [0-9a-f]* \([^ ]*\) .*/\1/p' |
		sort | tr '\n' ' '
}
tip() { # <repo> <nome>
	git -C "$TRASH/$1" rev-parse "refs/shared/$(git -C "$TRASH/$1" config -f .gitshared "shared.$2.id")"
}
base() { # <repo> <nome>
	git -C "$TRASH/$1" config --blob HEAD:.gitshared "shared.$2.base"
}
pulita() {
	git -C "$TRASH/$1" status --porcelain
}
conta() { # <repo>: i commit
	git -C "$TRASH/$1" rev-list --count HEAD
}
# traccia <repo>: quello che un comando fallito non deve lasciare
traccia() {
	(
		cd "$TRASH/$1" || exit 1
		git rev-parse HEAD
		git status --porcelain
		git ls-files -s
		git config --local --get-regexp '^shared\..*\.' | sort
		git for-each-ref | grep shared
		find . -path ./.git -prune -o -print | sort
	)
}
# nuova <repo>: una repo con un commit
nuova() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	put o.txt o
}

make_repo A
cd "$TRASH/A" || exit 1
mkdir -p lib/src
put lib/can.h h1
put lib/src/can.c c1
put sola.h s1
git shared set -c lib/can.h >/dev/null
git shared set -c lib/src/can.c >/dev/null
git shared set -c sola.h >/dev/null
git shared group create -c lib/$G lib/can.h lib/src/can.c >/dev/null
git shared group publish -c --label v1 >/dev/null 2>&1
H1=$(tip A can.h)
# dopo la dichiarazione can.h va avanti: il gruppo resta a h1
put lib/can.h h2
git shared publish lib/can.h >/dev/null 2>&1
H2=$(tip A can.h)

# --- uso ed errori ------------------------------------------------------------------------
nuova B
run git shared group link
expect_rc "senza argomenti: codice 129" 129
run git shared group link a b c
expect_rc "troppi argomenti: codice 129" 129
run git shared group link --label x ../A/lib/$G
expect_rc "opzione di un altro comando: codice 129" 129
PRIMA=$(traccia B)
run git shared group link ../nonce/$G
expect_rc "sorgente che non c'e': codice 1" 1
expect_err "sorgente che non c'e': lo dice" "is not a group file of another repository on this machine"
run git shared group link https://example.invalid/r.git
expect_err "un URL: non ancora" "is not a group file of another repository on this machine"
run git shared group link ../A/lib/nonce.group
expect_err "file che non c'e': lo dice" "is not a shared file there"
run git shared group link ../A/sola.h
expect_err "un file che non e' un gruppo: lo dice" "is a shared file, but not a group"
run git shared group link ../A/lib/$G ../fuori
expect_err "cartella fuori dalla repo" "is outside this repository"
expect_eq "errori: niente di cambiato" "$(traccia B)" "$PRIMA"
cd "$TRASH/A" || exit 1
run git shared group link lib/$G
expect_err "gruppo di questa repo: lo dice" "is in this repository"

# --- il caso normale: stessi path, un commit solo, versioni dichiarate --------------------
cd "$TRASH/B" || exit 1
N=$(conta B)
run git shared group link -c ../A/lib/$G
expect_rc "link -c: codice 0" 0
expect_out "link -c: la prima riga" "lib/can.group: group of 2 files v1, linked, committed:"
expect_eq "link -c: un commit solo" "$(conta B)" "$((N + 1))"
expect_eq "link -c: il messaggio" "$(git log -1 --format=%s)" "Link the group lib/can.group: v1"
expect_eq "link -c: niente di sospeso" "$(pulita B)" ""
expect_eq "link -c: can.h alla versione del gruppo" "$(cat lib/can.h)" h1
expect_eq "link -c: can.c" "$(cat lib/src/can.c)" c1
expect_eq "link -c: la base di can.h" "$(base B can.h)" "$H1 pinned $H2"
expect_eq "link -c: il gruppo e' allineato" "$(gruppo B)" "aligned aligned aligned "
expect_eq "link -c: can.h ha una versione nuova" "$(stato B lib/can.h)" to-apply
expect_eq "link -c: il file del gruppo" "$(stato B lib/$G)" aligned
expect_eq "link -c: nessuna attesa" "$(git config --local --get-regexp '\.pending')" ""
expect_eq "link -c: A conosce B" "$(git -C "$TRASH/A" config --get-regexp '\.peer$' | grep -c /B)" 3
run git shared group link -c ../A/lib/$G
expect_rc "di nuovo: codice 0" 0
expect_out "di nuovo: gia' collegato" "already linked:"
expect_eq "di nuovo: nessun commit" "$(conta B)" "$((N + 1))"
run git shared group link ../A/lib/$G altrove
expect_rc "di nuovo, in un'altra cartella: codice 1" 1
expect_err "di nuovo, in un'altra cartella: lo dice" "already linked here, in this folder"
# un membro gia' collegato e' rimasto avanti: non si tocca, e lo dice
git shared update -c lib/can.h >/dev/null 2>&1
run git shared group link ../A/lib/$G
expect_out "gia' collegato, avanti" "lib/can.h: already linked, not at version"
expect_out "gia' collegato, avanti: che cosa fare" "git shared group update lib/can.group"
expect_eq "gia' collegato, avanti: non toccato" "$(cat lib/can.h)" h2

# --- in un'altra cartella, da una sottocartella, senza commit -----------------------------
nuova C
mkdir -p sub
cd sub || exit 1
run git shared group link ../../A/lib/$G "dir nuova"
expect_rc "altra cartella: codice 0" 0
expect_out "altra cartella: da committare" "sub/dir nuova/can.group: group of 2 files v1, linked. Commit to confirm:"
cd .. || exit 1
expect_eq "altra cartella: in attesa" "$(stato C "sub/dir nuova/can.h")" pending
expect_eq "altra cartella: tre file e .gitshared in staging" \
	"$(git diff --cached --name-only | wc -l | tr -d ' ')" 4
git commit -q -m gruppo
expect_eq "altra cartella: allineato" "$(gruppo C)" "aligned aligned aligned "
expect_eq "altra cartella: i path interni restano" "$(cat "sub/dir nuova/src/can.c")" c1

# --- nella radice; un membro che nella sorgente sta altrove ------------------------------
nuova D
git shared link -c ../A/lib/can.h include/can.h >/dev/null
git shared group link -c ../A/lib/$G >/dev/null
expect_eq "membro gia' altrove: resta li'" "$(ls lib)" "$(printf 'can.group\nsrc')"
nuova E
run git shared group link -c ../D/lib/$G .
expect_rc "dalla repo con un membro altrove: codice 0" 0
expect_eq "nella radice: i path sono quelli del gruppo" "$(git ls-files)" \
	"$(printf '.gitshared\ncan.group\ncan.h\no.txt\nsrc/can.c')"
expect_eq "nella radice: allineato" "$(gruppo E)" "aligned aligned aligned "

# --- destinazioni che esistono ------------------------------------------------------------
nuova F
mkdir -p lib/src
put lib/can.h h1
put lib/src/can.c mio
PRIMA=$(traccia F)
run git shared group link -c ../A/lib/$G
expect_rc "file diverso: codice 1" 1
expect_err "file diverso: lo dice" "lib/src/can.c: already exists, and is not the version of the group"
expect_no_err "file uguale: nessun errore" "lib/can.h"
expect_err "file diverso: niente di fatto" "no file was linked"
expect_eq "file diverso: niente di cambiato" "$(traccia F)" "$PRIMA"
run git shared group link -f -c ../A/lib/$G
expect_rc "-f: codice 0" 0
expect_eq "-f: sovrascritto" "$(cat lib/src/can.c)" c1
expect_eq "-f: allineato" "$(gruppo F)" "aligned aligned aligned "
expect_eq "-f: niente di sospeso" "$(pulita F)" ""

# --- tutti o nessuno: un link che fallisce a meta' ----------------------------------------
# per fallire a meta' serve un errore che solo il core vede: un file al posto
# della cartella src
nuova H
mkdir lib
printf 'non tracciato\n' >lib/can.h
put lib/src file
PRIMA=$(traccia H)
run git shared group link -f -c ../A/lib/$G
expect_rc "fallito a meta': codice 1" 1
expect_err "fallito a meta': niente di fatto" "no file was linked"
expect_eq "fallito a meta': tutto come prima" "$(traccia H)" "$PRIMA"
expect_eq "fallito a meta': il file sovrascritto torna" "$(cat lib/can.h)" "non tracciato"
git rm -q lib/src && git commit -q -m via
run git shared group link -f -c ../A/lib/$G
expect_rc "poi riesce" 0
# con un .gitshared che c'era gia'
nuova I
put p.h p
git shared set -c p.h >/dev/null
put lib file
PRIMA=$(traccia I)
run git shared group link -c ../A/lib/$G
expect_rc "cartella che e' un file: codice 1" 1
expect_eq "cartella che e' un file: tutto come prima" "$(traccia I)" "$PRIMA"
git config -f .gitshared shared.p.h.prova x
run git shared group link ../A/lib/$G altra
expect_rc ".gitshared modificato: codice 1" 1
expect_err ".gitshared modificato: lo dice" ".gitshared has changes not committed"
expect_eq ".gitshared modificato: resta" "$(git config -f .gitshared shared.p.h.prova)" x
git checkout -q .gitshared
# il nome di un membro gia' usato
mkdir n
put n/can.h altro
git shared set -c n/can.h >/dev/null
run git shared group link ../A/lib/$G altra
expect_err "nome gia' usato: lo dice" "the name 'can.h' is already used in .gitshared by n/can.h"

# --- un commit rifiutato da un hook: in staging, e lo dice --------------------------------
nuova L
printf '#!/bin/sh\nexit 1\n' >.git/hooks/pre-commit
chmod +x .git/hooks/pre-commit
run git shared group link -c ../A/lib/$G
expect_rc "commit rifiutato: codice 1" 1
expect_err "commit rifiutato: lo dice" "are staged, commit them by hand"
rm .git/hooks/pre-commit
git commit -q -m gruppo
expect_eq "commit rifiutato, poi a mano: allineato" "$(gruppo L)" "aligned aligned aligned "

# --- un clone: riaggancia, senza commit ---------------------------------------------------
git clone -q "$TRASH/C" "$TRASH/K"
cd "$TRASH/K" || exit 1
N=$(conta K)
run git shared group link -c ../A/lib/$G
expect_rc "clone: codice 0" 0
expect_out "clone: il file del gruppo" "sub/dir nuova/can.group: group of 2 files v1, linked:"
expect_out "clone: riagganciato alla versione" "can.h: $(printf %.7s "$H1"), linked again"
expect_eq "clone: nessun commit" "$(conta K)" "$N"
expect_eq "clone: niente di sospeso" "$(pulita K)" ""
expect_eq "clone: allineato" "$(gruppo K)" "aligned aligned aligned "

# --- la sorgente non va bene --------------------------------------------------------------
nuova M
git shared link -c ../A/lib/$G lib/$G >/dev/null
nuova N
PRIMA=$(traccia N)
run git shared group link -c ../M/lib/$G
expect_rc "la sorgente non ha i membri: codice 1" 1
expect_err "la sorgente non ha i membri: il primo" "can.h: member of the group, but not linked in"
expect_err "la sorgente non ha i membri: anche il secondo" "src/can.c: member of the group, but not linked in"
expect_eq "la sorgente non ha i membri: niente di cambiato" "$(traccia N)" "$PRIMA"

# --- group update collega i membri che mancano --------------------------------------------
cd "$TRASH/M" || exit 1
expect_eq "M: i membri mancano" "$(gruppo M)" "missing missing not-aligned "
run git shared group status
expect_out "status: che cosa fare" "'git shared group update lib/can.group' links the missing files"
N=$(conta M)
run git shared group update -c
expect_rc "update con membri mancanti: codice 0" 0
expect_out "update con membri mancanti: lo dice" "lib/can.h: $(printf %.7s "$H1"), new in the group, linked"
expect_eq "update con membri mancanti: un commit" "$(conta M)" "$((N + 1))"
expect_eq "update con membri mancanti: allineato" "$(gruppo M)" "aligned aligned aligned "
expect_eq "update con membri mancanti: niente di sospeso" "$(pulita M)" ""

# una versione nuova del gruppo con un membro in piu' e uno che cambia. Il
# membro in piu' per ora si scrive a mano: un gruppo nuovo, la sua riga e il
# check che publish ricalcola
cd "$TRASH/A" || exit 1
put lib/tx.h t1
git shared set -c lib/tx.h >/dev/null
git shared group create lib/tmp.group lib/tx.h >/dev/null
RIGA=$(grep '^member' lib/tmp.group)
git shared status >/dev/null 2>&1
git rm -q --cached lib/tmp.group
rm lib/tmp.group
git checkout -q HEAD -- .gitshared
git shared status >/dev/null 2>&1
{
	sed -n '/^member/!p' lib/$G
	{ grep '^member' lib/$G; printf '%s\n' "$RIGA"; } | sort
} >nuovo && mv nuovo lib/$G
run git shared group publish -c --label v2
expect_rc "versione con un membro in piu': pubblicata" 0
expect_eq "versione con un membro in piu': A" "$(gruppo A)" "aligned aligned aligned aligned "

cd "$TRASH/C" || exit 1
printf 'non mio\n' >"sub/dir nuova/tx.h"
PRIMA=$(traccia C | grep -v refs/shared)
run git shared group update -c
expect_rc "membro nuovo, destinazione occupata: codice 1" 1
expect_err "membro nuovo, destinazione occupata: lo dice" "tx.h: already exists"
expect_eq "membro nuovo, destinazione occupata: niente di cambiato" \
	"$(traccia C | grep -v refs/shared)" "$PRIMA"
rm "sub/dir nuova/tx.h"
# un altro membro con modifiche non committate: il core rifiuta, e il
# collegamento gia' fatto si annulla
printf 'mia\n' >>"sub/dir nuova/can.h"
PRIMA=$(traccia C | grep -v refs/shared)
run git shared group update -c
expect_rc "membro nuovo e modifiche: codice 1" 1
expect_eq "membro nuovo e modifiche: niente di cambiato" \
	"$(traccia C | grep -v refs/shared)" "$PRIMA"
git checkout -q -- .
N=$(conta C)
run git shared group update -c
expect_rc "membro nuovo: codice 0" 0
expect_out "membro nuovo: lo dice" "sub/dir nuova/tx.h: "
expect_eq "membro nuovo: un commit solo" "$(conta C)" "$((N + 1))"
expect_eq "membro nuovo: il messaggio" "$(git log -1 --format=%s)" \
	"Update the group sub/dir nuova/can.group: v2"
expect_eq "membro nuovo: il commit" "$(git show --format= --name-only HEAD | wc -l | tr -d ' ')" 4
expect_eq "membro nuovo: can.h avanti" "$(cat "sub/dir nuova/can.h")" h2
expect_eq "membro nuovo: il file" "$(cat "sub/dir nuova/tx.h")" t1
expect_eq "membro nuovo: allineato" "$(gruppo C)" "aligned aligned aligned aligned "
expect_eq "membro nuovo: niente di sospeso" "$(pulita C)" ""
# senza -c: in staging, e il commit e' dell'utente
cd "$TRASH/E" || exit 1
run git shared group update
expect_rc "membro nuovo senza -c: codice 0" 0
expect_out "membro nuovo senza -c: lo dice" "Commit to confirm"
git commit -q -m v2
expect_eq "membro nuovo senza -c: allineato" "$(gruppo E)" "aligned aligned aligned aligned "
expect_eq "membro nuovo senza -c: niente di sospeso" "$(pulita E)" ""

done_testing
