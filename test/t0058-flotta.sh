#!/bin/sh
# t0058-flotta.sh - piu' repo che scrivono insieme lo stesso file shared,
# in ordine grazie al mutex (REQ-F-041, REQ-F-042, D-146, D-147).
#
# N repo, ognuna con un "agente" (un ciclo di shell in background) che per
# G giri fa: lock --wait, update -c, una riga in fondo al file, commit,
# publish, unlock. Tutti scrivono nello stesso punto del file: senza
# mutex ogni coppia di versioni concorrenti sarebbe un conflitto. Con il
# mutex ogni versione discende dalla precedente: nessuna unione, nessun
# conflitto, e alla fine tutte le repo hanno lo stesso file con le righe
# di tutti.
#
#   FLOTTA_REPO=<n>  repo che scrivono (default 4, al piu' 9)
#   FLOTTA_GIRI=<g>  giri per repo (default 3)
#
# Per una prova piu' grande: FLOTTA_REPO=8 FLOTTA_GIRI=10 sh test/run.sh t0058

. "$(dirname "$0")/lib.sh"

N=${FLOTTA_REPO:-4}
G=${FLOTTA_GIRI:-3}
case "$N$G" in
*[!0-9]*) echo "Bail out! FLOTTA_REPO e FLOTTA_GIRI: numeri"; exit 1 ;;
esac
if [ "$N" -lt 2 ] || [ "$N" -gt 9 ] || [ "$G" -lt 1 ]; then
	echo "Bail out! FLOTTA_REPO da 2 a 9, FLOTTA_GIRI almeno 1"
	exit 1
fi

# agent <repo>: G giri; esce con il numero del passo che non e' riuscito
agent() {
	cd "$TRASH/$1" || exit 9
	_g=0
	while [ "$_g" -lt "$G" ]; do
		git shared lock --wait --timeout 600 f.txt >>"$TRASH/$1.log" 2>&1 || exit 1
		git shared update -c >>"$TRASH/$1.log" 2>&1 || exit 2
		printf '%s %s\n' "$1" "$_g" >>f.txt
		git commit -q -a -m "$1 giro $_g" >>"$TRASH/$1.log" 2>&1 || exit 3
		git shared publish >>"$TRASH/$1.log" 2>&1 || exit 4
		git shared unlock f.txt >>"$TRASH/$1.log" 2>&1 || exit 5
		_g=$((_g + 1))
	done
	exit 0
}

# --- le repo: R1 condivide il file, le altre lo collegano -------------------
make_repo R1
cd "$TRASH/R1" || exit 1
put f.txt inizio
git shared set -c f.txt >/dev/null
ID=$(shared_id f.txt)
k=2
while [ "$k" -le "$N" ]; do
	make_repo "R$k"
	cd "$TRASH/R$k" || exit 1
	put o.txt o
	git shared link -c ../R1/f.txt >/dev/null
	k=$((k + 1))
done
# un lettore: non scrive mai, alla fine deve avere tutto
make_repo L
cd "$TRASH/L" || exit 1
put o.txt o
git shared link -c ../R1/f.txt >/dev/null

# --- tutti insieme ----------------------------------------------------------
START=$(date +%s)
PIDS=
k=1
while [ "$k" -le "$N" ]; do
	(agent "R$k") &
	PIDS="$PIDS $!"
	k=$((k + 1))
done
k=1
for p in $PIDS; do
	wait "$p"
	RC=$?
	ERR=$(cat "$TRASH/R$k.log" 2>/dev/null)
	expect_rc "R$k: $G giri completati" 0
	k=$((k + 1))
done
END=$(date +%s)
echo "# $N repo, $G giri ciascuna: $((N * G)) versioni in $((END - START)) s"

# --- nessun conflitto, nessuna unione ---------------------------------------
LOGS=$(cat "$TRASH"/R*.log)
case "$LOGS" in
*onflict* | *diverged* | *"to merge"* | *"error:"* | *"fatal:"*)
	not_ok "nessun conflitto ne' errore nei comandi" "$LOGS"
	;;
*) ok "nessun conflitto ne' errore nei comandi" ;;
esac
expect_fail "alla fine nessun mutex: la cartella non c'e'" test -e "$MUTEX_DIR"

# --- tutte le repo allineate sulla stessa versione --------------------------
k=1
while [ "$k" -le "$N" ]; do
	(cd "$TRASH/R$k" && git shared update -c >/dev/null 2>&1)
	k=$((k + 1))
done
cd "$TRASH/L" || exit 1
run git shared wait --timeout 0
expect_rc "il lettore: wait dice che c'e' qualcosa" 0
run git shared update -c
expect_rc "il lettore: update, codice 0" 0
TIP=$(git -C "$TRASH/R1" rev-parse "refs/shared/$ID")
WANT=$(cat "$TRASH/R1/f.txt")
for R in L $(k=2; while [ "$k" -le "$N" ]; do printf 'R%s ' "$k"; k=$((k + 1)); done); do
	expect_eq "$R: stessa ultima versione di R1" "$(git -C "$TRASH/$R" rev-parse "refs/shared/$ID")" "$TIP"
	expect_eq "$R: stesso file di R1" "$(cat "$TRASH/$R/f.txt")" "$WANT"
	run git -C "$TRASH/$R" shared status
	expect_out "$R: allineato" "state  aligned"
done

# --- il file ha le righe di tutti, una volta sola ---------------------------
expect_eq "righe del file: una per versione, piu' la prima" \
	"$(wc -l <"$TRASH/R1/f.txt" | tr -d ' ')" "$((N * G + 1))"
MISSING=
k=1
while [ "$k" -le "$N" ]; do
	g=0
	while [ "$g" -lt "$G" ]; do
		[ "$(grep -c "^R$k $g\$" "$TRASH/R1/f.txt")" = 1 ] || MISSING="$MISSING R$k:$g"
		g=$((g + 1))
	done
	k=$((k + 1))
done
expect_eq "ogni riga di ogni repo c'e' una volta" "$MISSING" ""

# --- la catena: lineare, una versione per giro ------------------------------
expect_eq "versioni nella catena" \
	"$(git -C "$TRASH/R1" rev-list --count "refs/shared/$ID")" "$((N * G + 1))"
expect_eq "nessuna unione nella catena" \
	"$(git -C "$TRASH/R1" rev-list --count --merges "refs/shared/$ID")" 0
expect_eq "un asse per repo che scrive" \
	"$(git -C "$TRASH/R1" cat-file blob "refs/shared/$ID:vector" | wc -l | tr -d ' ')" "$N"

done_testing
