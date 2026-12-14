#!/bin/sh
# t0060-eventi.sh - registro degli eventi di una repo, .git/shared/events
# (REQ-F-044, D-149).
#
# Una riga per ogni cambio fatto da un comando: mutex (lock, renew, queue,
# pass, withdraw, unlock), publish, update (ff, merge, conflict, ours,
# theirs, anche nei peer di update --peers), link, unlink.
#
#     <n> <ms> <evento> <id> <attore> [<campi>]
#
# Al piu' 256 eventi: events arriva a 128 righe e diventa events.1.

. "$(dirname "$0")/lib.sh"

top() {
	git -C "$TRASH/$1" rev-parse --show-toplevel
}

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$IDP"
}

evf() {
	printf '%s' "$TRASH/$1/.git/shared/events"
}

# ev <repo>: gli eventi senza numero e ora
ev() {
	cut -d' ' -f3- "$(evf "$1")" 2>/dev/null
}

# last <repo>: l'ultimo evento, senza numero e ora
last() {
	ev "$1" | tail -1
}

# nums <repo> [<file>]: i numeri degli eventi, su una riga
nums() {
	cut -d' ' -f1 "${2:-$(evf "$1")}" 2>/dev/null | tr '\n' ' '
}

count() {
	if [ -f "$(evf "$1")" ]; then
		wc -l <"$(evf "$1")" | tr -d ' '
	else
		echo 0
	fi
}

# edit <riga1> <riga2> <riga3>: p.h di tre righe, committato
edit() {
	printf '%s\n%s\n%s\n' "$1" "$2" "$3" >p.h
	git add p.h
	git commit -q -m "p.h: $1 $2 $3"
}

# --- un file in A, due peer ---------------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
edit a0 l2 l3
git shared set -c p.h >/dev/null
IDP=$(shared_id p.h)
for R in B C; do
	make_repo "$R"
	cd "$TRASH/$R" || exit 1
	put o.txt o
	git shared link -c ../A/p.h >/dev/null
done
TOP_B=$(top B)

expect_eq "link: l'evento in B" "$(ev B)" "link $IDP -"
expect_eq "link: il primo e' il numero 1" "$(nums B)" "1 "
expect_ok "riga: numero, ora in millisecondi, evento" \
	grep -Eq "^1 [0-9]{13} link $IDP -\$" "$(evf B)"
expect_eq "link: niente in A" "$(count A)" 0

# --- mutex ---------------------------------------------------------------------
cd "$TRASH/A" || exit 1
GIT_SHARED_ACTOR=agent-a git shared lock p.h >/dev/null
expect_eq "lock: l'evento, con l'attore" "$(last A)" "lock $IDP agent-a"
git shared lock p.h >/dev/null
expect_eq "lock ripetuto: renew, senza attore" "$(last A)" "renew $IDP -"
GIT_SHARED_ACTOR="$(printf '%070d' 7)" git shared lock p.h >/dev/null
expect_eq "attore lungo: 64 caratteri" "$(last A)" "renew $IDP $(printf '%064d' 0)"
GIT_SHARED_ACTOR="$(printf 'agente b\tx\303\250')" git shared lock p.h >/dev/null
expect_eq "attore: spazi e non ASCII diventano _" "$(last A)" "renew $IDP agente_b_x__"
expect_eq "A: numeri consecutivi" "$(nums A)" "1 2 3 4 "
cd "$TRASH/B" || exit 1
git shared lock p.h >/dev/null
expect_eq "B in coda: queue 1" "$(last B)" "queue $IDP - 1"
cd "$TRASH/C" || exit 1
git shared lock p.h >/dev/null
expect_eq "C in coda: queue 2" "$(last C)" "queue $IDP - 2"
git shared lock p.h >/dev/null
expect_eq "C ancora in coda: nessun evento" "$(count C)" 2

# --- publish, update --peers (percorso veloce) -------------------------------
cd "$TRASH/A" || exit 1
edit a1 l2 l3
git shared publish >/dev/null
expect_eq "publish: la versione" "$(last A)" "publish $IDP - $(tip A)"
GIT_SHARED_ACTOR=agent-a git shared update --peers >/dev/null 2>&1
expect_eq "update --peers: in B, ff con l'attore di A" "$(last B)" "update $IDP agent-a $(tip A) ff"
expect_eq "update --peers: in C" "$(last C)" "update $IDP agent-a $(tip A) ff"
expect_eq "update --peers: niente in A, allineata" "$(last A)" "publish $IDP - $(tip A)"

# --- rilascio ------------------------------------------------------------------
git shared unlock p.h >/dev/null
expect_eq "unlock con coda: pass alla prossima" "$(last A)" "pass $IDP - $TOP_B"
cd "$TRASH/C" || exit 1
git shared unlock p.h >/dev/null
expect_eq "unlock in coda: withdraw" "$(last C)" "withdraw $IDP -"
cd "$TRASH/B" || exit 1
N=$(count B)
git shared lock p.h >/dev/null
expect_eq "lock che conferma il passaggio: lock" "$(last B)" "lock $IDP -"
git shared unlock p.h >/dev/null
expect_eq "unlock senza coda: unlock" "$(last B)" "unlock $IDP -"
git shared unlock p.h >/dev/null
expect_eq "unlock di chi non lo tiene: nessun evento" "$(count B)" $((N + 2))

# --- update: ff, merge -----------------------------------------------------------
cd "$TRASH/A" || exit 1
edit a2 l2 l3
git shared publish >/dev/null
cd "$TRASH/B" || exit 1
git shared update -c >/dev/null
expect_eq "update: ff" "$(last B)" "update $IDP - $(tip A) ff"
cd "$TRASH/A" || exit 1
edit a2 l2 x3
git shared publish >/dev/null
cd "$TRASH/B" || exit 1
edit b1 l2 l3
git shared update -c >/dev/null 2>&1
expect_eq "update: unione pulita, la versione nuova" "$(last B)" "update $IDP - $(tip B) merge"
expect_fail "unione: versione diversa da quella di A" test "$(tip B)" = "$(tip A)"
N=$(count B)
git shared publish >/dev/null
expect_eq "publish dell'unione: la versione c'e' gia', nessun evento" "$(count B)" "$N"
(cd "$TRASH/A" && git shared update -c >/dev/null)

# --- conflitto, --theirs, --ours ------------------------------------------------
cd "$TRASH/A" || exit 1
edit ca l2 x3
git shared publish >/dev/null
cd "$TRASH/B" || exit 1
edit cb l2 x3
git shared update >/dev/null 2>&1
expect_eq "update: conflitto, la versione che non si unisce" "$(last B)" "update $IDP - $(tip A) conflict"
git shared update --theirs -c >/dev/null 2>&1
expect_eq "update --theirs" "$(last B)" "update $IDP - $(tip B) theirs"
expect_eq "--theirs: la versione di A" "$(tip B)" "$(tip A)"
cd "$TRASH/A" || exit 1
edit oa l2 x3
git shared publish >/dev/null
cd "$TRASH/B" || exit 1
edit ob l2 x3
git shared update >/dev/null 2>&1
git shared update --ours -c >/dev/null 2>&1
expect_eq "update --ours: la versione nuova" "$(last B)" "update $IDP - $(tip B) ours"
expect_eq "--ours: il contenuto di B" "$(head -1 p.h)" "ob"

# --- unlink: lascia il mutex, poi l'evento -------------------------------------
git shared lock p.h >/dev/null
git shared unlink -c p.h >/dev/null
expect_eq "unlink: unlock e unlink" "$(ev B | tail -2 | tr '\n' '|')" "unlock $IDP -|unlink $IDP -|"

# --- passaggio a events.1 ---------------------------------------------------------
cd "$TRASH/C" || exit 1
printf '128 1 lock %s -\n' "$IDP" >>"$(evf C)"
git shared lock p.h >/dev/null
expect_eq "pieno: events diventa events.1" "$(nums C "$(evf C).1" | sed 's/.* \([0-9]* \)$/\1/')" "128 "
expect_eq "pieno: events riparte dal numero dopo" "$(nums C)" "129 "
expect_eq "pieno: l'evento in events" "$(last C)" "lock $IDP -"
printf '256 1 lock %s -\n' "$IDP" >>"$(evf C)"
git shared unlock p.h >/dev/null
expect_eq "di nuovo pieno: events.1 e' quello di prima" "$(nums C "$(evf C).1")" "129 256 "
expect_eq "di nuovo pieno: 257" "$(nums C)" "257 "
rm "$(evf C)"
git shared lock p.h >/dev/null
expect_eq "events tolto: si continua da events.1" "$(nums C)" "257 "
printf '258 1 lock' >>"$(evf C)"
git shared unlock p.h >/dev/null
expect_eq "riga troncata: la nuova va a capo" "$(tail -1 "$(evf C)" | cut -d' ' -f1,3)" "258 unlock"
expect_eq "riga troncata: resta com'era" "$(sed -n 2p "$(evf C)")" "258 1 lock"

# --- .git file (B-50): nessun registro -----------------------------------------------
cd "$TRASH/A" || exit 1
git worktree add -q "$TRASH/W" -b wt
cd "$TRASH/W" || exit 1
printf 'w\n' >w.h
git add w.h
git commit -q -m w.h
N=$(count A)
git shared set -c w.h >/dev/null
GIT_SHARED_ACTOR=w git shared lock w.h >/dev/null 2>&1
expect_fail ".git file: nessun registro" test -e "$TRASH/W/.git/shared/events"
expect_eq ".git file: niente nel registro di A" "$(count A)" "$N"

done_testing
