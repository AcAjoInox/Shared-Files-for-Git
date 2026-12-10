#!/bin/sh
# t0054-confronto.sh - git shared compare (REQ-F-039, D-143): il confronto
# tra due versioni dai soli vettori. La relazione (la stessa, una contiene
# l'altra, divergenti), le versioni in piu' asse per asse, la storia comune,
# la parentela; i nomi delle versioni (nome breve, latest, authority, base),
# la scelta del file, --porcelain e -z, gli errori, una versione fuori dalla
# catena (vettore non verificato). Il comando non riceve e non scrive.

. "$(dirname "$0")/lib.sh"

tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$ID"
}
abbrev() {
	git -C "$TRASH/$1" rev-parse --short "$2"
}
# vdate <repo> <versione> <riga>: la data nella riga del vettore
vdate() {
	git -C "$TRASH/$1" cat-file blob "$2:vector" | sed -n "$3p" | cut -d' ' -f3
}

make_repo A
cd "$TRASH/A" || exit 1
put o.txt o

# --- argomenti, nessun file --------------------------------------------------------------
run git shared compare -h
expect_out "uso" "usage: git shared compare [--porcelain] [-z] [<path>]"
run git shared compare --help
expect_out "manuale" "GIT-SHARED-COMPARE(1)"
run git shared compare --boh
expect_rc "opzione sconosciuta: codice 129" 129
run git shared compare a b c d
expect_rc "quattro argomenti: codice 129" 129
run git shared compare
expect_rc "nessun file: codice 1" 1
expect_err "nessun file: lo dice" "no shared file here"

# --- una versione: la stessa -------------------------------------------------------------
printf 'a\nb\nc\n' >p.h
git add p.h
git commit -q -m p.h
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
V1=$(tip A)
S1=$(abbrev A "$V1")
run git shared compare
expect_rc "una versione: codice 0" 0
expect_out "una versione: base e latest" "p.h: $S1 (latest, this branch) and $S1 (latest, this branch)"
expect_out "una versione: la stessa" "  the same version"
expect_out "una versione: storia comune, singolare" "  common history: 1 version, until "
expect_out "una versione: la data e' dichiarata" "(declared date)"
expect_out "una versione: parentela 100%" "  kinship: 100%"
expect_no_out "una versione: niente in piu'" "only in"

# --- una contiene l'altra ----------------------------------------------------------------
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null
cd "$TRASH/A" || exit 1
printf 'A\nb\nc\n' >p.h
git commit -q -a -m A
git shared publish >/dev/null 2>&1
VA=$(tip A)
SA=$(abbrev A "$VA")
run git shared compare "$S1"
expect_rc "contiene: codice 0" 0
expect_out "contiene: una versione sola, contro latest" "p.h: $S1 and $SA (latest, this branch)"
expect_out "contiene: chi contiene chi" "  $SA contains $S1"
expect_out "contiene: una in piu'" "  only in $SA: 1 version"
expect_out "contiene: l'asse con l'autore" "      1  Test Author ($S1)"
expect_out "contiene: parentela 50%" "  kinship: 50%"
run git shared compare "$SA" "$S1"
expect_out "contiene: stesso verso con l'ordine scambiato" "  $SA contains $S1"

# --- due peer pubblicano senza vedersi: divergenti, poi l'unione -------------------------
cd "$TRASH/B" || exit 1
mv "$TRASH/A" "$TRASH/A.off"
printf 'a\nb\nC\n' >p.h
git commit -q -a -m C
git shared publish >/dev/null 2>&1
VB=$(tip B)
SB=$(abbrev B "$VB")
mv "$TRASH/A.off" "$TRASH/A"
git shared update -c >/dev/null 2>&1
git shared publish >/dev/null 2>&1
VM=$(tip B)
SM=$(abbrev B "$VM")
run git shared compare "$SA" "$SB"
expect_rc "divergenti: codice 0" 0
expect_out "divergenti: lo dice" "  diverged"
expect_out "divergenti: storia comune" "  common history: 1 version, until "
expect_out "divergenti: in piu' nella prima" "  only in $SA: 1 version"
expect_out "divergenti: asse di A" "      1  Test Author ($S1)"
expect_out "divergenti: in piu' nella seconda" "  only in $SB: 1 version"
expect_out "divergenti: asse di B" "      1  Test Author ($SB)"
expect_out "divergenti: parentela 33%" "  kinship: 33%"
expect_no_out "divergenti: versioni della catena, nessuna nota" "not verified"

run git shared compare "$S1" "$SM"
expect_out "unione: contiene la prima" "  $SM contains $S1"
expect_out "unione: tre in piu', plurale" "  only in $SM: 3 versions"
expect_out "unione: una sull'asse di A" "      1  Test Author ($S1)"
expect_out "unione: due sull'asse di B" "      2  Test Author ($SB)"
expect_out "unione: parentela 25%" "  kinship: 25%"
expect_out "unione: il segno latest" "and $SM (latest, this branch)"

# parole al posto dei nomi
run git shared compare latest latest
expect_out "latest latest: la stessa" "  the same version"
run git shared compare base latest
expect_out "base latest: la stessa" "  the same version"
run git shared compare "$S1" base
expect_out "base come seconda" "  $SM contains $S1"

# il file per path e per id, con le versioni dopo
run git shared compare p.h "$S1" "$SM"
expect_out "per path" "  $SM contains $S1"
run git shared compare "$ID" "$S1"
expect_out "per id, una versione" "  $SM contains $S1"
run git shared compare p.h
expect_out "solo il path: base e latest" "  the same version"

# --- porcelain ---------------------------------------------------------------------------
run git shared compare --porcelain "$SM" "$S1"
expect_rc "porcelain: codice 0" 0
expect_eq "porcelain: tutto" "$OUT" "# porcelain 1
# id $ID
# path p.h
version $VM verified
version $V1 verified
relation - first-contains
common - 1 $(vdate B "$V1" 1)
total - 4
kinship - 25
only $VM 3
axis $VM $V1 1 Test Author
axis $VM $VB 2 Test Author
only $V1 0"
run git shared compare --porcelain "$S1" "$SM"
expect_out "porcelain: l'altro verso" "relation - second-contains"
run git shared compare --porcelain "$SA" "$SB"
expect_out "porcelain: divergenti" "relation - diverged"
expect_out "porcelain: parentela" "kinship - 33"
run git shared compare --porcelain latest latest
expect_out "porcelain: la stessa" "relation - same"
git shared compare --porcelain "$SA" "$SB" >"$TRASH/p.out"
expect_eq "porcelain: solo LF" "$(tr -cd '\r' <"$TRASH/p.out" | wc -c | tr -d ' ')" "0"
git shared compare -z "$SA" "$SB" >"$TRASH/z.out"
expect_eq "-z: nessun a capo" "$(tr -cd '\n' <"$TRASH/z.out" | wc -c | tr -d ' ')" "0"
expect_eq "-z: NUL come fine riga" "$(tr '\0' '\n' <"$TRASH/z.out")" "$(cat "$TRASH/p.out")"

# --- non riceve e non scrive -------------------------------------------------------------
cd "$TRASH/A" || exit 1
git shared update -c >/dev/null 2>&1
printf 'A\nb\nC\nx\n' >p.h
git commit -q -a -m x
git shared publish >/dev/null 2>&1
VX=$(tip A)
cd "$TRASH/B" || exit 1
REFS=$(git for-each-ref)
CFG=$(cat .git/config)
run git shared compare
expect_out "non riceve: latest e' ancora quella di prima" "  the same version"
expect_eq "non riceve: T non avanza" "$(tip B)" "$VM"
expect_eq "non scrive: le ref" "$(git for-each-ref)" "$REFS"
expect_eq "non scrive: la config" "$(cat .git/config)" "$CFG"
expect_eq "non scrive: niente da committare" "$(git status --porcelain)" ""

# dopo status la versione nuova c'e': base indietro di una
git shared status >/dev/null 2>&1
expect_eq "status riceve" "$(tip B)" "$VX"
SX=$(abbrev B "$VX")
run git shared compare
expect_out "base indietro: i segni" "p.h: $SM (this branch) and $SX (latest)"
expect_out "base indietro: contiene" "  $SX contains $SM"
expect_out "base indietro: una in piu'" "  only in $SX: 1 version"
expect_no_out "base indietro: niente in piu' nella base" "only in $SM"

# --- una versione fuori dalla catena: vettore non verificato -----------------------------
HV=$(git commit-tree "$(vretree "$VX")" -p "$VX" -m "shared: p.h")
SH=$(abbrev B "$HV")
run git shared compare "$SH"
expect_rc "fuori catena: codice 0" 0
expect_out "fuori catena: si confronta lo stesso" "  $SH contains $SX"
expect_out "fuori catena: lo dice" "  $SH is not in the local chain: its version vector is not verified"
run git shared compare --porcelain "$SH"
expect_out "fuori catena, porcelain" "version $HV unverified"
expect_out "fuori catena, porcelain: l'altra e' verificata" "version $VX verified"

# --- errori ------------------------------------------------------------------------------
run git shared compare authority
expect_rc "nessuna autorita': codice 1" 1
expect_err "nessuna autorita': lo dice" "p.h: no version seen on the authority yet"
run git shared compare zzzz
expect_rc "nome che non e' una versione: codice 1" 1
expect_err "nome che non e' una versione: lo dice" "'zzzz' is not a version of p.h"
run git shared compare 0123456
expect_rc "versione che non c'e': codice 1" 1
expect_err "versione che non c'e': lo dice" "'0123456' is not a version of p.h"
HC=$(git rev-parse --short HEAD)
run git shared compare "$HC"
expect_rc "un commit della repo: codice 1" 1
expect_err "un commit della repo: non e' una versione" "'$HC' is not a version of p.h"
run git shared compare x.h "$S1" "$SM"
expect_rc "tre argomenti, il primo non e' un file: codice 1" 1
expect_err "tre argomenti, il primo non e' un file: lo dice" "'x.h' is not a shared file"

# --- piu' file: quale, e una versione di un altro file -----------------------------------
put q.h q
git shared set -c q.h >/dev/null
SQ=$(git rev-parse --short "refs/shared/$(shared_id q.h)")
run git shared compare
expect_rc "piu' file: codice 1" 1
expect_err "piu' file: chiede quale" "for example 'git shared compare <path>'"
run git shared compare q.h
expect_out "piu' file: q.h" "  the same version"
run git shared compare p.h "$SQ"
expect_rc "versione di un altro file: codice 1" 1
expect_err "versione di un altro file: lo dice" "'$SQ' is not a version of p.h"

# --- non collegato (un clone) ------------------------------------------------------------
git clone -q "$TRASH/A" "$TRASH/K"
cd "$TRASH/K" || exit 1
run git shared compare p.h
expect_rc "clone: codice 1" 1
expect_err "clone: non collegato" "'p.h' is not linked here"

done_testing
