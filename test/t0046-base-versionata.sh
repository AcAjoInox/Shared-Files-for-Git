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
# conflitto. B-72: un peer torna a un contenuto gia' pubblicato.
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

# --- B-61: la base di HEAD si legge da HEAD, non dal working tree ----------------------
# update senza commit, poi git reset: l'index torna uguale a HEAD, il file e
# .gitshared restano modificati nel working tree. La base di HEAD e' quella
# di prima: la versione nuova e' da applicare, non c'e' niente da pubblicare.
pubblica A quindici
V15=$(tip A)
cd "$TRASH/B" || exit 1
BH=$(base_head B)
git shared update >/dev/null 2>&1
git reset -q
expect_eq "B-61: index uguale a HEAD" "$(git diff --cached --name-only)" ""
expect_eq "B-61: base nuova solo nel working tree" "$(base_wt B)" "$V15"
expect_eq "B-61: base di HEAD invariata" "$(base_head B)" "$BH"
expect_eq "B-61: da applicare, non da pubblicare" "$(stato B)" to-apply
run git shared update
expect_no_out "B-61: update non manda a publish" "run 'git shared publish'"
run git shared publish
expect_rc "B-61: publish rifiuta" 1
expect_err_none "B-61: non per la storia del file" "was never in this file's history"
expect_eq "B-61: nessuna versione nuova" "$(tip B)" "$V15"
git checkout -q -- f.h .gitshared
expect_eq "B-61: ripristinati, ancora da applicare" "$(stato B)" to-apply
applica B
expect_eq "B-61: poi update -c, allineato" "$(stato B)" aligned

# Lo stesso dopo un'unione conclusa e non committata: righe lontane, senza
# conflitto. La base di HEAD e' quella di prima: divergente.
printf 'uno\ndue\ntre\nquattro\ncinque\n' >f.h
git commit -q -a -m "cinque righe"
git shared publish >/dev/null 2>&1
applica A
cd "$TRASH/A" || exit 1
filtra f.h sed '1s/.*/UNO/'
git commit -q -a -m "A: riga 1"
git shared publish >/dev/null 2>&1
cd "$TRASH/B" || exit 1
filtra f.h sed '5s/.*/CINQUE/'
git commit -q -a -m "B: riga 5"
run git shared update
expect_rc "B-61 unione: update unisce" 0
expect_eq "B-61 unione: contenuto unito" "$(sed -n '1p;5p' f.h | tr '\n' ' ')" "UNO CINQUE "
git reset -q
expect_eq "B-61 unione: dopo il reset, divergente" "$(stato B)" diverged
run git shared publish
expect_err_none "B-61 unione: publish non parla della storia" "was never in this file's history"
git checkout -q -- f.h .gitshared
applica B
expect_eq "B-61 unione: poi update -c, da pubblicare" "$(stato B)" to-publish
git shared publish >/dev/null 2>&1
applica A

# .gitshared cambiato nel working tree per un altro file: la base di f.h e'
# la stessa e lo stato non cambia (il ripiego legge HEAD:.gitshared).
cd "$TRASH/B" || exit 1
printf 'g\n' >g.h
git add g.h
git commit -q -m g.h
git shared set -c g.h >/dev/null
git shared unlink g.h >/dev/null 2>&1
git reset -q
expect_eq "B-61: .gitshared cambiato per un altro file, allineato" "$(stato B)" aligned
git checkout -q -- .gitshared
expect_eq "B-61: ripristinato, allineato" "$(stato B)" aligned

# --- B-59: la nota di status sulla base non committata ----------------------------------
# nota <repo>: la riga uncommitted-base di f.h, senza tipo e id
nota() {
	git -C "$TRASH/$1" shared status --porcelain 2>/dev/null |
		sed -n "s/^uncommitted-base $ID //p"
}
expect_eq "nota: allineato, nessuna nota" "$(nota B)" ""
pubblica A sedici
V16=$(tip A)
cd "$TRASH/B" || exit 1
git shared update >/dev/null 2>&1
expect_eq "nota: update in staging, lo dice lo stato" "$(stato B)" to-commit
expect_eq "nota: update in staging, nessuna nota" "$(nota B)" ""
git reset -q
expect_eq "nota: tolto dallo staging, il file e' la versione" "$(nota B)" "$V16 version"
run git shared status
expect_out "nota: come confermare o rinunciare" \
	"is the base in .gitshared, not committed: commit .gitshared with f.h if the file has its changes"
git checkout -q -- f.h
expect_eq "nota: file ripristinato, come in HEAD" "$(nota B)" "$V16 head"
run git shared status
expect_out "nota: il commit farebbe annullare la versione" \
	"f.h is back as in HEAD: committing .gitshared would make 'publish' undo that version"
printf 'mio\n' >f.h
expect_eq "nota: file ripristinato e poi cambiato" "$(nota B)" "$V16 other"
git checkout -q -- f.h .gitshared
expect_eq "nota: tutto ripristinato, nessuna nota" "$(nota B)" ""
# il gesto del manuale per rinunciare a un'unione, sul solo file (B-59)
git shared update >/dev/null 2>&1
git restore -s HEAD -SW -- f.h
expect_eq "nota: restore del solo file, .gitshared in staging" "$(nota B)" "$V16 head"
git restore -s HEAD -SW -- .gitshared
expect_eq "nota: restore anche di .gitshared, nessuna nota" "$(nota B)" ""
expect_eq "nota: da applicare" "$(stato B)" to-apply
applica B
expect_eq "nota: update -c, nessuna nota" "$(nota B)" ""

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

# --- U-23: --ours lascia il file di HEAD: niente in .gitshared, la base e' il From ---
make_repo H
# scrivi_tre <repo> <riga 1> <riga 2> <riga 3>: f.h con tre righe, committato
scrivi_tre() {
	cd "$TRASH/$1" || exit 1
	printf '%s\n' "$2" "$3" "$4" >f.h
	git add f.h
	git commit -q -m "f.h: $2 $3 $4"
}
scrivi_tre H l1 l2 l3
git shared set -c f.h >/dev/null 2>&1
ID=$(shared_id f.h)
make_repo K
cd "$TRASH/K" || exit 1
put x.txt x
git shared link -c ../H/f.h >/dev/null 2>&1
scrivi_tre H l1 H2 l3
git shared publish >/dev/null 2>&1
scrivi_tre K l1 K2 l3
git shared update >/dev/null 2>&1
run git shared update --ours
expect_rc "U-23: --ours: codice 0" 0
expect_out "U-23: --ours: lo dice" "merged, nothing to commit"
expect_eq "U-23: --ours: davvero niente da committare" "$(git status --porcelain)" ""
expect_eq "U-23: --ours: From = HEAD" "$(from "$(tip K)" K)" "$(git rev-parse HEAD)"
expect_eq "U-23: --ours: da pubblicare" "$(stato K)" to-publish
run git shared publish
expect_rc "U-23: publish dell'unione: codice 0" 0
expect_eq "U-23: dopo publish: allineato" "$(stato K)" aligned
# una modifica dopo parte dall'unione: si pubblica, senza unirla con se stessa
scrivi_tre K l1 K2 K3
expect_eq "U-23: la modifica dopo: da pubblicare" "$(stato K)" to-publish
run git shared publish
expect_rc "U-23: la modifica dopo: publish accettato" 0
cd "$TRASH/H" || exit 1
git shared update -c >/dev/null 2>&1
expect_eq "U-23: H riceve tutto" "$(tr '\n' ' ' <f.h)" "l1 K2 K3 "
# con -c non nasce un commit vuoto
scrivi_tre H l1 H4 K3
git shared publish >/dev/null 2>&1
scrivi_tre K l1 K4 K3
HK=$(git rev-parse HEAD)
git shared update -c >/dev/null 2>&1
run git shared update -c --ours
expect_rc "U-23: --ours -c: codice 0" 0
expect_eq "U-23: --ours -c: nessun commit" "$(git rev-parse HEAD)" "$HK"
expect_eq "U-23: --ours -c: niente da committare" "$(git status --porcelain)" ""
# un'unione con un contenuto nuovo scrive la base come prima, senza From
git shared publish >/dev/null 2>&1
cd "$TRASH/H" || exit 1
git shared update -c >/dev/null 2>&1
scrivi_tre H H5 K4 K3
git shared publish >/dev/null 2>&1
scrivi_tre K l1 K4 K5
git shared update -c >/dev/null 2>&1
expect_eq "U-23: unione con contenuto nuovo: il file" "$(tr '\n' ' ' <f.h)" "H5 K4 K5 "
expect_eq "U-23: unione con contenuto nuovo: la base in HEAD" "$(base_head K)" "$(tip K)"
expect_eq "U-23: unione con contenuto nuovo: nessun From" "$(from "$(tip K)" K)" ""

# --- B-67, B-68: T applicata in fast-forward, poi conflitto con un altro peer ----
# insieme <n>: le repo P<n>, Q<n>, R<n>; P e Q pubblicano la stessa riga senza
# ricevere l'una dall'altra, R ha i due avvisi. Quale delle due diventa T in R
# dipende dall'ordine: i controlli valgono per entrambe.
insieme() {
	make_repo "P$1"
	scrivi_tre "P$1" l1 l2 l3
	git shared set -c f.h >/dev/null 2>&1
	ID=$(shared_id f.h)
	for r in "Q$1" "R$1"; do
		make_repo "$r"
		cd "$TRASH/$r" || exit 1
		put x.txt x
		git shared link -c "../P$1/f.h" >/dev/null 2>&1
	done
	scrivi_tre "P$1" l1 PP l3
	git shared publish >/dev/null 2>&1
	scrivi_tre "Q$1" l1 QQ l3
	mv .git/shared/inbox inbox.off
	git shared publish >/dev/null 2>&1
	mv inbox.off .git/shared/inbox
	cd "$TRASH/R$1" || exit 1
}

# B-67: con -c il file in conflitto non si committa
insieme 1
HR=$(git rev-parse HEAD)
run git shared update -c
expect_rc "B-67: update -c in conflitto: codice 1" 1
expect_err "B-67: il conflitto e' detto" "merge conflict"
expect_no_out "B-67: non dice committato" "applied and committed"
expect_eq "B-67: nessun commit" "$(git rev-parse HEAD)" "$HR"
expect_eq "B-67: il conflitto resta aperto" "$(git status --porcelain)" "UU f.h"
expect_eq "B-67: unione in corso" "$(stato R1)" merging
printf 'l1\nPP QQ\nl3\n' >f.h
git add f.h
run git shared update -c
expect_rc "B-67: risolto: codice 0" 0
expect_eq "B-67: risolto: il file in HEAD" "$(git show HEAD:f.h | tr '\n' ' ')" "l1 PP QQ l3 "
expect_eq "B-67: risolto: la base in HEAD" "$(base_head R1)" "$(tip R1)"
git shared publish >/dev/null 2>&1
applica P1
expect_eq "B-67: P riceve la risoluzione" "$(tr '\n' ' ' <"$TRASH/P1/f.h")" "l1 PP QQ l3 "

# B-68: --abort lascia tutto come in HEAD, base compresa
insieme 2
BR=$(base_head R2)
run git shared update
expect_rc "B-68: update in conflitto: codice 1" 1
expect_eq "B-68: la base non avanza" "$(base_wt R2)" "$BR"
run git shared update --abort f.h
expect_rc "B-68: --abort: codice 0" 0
expect_eq "B-68: --abort: niente in staging" "$(git status --porcelain)" ""
printf 'l1\nl2\nR3\n' >f.h
git commit -q -a -m "lavoro di R"
expect_eq "B-68: poi una modifica: divergente, non da pubblicare" "$(stato R2)" diverged
run git shared publish
expect_rc "B-68: publish rifiutato: le versioni di P e Q restano" 1

# --- B-72: un peer torna a un contenuto gia' pubblicato ----
# ritorno <n>: V<n>, W<n>, Z<n> con f.h = uno; W pubblica due, V lo prende,
# rimette uno e lo pubblica. La base scritta in W e' ancora la prima
# versione, che ha lo stesso contenuto dell'ultima. Z non ha ricevuto niente.
ritorno() {
	make_repo "V$1"
	cd "$TRASH/V$1" || exit 1
	put f.h uno
	git shared set -c f.h >/dev/null 2>&1
	ID=$(shared_id f.h)
	for r in "W$1" "Z$1"; do
		make_repo "$r"
		cd "$TRASH/$r" || exit 1
		# contenuto diverso in W e Z: se no, nello stesso secondo, i loro
		# commit hanno lo stesso hash e la versione di W sembra nata in Z
		put x.txt "$r"
		git shared link -c "../V$1/f.h" >/dev/null 2>&1
	done
	pubblica "W$1" due
	applica "V$1"
	pubblica "V$1" uno
}

# chi ha pubblicato la versione annullata riceve il ritorno
ritorno 1
expect_eq "B-72: W non ha modifiche: da applicare" "$(stato W1)" to-apply
cd "$TRASH/W1" || exit 1
run git shared publish
expect_eq "B-72: publish non rimette la versione annullata" "$(tip W1)" "$(tip V1)"
run git shared update -c
expect_rc "B-72: update -c: codice 0" 0
expect_eq "B-72: W riceve il ritorno" "$(cat f.h)" uno
expect_eq "B-72: poi allineato" "$(stato W1)" aligned
expect_eq "B-72: la base e' l'ultima versione" "$(base_head W1)" "$(tip W1)"

# con una modifica sua in piu': divergente, il ritorno non si annulla
ritorno 2
scrivi W2 tre
expect_eq "B-72: ritorno e modifica di W: divergente" "$(stato W2)" diverged
run git shared publish
expect_rc "B-72: publish rifiutato: il ritorno resta" 1
expect_eq "B-72: l'ultima versione e' quella di V" "$(tip W2)" "$(tip V2)"

# contenuti ripetuti piu' volte: uno, due, uno, due, uno
ritorno 3
pubblica V3 due
pubblica V3 uno
expect_eq "B-72: contenuti ripetuti: da applicare" "$(stato W3)" to-apply
applica W3
expect_eq "B-72: contenuti ripetuti: il file" "$(cat "$TRASH/W3/f.h")" uno

# chi e' rimasto alla prima versione e scrive apposta il contenuto annullato
# ha una modifica sua: update non la toglie
ritorno 4
scrivi Z4 due
expect_eq "B-72: contenuto annullato riscritto apposta: da pubblicare" "$(stato Z4)" to-publish
applica Z4
expect_eq "B-72: update non toglie la modifica voluta" "$(cat "$TRASH/Z4/f.h")" due

# W torna da solo a uno prima di ricevere: ha gia' l'ultimo contenuto
ritorno 5
scrivi W5 uno
expect_eq "B-72: W torna a uno da solo: allineato" "$(stato W5)" aligned

done_testing
