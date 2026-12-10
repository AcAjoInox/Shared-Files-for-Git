#!/bin/bash
# p03-storia.sh - storia lunga (A-33): B ha $STORIA commit sopra il link,
# p.h toccato di rado (solo al link). Lo stato ricava la base leggendo la
# storia di p.h: senza commit-graph, poi con i filtri di Bloom per path
# (A-33 punto 2), che l'utente puo' scrivere ma git shared non scrive mai.

. "$(dirname "$0")/lib-prest.sh"

STORIA=${STORIA:-10000}

coppia
cd "$TRASH/B" || exit 1

# $STORIA commit su o.txt con fast-import: un processo invece di 3*STORIA
cronometro
git rev-parse HEAD >"$TRASH/.base"
awk -v n="$STORIA" -v base="$(cat "$TRASH/.base")" 'BEGIN {
	for (i = 1; i <= n; i++) {
		print "commit refs/heads/main"
		print "committer Test Committer <committer@example.com> " (1700000000 + i) " +0000"
		print "data 3"
		print "c" (i % 10)
		if (i == 1) print "from " base
		s = "o" i
		print "M 100644 inline o.txt"
		print "data " (length(s) + 1)
		print s
		print ""
	}
}' | git fast-import --quiet
git reset -q --hard
info "preparazione: $STORIA commit in B in $(ms_da) ms"

passo() {
	(cd "$TRASH/B" && git shared publish && cd "$TRASH/A" &&
		git shared update -c) >/dev/null 2>&1
	misura "$1" "status allineato, $STORIA commit$2" 300 st B
	pubblica_A >/dev/null 2>&1
	st B >/dev/null 2>&1
	misura "$3" "status da applicare, $STORIA commit$2" 300 st B
	cd "$TRASH/B" && riga 5 "e-$1" >/dev/null 2>&1
	misura "$4" "status divergente, $STORIA commit$2" 300 st B
	misura_dopo "$5" "update -c con unione, $STORIA commit$2" - diverge upd B
}

passo P31 "" P32 P33 P34

cronometro
git -C "$TRASH/B" commit-graph write --reachable --changed-paths
info "commit-graph con filtri di Bloom in $(ms_da) ms"
passo P35 ", commit-graph" P36 P37 P38
