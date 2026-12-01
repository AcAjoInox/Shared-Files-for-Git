#!/bin/sh
# t0041-nascita-push.sh - la nascita al primo push, fase 2 di D-130: scritta
# in .gitshared con un commit dedicato del solo .gitshared (cio' che e' in
# staging non entra), oppure solo in staging se il commit non si puo' fare
# (HEAD staccata, .gitshared con modifiche), con il promemoria di status;
# gli altri branch restano a zero e valgono lo stesso; link locale la
# copia dalla catena della sorgente.

. "$(dirname "$0")/lib.sh"

zero=0000000000000000000000000000000000000000
birth_at() { # <rev>: la nascita di p.h nel .gitshared di quella revisione
	git config --blob "$1:.gitshared" shared.p.h.birth 2>/dev/null
}
# creator_repo <nome>: repo con p.h dichiarato (set -c) e un remote bare
creator_repo() {
	git init -q --bare -b main "$TRASH/$1.git"
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	git remote add origin "$TRASH/$1.git"
	put p.h l1
	put other.txt x
	git shared set -c p.h >/dev/null
	ID=$(shared_id p.h)
}

# --- il caso normale: commit dedicato ------------------------------------------------
creator_repo A
printf 'y\n' >>other.txt
git add other.txt
H0=$(git rev-parse HEAD)
run git shared push origin p.h
expect_rc "push creatore: codice 0" 0
expect_out "push creatore: la nascita nel commit" "p.h: birth written to .gitshared and committed"
B=$(git rev-parse "refs/shared/$ID")
expect_eq "un commit nuovo sopra HEAD" "$(git rev-parse HEAD^)" "$H0"
expect_eq "il commit dice la nascita" "$(git log -1 --format=%s)" "Birth of p.h"
expect_eq "solo .gitshared nel commit" "$(git show --format= --name-only HEAD)" ".gitshared"
expect_eq "la nascita nel .gitshared di HEAD" "$(birth_at HEAD)" "$B"
expect_eq "other.txt resta in staging" "$(git diff --cached --name-only)" "other.txt"
expect_eq "la nascita ricordata in .git/config" "$(git config "shared.$ID.birth")" "$B"
expect_eq "il branch non va sul remoto" "$(git --git-dir="$TRASH/A.git" rev-parse -q --verify refs/heads/main)" ""
run git shared status
expect_no_out "status: nessun promemoria" "not committed yet"
expect_out "status: l'ID firmato" "    id     $ID:$B"

# Un altro branch, fermo a prima della nascita: zero, vale la catena.
git stash -q
git checkout -q -b vecchio "$H0"
expect_eq "altro branch: nascita zero" "$(birth_at HEAD)" "$zero"
run git shared status
expect_out "altro branch: l'ID firmato dalla catena" "    id     $ID:$B"
expect_no_out "altro branch: nessun promemoria" "not committed yet"
git checkout -q main

# --- link locale: la nascita dalla catena della sorgente -----------------------------
make_repo L
cd "$TRASH/L" || exit 1
put o.txt o
run git shared link -c "$TRASH/A/p.h"
expect_rc "link locale: codice 0" 0
expect_eq "link locale: la nascita in .gitshared" \
	"$(git config -f .gitshared shared.p.h.birth)" "$B"

# --- HEAD staccata: solo staging, e il promemoria ------------------------------------
creator_repo D
git checkout -q --detach
run git shared push origin p.h
expect_rc "HEAD staccata: il push riesce" 0
expect_err "HEAD staccata: in staging, non committata" \
	"p.h: the birth of the file is in .gitshared, staged but not committed"
BD=$(git rev-parse "refs/shared/$ID")
expect_eq "HEAD staccata: nessun commit" "$(birth_at HEAD)" "$zero"
expect_eq "HEAD staccata: la nascita nell'index" \
	"$(git config --blob :.gitshared shared.p.h.birth)" "$BD"
run git shared status
expect_out "status: il promemoria" "the birth of the file is not committed yet"
run git shared status --porcelain
expect_out "status, porcelain: birth-uncommitted" "birth-uncommitted $ID"
git commit -q -m "nascita" -- .gitshared
run git shared status
expect_no_out "dopo il commit: nessun promemoria" "not committed yet"

# --- .gitshared con modifiche non committate: solo staging ---------------------------
creator_repo M
printf '# una nota\n' >>.gitshared
run git shared push origin p.h
expect_rc ".gitshared modificato: il push riesce" 0
expect_err ".gitshared modificato: in staging" "staged but not committed"
expect_eq ".gitshared modificato: nessun commit" "$(git log -1 --format=%s)" "Share p.h"
expect_ok ".gitshared modificato: la nota resta" grep -q "una nota" .gitshared

done_testing
