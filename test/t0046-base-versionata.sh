#!/bin/sh
# t0046-base-versionata.sh - la base scritta in .gitshared (D-137).
#
# La base e' la versione da cui deriva il contenuto committato: la
# scrivono link, update, pull e update --peers nello stesso staging del
# file; publish non la scrive, ma mette nella versione il commit di origine
# (From: <HEAD>). Lo stato si ricava da file, base e T, senza leggere la
# storia: B-58 (contenuto uguale a una versione futura), B-41 (link e
# modifica prima del commit), B-56 (contenuto nato da un merge di git).
# Controlli: base che non e' della catena, base spostata in avanti a mano,
# base che torna indietro (verify --base), base assente, .gitshared in
# conflitto.
#
# Scritto prima del codice: sul codice di prima di D-137 i casi nuovi
# falliscono.

. "$(dirname "$0")/lib.sh"

git config --global shared.heir false

ZERO=0000000000000000000000000000000000000000

# stato <repo> [<path>]: lo stato del file in status --porcelain
stato() {
	git -C "$TRASH/$1" shared status --porcelain 2>/dev/null |
		sed -n "s/^file [^ ]* \([^ ]*\) [^ ]* ${2:-f.h}\$/\1/p"
}

# base_wt / base_index / base_head <repo>: il campo base di f.h in
# .gitshared del working tree, dell'index, di HEAD
base_wt() {
	git -C "$TRASH/$1" config -f .gitshared shared.f.h.base
}
base_index() {
	git -C "$TRASH/$1" config --blob :.gitshared shared.f.h.base
}
base_head() {
	git -C "$TRASH/$1" config --blob HEAD:.gitshared shared.f.h.base
}

# tip <repo>: refs/shared/<id>
tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}

# from <versione> [<repo>]: il commit di origine scritto nella versione
from() {
	git -C "$TRASH/${2:-A}" log -1 --format=%B "$1" | sed -n 's/^From: //p'
}

# scrivi <repo> <testo>: f.h con il testo, committato
scrivi() {
	cd "$TRASH/$1" || exit 1
	printf '%s\n' "$2" >f.h
	git commit -q -a -m "f.h: $2"
}

# pubblica <repo> <testo>: scrivi e publish
pubblica() {
	scrivi "$1" "$2"
	git shared publish >/dev/null 2>&1
}

# applica <repo>: update -c
applica() {
	(cd "$TRASH/$1" && git shared update -c) >/dev/null 2>&1
}

mkdir "$TRASH/srv"
git init -q --bare -b main "$TRASH/srv/A.git"

make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/srv/A.git"
printf 'uno\n' >f.h
git add f.h
git commit -q -m init
git shared set -c f.h >/dev/null
ID=$(shared_id f.h)

# --- chi scrive la base ---------------------------------------------------------------
expect_eq "set: base zero (la prima versione)" "$(base_head A)" "$ZERO"

make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/f.h >/dev/null
V1=$(tip A)
expect_eq "link -c: base = versione collegata, nel commit" "$(base_head B)" "$V1"
expect_eq "link -c: allineato" "$(stato B)" aligned

cd "$TRASH/A" || exit 1
C2=$(git rev-parse HEAD)
pubblica A due
V2=$(tip A)
expect_eq "publish: nessun commit nella storia" "$(git -C "$TRASH/A" rev-parse HEAD~1)" "$C2"
expect_eq "publish: From = HEAD" "$(from "$V2")" "$(git -C "$TRASH/A" rev-parse HEAD)"
expect_eq "publish: .gitshared non cambia" "$(git -C "$TRASH/A" status --porcelain -- .gitshared)" ""

cd "$TRASH/B" || exit 1
run git shared update
expect_rc "update: codice 0" 0
expect_eq "update: base in staging con il file" "$(base_index B)" "$V2"
expect_eq "update: .gitshared in staging" \
	"$(git diff --cached --name-only | sort | tr '\n' ' ')" ".gitshared f.h "
git commit -q -m "applico due"
expect_eq "update e commit: base nel commit" "$(base_head B)" "$V2"
expect_eq "update e commit: allineato" "$(stato B)" aligned

pubblica A tre
V3=$(tip A)
applica B
expect_eq "update -c: base nel commit" "$(base_head B)" "$V3"
expect_eq "update -c: niente in sospeso" "$(git -C "$TRASH/B" status --porcelain -- .gitshared f.h)" ""

# --- B-58: una prova locale uguale a una versione che arriva dopo ----------------------
scrivi B quattro
scrivi B tre
expect_eq "B-58: tornato com'era, allineato" "$(stato B)" aligned
pubblica A quattro
expect_eq "B-58: la versione nuova e' da applicare" "$(stato B)" to-apply
run git -C "$TRASH/B" shared update -c
expect_rc "B-58: update la applica" 0
expect_eq "B-58: contenuto applicato" "$(cat "$TRASH/B/f.h")" quattro
expect_eq "B-58: A intatta" "$(cat "$TRASH/A/f.h")" quattro

# --- B-01: revert voluto di una versione applicata --------------------------------------
pubblica A cinque
applica B
scrivi B quattro
expect_eq "B-01: revert voluto, da pubblicare" "$(stato B)" to-publish
(cd "$TRASH/B" && git shared publish) >/dev/null 2>&1
applica A
expect_eq "B-01: il revert arriva ad A" "$(cat "$TRASH/A/f.h")" quattro

# --- versione propria: un'altra modifica, un revert, un altro branch, un reset --------
pubblica B sei
C6=$(git -C "$TRASH/B" rev-parse HEAD)
V6=$(tip B)
expect_eq "publish in B: From = HEAD di B" "$(from "$V6" B)" "$C6"
scrivi B sette
expect_eq "propria e poi modifica: da pubblicare" "$(stato B)" to-publish
git -C "$TRASH/B" reset -q --hard "$C6"
scrivi B quattro
expect_eq "propria e poi revert a mano: da pubblicare" "$(stato B)" to-publish
git -C "$TRASH/B" reset -q --hard "$C6"
expect_eq "propria: allineato" "$(stato B)" aligned

cd "$TRASH/B" || exit 1
git branch -q vecchio "$C6~1"
git switch -q vecchio
expect_eq "propria, branch senza il commit di origine: da applicare" "$(stato B)" to-apply
git switch -q main
git reset -q --hard "$C6~1"
expect_eq "propria, reset a prima del commit di origine: da applicare" "$(stato B)" to-apply
git reset -q --hard "$C6"
git branch -q -D vecchio
applica A

# --- commit parziale dopo update: solo il file, .gitshared resta in staging ------------
pubblica A otto
V8=$(tip A)
cd "$TRASH/B" || exit 1
PRIMA=$(base_head B)
git shared update >/dev/null 2>&1
git commit -q -m "solo il file" -- f.h
expect_eq "commit parziale: base di prima in HEAD" "$(base_head B)" "$PRIMA"
expect_eq "commit parziale: base nuova ancora in staging" "$(base_index B)" "$V8"
expect_eq "commit parziale: allineato" "$(stato B)" aligned
pubblica A nove
expect_eq "commit parziale: la versione dopo e' da applicare" "$(stato B)" to-apply
applica B
expect_eq "commit parziale: poi update -c porta la base" "$(base_head B)" "$(tip A)"


# --- B-41: link e modifica prima del commit -----------------------------------------
make_repo N
cd "$TRASH/N" || exit 1
put o.txt o
git shared link ../A/f.h >/dev/null
printf 'mia\n' >f.h
git add f.h
git commit -q -m "link e modifica"
expect_eq "B-41: base = versione collegata" "$(base_head N)" "$(tip A)"
expect_eq "B-41: da pubblicare, non divergente" "$(stato N)" to-publish

# --- B-56: contenuto nato da un commit di merge di git, poi pubblicato ----------------
make_repo C
cd "$TRASH/C" || exit 1
printf 'a\nb\nc\nd\ne\n' >g.h
git add g.h
git commit -q -m init
git shared set -c g.h >/dev/null
IDG=$(shared_id g.h)
make_repo D
cd "$TRASH/D" || exit 1
put o.txt o
git shared link -c ../C/g.h >/dev/null
git switch -q -c lato
filtra g.h sed '5s/.*/E/'
git commit -q -a -m "lato: riga 5"
git switch -q main
filtra g.h sed '1s/.*/A/'
git commit -q -a -m "main: riga 1"
git merge -q --no-edit lato
git shared publish >/dev/null 2>&1
(cd "$TRASH/C" && git shared update -c) >/dev/null 2>&1
cd "$TRASH/C" || exit 1
filtra g.h sed '3s/.*/C/'
git commit -q -a -m "riga 3"
git shared publish >/dev/null 2>&1
expect_eq "B-56: dopo un merge di git, la versione nuova e' da applicare" \
	"$(stato D g.h)" to-apply

# --- controllo 1: base che non e' una versione della catena ----------------------------
cd "$TRASH/B" || exit 1
git switch -q -c prova1
git config -f .gitshared shared.f.h.base 0123456789012345678901234567890123456789
git commit -q -m "base inventata" -- .gitshared
expect_eq "controllo 1: base inventata, incoerente" "$(stato B)" inconsistent
run git shared status
expect_err "controllo 1: lo dice" "f.h: the base in .gitshared is not a version of this file"
git config -f .gitshared shared.f.h.base "$(git rev-parse HEAD~1)"
git commit -q -m "base che e' un commit, non una versione" -- .gitshared
expect_eq "controllo 1: un commit che non e' una versione, incoerente" "$(stato B)" inconsistent
git switch -q main
git branch -q -D prova1

# --- controllo 2: base spostata in avanti a mano -------------------------------------
pubblica A undici
cd "$TRASH/B" || exit 1
git switch -q -c prova2
git config -f .gitshared shared.f.h.base "$(tip A)"
git commit -q -m "base in avanti" -- .gitshared
# Il controllo e' in publish, l'unico comando che fa danni con una base
# falsa: status dice "da pubblicare", publish rifiuta (D-137, decisione
# dell'autore: un processo solo in publish, nessuno in status).
expect_eq "controllo 2: status la vede da pubblicare" "$(stato B)" to-publish
T_PRIMA=$(tip A)
run git shared publish
expect_rc "controllo 2: publish rifiuta" 1
expect_err "controllo 2: lo dice" \
	"f.h: the base in .gitshared was never in this file's history"
expect_eq "controllo 2: nessuna versione nuova" "$(tip B)" "$T_PRIMA"
git switch -q main
git branch -q -D prova2
applica B

# --- controllo 3: verify --base, base tornata indietro ---------------------------------
cd "$TRASH/B" || exit 1
NUOVA=$(base_head B)
git switch -q -c prova3
git config -f .gitshared shared.f.h.base "$V3"
git commit -q -m "base indietro" -- .gitshared
run git shared verify --base main
expect_rc "controllo 3: verify --base rosso" 1
expect_err "controllo 3: lo dice" \
	"f.h: the base in .gitshared went back from $NUOVA to $V3"
git switch -q main
git branch -q -D prova3
run git shared verify --base main
expect_rc "controllo 3: niente di cambiato, verde" 0

# --- base assente ----------------------------------------------------------------------
git switch -q -c prova4
git config -f .gitshared --unset shared.f.h.base
git commit -q -m "senza base" -- .gitshared
expect_eq "base assente: incoerente" "$(stato B)" inconsistent
run git shared status
expect_err "base assente: dice di ricollegare" "f.h: no base in .gitshared: link the file again"
git switch -q main
git branch -q -D prova4

# --- merge tra branch: .gitshared in conflitto -------------------------------------------
cd "$TRASH/B" || exit 1
git config --add "shared.$ID.branch" ramo1 # attivo anche li', o update non applica
git switch -q -c ramo1
pubblica A dodici
applica B
cd "$TRASH/B" || exit 1
git switch -q main
pubblica A tredici
applica B
cd "$TRASH/B" || exit 1
git merge -q --no-edit ramo1 >/dev/null 2>&1
run git shared status
expect_err "merge: .gitshared in conflitto, come uscirne" \
	".gitshared has a merge conflict: keep the newer base for each file, then 'git add .gitshared'"
git merge --abort
git branch -q -D ramo1

# --- B-62: update -c con il commit rifiutato da un hook --------------------------------
# La base va in staging con il file: chi rinuncia ripristinando i file in
# staging non lascia la base avanzata, e publish non annulla A (B-59).
applica B
pubblica A quattordici
cd "$TRASH/B" || exit 1
printf '#!/bin/sh\nexit 1\n' >.git/hooks/pre-commit
chmod +x .git/hooks/pre-commit
T14=$(tip A)
BH=$(base_head B)
run git shared update -c
expect_rc "hook che rifiuta: codice 1" 1
expect_err "hook che rifiuta: come confermare e come rinunciare" \
	"commit failed: f.h and .gitshared are staged: commit them together, or give up with 'git restore -s HEAD -SW -- f.h .gitshared'"
expect_eq "hook che rifiuta: base in staging" "$(base_index B)" "$T14"
expect_eq "hook che rifiuta: base di HEAD invariata" "$(base_head B)" "$BH"
git restore -s HEAD -SW -- f.h .gitshared
expect_eq "rinuncia: nessuna modifica" "$(git status --porcelain)" ""
expect_eq "rinuncia: da applicare" "$(stato B)" to-apply
rm -f .git/hooks/pre-commit
applica B
expect_eq "senza hook: allineato" "$(stato B)" aligned

# --- versione di soli metadati (push del creatore): la base la attraversa -------------
# Repo a parte: il creatore cambia cio' che verify controlla.
make_repo E
cd "$TRASH/E" || exit 1
git remote add origin "$TRASH/srv/E.git"
git init -q --bare -b main "$TRASH/srv/E.git"
printf 'e1\n' >f.h
git add f.h
git commit -q -m init
git shared set -c f.h >/dev/null
IDE=$(shared_id f.h)
scrivi E e2
git shared publish >/dev/null 2>&1
git shared push origin f.h >/dev/null 2>&1
TE=$(git rev-parse "refs/shared/$IDE")
expect_eq "push: versione nuova con lo stesso contenuto" \
	"$(git rev-parse "$TE:content")" "$(git rev-parse "$TE~1:content")"
expect_eq "push: allineato" "$(stato E)" aligned
scrivi E e3
expect_eq "dopo il push, una modifica: da pubblicare" "$(stato E)" to-publish

done_testing
