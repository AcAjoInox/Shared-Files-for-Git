#!/bin/sh
# t0053-vettore.sh - il vettore delle versioni (D-142, REQ-F-038): la voce
# "vector" in ogni versione nuova, un asse per repo che scrive, il
# contatore senza buchi e mai riusato, la memoria locale dell'asse.

. "$(dirname "$0")/lib.sh"
. "$TEST_DIR/lib-merge.sh"

# vec [<suffisso>]: la voce vector di T (o di T<suffisso>, es. ^1)
vec() {
	git cat-file -p "$(tip "$1"):vector" 2>/dev/null
}

# axes [<suffisso>]: "<asse>=<contatore>" per riga, senza le date
axes() {
	vec "$1" | awk '{ print $1 "=" $2 }' | tr '\n' ' '
}

# naxes [<suffisso>]: quanti assi
naxes() {
	vec "$1" | wc -l | tr -d ' '
}

mem() {
	sed -n 1p ".git/shared-axis/$(shared_id f.h)" 2>/dev/null
}

# --- la prima versione fonda l'asse ----------------------------------------------
pair E F
cd "$TRASH/E" || exit 1
V1=$(tip)
expect_eq "set: un asse, magic e contatore 1" "$(axes)" "big-bang=1 "
case "$(vec | awk '{ print $3 }')" in
'' | *[!0-9]*) not_ok "set: la data e' un numero" "voce: $(vec)" ;;
*) ok "set: la data e' un numero" ;;
esac
expect_eq "set: la memoria ricorda asse e contatore" "$(mem)" "$V1 1"
expect_eq "set: la memoria ricorda la cartella .git" \
	"$(sed -n 2p ".git/shared-axis/$(shared_id f.h)")" \
	"$(git rev-parse --absolute-git-dir)"

# --- la stessa repo continua il suo asse -----------------------------------------
change E1 b c d e
git shared publish >/dev/null 2>&1
expect_eq "publish: stesso asse, col nome della prima versione" "$(axes)" "$V1=2 "
expect_eq "publish: la memoria avanza" "$(mem)" "$V1 2"
V2=$(tip)

# --- un'altra repo fonda il suo --------------------------------------------------
cd "$TRASH/F" || exit 1
git shared update -c >/dev/null 2>&1
expect_eq "F: applicare non crea versioni" "$(tip)" "$V2"
expect_eq "F: nessuna memoria prima di scrivere" "$(mem)" ""
change E1 b c d F5
git shared publish >/dev/null 2>&1
VF=$(tip)
expect_eq "F: l'asse di E resta, il suo nasce in fondo" "$(axes)" "$V1=2 big-bang=1 "
expect_eq "F: la memoria ha il nome dell'asse" "$(mem)" "$VF 1"

# --- due versioni scritte senza vedersi, poi unite -------------------------------
cd "$TRASH/E" || exit 1
git shared update -c >/dev/null 2>&1
cd "$TRASH" || exit 1
mv F F.off
cd "$TRASH/E" || exit 1
change E2 b c d F5
git shared publish >/dev/null 2>&1
T_E=$(tip)
expect_eq "E: avanza sul suo asse" "$(axes)" "$V1=3 $VF=1 "
cd "$TRASH" || exit 1
mv F.off F
cd "$TRASH/F" || exit 1
change E1 b c d F6
git shared publish >/dev/null 2>&1
expect_eq "F: avanza sul suo asse, senza la versione di E" "$(axes)" "$V1=2 $VF=2 "
run git shared update --scan
expect_out "unione: unite" "f.h: merged"
expect_eq "unione: secondo genitore la versione di E" "$(tip ^2)" "$T_E"
expect_eq "unione: massimo per asse, piu' 1 su chi unisce" "$(axes)" "$V1=3 $VF=3 "
expect_eq "unione: la memoria avanza" "$(mem)" "$VF 3"
git commit -q -m "merge f.h"

# --- la coordinata persa non si riusa: asse nuovo --------------------------------
# La repo ricorda di aver scritto piu' versioni di quelle che i genitori
# hanno (versioni perse con la ref): fonda un asse nuovo.
printf '%s 9\n%s\n' "$VF" "$(git rev-parse --absolute-git-dir)" \
	>".git/shared-axis/$(shared_id f.h)"
change E2 b c d F7
git shared publish >/dev/null 2>&1
VN=$(tip)
expect_eq "versioni perse: asse nuovo, il vecchio resta fermo" "$(axes)" \
	"$V1=3 $VF=3 big-bang=1 "
expect_eq "versioni perse: la memoria passa all'asse nuovo" "$(mem)" "$VN 1"

# --- repo copiata o spostata: asse nuovo -----------------------------------------
printf '%s 1\n%s\n' "$VN" "/un/altra/cartella/.git" \
	>".git/shared-axis/$(shared_id f.h)"
change E2 b c d F8
git shared publish >/dev/null 2>&1
VC=$(tip)
expect_eq "altra cartella: asse nuovo" "$(axes)" "$V1=3 $VF=3 $VN=1 big-bang=1 "

# --- senza memoria (clone): asse nuovo -------------------------------------------
rm -f ".git/shared-axis/$(shared_id f.h)"
change E2 b c d F9
git shared publish >/dev/null 2>&1
expect_eq "senza memoria: asse nuovo" "$(naxes)" "5"
expect_eq "senza memoria: gli altri assi fermi" \
	"$(vec | sed -n 1,4p | awk '{ print $1 "=" $2 }' | tr '\n' ' ')" \
	"$V1=3 $VF=3 $VN=1 $VC=1 "

# --- memoria illeggibile: asse nuovo, nessun errore ------------------------------
printf 'non una memoria\n' >".git/shared-axis/$(shared_id f.h)"
change E2 b c d F10
run git shared publish
expect_rc "memoria illeggibile: publish riesce" 0
expect_eq "memoria illeggibile: asse nuovo" "$(naxes)" "6"

# --- il commit provvisorio di un'unione in conflitto non e' una versione ---------
pair G H
cd "$TRASH" || exit 1
mv H H.off
cd "$TRASH/G" || exit 1
change G1 b c d e
git shared publish >/dev/null 2>&1
cd "$TRASH" || exit 1
mv H.off H
cd "$TRASH/H" || exit 1
change H1 b c d e
git shared publish >/dev/null 2>&1
T_H=$(tip)
run git shared update --scan
expect_ok "conflitto: l'unione resta registrata" has_marker
expect_fail "conflitto: il commit provvisorio non ha il vettore" \
	git cat-file -e "refs/shared-merge/$(shared_id f.h):vector"
expect_eq "conflitto: T non si muove" "$(tip)" "$T_H"
expect_eq "conflitto: la memoria non avanza" "$(mem)" "$T_H 1"
lines f.h GH b c d e
git add f.h
git shared update >/dev/null 2>&1
git commit -q -m "merge f.h" 2>/dev/null
expect_eq "conflitto risolto: un passo solo sull'asse di chi unisce" \
	"$(vec | awk '{ print $2 }' | tr '\n' ' ')" "2 2 "

# --- un genitore con un vettore che non vale: nessuna versione sopra -------------
# vbad <testo della voce>: versione sopra T con lo stesso contenuto e quella
# voce vector
vbad() {
	_b=$(git rev-parse "$(tip):content")
	_v=$(printf "$1" | git hash-object -w --stdin)
	_t=$(printf '100644 blob %s\tcontent\n100644 blob %s\tvector\n' "$_b" "$_v" |
		git mktree)
	git commit-tree "$_t" -p "$(tip)" -m "shared: f.h"
}

make_repo K
cd "$TRASH/K" || exit 1
lines f.h a b c d e
git add f.h
git commit -q -m init
git shared set -c f.h >/dev/null
K1=$(tip)
n=0
for bad in \
	'' \
	"$K1 1 5" \
	"$K1 0 5\n" \
	"$K1 01 5\n" \
	"$K1 1\n" \
	"$K1 1 5 6\n" \
	"$K1 1 x\n" \
	"$K1 99999999999 5\n" \
	"$K1  1 5\n" \
	"$K1 1 5\n$K1 2 5\n" \
	"big-bang 2 5\n" \
	"big-bang 1 5\nbig-bang 1 5\n" \
	"zzzz 1 5\n" \
	"$(printf '%s' "$K1" | tr 'a-f' 'A-F') 1 5\n"; do
	n=$((n + 1))
	git update-ref "refs/shared/$(shared_id f.h)" "$K1"
	git reset -q --hard
	git update-ref "refs/shared/$(shared_id f.h)" "$(vbad "$bad")"
	lines f.h a b c d "K$n"
	git commit -q -a -m "f.h: K$n" 2>/dev/null
	T0=$(tip)
	run git shared publish
	expect_eq "voce non valida $n: nessuna versione nuova" "$(tip)" "$T0"
	git reset -q --hard HEAD~1
done

# una voce valida scritta a mano si continua
git update-ref "refs/shared/$(shared_id f.h)" "$K1"
git update-ref "refs/shared/$(shared_id f.h)" "$(vbad "$K1 1 5\n")"
lines f.h a b c d K
git commit -q -a -m "f.h: K" 2>/dev/null
run git shared publish
expect_rc "voce valida a mano: publish riesce" 0
expect_eq "voce valida a mano: l'asse continua" "$(axes)" "$K1=2 "

done_testing
