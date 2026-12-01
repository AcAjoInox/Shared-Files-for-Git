#!/bin/sh
# t0043-copia-e-difese.sh - fase 4 di D-130: una copia della stessa
# famiglia serve solo da indirizzo (S-04, punti 2 e 3): il contenuto viene
# dall'autorita', le versioni della copia che l'autorita' non ha restano
# fuori, con l'autorita' muta link si ferma salvo --from-copy; verify
# --base rifiuta id e nascita cambiati in .gitshared e segnala le modifiche
# al file shared; gli hook avvisano quando un merge cambia la nascita.

. "$(dirname "$0")/lib.sh"

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}

git init -q --bare -b main "$TRASH/A.git"
git init -q --bare -b main "$TRASH/M.git"
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/A.git"
put p.h l1
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
git shared push origin p.h >/dev/null 2>&1
git push -q origin main 2>/dev/null
A=$(git remote get-url origin)
N=$(git rev-parse "refs/shared/$ID")
SIG="$ID:$N"

# Il mirror M: una copia della catena con una versione in piu' (la proposta
# di un lettore, o un contenuto malevolo), sopra quella vera.
make_repo M
cd "$TRASH/M" || exit 1
git remote add origin "$TRASH/M.git"
put o.txt o
git shared link -c "$A" "$SIG" >/dev/null 2>&1
printf 'evil\n' >>p.h
git add p.h
git commit -q -m evil 2>/dev/null
git shared publish >/dev/null 2>&1
git push -q -f origin "refs/shared/$ID:refs/shared/$ID" 2>/dev/null
expect_ok "il mirror ha una versione che A non ha" test "$(tip M)" != "$N"

# --- S-04: dalla copia si prende l'autorita' -----------------------------------------
make_repo R
cd "$TRASH/R" || exit 1
put o.txt o
run git shared link -c "$TRASH/M.git" "$SIG"
expect_rc "link dalla copia: codice 0" 0
expect_out "link dalla copia: dice chi e' l'autorita'" "is a copy: the authority of the file is $A"
expect_err "link dalla copia: le versioni in piu' restano fuori" \
	"1 versions of $TRASH/M.git are not on the authority: not taken"
expect_eq "link dalla copia: T e' quella dell'autorita'" "$(tip R)" "$N"
expect_fail "link dalla copia: il contenuto in piu' non entra" grep -q evil p.h

# --- autorita' muta: errore, salvo --from-copy ---------------------------------------
mv "$TRASH/A.git" "$TRASH/A.off"
make_repo S
cd "$TRASH/S" || exit 1
put o.txt o
run git shared link -c "$TRASH/M.git" "$SIG"
expect_rc "autorita' muta: codice 1" 1
expect_err "autorita' muta: lo dice, con --from-copy" "take the copy as it is with --from-copy"
expect_fail "autorita' muta: niente .gitshared" test -f .gitshared
run git shared link -c --from-copy "$TRASH/M.git" "$SIG"
expect_rc "--from-copy: codice 0" 0
expect_ok "--from-copy: il contenuto della copia" grep -q evil p.h
mv "$TRASH/A.off" "$TRASH/A.git"

# --- verify --base: id e nascita in .gitshared -----------------------------------------
cd "$TRASH/R" || exit 1
git checkout -q -b pr
git config -f .gitshared shared.p.h.birth "$FAKE_BIRTH"
git commit -q -m "nascita alterata" -- .gitshared
run git shared verify --base main
expect_rc "verify --base, nascita cambiata: codice 1" 1
expect_err "verify --base, nascita cambiata: lo dice" \
	"p.h: the birth in .gitshared changed from $N to $FAKE_BIRTH"
git checkout -q main
git branch -q -D pr
git checkout -q -b pr2
git config -f .gitshared shared.p.h.id 0123456789abcdef0123456789abcdef
git commit -q -m "id alterato" -- .gitshared
run git shared verify --base main
expect_rc "verify --base, id cambiato: codice 1" 1
expect_err "verify --base, id cambiato: lo dice" "the ID in .gitshared changed from $ID"
git checkout -q main
git branch -q -D pr2
run git shared verify --base non-esiste
expect_rc "verify --base che non c'e': codice 1" 1
expect_err "verify --base che non c'e': lo dice" "non-esiste: not a commit of this repository"
run git shared verify --base main
expect_rc "verify --base, niente di cambiato: codice 0" 0

# --- verify: un commit che modifica il file shared -----------------------------------
cd "$TRASH/A" || exit 1
printf 'l2\n' >>p.h
git add p.h
git commit -q -m l2 2>/dev/null
run git shared verify
expect_rc "modifica nella repo dell'autorita': codice 0" 0
expect_err "modifica: avviso" "this change modifies the shared file: it will go to the authority"
run git shared verify --strict
expect_rc "modifica, --strict: codice 1" 1
git reset -q --hard HEAD~1

# --- hook: un merge che cambia la nascita --------------------------------------------
cd "$TRASH/R" || exit 1
git shared status >/dev/null 2>&1 # la nascita ricordata
git checkout -q -b altro
git config -f .gitshared shared.p.h.birth "$FAKE_BIRTH"
git commit -q -m "nascita alterata" -- .gitshared
git checkout -q main
run git merge -q --no-edit altro
expect_err "hook post-merge: avvisa del cambio di nascita" \
	"p.h: birth changed in .gitshared, from $N to $FAKE_BIRTH"

done_testing
