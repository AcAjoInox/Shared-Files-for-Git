#!/bin/sh
# t0056-wait.sh - git shared wait (REQ-F-041, D-146).
#
# wait resta fermo finche' un peer annuncia una versione di un file shared
# (un avviso in .git/shared/inbox/<id>, D-099), poi lo dice ed esce. Non
# riceve e non scrive: il passo dopo e' update.

. "$(dirname "$0")/lib.sh"

top() {
	git -C "$TRASH/$1" rev-parse --show-toplevel
}

# tip <repo> <id>: refs/shared/<id> della repo
tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$2"
}

# notices <repo> <id>: quanti avvisi ci sono
notices() {
	ls "$TRASH/$1/.git/shared/inbox/$2" 2>/dev/null | wc -l | tr -d ' '
}

# change <file> <testo>: riga nuova in fondo, committata
change() {
	printf '%s\n' "$2" >>"$1"
	git commit -q -a -m "$1: $2"
}

# --- fuori da una repo, uso ------------------------------------------------
cd "$TRASH" || exit 1
run git shared wait --timeout 0
expect_rc "fuori da una repo: codice 128" 128
expect_err "fuori da una repo: errore" "fatal: not a git repository"

run git shared wait -h
expect_rc "-h: codice 129" 129
expect_out "-h: uso" "usage: git shared wait [--timeout <seconds>] [--] [<path>...]"
run git shared wait --nope
expect_rc "opzione sconosciuta: codice 129" 129
expect_err "opzione sconosciuta: errore" "unknown option: '--nope'"
run git shared wait --timeout
expect_rc "--timeout senza valore: codice 129" 129
expect_err "--timeout senza valore: errore" "option '--timeout' requires a value"
for v in abc -1 1.5 5s "" 99999999999999999999999; do
	run git shared wait --timeout "$v"
	expect_rc "--timeout '$v': codice 129" 129
	expect_err "--timeout '$v': errore" "'$v' is not a number of seconds"
done

# --- tre repo, due file ----------------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
put p.h p0
mkdir sub
put sub/q.h q0
run git shared wait --timeout 0
expect_rc "repo senza file shared: codice 1" 1
expect_err "repo senza file shared: errore" "no shared file linked here: nothing to wait for"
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
TOP_A=$(top A)
TOP_C=$(top C)

# --- niente di nuovo --------------------------------------------------------
cd "$TRASH/B" || exit 1
run git shared wait --timeout 0
expect_rc "niente di nuovo, --timeout 0: codice 2" 2
expect_eq "niente di nuovo: lo dice" "$OUT" "no new version announced"
expect_eq "niente di nuovo: nessun errore" "$ERR" ""
run git shared wait --timeout 1
expect_rc "niente di nuovo, --timeout 1: codice 2" 2
run git shared wait --timeout 0 o.txt
expect_rc "file non shared: codice 1" 1
expect_err "file non shared: errore" "'o.txt' is not a shared file"
run git shared wait --timeout 0 p.h nope.h
expect_rc "un path buono e uno no: codice 1" 1
expect_err "un path buono e uno no: errore" "'nope.h' is not a shared file"

# --- un avviso gia' presente: esce subito, non riceve ---------------------
cd "$TRASH/A" || exit 1
change p.h a1
git shared publish >/dev/null
T1=$(tip A "$IDP")
cd "$TRASH/B" || exit 1
OLD=$(tip B "$IDP")
run git shared wait --timeout 0
expect_rc "avviso presente: codice 0" 0
expect_eq "avviso presente: file e repo che annuncia" "$OUT" "p.h: new version announced by $TOP_A"
expect_eq "avviso presente: nessun errore" "$ERR" ""
expect_eq "wait non riceve: T non cambia" "$(tip B "$IDP")" "$OLD"
expect_eq "wait non riceve: l'avviso resta" "$(notices B "$IDP")" 1
expect_eq "wait non scrive: working tree pulito" "$(git status --porcelain)" ""
run git shared wait
expect_rc "avviso presente, senza timeout: esce subito con 0" 0

# --- scelta dei file --------------------------------------------------------
run git shared wait --timeout 0 p.h
expect_rc "path con l'avviso: codice 0" 0
run git shared wait --timeout 0 sub/q.h
expect_rc "path senza avviso: codice 2" 2
run git shared wait --timeout 0 sub/q.h p.h
expect_rc "due path, uno con l'avviso: codice 0" 0
expect_eq "due path: solo il file con l'avviso" "$OUT" "p.h: new version announced by $TOP_A"
run git shared wait --timeout 0 "$IDP"
expect_rc "l'ID al posto del path: codice 0" 0
run git shared wait --timeout 0 -- p.h
expect_rc "path dopo --: codice 0" 0
cd sub || exit 1
run git shared wait --timeout 0 q.h
expect_rc "da una sottocartella, path relativo: codice 2" 2
run git shared wait --timeout 0 ../p.h
expect_rc "da una sottocartella, ../p.h: codice 0" 0
cd "$TRASH/B" || exit 1

# --- dopo update l'avviso non c'e' piu' ------------------------------------
git shared update -c >/dev/null
expect_eq "update: T avanzata" "$(tip B "$IDP")" "$T1"
run git shared wait --timeout 0
expect_rc "dopo update: codice 2" 2

# --- le proprie versioni non svegliano -------------------------------------
change p.h b1
git shared publish >/dev/null
run git shared wait --timeout 0
expect_rc "la propria versione: codice 2" 2

# --- piu' avvisi: una riga per file e per repo -----------------------------
cd "$TRASH/C" || exit 1
git shared update -c >/dev/null
change sub/q.h c1
git shared publish >/dev/null
change sub/q.h c2
git shared publish >/dev/null
cd "$TRASH/A" || exit 1
run git shared wait --timeout 0
expect_rc "due file annunciati: codice 0" 0
expect_out "due file annunciati: p.h" "p.h: new version announced by $(top B)"
expect_out "due file annunciati: q.h" "sub/q.h: new version announced by $TOP_C"
expect_eq "due versioni della stessa repo: una riga per file" "$(printf '%s\n' "$OUT" | wc -l | tr -d ' ')" 2
expect_eq "due versioni della stessa repo: due avvisi" "$(notices A "$IDQ")" 2
git shared update -c >/dev/null
run git shared wait --timeout 0
expect_rc "dopo update in A: codice 2" 2

# --- wait in attesa: lo sveglia il publish di un peer -----------------------
cd "$TRASH/B" || exit 1
git shared update -c >/dev/null
git shared wait --timeout 60 >"$TRASH/.wout" 2>"$TRASH/.werr" &
WPID=$!
sleep 1
expect_ok "in attesa: il processo e' vivo" kill -0 "$WPID"
expect_eq "in attesa: ancora nessuna riga" "$(cat "$TRASH/.wout")" ""
cd "$TRASH/A" || exit 1
change p.h a2
git shared publish >/dev/null
wait "$WPID"
RC=$?
expect_rc "svegliato dal publish: codice 0" 0
expect_eq "svegliato dal publish: file e repo" "$(cat "$TRASH/.wout")" "p.h: new version announced by $TOP_A"
expect_eq "svegliato dal publish: nessun errore" "$(cat "$TRASH/.werr")" ""

# --- un avviso senza la repo che annuncia ----------------------------------
cd "$TRASH/C" || exit 1
git shared update -c >/dev/null 2>&1
mkdir -p ".git/shared/inbox/$IDP"
: >".git/shared/inbox/$IDP/$(git rev-parse HEAD)"
run git shared wait --timeout 0 p.h
expect_rc "avviso senza mittente: codice 0" 0
expect_eq "avviso senza mittente: solo il file" "$OUT" "p.h: new version announced"
# un nome che non e' un oid non e' un avviso (REQ-NF-009)
rm ".git/shared/inbox/$IDP/"*
: >".git/shared/inbox/$IDP/tmp-123"
run git shared wait --timeout 0 p.h
expect_rc "file che non e' un avviso: codice 2" 2
rm ".git/shared/inbox/$IDP/tmp-123"

# --- file dichiarato ma non collegato --------------------------------------
git clone -q "$TRASH/A" "$TRASH/D"
cd "$TRASH/D" || exit 1
run git shared wait --timeout 0
expect_rc "clone senza link: codice 1" 1
expect_err "clone senza link: nessun file collegato" "no shared file linked here: nothing to wait for"
run git shared wait --timeout 0 p.h
expect_rc "clone senza link, path: codice 1" 1
expect_err "clone senza link, path: non collegato" "'p.h' is not linked here"

# --- worktree secondario: .git e' un file, nessun avviso (B-50) -----------
cd "$TRASH/B" || exit 1
git worktree add -q "$TRASH/W" -b side 2>/dev/null
cd "$TRASH/W" || exit 1
run git shared wait --timeout 0
expect_rc "worktree secondario: codice 1" 1
expect_err "worktree secondario: lo dice" "the .git of this repository is a file"

done_testing
