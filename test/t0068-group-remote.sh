#!/bin/sh
# t0068-group-remote.sh - un gruppo attraverso un remoto (D-164): la nascita
# dei membri nel file del gruppo, group link <url> <gruppo> che scarica
# anche i membri, group update che collega dal remoto un membro nuovo; e i
# rifiuti: un membro non ancora inviato, una copia.

. "$(dirname "$0")/lib.sh"

G=can.group
git config --global shared.heir false

# gruppo <repo>: lo stato del gruppo e dei membri, su una riga
gruppo() {
	git -C "$TRASH/$1" shared group status --porcelain 2>/dev/null |
		sed -n 's/^group [0-9a-f]* \([^ ]*\) .*/\1/p; s/^member [0-9a-f]* [0-9a-f]* \([^ ]*\) .*/\1/p' |
		sort | tr '\n' ' '
}
# nascite <file del gruppo>: quante righe member hanno la nascita
nascite() {
	sed -n 's/^member [0-9a-f]* \([0-9a-f]*\) .*/\1/p' "$1" | grep -vc '^0*$'
}
pulita() {
	git -C "$TRASH/$1" status --porcelain
}
conta() {
	git -C "$TRASH/$1" rev-list --count HEAD
}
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
nuova() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	put o.txt o
}

mkdir "$TRASH/srv"
git init -q --bare -b main "$TRASH/srv/A.git"
git init -q --bare -b main "$TRASH/srv/C.git"
URL="$TRASH/srv/A.git"

make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$URL"
mkdir -p lib/src
put lib/can.h h1
put lib/src/can.c c1
git shared set -c lib/can.h >/dev/null
git shared set -c lib/src/can.c >/dev/null
git shared group create -c lib/$G lib/can.h lib/src/can.c >/dev/null
expect_eq "prima del push: nessuna nascita" "$(nascite lib/$G)" 0
git push -q origin main
git shared push origin lib/can.h >/dev/null 2>&1
git shared push origin lib/src/can.c >/dev/null 2>&1
git shared push origin lib/$G >/dev/null 2>&1

# --- il gruppo dichiarato prima di inviare i file: non basta ------------------------------
nuova B
PRIMA=$(traccia B)
run git shared group link -c "$URL" $G
expect_rc "membri senza nascita: codice 1" 1
expect_err "membri senza nascita: lo dice" \
	"can.h: the group declares it from before it was sent to a remote"
expect_err "membri senza nascita: niente di fatto" "no file was linked"
expect_eq "membri senza nascita: tutto come prima" "$(traccia B)" "$PRIMA"

# chi dichiara il gruppo lo ridichiara dopo il push dei file
cd "$TRASH/A" || exit 1
git shared group publish -c --label v1 >/dev/null 2>&1
expect_eq "ridichiarato: le nascite" "$(nascite lib/$G)" 2
git shared push >/dev/null 2>&1

# --- uso ed errori ----------------------------------------------------------------------------
cd "$TRASH/B" || exit 1
run git shared group link "$URL"
expect_rc "URL senza gruppo: codice 129" 129
expect_err "URL senza gruppo: lo dice" "is not a group file, whose name ends in .group"
run git shared group link "$URL" nonce.group
expect_rc "nome che non c'e': codice 1" 1
expect_err "nome che non c'e': lo dice" "no shared file 'nonce.group' at"
run git shared group link "$URL" can.h
expect_rc "un nome che non finisce in .group: codice 1" 1
expect_err "un nome che non finisce in .group: lo dice" \
	"'can.h' is not a group file: give the name of the group file at"
expect_eq "errori: tutto come prima" "$(traccia B)" "$PRIMA"

# --- il gruppo intero da un remoto, un commit solo ----------------------------------------
N=$(conta B)
run git shared group link -c "$URL" $G lib
expect_rc "da remoto: codice 0" 0
expect_out "da remoto: la prima riga" "lib/can.group: group of 2 files v1, linked, committed:"
expect_eq "da remoto: un commit solo" "$(conta B)" "$((N + 1))"
expect_eq "da remoto: il contenuto" "$(cat lib/can.h lib/src/can.c)" "$(printf 'h1\nc1')"
expect_eq "da remoto: allineato" "$(gruppo B)" "aligned aligned aligned "
expect_eq "da remoto: niente di sospeso" "$(pulita B)" ""
run git shared group link -c "$URL" $G
expect_rc "di nuovo: codice 1" 1
expect_err "di nuovo: lo dice" "the group is already linked here"

# per ID firmato, da una sottocartella, con un path relativo, nella radice
firmato() {
	git shared status --porcelain | sed -n 's/^birth \([0-9a-f]*\) \([0-9a-f]*\)$/\1\2/p' |
		while read -r s; do
			case "$s" in "$(git config -f .gitshared "shared.$1.id")"*) echo "$s" ;; esac
		done
}
SID=$(firmato $G)
SIDH=$(firmato can.h)
nuova D
mkdir sub
cd sub || exit 1
run git shared group link "../../srv/A.git" "$SIDH"
expect_rc "per ID firmato, un file che non e' un gruppo: codice 1" 1
expect_err "per ID firmato, un file che non e' un gruppo: lo dice" "is 'can.h', not a group file"
run git shared group link "../../srv/A.git" "$SID"
expect_rc "per ID firmato, path relativo: codice 0" 0
expect_out "per ID firmato: da committare" "can.group: group of 2 files v1, linked. Commit to confirm:"
cd .. || exit 1
git commit -q -m gruppo
expect_eq "per ID firmato: nella radice" "$(git ls-files | tr '\n' ' ')" \
	".gitshared can.group can.h o.txt src/can.c "
expect_eq "per ID firmato: allineato" "$(gruppo D)" "aligned aligned aligned "

# --- un membro nuovo: prima va inviato, poi ridichiarato -------------------------------
cd "$TRASH/A" || exit 1
put lib/tx.h t1
git shared set -c lib/tx.h >/dev/null
git shared group add -c --label v2 lib/$G lib/tx.h >/dev/null 2>&1
git shared push >/dev/null 2>&1
cd "$TRASH/B" || exit 1
git shared pull >/dev/null 2>&1
PRIMA=$(traccia B | grep -v refs/shared)
run git shared group update -c
expect_rc "membro nuovo non inviato: codice 1" 1
expect_err "membro nuovo non inviato: lo dice" \
	"lib/tx.h: the group declares it from before it was sent to a remote"
expect_eq "membro nuovo non inviato: niente di cambiato" \
	"$(traccia B | grep -v refs/shared)" "$PRIMA"
cd "$TRASH/A" || exit 1
git shared push origin lib/tx.h >/dev/null 2>&1
git shared group publish -c --label v2 >/dev/null 2>&1
git shared push >/dev/null 2>&1
cd "$TRASH/B" || exit 1
git shared pull >/dev/null 2>&1
N=$(conta B)
run git shared group update -c
expect_rc "membro nuovo dal remoto: codice 0" 0
expect_out "membro nuovo dal remoto: lo dice" "lib/tx.h: "
expect_out "membro nuovo dal remoto: collegato" "new in the group, linked"
expect_eq "membro nuovo dal remoto: un commit" "$(conta B)" "$((N + 1))"
expect_eq "membro nuovo dal remoto: il file" "$(cat lib/tx.h)" t1
expect_eq "membro nuovo dal remoto: allineato" "$(gruppo B)" "aligned aligned aligned aligned "
expect_eq "membro nuovo dal remoto: niente di sospeso" "$(pulita B)" ""

# --- un clone: riaggancia tutto dal remoto, senza commit -------------------------------
git clone -q "$TRASH/B" "$TRASH/K"
cd "$TRASH/K" || exit 1
N=$(conta K)
run git shared group link -c "$URL" $G
expect_rc "clone: codice 0" 0
expect_out "clone: il file del gruppo" "lib/can.group: group of 3 files v2, linked:"
expect_out "clone: riagganciato" "linked again"
expect_eq "clone: nessun commit" "$(conta K)" "$N"
expect_eq "clone: allineato" "$(gruppo K)" "aligned aligned aligned aligned "

# --- una copia: il membro ha l'autorita' altrove --------------------------------------
# C ha il gruppo e can.c sono di C, can.h viene da A: a C.git can.h e' una copia
make_repo C
cd "$TRASH/C" || exit 1
git remote add origin "$TRASH/srv/C.git"
put o.txt o
git push -q origin main
git shared link -c "$URL" can.h >/dev/null 2>&1
put c.c x1
git shared set -c c.c >/dev/null
git shared push origin c.c >/dev/null 2>&1
git shared push origin can.h >/dev/null 2>&1
git shared group create -c c.group can.h c.c >/dev/null
git shared push origin c.group >/dev/null 2>&1
nuova E
PRIMA=$(traccia E)
run git shared group link -c "$TRASH/srv/C.git" c.group
expect_rc "membro copia: codice 1" 1
expect_err "membro copia: dove sta l'autorita'" "can.h: at "
expect_err "membro copia: il comando" "it is a copy, its authority is"
expect_eq "membro copia: tutto come prima" "$(traccia E)" "$PRIMA"
# dall'autorita' prima, poi il gruppo
git shared link -c "$URL" can.h >/dev/null 2>&1
run git shared group link -c "$TRASH/srv/C.git" c.group
expect_rc "membro gia' collegato dall'autorita': codice 0" 0
expect_eq "membro gia' collegato dall'autorita': allineato" "$(gruppo E)" "aligned aligned aligned "

done_testing
