#!/bin/sh
# t0039-eredi-scorciatoie.sh - eredi senza scorciatoie (D-134, S-02):
# un erede nuovo si vede; una versione che toglie un erede non e'
# candidata, e l'unione non lo toglie; un'autorita' che risponde senza il
# file non fa partire la visita; un erede incoronato non si segue da solo.
#
# Repo "remote" bare in $TRASH/srv/<casata>/<nome>.git:
#   luca/A   il creatore      anna/B   erede 1      paolo/D  erede 2
# Repo locali: A (Luca), B (Anna), D (Paolo), X (chi ha rubato un token);
# R0, R, R2 lettori senza remote.

. "$(dirname "$0")/lib.sh"

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}
srv() { # <casata/nome>: URL della repo remota
	printf '%s' "$SRVROOT/$1.git"
}
srv_tip() {
	git --git-dir="$TRASH/srv/$1.git" rev-parse -q --verify "refs/shared/$ID"
}
heirs_of() { # <repo> <versione>: la voce heirs
	git -C "$TRASH/$1" cat-file blob "$2:heirs" 2>/dev/null
}
lock() {
	printf '#!/bin/sh\nexit 1\n' >"$TRASH/srv/$1.git/hooks/pre-receive"
	chmod +x "$TRASH/srv/$1.git/hooks/pre-receive"
}
unlock() {
	rm -f "$TRASH/srv/$1.git/hooks/pre-receive"
}
# reader <nome> [<casata/nome del suo origin>]: collegato al creatore
reader() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	put o.txt o
	git shared link -c "$A" "$(sid "$A" "$ID")" >/dev/null 2>&1
	if [ -n "$2" ]; then
		git remote add origin "$(srv "$2")"
	fi
}

for R in luca/A anna/B paolo/D; do
	mkdir -p "$TRASH/srv/${R%/*}"
	git init -q --bare -b main "$TRASH/srv/$R.git"
done

# --- Luca crea da A, R0 si collega subito -------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/srv/luca/A.git"
SRVROOT=$(dirname "$(dirname "$(git remote get-url origin)")")
printf 'l1\n' >p.h
git add p.h
git commit -q -m p.h
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
git shared push origin p.h >/dev/null 2>&1
A=$(srv luca/A)
B=$(srv anna/B)
D=$(srv paolo/D)
reader R0

# --- iscrizioni: B erede 1, D erede 2 -----------------------------------------------
reader B anna/B
git shared push >/dev/null 2>&1
reader D paolo/D
git shared push >/dev/null 2>&1
expect_eq "due eredi sul creatore" "$(heirs_of D "$(srv_tip luca/A)")" \
	"$(printf '%s\t%s\n%s\t%s' "$A" "$B" "$A" "$D")"

# Punto 4: chi riceve un erede nuovo lo vede.
cd "$TRASH/R0" || exit 1
run git shared pull
expect_rc "R0 pull: codice 0" 0
expect_err "R0 pull: l'erede nuovo si vede" "p.h: new heir in the chain: $B"
expect_eq "R0 pull: T come il creatore" "$(tip R0)" "$(srv_tip luca/A)"
run git shared pull
expect_no_err "R0 di nuovo: nessun erede nuovo, nessun avviso" "new heir"

reader R
reader R2
edit_r2() {
	printf 'r2\n' >>p.h
	git add p.h
	git commit -q -m r2 2>/dev/null
	git shared publish >/dev/null 2>&1
}
edit_r2
TR2=$(tip R2)

# --- Punto 3: un token rubato toglie l'erede B sul creatore -------------------------
make_repo X
cd "$TRASH/X" || exit 1
git fetch -q "$A" "refs/shared/$ID:refs/shared/$ID"
TIP=$(git rev-parse "refs/shared/$ID")
CB=$(git rev-parse "$TIP:creator")
HB=$(git cat-file blob "$TIP:heirs" | grep -v -F "$B" | git hash-object -w --stdin)
TREE=$(printf '100644 blob %s\tcontent\n100644 blob %s\tcreator\n100644 blob %s\theirs\n' \
	"$(git rev-parse "$TIP:content")" "$CB" "$HB" | vtree "$TIP")
V=$(git commit-tree "$TREE" -p "$TIP" -m 'shared: p.h')
git push -q "$A" "$V:refs/shared/$ID" 2>/dev/null
expect_eq "la versione che toglie B e' sul creatore" "$(srv_tip luca/A)" "$V"

cd "$TRASH/R" || exit 1
TR=$(tip R)
run git shared pull
expect_rc "R pull: codice 0" 0
expect_eq "R pull: T non avanza sulla versione che toglie un erede" "$(tip R)" "$TR"
expect_ok "R pull: B resta erede" sh -c "git cat-file blob '$TR:heirs' | grep -q -F '$B'"
run git shared status
VS=$(printf '%s' "$V" | cut -c1-10)
expect_out "R status: lo dice" "version $VS removes the heir $B: not taken"
run git shared status --porcelain
expect_out "R status, porcelain: heir-gone" "heir-gone $ID $V $B"

# L'unione non toglie: R2 ha una versione sua, quella del creatore diverge.
cd "$TRASH/R2" || exit 1
run git shared pull
expect_rc "R2 pull: codice 0" 0
expect_ok "R2 pull: la versione unita ha due genitori" git rev-parse -q --verify "$(tip R2)^2"
expect_ok "R2 pull: B resta tra gli eredi dell'unione" \
	sh -c "git cat-file blob '$(tip R2):heirs' | grep -q -F '$B'"
expect_ok "R2 pull: anche D" sh -c "git cat-file blob '$(tip R2):heirs' | grep -q -F '$D'"
expect_ok "R2 pull: la modifica di R2 resta" grep -q r2 p.h

# --- Punto 2: D si incorona senza dirlo al creatore, poi la catena sparisce ---------
# Il creatore torna alla versione con i due eredi (riparazione del furto).
git --git-dir="$TRASH/srv/luca/A.git" update-ref "refs/shared/$ID" "$TR"
cd "$TRASH/D" || exit 1
lock luca/A
run git shared crown --yes p.h
expect_rc "D si incorona: codice 0" 0
expect_err "D si incorona: i lettori di A non lo sapranno" "readers of $A will not be told"
unlock luca/A
git --git-dir="$TRASH/srv/luca/A.git" update-ref -d "refs/shared/$ID"

cd "$TRASH/R" || exit 1
run git shared pull
expect_rc "creatore senza il file: codice 1" 1
expect_err "creatore senza il file: lo dice" "answers but no longer has the file"
expect_no_err "creatore senza il file: nessuna visita degli eredi" "says it is now"
expect_eq "creatore senza il file: T non cambia" "$(tip R)" "$TR"
run git shared status --remote
expect_out "status --remote: risponde senza il file" "answers but no longer has the file"
expect_no_out "status --remote: nessuna visita" "says the authority is now"
run git shared status --remote --porcelain
expect_no_out "status --remote, porcelain: nessuna riga succession" "succession "

# --- Punto 1: il creatore sparisce davvero, D e' un erede incoronato ----------------
mv "$TRASH/srv/luca/A.git" "$TRASH/srv/luca/A.gone"
run git shared pull
expect_rc "erede incoronato: non si segue da solo, codice 1" 1
expect_err "erede incoronato: lo dice, con il comando" \
	"to follow it, 'git shared crown $D p.h'"
expect_eq "erede incoronato: T non cambia" "$(tip R)" "$TR"
run git shared status --remote
expect_out "status --remote: il comando per seguirlo" \
	"says the authority is now heir 2 $D: to follow it, 'git shared crown $D p.h'"
run git shared crown --yes "$D" p.h
expect_rc "seguirlo con crown: codice 0" 0
expect_out "seguirlo con crown" "p.h: now follows $D"
expect_eq "seguito: T come la sovrana" "$(tip R)" "$(srv_tip paolo/D)"

done_testing
