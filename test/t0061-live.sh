#!/bin/sh
# t0061-live.sh - git shared live --porcelain (REQ-F-045, D-149, fase F2).
# Il server e la pagina: t0062-live-http.sh.
#
# live resta acceso: parte in background, le repo cambiano, le righe
# arrivano. Ogni attesa ha un tetto (wait_line), e --timeout ferma live
# anche se il test si interrompe.

. "$(dirname "$0")/lib.sh"

LIVE_OUT="$TRASH/live.out"

top() {
	git -C "$TRASH/$1" rev-parse --show-toplevel
}

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$IDP"
}

# edit <riga1> <riga2> <riga3>: p.h di tre righe, committato
edit() {
	printf '%s\n%s\n%s\n' "$1" "$2" "$3" >p.h
	git add p.h
	git commit -q -m "p.h: $1 $2 $3"
}

# body: le righe numerate senza numero e ora
body() {
	sed -n 's/^[0-9]* [0-9]* //p' "$LIVE_OUT"
}

# has <testo>: una riga (senza numero e ora) che comincia cosi'
has() {
	body | awk -v p="$1" 'index($0, p) == 1 { f = 1 } END { exit !f }'
}

# wait_line <descrizione> <testo>: aspetta la riga, al piu' 20 s
wait_line() {
	_i=0
	while ! has "$2"; do
		_i=$((_i + 1))
		if [ $_i -gt 100 ]; then
			not_ok "$1" "nessuna riga '$2'" "$(cat "$LIVE_OUT")"
			return
		fi
		sleep 0.2
	done
	ok "$1"
}

# repo_k <repo>: il numero della repo nelle righe di live
repo_k() {
	body | sed -n "s|^repo \\([0-9]*\\) $(top "$1")\$|\\1|p"
}

# git avviati da live e dai suoi status (trace2 li vede tutti)
starts() {
	grep -c '"event":"start"' "$TRASH/live.tr2" 2>/dev/null || echo 0
}

live_start() {
	GIT_TRACE2_EVENT="$TRASH/live.tr2" \
		git shared live --porcelain --timeout 120 >"$LIVE_OUT" 2>"$TRASH/live.err" &
	LIVE_PID=$!
	_i=0
	while ! grep -q '^# ready$' "$LIVE_OUT" 2>/dev/null; do
		_i=$((_i + 1))
		[ $_i -gt 150 ] && break
		sleep 0.2
	done
}

live_stop() {
	kill "$LIVE_PID" 2>/dev/null
	wait "$LIVE_PID" 2>/dev/null
}

# --- uso -------------------------------------------------------------------
cd "$TRASH" || exit 1
run git shared live -h
expect_rc "live -h: codice 0" 0
expect_out "live -h: uso" "usage: git shared live [--port <n>] [--no-browser] [--timeout <seconds>]"
expect_out "live -h: uso con --porcelain" "   or: git shared live --porcelain [--timeout <seconds>]"
run git shared live --nope
expect_rc "opzione sconosciuta: codice 129" 129
run git shared live --porcelain --timeout x
expect_rc "--timeout non numerico: codice 129" 129
run git shared live --porcelain --timeout
expect_rc "--timeout senza valore: codice 129" 129
run git shared live --porcelain --timeout 1
expect_rc "fuori da una repo: codice 128" 128
run git shared live --help
expect_rc "live --help: codice 0" 0
expect_out "live --help: la pagina" "git shared live - follow the repositories"

# --- tre repo, un file -------------------------------------------------------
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
T0=$(tip A)

# --- avvio: quello che c'e' --------------------------------------------------
cd "$TRASH/A" || exit 1
live_start
expect_eq "avvio: prima riga" "$(sed -n 1p "$LIVE_OUT")" "# live 1"
expect_ok "avvio: pronto" grep -q '^# ready$' "$LIVE_OUT"
KA=$(repo_k A)
KB=$(repo_k B)
KC=$(repo_k C)
expect_eq "avvio: la repo corrente e' la 1" "$KA" 1
expect_ok "avvio: B e C nel gruppo" test -n "$KB" -a -n "$KC"
expect_ok "avvio: il file" has "file $IDP p.h"
expect_ok "avvio: A allineata" has "link $IDP $KA aligned $T0 - -"
expect_ok "avvio: B allineata" has "link $IDP $KB aligned $T0 - -"
expect_ok "avvio: C allineata" has "link $IDP $KC aligned $T0 - -"
expect_fail "avvio: la storia del registro non si dice" has "event"
expect_eq "avvio: righe numerate da 1, senza buchi" \
	"$(grep -v '^#' "$LIVE_OUT" | cut -d' ' -f1 | tr '\n' ' ')" \
	"$(seq 1 "$(grep -vc '^#' "$LIVE_OUT")" | tr '\n' ' ')"

S1=$(starts)
sleep 2
expect_eq "fermo: nessun processo se nulla cambia" "$(starts)" "$S1"

# --- mutex ---------------------------------------------------------------------
cd "$TRASH/B" || exit 1
GIT_SHARED_ACTOR=agent-b git shared lock p.h >/dev/null
wait_line "lock: l'evento di B, con l'attore" "event $KB lock $IDP agent-b"
wait_line "lock: B tiene il mutex" "link $IDP $KB aligned $T0 holder:"
cd "$TRASH/C" || exit 1
git shared lock p.h >/dev/null
wait_line "lock occupato: C in coda" "event $KC queue $IDP - 1"
wait_line "C al primo posto della coda" "link $IDP $KC aligned $T0 queue:1"

# --- publish: B pubblica, A e C la vedono ------------------------------------------
cd "$TRASH/B" || exit 1
edit b1 l2 l3
git shared publish >/dev/null
T1=$(tip B)
wait_line "publish: l'evento" "event $KB publish $IDP - $T1"
wait_line "publish: B allineata alla versione nuova" "link $IDP $KB aligned $T1 holder:"
wait_line "publish: A ha la versione annunciata" "link $IDP $KA aligned $T0 - announced"
wait_line "publish: C ha la versione annunciata" "link $IDP $KC aligned $T0 queue:1 announced"

# --- passaggio del mutex -----------------------------------------------------------
git shared unlock p.h >/dev/null
wait_line "unlock: pass a C" "event $KB pass $IDP - $(top C)"
wait_line "unlock: B non lo tiene piu'" "link $IDP $KB aligned $T1 - -"
wait_line "unlock: C lo tiene" "link $IDP $KC aligned $T0 holder:"

# --- update -----------------------------------------------------------------------
cd "$TRASH/C" || exit 1
git shared update -c >/dev/null
wait_line "update: l'evento" "event $KC update $IDP - $T1 ff"
wait_line "update: C allineata" "link $IDP $KC aligned $T1 holder:"
git shared unlock p.h >/dev/null
wait_line "unlock senza coda" "event $KC unlock $IDP -"
wait_line "unlock: libero" "link $IDP $KC aligned $T1 - -"

# --- scadenza: nessun evento, live la vede da se' -------------------------------------
cd "$TRASH/A" || exit 1
GIT_SHARED_TEST_MUTEX_LEASE=2 git shared lock p.h >/dev/null
wait_line "lease corto: A lo tiene" "link $IDP $KA aligned $T0 holder:"
wait_line "scaduto: A non lo tiene piu'" "link $IDP $KA aligned $T0 - announced"

# --- una repo nuova entra, poi esce ---------------------------------------------------
make_repo D
cd "$TRASH/D" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null
wait_line "link: la repo nuova" "repo 4 $(top D)"
wait_line "link: il suo legame, da A con l'avviso di B" "link $IDP 4 aligned $T0 - announced"
git shared unlink -c p.h >/dev/null
wait_line "unlink: l'evento" "event 4 unlink $IDP -"
wait_line "unlink: il legame sparisce" "link $IDP 4 none - - -"

# --- eventi di repo diverse: in ordine di ora ------------------------------------------
# B prima, con l'ora piu' vecchia, poi A: nello stesso giro A (letta per
# prima) uscirebbe prima di B se live non ordinasse; in due giri l'ordine e'
# giusto comunque, quindi il controllo non fallisce per caso.
next_n() {
	echo $(( $(tail -n 1 "$TRASH/$1/.git/shared/events" | cut -d' ' -f1) + 1 ))
}
NB=$(next_n B)
NA=$(next_n A)
printf '%s 1000000000001 renew %s order-b\n' "$NB" "$IDP" >>"$TRASH/B/.git/shared/events"
printf '%s 1000000000002 renew %s order-a\n' "$NA" "$IDP" >>"$TRASH/A/.git/shared/events"
wait_line "ordine: l'evento di B" "event $KB renew $IDP order-b"
wait_line "ordine: l'evento di A" "event $KA renew $IDP order-a"
LB=$(grep -n " event $KB renew $IDP order-b\$" "$LIVE_OUT" | cut -d: -f1)
LA=$(grep -n " event $KA renew $IDP order-a\$" "$LIVE_OUT" | cut -d: -f1)
expect_ok "ordine: B, piu' vecchio, prima di A" test "$LB" -lt "$LA"

# --- fine ----------------------------------------------------------------------------
live_stop
expect_eq "righe numerate senza buchi" \
	"$(grep -v '^#' "$LIVE_OUT" | cut -d' ' -f1 | tr '\n' ' ')" \
	"$(seq 1 "$(grep -vc '^#' "$LIVE_OUT")" | tr '\n' ' ')"
expect_eq "nessun errore" "$(cat "$TRASH/live.err")" ""
expect_eq "live non scrive nelle repo: A pulita" "$(git -C "$TRASH/A" status --porcelain)" ""

# --- --timeout --------------------------------------------------------------------------
cd "$TRASH/A" || exit 1
run git shared live --porcelain --timeout 1
expect_rc "--timeout: codice 0" 0
expect_out "--timeout: pronto" "# ready"

done_testing
