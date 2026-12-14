#!/bin/sh
# t0057-mutex.sh - mutex tra repo locali: git shared lock, git shared unlock
# (REQ-F-042, D-147).
#
# Un mutex per file shared, con coda e passaggio diretto. La verita' sta in
# $MUTEX_DIR/<id> (lib.sh la mette in $TRASH con shared.mutexDir), una copia
# in .git/shared/mutex/<id> di ogni repo del gruppo. publish e update non lo
# guardano.

. "$(dirname "$0")/lib.sh"

top() {
	git -C "$TRASH/$1" rev-parse --show-toplevel
}

# truth <id>: il file della verita'
truth() {
	cat "$MUTEX_DIR/$1" 2>/dev/null
}

# holder <id>: la repo che tiene il mutex secondo la verita'
holder() {
	sed -n 's/^holder [0-9]* [0-9]* //p' "$MUTEX_DIR/$1" 2>/dev/null
}

# queue <id>: le repo in coda, su una riga
queue() {
	sed -n 's/^queue [0-9]* //p' "$MUTEX_DIR/$1" 2>/dev/null | tr '\n' ' '
}

# view <repo> <id>: la vista della repo
view() {
	cat "$TRASH/$1/.git/shared/mutex/$2" 2>/dev/null
}

change() {
	printf '%s\n' "$2" >>"$1"
	git commit -q -a -m "$1: $2"
}

# --- uso -------------------------------------------------------------------
cd "$TRASH" || exit 1
run git shared lock p.h
expect_rc "lock fuori da una repo: codice 128" 128
run git shared unlock p.h
expect_rc "unlock fuori da una repo: codice 128" 128
run git shared lock -h
expect_rc "lock -h: codice 129" 129
expect_out "lock -h: uso" "usage: git shared lock [--wait [--timeout <seconds>]] [--] <path>..."
run git shared unlock -h
expect_rc "unlock -h: codice 129" 129
expect_out "unlock -h: uso" "usage: git shared unlock [--next <repo>] [--] <path>..."
run git shared lock
expect_rc "lock senza path: codice 129" 129
expect_err "lock senza path: errore" "missing <path>"
run git shared unlock
expect_rc "unlock senza path: codice 129" 129
run git shared lock --nope p.h
expect_rc "lock, opzione sconosciuta: codice 129" 129
run git shared lock --timeout 5 p.h
expect_rc "--timeout senza --wait: codice 129" 129
expect_err "--timeout senza --wait: errore" "--timeout needs --wait"
run git shared lock --wait --timeout x p.h
expect_rc "--timeout non numerico: codice 129" 129
run git shared unlock --next
expect_rc "--next senza valore: codice 129" 129
expect_err "--next senza valore: errore" "option '--next' requires a value"

# --- tre repo, due file ----------------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
put p.h p0
mkdir sub
put sub/q.h q0
put o.txt o
run git shared lock o.txt
expect_rc "lock su un file non shared: codice 1" 1
expect_err "lock su un file non shared: errore" "'o.txt' is not a shared file"
git shared set -c p.h >/dev/null
git shared set -c sub/q.h >/dev/null
IDP=$(shared_id p.h)
IDQ=$(shared_id q.h)
for R in B C; do
	make_repo "$R"
	cd "$TRASH/$R" || exit 1
	put o.txt o
	git shared link -c ../A/p.h >/dev/null
	git shared link -c ../A/sub/q.h sub/q.h >/dev/null
done
make_repo Z
(cd "$TRASH/Z" && put z.txt z)
TOP_A=$(top A)
TOP_B=$(top B)
TOP_C=$(top C)
TOP_Z=$(top Z)

# --- libero: nessuna traccia ------------------------------------------------
expect_fail "libero: la cartella dei mutex non c'e'" test -e "$MUTEX_DIR"

# --- presa, rinnovo --------------------------------------------------------
cd "$TRASH/A" || exit 1
run git shared lock p.h
expect_rc "lock libero: codice 0" 0
expect_out "lock libero: preso" "p.h: mutex taken, yours until "
expect_eq "lock libero: nessun errore" "$ERR" ""
expect_eq "verita': lo tiene A" "$(holder "$IDP")" "$TOP_A"
expect_eq "verita': coda vuota" "$(queue "$IDP")" ""
expect_eq "vista in A uguale alla verita'" "$(view A "$IDP")" "$(truth "$IDP")"
expect_eq "vista in B uguale alla verita'" "$(view B "$IDP")" "$(truth "$IDP")"
expect_eq "vista in C uguale alla verita'" "$(view C "$IDP")" "$(truth "$IDP")"
expect_ok "A sa di tenerlo" test -f ".git/shared/mutex/$IDP.held"
expect_fail "B non lo tiene" test -f "$TRASH/B/.git/shared/mutex/$IDP.held"
expect_fail "nessun .lock rimasto" test -e "$MUTEX_DIR/$IDP.lock"
expect_eq "working tree pulito" "$(git status --porcelain)" ""
run git shared lock p.h
expect_rc "lock ripetuto: codice 0" 0
expect_out "lock ripetuto: rinnovato" "p.h: mutex renewed, yours until "
run git shared wait --timeout 0
expect_rc "wait di chi lo tiene e lo sa: codice 2" 2

# --- coda ------------------------------------------------------------------
cd "$TRASH/B" || exit 1
run git shared lock p.h
expect_rc "lock occupato: codice 2" 2
expect_out "lock occupato: chi lo tiene" "p.h: mutex held by $TOP_A until "
expect_out "lock occupato: prossima in coda" "this repository is in the queue, the next to get it"
expect_out "lock occupato: che cosa fare" "Not yours yet: 'git shared lock --wait' waits for the turn, 'git shared unlock' leaves the queue."
cd "$TRASH/C" || exit 1
run git shared lock p.h
expect_rc "terza repo: codice 2" 2
expect_out "terza repo: una davanti" "this repository is in the queue, 1 waiting before it (the holder not counted)"
cd "$TRASH/B" || exit 1
run git shared lock p.h
expect_out "lock ripetuto in coda: il posto non cambia" "this repository is in the queue, the next to get it"
expect_eq "verita': coda B, C" "$(queue "$IDP")" "$TOP_B $TOP_C "
expect_eq "vista in C aggiornata" "$(view C "$IDP")" "$(truth "$IDP")"
run git shared wait --timeout 0
expect_rc "wait di chi e' in coda: codice 2" 2

# --- status: chi lo tiene e la coda ------------------------------------------
run git shared status
expect_rc "status di chi e' in coda: codice 0" 0
expect_out "status: chi lo tiene" "    mutex  held by $TOP_A until "
expect_out "status: la coda, con questa repo" "           queue: this repository, $TOP_C"
expect_no_out "status: q.h non ha mutex" "sub/q.h${nl}    mutex"
run git shared status --porcelain
EXP=$(sed -n 's/^holder \([0-9]* [0-9]*\) /\1 /p' "$MUTEX_DIR/$IDP")
expect_out "status --porcelain: riga mutex" "mutex $IDP $EXP"
expect_out "status --porcelain: coda, prima B" "mutex-queue $IDP $(sed -n 's/^queue //p' "$MUTEX_DIR/$IDP" | sed -n 1p)"
expect_out "status --porcelain: coda, poi C" "mutex-queue $IDP $(sed -n 's/^queue //p' "$MUTEX_DIR/$IDP" | sed -n 2p)"
expect_no_out "status --porcelain: nessuna riga per q.h" "mutex $IDQ"
BEFORE=$(truth "$IDP")
run git shared status --no-receive --porcelain
expect_out "status --no-receive: riga mutex" "mutex $IDP "
expect_eq "status non tocca la verita'" "$(truth "$IDP")" "$BEFORE"
cd "$TRASH/A" || exit 1
run git shared status
expect_out "status di chi lo tiene" "    mutex  yours until "
expect_out "status di chi lo tiene: la coda" "           queue: $TOP_B, $TOP_C"
cd "$TRASH/B" || exit 1

# --- publish e update sono trasparenti ------------------------------------
BEFORE=$(truth "$IDP")
change p.h b1
run git shared publish
expect_rc "publish senza mutex: codice 0" 0
expect_no_out "publish senza mutex: non ne parla" "mutex"
expect_eq "publish senza mutex: nessun errore" "$ERR" ""
expect_eq "publish non tocca la verita'" "$(truth "$IDP")" "$BEFORE"
cd "$TRASH/A" || exit 1
run git shared update -c
expect_rc "update di chi tiene il mutex: codice 0" 0
expect_no_out "update: non ne parla" "mutex"
change p.h a1
run git shared publish
expect_rc "publish di chi tiene il mutex: codice 0" 0
expect_eq "publish non rilascia" "$(holder "$IDP")" "$TOP_A"
(cd "$TRASH/B" && git shared update -c >/dev/null)
(cd "$TRASH/C" && git shared update -c >/dev/null)

# --- rilascio: passaggio diretto al primo in coda -------------------------
run git shared unlock p.h
expect_rc "unlock: codice 0" 0
expect_eq "unlock: passato a B" "$OUT" "p.h: mutex passed to $TOP_B"
expect_eq "verita': lo tiene B" "$(holder "$IDP")" "$TOP_B"
expect_eq "verita': in coda C" "$(queue "$IDP")" "$TOP_C "
expect_fail "A non sa piu' di tenerlo" test -f ".git/shared/mutex/$IDP.held"
cd "$TRASH/B" || exit 1
run git shared wait --timeout 0
expect_rc "wait: il mutex e' passato a B, codice 0" 0
expect_out "wait: lo dice" "p.h: the mutex is yours until "
run git shared wait --timeout 0 p.h
expect_rc "wait: lo ridice finche' lock non conferma" 0
run git shared wait --timeout 0 sub/q.h
expect_rc "wait su un altro file: codice 2" 2
run git shared status
expect_out "status: passato e non confermato" "    mutex  passed to this repository, yours until "
expect_out "status: passato, il comando" "(git shared lock p.h)"
run git shared lock p.h
expect_rc "lock conferma: codice 0" 0
expect_out "lock conferma: preso" "p.h: mutex taken, yours until "
run git shared wait --timeout 0
expect_rc "wait dopo la conferma: codice 2" 2

# --- --next: passa davanti alla coda --------------------------------------
run git shared unlock --next ../nope p.h
expect_rc "--next verso una cartella che non c'e': codice 1" 1
expect_err "--next verso una cartella che non c'e': errore" "'../nope' is not a repository"
run git shared unlock --next ../Z p.h
expect_rc "--next verso una repo che non e' peer: codice 1" 1
expect_err "--next verso una repo che non e' peer: errore" "'$TOP_Z' is not a peer of 'p.h'"
expect_eq "--next rifiutato: il mutex resta a B" "$(holder "$IDP")" "$TOP_B"
run git shared unlock --next ../A p.h
expect_rc "--next: codice 0" 0
expect_eq "--next: passato ad A" "$OUT" "p.h: mutex passed to $TOP_A"
expect_eq "--next: A lo tiene" "$(holder "$IDP")" "$TOP_A"
expect_eq "--next: C resta in coda" "$(queue "$IDP")" "$TOP_C "
cd "$TRASH/C" || exit 1
run git shared unlock --next ../B p.h
expect_rc "--next da chi non lo tiene: codice 1" 1
expect_err "--next da chi non lo tiene: errore" "'p.h': this repository does not hold the mutex: $TOP_A holds it"
expect_eq "--next da chi non lo tiene: C resta in coda" "$(queue "$IDP")" "$TOP_C "

# --- ritiro dalla coda; rilascio con la coda vuota -------------------------
run git shared unlock p.h
expect_rc "unlock da chi e' in coda: codice 0" 0
expect_eq "unlock da chi e' in coda: richiesta ritirata" "$OUT" "p.h: request withdrawn from the queue"
expect_eq "verita': coda vuota" "$(queue "$IDP")" ""
cd "$TRASH/B" || exit 1
run git shared unlock p.h
expect_rc "unlock senza tenerlo: codice 1" 1
expect_err "unlock senza tenerlo: chi lo tiene" "'p.h': this repository does not hold the mutex: $TOP_A holds it"
cd "$TRASH/A" || exit 1
run git shared unlock p.h
expect_rc "unlock con la coda vuota: codice 0" 0
expect_eq "unlock con la coda vuota: libero" "$OUT" "p.h: mutex released"
expect_fail "libero: la verita' non c'e'" test -e "$MUTEX_DIR/$IDP"
expect_fail "libero: la cartella dei mutex non c'e'" test -e "$MUTEX_DIR"
expect_fail "libero: nessuna vista in A" test -e ".git/shared/mutex/$IDP"
expect_fail "libero: nessuna vista in B" test -e "$TRASH/B/.git/shared/mutex/$IDP"
expect_fail "libero: nessuna vista in C" test -e "$TRASH/C/.git/shared/mutex/$IDP"
run git shared status
expect_no_out "status con il mutex libero: nessuna riga" "mutex"
run git shared status --porcelain
expect_no_out "status --porcelain con il mutex libero: nessuna riga" "mutex $IDP"
run git shared unlock p.h
expect_rc "unlock di un mutex libero: codice 1" 1
expect_err "unlock di un mutex libero: errore" "'p.h': this repository does not hold the mutex"

# --- piu' file in un comando -----------------------------------------------
run git shared lock sub/q.h p.h p.h
expect_rc "due file: codice 0" 0
expect_out "due file: p.h" "p.h: mutex taken"
expect_out "due file: q.h" "sub/q.h: mutex taken"
expect_eq "due file, uno ripetuto: due righe" "$(printf '%s\n' "$OUT" | wc -l | tr -d ' ')" 2
cd "$TRASH/B/sub" || exit 1
run git shared lock q.h ../p.h
expect_rc "due file occupati: codice 2" 2
expect_eq "due file occupati: in coda su p.h" "$(queue "$IDP")" "$TOP_B "
expect_eq "due file occupati: in coda su q.h" "$(queue "$IDQ")" "$TOP_B "
cd "$TRASH/A" || exit 1
run git shared unlock "$IDP" sub/q.h
expect_rc "unlock di due file: codice 0" 0
expect_out "unlock di due file: p.h" "p.h: mutex passed to $TOP_B"
expect_out "unlock di due file: q.h" "sub/q.h: mutex passed to $TOP_B"
cd "$TRASH/B" || exit 1
run git shared wait --timeout 0
expect_out "wait: i due mutex" "sub/q.h: the mutex is yours until "
run git shared unlock p.h sub/q.h
expect_rc "unlock di chi l'ha ricevuto senza confermarlo: codice 0" 0
expect_fail "tutto libero" test -e "$MUTEX_DIR"

# --- lock --wait ------------------------------------------------------------
cd "$TRASH/B" || exit 1
git shared lock p.h >/dev/null
cd "$TRASH/A" || exit 1
run git shared lock --wait --timeout 1 p.h
expect_rc "--wait, tempo scaduto: codice 2" 2
expect_out "--wait, tempo scaduto: in coda" "p.h: mutex held by $TOP_B until "
expect_out "--wait: dice che aspetta" "p.h: waiting for the mutex"
expect_no_out "--wait: nessun consiglio di usare --wait" "Not yours yet"
expect_eq "--wait, tempo scaduto: resta in coda" "$(queue "$IDP")" "$TOP_A "
git shared lock --wait --timeout 60 p.h >"$TRASH/.lout" 2>"$TRASH/.lerr" &
LPID=$!
sleep 1
expect_ok "--wait: il processo aspetta" kill -0 "$LPID"
(cd "$TRASH/B" && git shared unlock p.h >/dev/null)
wait "$LPID"
RC=$?
expect_rc "--wait: svegliato dall'unlock, codice 0" 0
expect_eq "--wait: nessun errore" "$(cat "$TRASH/.lerr")" ""
case "$(cat "$TRASH/.lout")" in
*"p.h: waiting for the mutex"*"p.h: mutex taken after "*" s, yours until "*) ok "--wait: aspetta, poi preso, con la durata" ;;
*) not_ok "--wait: aspetta, poi preso, con la durata" "stdout: $(cat "$TRASH/.lout")" ;;
esac
expect_eq "--wait: lo tiene A" "$(holder "$IDP")" "$TOP_A"
run git shared wait --timeout 0
expect_rc "--wait conferma da se': wait non lo ridice" 2

# --- due repo in attesa insieme ---------------------------------------------
(cd "$TRASH/B" && git shared lock --wait --timeout 60 p.h >"$TRASH/.b" 2>&1 &&
	git shared unlock p.h >>"$TRASH/.b" 2>&1) &
PB=$!
(cd "$TRASH/C" && git shared lock --wait --timeout 60 p.h >"$TRASH/.c" 2>&1 &&
	git shared unlock p.h >>"$TRASH/.c" 2>&1) &
PC=$!
sleep 1
run git shared unlock p.h
expect_rc "unlock con due in attesa: codice 0" 0
wait "$PB"
RC=$?
expect_rc "due in attesa: B l'ha preso e rilasciato" 0
wait "$PC"
RC=$?
expect_rc "due in attesa: C l'ha preso e rilasciato" 0
expect_fail "due in attesa: alla fine libero" test -e "$MUTEX_DIR"

# --- scadenza ---------------------------------------------------------------
GIT_SHARED_TEST_MUTEX_LEASE=2
export GIT_SHARED_TEST_MUTEX_LEASE
cd "$TRASH/A" || exit 1
git shared lock p.h >/dev/null
(cd "$TRASH/B" && git shared lock p.h >/dev/null)
sleep 3
# da qui la durata vera: a B, che lo riceve quando scade ad A, non scade
unset GIT_SHARED_TEST_MUTEX_LEASE
cd "$TRASH/B" || exit 1
run git shared wait --timeout 0
expect_rc "scaduto ad A: wait in B, codice 0" 0
expect_out "scaduto ad A: il mutex e' di B" "p.h: the mutex is yours until "
run git shared lock p.h
expect_rc "scaduto ad A: lock in B, codice 0" 0
expect_out "scaduto ad A: B lo prende" "p.h: mutex taken, yours until "
expect_eq "scaduto ad A: lo tiene B" "$(holder "$IDP")" "$TOP_B"
cd "$TRASH/A" || exit 1
run git shared unlock p.h
expect_rc "unlock dopo la scadenza: codice 1" 1
expect_err "unlock dopo la scadenza: lo dice" "'p.h': the mutex of this repository expired at "
expect_eq "unlock dopo la scadenza: resta a B" "$(holder "$IDP")" "$TOP_B"
run git shared unlock p.h
expect_err "unlock ripetuto: non lo tiene" "this repository does not hold the mutex: $TOP_B holds it"
# scaduto senza nessuno in coda: libero
GIT_SHARED_TEST_MUTEX_LEASE=1
export GIT_SHARED_TEST_MUTEX_LEASE
(cd "$TRASH/B" && git shared lock p.h >/dev/null)
sleep 2
unset GIT_SHARED_TEST_MUTEX_LEASE
run git shared lock p.h
expect_rc "scaduto senza coda: A lo prende, codice 0" 0
expect_eq "scaduto senza coda: lo tiene A" "$(holder "$IDP")" "$TOP_A"
git shared unlock p.h >/dev/null
(cd "$TRASH/B" && git shared unlock p.h >/dev/null 2>&1)

# --- dato non fidato, .lock abbandonato -------------------------------------
mkdir -p "$MUTEX_DIR"
printf 'holder x y z\ngarbage\n' >"$MUTEX_DIR/$IDP"
run git shared lock p.h
expect_rc "verita' che non vale: come libero, codice 0" 0
expect_eq "verita' che non vale: riscritta" "$(holder "$IDP")" "$TOP_A"
: >"$MUTEX_DIR/$IDP.lock"
touch -t 202001010000 "$MUTEX_DIR/$IDP.lock"
run git shared unlock p.h
expect_rc ".lock abbandonato: tolto, codice 0" 0
expect_fail ".lock abbandonato: non c'e' piu'" test -e "$MUTEX_DIR/$IDP.lock"

# --- cartelle diverse --------------------------------------------------------
git shared lock p.h >/dev/null
cd "$TRASH/B" || exit 1
run git -c shared.mutexDir="$TRASH/.other" shared lock p.h
expect_rc "cartelle diverse: codice 1" 1
expect_err "cartelle diverse: chi lo tiene" "'p.h': $TOP_A holds the mutex until "
expect_err "cartelle diverse: il rimedio" "set the same shared.mutexDir in both"
expect_fail "cartelle diverse: niente nell'altra cartella" test -e "$TRASH/.other/$IDP"
run git -c shared.mutexDir="$TRASH/.other" shared status
expect_out "cartelle diverse: status mostra la vista" "    mutex  held by $TOP_A until "
run git -c shared.mutexDir=rel/dir shared lock p.h
expect_rc "shared.mutexDir relativo: codice 1" 1
expect_err "shared.mutexDir relativo: errore" "shared.mutexDir must be an absolute path"
(cd "$TRASH/A" && git shared unlock p.h >/dev/null)

# --- worktree secondario ------------------------------------------------------
git worktree add -q "$TRASH/W" -b side 2>/dev/null
cd "$TRASH/W" || exit 1
run git shared lock p.h
expect_rc "worktree secondario, lock: codice 1" 1
expect_err "worktree secondario, lock: lo dice" "the mutex cannot be used here"
run git shared unlock p.h
expect_rc "worktree secondario, unlock: codice 1" 1

# --- unlink: chi smette di condividere il file lascia il mutex --------------
cd "$TRASH/C" || exit 1
run git shared unlink -c sub/q.h
expect_rc "unlink senza mutex: codice 0" 0
expect_no_out "unlink senza mutex: non ne parla" "mutex"
expect_fail "unlink senza mutex: nessuna cartella creata" test -e "$MUTEX_DIR"
(cd "$TRASH/A" && git shared lock p.h >/dev/null)
git shared lock p.h >/dev/null
(cd "$TRASH/B" && git shared lock p.h >/dev/null)
expect_eq "prima di unlink: coda C, B" "$(queue "$IDP")" "$TOP_C $TOP_B "
run git shared unlink p.h
expect_rc "unlink di chi e' in coda: codice 0" 0
expect_out "unlink di chi e' in coda: richiesta ritirata" "p.h: request withdrawn from the queue"
expect_eq "unlink di chi e' in coda: resta B" "$(queue "$IDP")" "$TOP_B "
git commit -q -m "C non condivide piu' p.h"
git shared status >/dev/null 2>&1
expect_fail "unlink completato: nessuna vista in C" test -e ".git/shared/mutex/$IDP"
cd "$TRASH/A" || exit 1
run git shared unlink p.h
expect_rc "unlink di chi tiene il mutex: codice 0" 0
expect_out "unlink di chi tiene il mutex: passato a B" "p.h: mutex passed to $TOP_B"
expect_eq "unlink di chi tiene il mutex: lo tiene B" "$(holder "$IDP")" "$TOP_B"
git commit -q -m "A non condivide piu' p.h"
git shared status >/dev/null 2>&1
expect_fail "unlink completato: nessuna vista in A" test -e ".git/shared/mutex/$IDP"
expect_fail "unlink completato: nessun segno in A" test -e ".git/shared/mutex/$IDP.held"
cd "$TRASH/B" || exit 1
git shared lock p.h >/dev/null
run git shared unlink -c p.h
expect_rc "unlink dell'ultima repo, che tiene il mutex: codice 0" 0
expect_out "unlink dell'ultima repo: rilasciato" "p.h: mutex released"
expect_fail "unlink dell'ultima repo: nessuna verita' rimasta" test -e "$MUTEX_DIR"
expect_fail "unlink dell'ultima repo: nessuna vista" test -e ".git/shared/mutex/$IDP"

done_testing
