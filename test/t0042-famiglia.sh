#!/bin/sh
# t0042-famiglia.sh - il controllo di famiglia, fase 3 di D-130: link vuole
# l'ID firmato <uuid><nascita> e rifiuta una catena di un'altra nascita;
# il ri-aggancio dopo un clone prende la nascita da .gitshared; la
# ricezione scarta le versioni di un'altra famiglia (una catena rifatta da
# zero con lo stesso creatore scritto, o una seconda nascita sopra T);
# crown e verify rifiutano un'altra famiglia; .gitshared con un'altra
# nascita rende il file incoerente.

. "$(dirname "$0")/lib.sh"

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}
# gd: git nella repo $GD, per vtree
gd() {
	git -C "$GD" "$@"
}
# forged <dir repo> <genitore|-> <contenuto>: una versione con creator = $A
forged() {
	GD=$1
	_c=$(printf '%s\n' "$3" | git -C "$1" hash-object -w --stdin)
	_cr=$(printf '%s\n' "$A" | git -C "$1" hash-object -w --stdin)
	if [ "$2" = - ]; then
		_t=$(printf '100644 blob %s\tcontent\n100644 blob %s\tcreator\n' "$_c" "$_cr" |
			vtree -g gd)
	else
		_t=$(printf '100644 blob %s\tcontent\n100644 blob %s\tcreator\n' "$_c" "$_cr" |
			vtree -g gd "$2")
	fi
	if [ "$2" = - ]; then
		git -C "$1" commit-tree "$_t" -m 'shared: p.h'
	else
		git -C "$1" commit-tree "$_t" -p "$2" -m 'shared: p.h'
	fi
}

git init -q --bare -b main "$TRASH/A.git"
git init -q --bare -b main "$TRASH/E.git"
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/A.git"
put p.h l1
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
git shared push origin p.h >/dev/null 2>&1
A=$(git remote get-url origin)
N=$(git rev-parse "refs/shared/$ID")

# --- link: l'ID firmato --------------------------------------------------------------
make_repo R
cd "$TRASH/R" || exit 1
put o.txt o
run git shared link "$A" "$ID$FAKE_BIRTH"
expect_rc "link con un'altra nascita: codice 1" 1
expect_err "link con un'altra nascita: lo dice" "has a different file with the ID $ID (another birth)"
expect_fail "link con un'altra nascita: niente .gitshared" test -f .gitshared
expect_fail "link con un'altra nascita: nessuna ref temporanea" \
	git rev-parse -q --verify "refs/shared-incoming/$ID/0"
run git shared link -c "$A" "$ID$N"
expect_rc "link con l'ID firmato: codice 0" 0
expect_eq "link: la nascita in .gitshared" "$(git config -f .gitshared shared.p.h.birth)" "$N"
run git shared status
expect_out "link: l'ID firmato in status" "    id     $ID$N"

# --- ri-aggancio dopo un clone: sempre l'ID firmato ----------------------------------
git clone -q "$TRASH/R" "$TRASH/K"
cd "$TRASH/K" || exit 1
run git shared link "$A" "$ID$FAKE_BIRTH"
expect_rc "clone, nascita diversa da .gitshared: codice 1" 1
expect_err "clone, nascita diversa: lo dice" ".gitshared says the birth is $N"
run git shared link "$A" "$ID"
expect_rc "clone, solo l'UUID: uso (serve l'ID firmato)" 129
expect_err "clone, solo l'UUID: lo dice" "give the signed ID <uuid><birth>"
run git shared link "$A" "$ID$N"
expect_rc "clone, l'ID firmato: codice 0" 0
run git shared status
expect_out "clone: allineato" "aligned"
expect_out "clone: l'ID firmato" "    id     $ID$N"

# --- ricezione: una catena rifatta da zero, stesso creatore scritto ------------------
git init -q -b main "$TRASH/X"
V0=$(forged "$TRASH/X" - "evil")
git -C "$TRASH/X" push -q -f "$A" "$V0:refs/shared/$ID" 2>/dev/null
cd "$TRASH/R" || exit 1
TR=$(tip R)
run git shared pull
expect_eq "catena rifatta: T non cambia" "$(tip R)" "$TR"
expect_fail "catena rifatta: il contenuto non entra" grep -q evil p.h
run git shared status
expect_out "catena rifatta: status lo dice" "is not the same file (another birth): not taken"
run git shared status --porcelain
expect_out "catena rifatta, porcelain: alien" "alien $ID $V0"

# --- ricezione: una seconda nascita sopra T ------------------------------------------
git -C "$TRASH/X" fetch -q "$TRASH/R" "refs/shared/$ID:refs/r"
GD="$TRASH/X"
NOC=$(printf '100644 blob %s\tcontent\n' "$(git -C "$TRASH/X" rev-parse "refs/r:content")" |
	vtree -g gd "$TR")
V1=$(git -C "$TRASH/X" commit-tree "$NOC" -p "$TR" -m 'shared: p.h')
V2=$(forged "$TRASH/X" "$V1" "evil2")
git -C "$TRASH/X" push -q -f "$A" "$V2:refs/shared/$ID" 2>/dev/null
cd "$TRASH/R" || exit 1
run git shared pull
expect_eq "seconda nascita sopra T: T non cambia" "$(tip R)" "$TR"
expect_fail "seconda nascita sopra T: il contenuto non entra" grep -q evil2 p.h
run git shared status
expect_out "seconda nascita sopra T: status lo dice" "is not the same file (another birth)"
# il creatore torna com'era
git -C "$TRASH/A" push -q -f origin "$N:refs/shared/$ID" 2>/dev/null

# --- crown e verify: un'altra famiglia allo stesso indirizzo -------------------------
git -C "$TRASH/X" push -q -f "$TRASH/E.git" "$V0:refs/shared/$ID" 2>/dev/null
cd "$TRASH/R" || exit 1
run git shared crown --yes "$TRASH/E.git" p.h
expect_rc "crown verso un'altra famiglia: codice 1" 1
expect_err "crown verso un'altra famiglia: lo dice" "has a different file with the ID $ID"
expect_eq "crown verso un'altra famiglia: T non cambia" "$(tip R)" "$TR"
run git shared verify --creator "$TRASH/E.git"
expect_rc "verify con un'altra famiglia: codice 1" 1
expect_err "verify con un'altra famiglia: lo dice" "is a different file with the same ID"

# --- .gitshared con un'altra nascita: incoerente -------------------------------------
git config -f .gitshared shared.p.h.birth "$FAKE_BIRTH"
run git shared status
expect_out ".gitshared alterato: incoerente" "inconsistent"
expect_out ".gitshared alterato: lo dice" "birth changed in .gitshared: the chain here says $N"
run git shared status --porcelain
expect_out ".gitshared alterato, porcelain" "birth-mismatch $ID $FAKE_BIRTH $N"
git checkout -q -- .gitshared
run git shared status
expect_no_out ".gitshared ripristinato: coerente" "inconsistent"

done_testing
