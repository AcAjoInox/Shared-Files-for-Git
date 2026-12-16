#!/bin/sh
# t0014-avvisi.sh - nessun silenzio: file sospeso su tutti i branch
# (reportIdea B-21) e publish/update su un file non utilizzabile (B-37).
# D-085.

. "$(dirname "$0")/lib.sh"

# --- B-21: branch rinominato ---------------------------------------------------------
make_repo r
cd "$TRASH/r" || exit 1
put o.txt o
put c.h v1
git shared set -c c.h >/dev/null
git branch dev

run git shared status
expect_no_out "al suo posto: nessuna nota" "note"

git switch -q dev
run git shared status
expect_out "altro branch esistente: sospeso" "suspended on this branch"
expect_no_out "altro branch esistente: nessuna nota (main esiste)" "note"
git switch -q main

git branch -m main master
run git shared status
expect_out "rinomina: sospeso" "suspended on this branch (aligned)"
expect_out "rinomina: nota con il rimedio" \
	"note   none of its active branches exists (main): git shared branch c.h -a <branch>"
run git shared status --porcelain
expect_out "rinomina, porcelain: sospeso" " aligned suspended c.h"
expect_out "rinomina, porcelain: branches-gone" "branches-gone "
expect_out "rinomina, porcelain: il branch che manca" " main"
run git shared branch c.h
expect_out "rinomina: branch segna il vecchio nome" "main (no such branch)"

# Gli hook avvisano (prima i file sospesi non avevano nessun avviso).
git switch -q dev 2>"$TRASH/hook.err"
expect_ok "rinomina: avviso dell'hook dopo il checkout" \
	grep -q "c.h: none of its active branches exists (main): run 'git shared branch c.h -a <branch>'" "$TRASH/hook.err"
git switch -q master 2>/dev/null

run git shared update
expect_err "rinomina: update avvisa" "c.h: suspended on this branch"
expect_err "rinomina: update dice il rimedio" "none of its active branches exists (main)"
run git shared publish
expect_err "rinomina: publish dice il rimedio" "none of its active branches exists (main)"

# Rimedio: niente piu' note ne' avvisi.
git shared branch c.h -a master -rm main >/dev/null
run git shared status
expect_no_out "corretto: nessuna nota" "note"
expect_out "corretto: allineato" "aligned"
git switch -q dev 2>"$TRASH/hook.err"
expect_eq "corretto: nessun avviso dell'hook" "$(cat "$TRASH/hook.err")" ""
git switch -q master

# Un branch futuro accanto a uno esistente non e' un problema.
git shared branch c.h -a release >/dev/null 2>&1
git switch -q dev
run git shared status
expect_no_out "branch futuro: nessuna nota" "note"
git switch -q master

# --- B-37: publish/update su un file in attesa o scollegato -------------------------------
make_repo p
cd "$TRASH/p" || exit 1
put o.txt o
put a.h a
git shared set -c a.h >/dev/null
put n.h n
git shared set n.h >/dev/null

run git shared publish n.h
expect_rc "in attesa, publish <file>: codice 1" 1
expect_err "in attesa, publish <file>: perche'" "'n.h' has a pending operation"
run git shared update n.h
expect_rc "in attesa, update <file>: codice 1" 1
expect_err "in attesa, update <file>: perche'" "'n.h' has a pending operation"
run git shared publish
expect_rc "in attesa, publish: codice 0" 0
expect_out "in attesa, publish: riga per il file saltato" "n.h: pending commit, nothing to do"
expect_out "in attesa, publish: l'altro file si pubblica" "a.h: no peers to send it to"
run git shared update
expect_out "in attesa, update: riga per il file saltato" "n.h: pending commit, nothing to do"

git clone -q "$TRASH/p" "$TRASH/c"
cd "$TRASH/c" || exit 1
run git shared update a.h
expect_rc "scollegato, update <file>: codice 1" 1
expect_err "scollegato, update <file>: come uscirne" \
	"'a.h' is not linked here: run 'git shared link' first"
run git shared publish a.h
expect_rc "scollegato, publish <file>: codice 1" 1
run git shared update
expect_rc "scollegato, update: codice 0" 0
expect_out "scollegato, update: riga per il file saltato" "a.h: unlinked, skipped: run 'git shared link' first"
# U-11: 'link <file>' del clone dice che serve il file di un'altra repo, e la
# nota di status da' un comando che funziona cosi' com'e', spazi compresi
run git shared link a.h
expect_rc "scollegato, link <file>: codice 1" 1
expect_err "scollegato, link <file>: che cosa serve" "'a.h' is the file of this repository"
git clone -q "$TRASH/p" "$TRASH/con spazi"
git clone -q "$TRASH/con spazi" "$TRASH/c2"
cd "$TRASH/con spazi" || exit 1
for d in "con spazi" c2; do
	cd "$TRASH/$d" || exit 1
	run git shared status
	expect_out "scollegato, $d: nota" "note   declared but not linked in this repository: run 'git shared link "
	CMD=$(printf '%s\n' "$OUT" | sed -n "/^ *path *a.h/,/^$/s/.*run '\(git shared link .*\)'$/\1/p")
	run eval "$CMD"
	expect_rc "scollegato, $d: il comando della nota riesce" 0
	run git shared status --porcelain
	expect_out "scollegato, $d: ora allineato" "aligned active a.h"
done
# la repo clonata non ha il file collegato: resta da indicare un peer
git clone -q "$TRASH/c" "$TRASH/c3"
cd "$TRASH/c3" || exit 1
run git shared status
expect_out "scollegato, origine scollegata: nota senza path" \
	"run 'git shared link <file>' with the file in a repository that shares it"

# --- B-16: branch nato prima del set -------------------------------------------
# Sezione locale c'e', .gitshared del branch non dichiara il file: qui non e'
# shared. Sospeso, con il branch su cui lo e', non incoerente con un unlink
# suggerito.
make_repo b16
cd "$TRASH/b16" || exit 1
put o.txt o
git branch old
put c.h v1
git shared set -c c.h >/dev/null
git switch -q old 2>"$TRASH/hook.err"
expect_eq "B-16: nessun avviso dell'hook al checkout" "$(cat "$TRASH/hook.err")" ""
run git shared status
expect_out "B-16: sospeso" "suspended on this branch (not declared here)"
expect_no_out "B-16: non incoerente" "inconsistent"
expect_out "B-16: path dal branch che lo dichiara" "    path   c.h"
expect_out "B-16: nota con il branch" \
	"note   shared on branch 'main', not on this one: nothing to do here"
ID16=$(git config --blob main:.gitshared shared.c.h.id)
run git shared status --porcelain
expect_out "B-16, porcelain: absent, path dal branch che lo dichiara" "file $ID16 absent suspended c.h"
expect_out "B-16, porcelain: elsewhere" "elsewhere $ID16 main"
run git shared update
expect_rc "B-16: update codice 0" 0
expect_eq "B-16: update non scrive nulla" "$ERR" ""
run git shared publish
expect_rc "B-16: publish codice 0" 0
expect_fail "B-16: nessun file creato" test -e c.h
git switch -q main 2>/dev/null
run git shared status
expect_out "B-16: su main allineato" "state  aligned"

# .gitshared toccato a mano sul branch che dichiara il file: incoerente.
git config -f .gitshared --remove-section shared.c.h
run git shared status
expect_out "B-16: sezione tolta a mano: incoerente" "inconsistent"
expect_out "U-06: sezione tolta a mano, nota con il rimedio" \
	"note   its entry is in the last commit but not in .gitshared: 'git checkout HEAD -- .gitshared' brings it back"
run git shared status --porcelain
expect_out "U-06: sezione tolta a mano, porcelain" "undeclared $ID16 head"
git checkout -- .gitshared
run git shared status
expect_out "B-16: ripristinata: allineato" "state  aligned"

done_testing
