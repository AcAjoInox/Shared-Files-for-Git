#!/bin/sh
# t0037-maps-remote.sh - git shared maps --remote e --all (D-127): albero
# dell'autorita' senza rete, cronologia, gruppi, anomalie del remoto; le
# righe sovereign, descent, descent-parent di status --porcelain e
# log --no-receive.
#
# Repo "remote" bare in $TRASH/srv/<casata>/<nome>.git:
#   luca/A   il creatore    luca/B   erede 1 del creatore
#   anna/D   erede 2, poi sovrana    marco/G  erede 1 di Anna
# Repo locali A, B, D, G con origin la remota omonima.

. "$(dirname "$0")/lib.sh"

tip() { # <repo> <id>
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$2"
}
seen_tip() { # <repo> <id>
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared-authority/$2"
}
# block <titolo> <titolo dopo>: le righe di $OUT dal primo titolo al
# secondo escluso, con gli spazi compressi, senza righe vuote
block() {
	printf '%s\n' "$OUT" | tr -s ' ' | sed -n "/^ $1\$/,/^ $2\$/p" | sed '$d' |
		sed '/^$/d'
}
# history: la prima cronologia di $OUT, senza le date, una riga per evento
history() {
	printf '%s\n' "$OUT" | tr -s ' ' | sed -n '/^ HISTORY$/,/^$/p' | sed '/^$/d' |
		sed 's/^ [0-9.-]* //'
}
# expect_sq <descrizione> <testo>: $OUT, con gli spazi compressi (le
# colonne sono allineate), contiene il testo
expect_sq() {
	case "$(printf '%s\n' "$OUT" | tr -s ' ')" in
	*"$2"*) ok "$1" ;;
	*) not_ok "$1" "stdout (spazi compressi) non contiene: $2" "stdout: $OUT" ;;
	esac
}

for R in luca/A luca/B anna/D marco/G; do
	mkdir -p "$TRASH/srv/${R%/*}"
	git init -q --bare -b main "$TRASH/srv/$R.git"
done
A="$TRASH/srv/luca/A.git"
B="$TRASH/srv/luca/B.git"
D="$TRASH/srv/anna/D.git"
G="$TRASH/srv/marco/G.git"

# --- solo locale: nessun creatore -------------------------------------------------------------
make_repo L
cd "$TRASH/L" || exit 1
put l.h l1
git shared set -c l.h >/dev/null
run git shared maps --remote
expect_rc "--remote senza creatore: codice 0" 0
expect_out "--remote senza creatore: la nota" "REMOTE  no shared file has a creator yet: the remote part starts with 'git shared push'"
expect_no_out "--remote senza creatore: niente matrice" "1 repository"
run git shared maps
expect_rc "--all senza creatore: codice 0" 0
expect_out "--all: la parte locale" "1 repository, 1 shared file"
expect_out "--all: la nota alla fine" "REMOTE  no shared file has a creator yet"
expect_eq "--all: la nota prima delle anomalie" "$(printf '%s\n' "$OUT" | tail -3 | head -1)" \
	"REMOTE  no shared file has a creator yet: the remote part starts with 'git shared push'"
expect_eq "--all: le anomalie alla fine" "$(printf '%s\n' "$OUT" | tail -1)" "ANOMALIES  none"
run git shared maps --local
expect_no_out "--local: nessuna parte remota" "REMOTE"
run git shared maps --local --remote
expect_rc "due ambiti: codice 129" 129
expect_err "due ambiti: messaggio" "--all, --local and --remote cannot be used together"
run git shared maps -h
expect_out "uso: --remote" "--remote   only the remote part, for the files of this repository"

# --- il creatore, due file, nessun erede: un gruppo ---------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$A"
put p.h l1
put q.h q1
git shared set -c p.h >/dev/null
git shared set -c q.h >/dev/null
ID=$(shared_id p.h)
IDQ=$(shared_id q.h)
git shared push origin p.h >/dev/null 2>&1
git shared push origin q.h >/dev/null 2>&1
run git shared maps --remote
expect_rc "creatore: codice 0" 0
expect_out "creatore: un albero per due file" "REMOTE  2 shared files with a creator, 1 authority tree"
expect_out "creatore: la base degli URL" "URLs relative to $TRASH/srv/luca/"
expect_out "creatore: il gruppo" "p.h, q.h"
expect_out "creatore: l'autorita'" "authority  A.git"
expect_out "creatore: tabella dei file" "COMPARED WITH THE AUTHORITY"
expect_sq "creatore: confronto" " p.h same version 2"
expect_sq "creatore: radice dell'albero" " creator A.git authority"
expect_eq "creatore: cronologia" "$(history)" " HISTORY
creator A.git"
expect_anomaly "creatore: nessun erede" "p.h: nobody is in the line of succession"
expect_anomaly "creatore: nessun erede, anche q.h" "q.h: nobody is in the line of succession"

# --- eredi e sovrana ------------------------------------------------------------------------------
for R in B:luca/B D:anna/D; do
	make_repo "${R%%:*}"
	cd "$TRASH/${R%%:*}" || exit 1
	git remote add origin "$TRASH/srv/${R#*:}.git"
	put o.txt o
	git shared link -c "$A" "$(sid "$A" "$ID")" >/dev/null 2>&1
	git shared push >/dev/null 2>&1
done
cd "$TRASH/D" || exit 1
git shared crown --yes p.h >/dev/null 2>&1
make_repo G
cd "$TRASH/G" || exit 1
git remote add origin "$G"
put o.txt o
git shared link -c "$A" "$(sid "$A" "$ID")" >/dev/null 2>&1
git shared crown --yes --accept p.h >/dev/null 2>&1
git shared push >/dev/null 2>&1

# status --porcelain: le righe nuove
run git shared status --porcelain
expect_out "porcelain: sovereign" "sovereign $ID 1 $D"
expect_out "porcelain: coppia 1, erede" "descent $ID 1 $B"
expect_out "porcelain: coppia 1, padre" "descent-parent $ID 1 $A"
expect_out "porcelain: coppia 2, erede" "descent $ID 2 $D"
expect_out "porcelain: coppia 2, padre" "descent-parent $ID 2 $A"
expect_out "porcelain: coppia 3, erede" "descent $ID 3 $G"
expect_out "porcelain: coppia 3, padre" "descent-parent $ID 3 $D"

T_G=$(tip G "$ID")
S_G=$(seen_tip G "$ID")
run git shared maps --remote
expect_rc "albero: codice 0" 0
expect_out "albero: la base degli URL" "URLs relative to $TRASH/srv/"
expect_eq "albero: le righe" "$(block TREE HISTORY)" " TREE
 creator luca/A.git
 |-- 1 luca/B.git succession 2
 \`-- 2 anna/D.git sovereign, authority
 \`-- 1 marco/G.git succession 1"
expect_out "albero: l'autorita' e' la sovrana" "authority  anna/D.git"
expect_eq "cronologia: creatore e incoronazione" \
	"$(history)" " HISTORY
creator luca/A.git
authority anna/D.git"
expect_out "nessuna anomalia" "ANOMALIES  none"
expect_eq "maps non riceve: T" "$(tip G "$ID")" "$T_G"
expect_eq "maps non riceve: ultima versione vista" "$(seen_tip G "$ID")" "$S_G"

# --- da A: il cambio di autorita' da decidere, due alberi --------------------------------------
cd "$TRASH/A" || exit 1
git shared pull >/dev/null 2>&1
run git shared maps
expect_anomaly "A: cambio nella parte locale" "p.h: this repository has a change of authority to accept or reject (git shared crown)"
expect_out "A: due alberi" "REMOTE  2 shared files with a creator, 2 authority trees"
expect_sq "A: versione piu' nuova sull'autorita'" " p.h newer version on the authority"
expect_eq "--all: il cambio una volta sola" \
	"$(printf '%s\n' "$OUT" | grep -c 'change of authority to accept or reject')" 1
run git shared maps --remote
expect_anomaly "--remote: il cambio tra le anomalie remote" "p.h: this repository has a change of authority to accept or reject"

# --- versioni da mandare e da un peer locale -------------------------------------------------
cd "$TRASH/A" || exit 1
put q.h q2
git shared publish q.h >/dev/null 2>&1
run git shared maps --remote
expect_sq "ahead: confronto" " q.h ahead: versions to push"
expect_anomaly "ahead: anomalia" "q.h: this repository has versions the authority does not have (git shared push)"

make_repo P
cd "$TRASH/P" || exit 1
put o.txt o
git shared link -c "../A/p.h" >/dev/null 2>&1
git shared link -c "../A/q.h" >/dev/null 2>&1
git -C "$TRASH/A" shared unlink -c p.h >/dev/null 2>&1
cd "$TRASH/A" || exit 1
run git shared maps
expect_out "--all: la colonna FROM" "FROM"
expect_eq "--all: il file visto da un peer" \
	"$(printf '%s\n' "$OUT" | tr -s ' ' | grep -c '^ p\.h .* \.\./P$')" 1

# --- log --no-receive ----------------------------------------------------------------------
make_repo X
cd "$TRASH/X" || exit 1
put x.h x1
git shared set -c x.h >/dev/null
IDX=$(shared_id x.h)
make_repo Y
cd "$TRASH/Y" || exit 1
put o.txt o
git shared link -c ../X/x.h >/dev/null
put x.h x2
git shared publish >/dev/null
cd "$TRASH/X" || exit 1
T_X=$(tip X "$IDX")
run git shared log -h
expect_out "log -h: --no-receive" "--no-receive  change nothing here: show the chain as it is"
run git shared log --no-receive --porcelain x.h
expect_rc "log --no-receive: codice 0" 0
expect_eq "log --no-receive: T non avanza" "$(tip X "$IDX")" "$T_X"
expect_ok "log --no-receive: l'avviso resta" test -n "$(ls "$TRASH/X/.git/shared/inbox/$IDX" 2>/dev/null)"
expect_eq "log --no-receive: una versione" "$(printf '%s\n' "$OUT" | grep -c '^version ')" 1
run git shared log --porcelain x.h
expect_eq "log: riceve" "$(printf '%s\n' "$OUT" | grep -c '^version ')" 2

done_testing
