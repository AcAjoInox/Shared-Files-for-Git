#!/bin/sh
# t0040-nascita.sh - la nascita, fase 1 di D-130: il campo birth di
# .gitshared (zero al set, validato), la nascita ricavata dalla catena (la
# versione d'ingresso del creatore), l'ID firmato <uuid><nascita> in
# status e la riga birth di --porcelain, anche con SHA-256.

. "$(dirname "$0")/lib.sh"

ZERO40=0000000000000000000000000000000000000000
ZERO64=$ZERO40$(printf '%024d' 0)

# id_line: la riga id dell'ultimo status
id_line() {
	printf '%s\n' "$OUT" | grep '^    id '
}

git init -q --bare -b main "$TRASH/srv.git"
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/srv.git"
put p.h l1
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)

# --- set: nascita zero ---------------------------------------------------------------
expect_eq "set: birth a zero in .gitshared" "$(git config -f .gitshared shared.p.h.birth)" "$ZERO40"
run git shared status
expect_out "solo locale: l'ID senza nascita" "    id     $ID"
expect_eq "solo locale: solo l'UUID" "$(id_line)" "    id     $ID"
run git shared status --porcelain
expect_no_out "solo locale, porcelain: nessuna riga birth" "birth $ID"

# --- primo push: la nascita e' la versione con il creatore ---------------------------
git shared push origin p.h >/dev/null 2>&1
B=$(git rev-parse "refs/shared/$ID")
expect_ok "la nascita ha creator" git cat-file -e "$B:creator"
expect_fail "il genitore no" git cat-file -e "$B^:creator"
expect_eq "il push ricorda la nascita in .git/config" "$(git config "shared.$ID.birth")" "$B"
git config --unset "shared.$ID.birth"
run git shared status
expect_out "dopo il push: l'ID firmato" "    id     $ID$B"
expect_eq "dopo il push: 72 cifre, senza separatore" "$(id_line | awk '{ print length($2) }')" 72
expect_eq "status: la nascita, calcolata, si ricorda" "$(git config "shared.$ID.birth")" "$B"
run git shared status --porcelain
expect_out "dopo il push, porcelain: birth" "birth $ID $B"

# Versioni dopo la nascita: la nascita non cambia.
put p.h l2
git shared publish >/dev/null 2>&1
git shared push >/dev/null 2>&1
expect_ok "una versione dopo" test "$(git rev-parse "refs/shared/$ID")" != "$B"
run git shared status
expect_out "versione dopo: stessa nascita" "    id     $ID$B"

# --- .gitshared con la nascita scritta ------------------------------------------------
git config -f .gitshared shared.p.h.birth "$B"
run git shared status
expect_out "nascita in .gitshared, uguale: l'ID firmato" "    id     $ID$B"

# Non valida: la voce non vale (come un id non valido).
git config -f .gitshared shared.p.h.birth "XYZ"
run git shared status
expect_no_out "nascita non valida: nessun ID firmato" "$ID$B"
git config -f .gitshared shared.p.h.birth "$ZERO64"
run git shared status
expect_no_out "nascita SHA-256 in una repo SHA-1: non vale" "$ID$B"
git config -f .gitshared shared.p.h.birth "$ZERO40"

# --- la nascita ricordata si usa senza ricalcolarla -----------------------------------
git config "shared.$ID.birth" "$(git rev-parse HEAD)"
run git shared status
expect_out "nascita ricordata: si usa quella" "    id     $ID$(git rev-parse HEAD)"
git config "shared.$ID.birth" "$B"

# --- due nascite nella catena: nessun ID firmato -------------------------------------
# (con la chiave tolta: la catena locale si fida di se stessa, il controllo
# di famiglia e' all'arrivo, fase 3)
T=$(git rev-parse "refs/shared/$ID")
EVIL=$(printf 'https://evil.invalid/x\n' | git hash-object -w --stdin)
NOC=$(printf '100644 blob %s\tcontent\n' "$(git rev-parse "$T:content")" | git mktree)
V1=$(git commit-tree "$NOC" -p "$T" -m 'shared: p.h')
WITH=$(printf '100644 blob %s\tcontent\n100644 blob %s\tcreator\n' \
	"$(git rev-parse "$T:content")" "$EVIL" | git mktree)
V2=$(git commit-tree "$WITH" -p "$V1" -m 'shared: p.h')
git update-ref "refs/shared/$ID" "$V2"
git config --unset "shared.$ID.birth"
run git shared status --porcelain
expect_no_out "due nascite: nessuna riga birth" "birth $ID"
expect_eq "due nascite: niente da ricordare" "$(git config "shared.$ID.birth")" ""
git update-ref "refs/shared/$ID" "$T"

# --- SHA-256 -------------------------------------------------------------------------
git init -q --bare -b main --object-format=sha256 "$TRASH/srv256.git"
git init -q -b main --object-format=sha256 "$TRASH/S"
cd "$TRASH/S" || exit 1
git remote add origin "$TRASH/srv256.git"
put q.h q1
git shared set -c q.h >/dev/null
IDS=$(shared_id q.h)
expect_eq "SHA-256: birth a 64 zeri" "$(git config -f .gitshared shared.q.h.birth)" "$ZERO64"
git shared push origin q.h >/dev/null 2>&1
BS=$(git rev-parse "refs/shared/$IDS")
expect_eq "SHA-256: nascita di 64 cifre" "${#BS}" 64
run git shared status
expect_out "SHA-256: l'ID firmato" "    id     $IDS$BS"
expect_eq "SHA-256: 96 cifre, senza separatore" "$(id_line | awk '{ print length($2) }')" 96

done_testing
