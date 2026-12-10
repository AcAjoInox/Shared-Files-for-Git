#!/bin/sh
# t0055-maps-versioni.sh - la sezione VERSIONS di git shared maps (D-145,
# REQ-F-040): le versioni diverse di un file tra le repo della mappa,
# confrontate dai vettori di status --porcelain --vectors. Nessuna sezione
# se tutte hanno la stessa versione; indietro, avanti, divergenti; la
# storia comune a tutte e la versione che contiene le altre; le stesse
# coordinate in due versioni diverse. Le risposte di maps e quelle di
# git shared compare sulle stesse versioni devono coincidere (le quattro
# operazioni sul vettore sono scritte due volte: maps non usa src/).

. "$(dirname "$0")/lib.sh"

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}
short() {
	printf '%s' "$1" | cut -c1-7
}
# vrow <versione>: la riga di VERSIONS di quella versione, spazi compressi
vrow() {
	printf '%s\n' "$OUT" | sed -n '/^VERSIONS/,$p' | tr -s ' ' | grep -F -- " $(short "$1") " | sed -n 1p
}
# porc <tipo> <chiave>: i campi di quella riga dell'ultimo compare --porcelain
porc() {
	printf '%s\n' "$CMP" | sed -n "s/^$1 $2 //p" | sed -n 1p
}

make_repo A
cd "$TRASH/A" || exit 1
put o.txt o
printf 'a\nb\nc\n' >p.h
git add p.h
git commit -q -m p.h
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
V1=$(tip A)
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null

# --- status --vectors: le righe che maps legge ---------------------------------------------
run git shared status --porcelain --vectors
expect_out "status --vectors: una riga per asse" \
	"vector $ID $V1 1 $(git cat-file blob "$V1:vector" | cut -d' ' -f3) Test Author"
run git shared status --porcelain
expect_no_out "senza --vectors: nessuna riga vector" "vector $ID"

# --- tutte alla stessa versione: nessuna sezione -------------------------------------------
run git shared maps --local
expect_rc "stessa versione: codice 0" 0
expect_no_out "stessa versione: niente VERSIONS" "VERSIONS"

# --- una repo indietro -----------------------------------------------------------------------
cd "$TRASH/A" || exit 1
printf 'A\nb\nc\n' >p.h
git commit -q -a -m A
git shared publish >/dev/null 2>&1
VA=$(tip A)
run git shared maps --local
expect_rc "indietro: codice 0" 0
expect_out "indietro: il titolo" "VERSIONS  1 file with more than one version"
expect_out "indietro: il file" "p.h  2 versions in 2 repositories"
expect_eq "indietro: la versione di questa repo" "$(vrow "$VA")" " $(short "$VA") . reference"
expect_eq "indietro: la versione di B" "$(vrow "$V1")" \
	" $(short "$V1") ../B 1 behind: 1 Test Author ($(short "$V1"))"
expect_out "indietro: comune a tutte" "    common to all: 1 version, until "
expect_out "indietro: la data e' dichiarata" "(declared date)"
expect_out "indietro: chi contiene tutte" "    contains all the others: $(short "$VA") (.)"
expect_eq "maps non riceve: B e' ancora indietro" "$(tip B)" "$V1"

# visto da B: la stessa differenza, nell'altro verso
cd "$TRASH/B" || exit 1
run git shared maps --local
expect_eq "avanti: la versione di A" "$(vrow "$VA")" \
	" $(short "$VA") ../A 1 ahead: 1 Test Author ($(short "$V1"))"
expect_eq "avanti: il riferimento e' B" "$(vrow "$V1")" " $(short "$V1") . reference"

# --- divergenti ------------------------------------------------------------------------------
mv "$TRASH/A" "$TRASH/A.off"
printf 'a\nb\nC\n' >p.h
git commit -q -a -m C
git shared publish >/dev/null 2>&1
VB=$(tip B)
mv "$TRASH/A.off" "$TRASH/A"
run git shared maps --local
expect_eq "divergenti: la versione di A" "$(vrow "$VA")" \
	" $(short "$VA") ../A diverged, 1 ahead: 1 Test Author ($(short "$V1")); 1 behind: 1 Test Author ($(short "$VB"))"
expect_out "divergenti: comune a tutte" "    common to all: 1 version, until "
expect_out "divergenti: nessuna contiene le altre" "    no version contains all the others"

# le stesse due versioni con compare: stessa relazione, stessi numeri
git shared status >/dev/null 2>&1
expect_eq "status non unisce: T di B resta" "$(tip B)" "$VB"
CMP=$(git shared compare --porcelain "$(short "$VA")" "$(short "$VB")")
expect_eq "compare: divergenti" "$(porc relation -)" "diverged"
expect_eq "compare: in piu' in A, come 'ahead' di maps" "$(porc only "$VA")" "1"
expect_eq "compare: in piu' in B, come 'behind' di maps" "$(porc only "$VB")" "1"
expect_eq "compare: storia comune, come 'common to all'" "$(porc common - | cut -d' ' -f1)" "1"
expect_eq "compare: lo stesso asse di maps per A" "$(porc "axis $VA" "$V1")" "1 Test Author"
expect_eq "compare: lo stesso asse di maps per B" "$(porc "axis $VB" "$VB")" "1 Test Author"

# --- l'unione contiene tutte; una terza repo -------------------------------------------------
git shared update -c >/dev/null 2>&1
git shared publish >/dev/null 2>&1
VM=$(tip B)
make_repo C
cd "$TRASH/C" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null 2>&1
cd "$TRASH/B" || exit 1
run git shared maps --local
VC=$(tip C)
if [ "$VC" = "$VA" ] && [ "$(tip A)" = "$VA" ]; then
	expect_out "unione: tre repo, due versioni" "p.h  2 versions in 3 repositories"
	expect_eq "unione: A e C insieme, indietro di due" "$(vrow "$VA")" \
		" $(short "$VA") ../A, ../C 2 behind: 2 Test Author ($(short "$VB"))"
	expect_eq "unione: il riferimento" "$(vrow "$VM")" " $(short "$VM") . reference"
	expect_out "unione: comune a tutte, plurale" "    common to all: 2 versions, until "
	expect_out "unione: contiene tutte" "    contains all the others: $(short "$VM") (.)"
	CMP=$(git shared compare --porcelain "$(short "$VA")" "$(short "$VM")")
	expect_eq "compare: l'unione contiene A" "$(porc relation -)" "second-contains"
	expect_eq "compare: due in piu' nell'unione" "$(porc only "$VM")" "2"
	expect_eq "compare: storia comune 2" "$(porc common - | cut -d' ' -f1)" "2"
else
	not_ok "unione: la scena non e' quella attesa" "A $(tip A) C $VC, attese $VA"
fi

# --- le stesse coordinate in due versioni diverse --------------------------------------------
# In C una versione fatta a mano con il vettore di VA e un altro contenuto.
cd "$TRASH/C" || exit 1
FB=$(printf 'falso\n' | git hash-object -w --stdin)
FT=$(git ls-tree "$VA" | sed "s/[0-9a-f]*\(	content\)\$/$FB\1/" | git mktree)
FV=$(git commit-tree "$FT" -p "$V1" -m "shared: p.h")
git update-ref "refs/shared/$ID" "$FV"
cd "$TRASH/A" || exit 1
run git shared maps --local
expect_eq "stesse coordinate: lo dice la riga" "$(vrow "$FV")" \
	" $(short "$FV") ../C the same coordinates, another version"
expect_out "stesse coordinate: l'anomalia" \
	"$(short "$FV") and $(short "$VA") have the same coordinates in two different versions"

done_testing
