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
git update-ref "refs/shared/$(shared_id f.h)" "$(vbad "$K1 2 5\n")"
lines f.h a b c d K
git commit -q -a -m "f.h: K" 2>/dev/null
run git shared publish
expect_rc "voce valida a mano: publish riesce" 0
expect_eq "voce valida a mano: asse nuovo, la memoria non la conosce" "$(axes)" \
	"$K1=2 big-bang=1 "

# --- controllo all'ingresso: una versione ricevuta da un peer (D-142) -------------
pair M N
IDM=$(shared_id f.h)
cd "$TRASH/M" || exit 1
TM=$(tip)

# hand <voce|-|ok> <contenuto>: in M, una versione sopra TM con quel
# contenuto; la voce data, nessuna voce (-), o una voce giusta (ok)
hand() {
	_b=$(printf '%s\n' "$2" | git -C "$TRASH/M" hash-object -w --stdin)
	case "$1" in
	-) _t=$(printf '100644 blob %s\tcontent\n' "$_b" | git -C "$TRASH/M" mktree) ;;
	ok) _t=$(printf '100644 blob %s\tcontent\n' "$_b" | vtree -g gm "$TM") ;;
	*)
		_v=$(printf "$1" | git -C "$TRASH/M" hash-object -w --stdin)
		_t=$(printf '100644 blob %s\tcontent\n100644 blob %s\tvector\n' "$_b" "$_v" |
			git -C "$TRASH/M" mktree)
		;;
	esac
	git -C "$TRASH/M" commit-tree "$_t" -p "$TM" -m "shared: f.h"
}
gm() {
	git -C "$TRASH/M" "$@"
}
# announce <versione>: M ha quella versione come T e N ne ha l'avviso
announce() {
	git -C "$TRASH/M" update-ref "refs/shared/$IDM" "$1"
	mkdir -p "$TRASH/N/.git/shared/inbox/$IDM"
	printf '%s\n' "$TRASH/M" >"$TRASH/N/.git/shared/inbox/$IDM/$1"
}

cd "$TRASH/N" || exit 1
n=0
for bad in \
	- \
	"$TM 1 5\n" \
	"$TM 3 5\n" \
	"$TM 2 5\nbig-bang 1 5\n" \
	"big-bang 1 5\n" \
	"big-bang 1 5\n$TM 1 5\n" \
	"$TM 2 5\n$TM 1 5\n" \
	"0000000000000000000000000000000000000001 1 5\n"; do
	n=$((n + 1))
	VB=$(hand "$bad" "x$n")
	announce "$VB"
	run git shared status
	expect_eq "ingresso $n: T non avanza" "$(tip)" "$TM"
	expect_out "ingresso $n: status lo dice" \
		"has an invalid version vector: not taken"
	announce "$VB" # il primo status ha tolto l'avviso della versione scartata
	run git shared status --porcelain
	expect_out "ingresso $n: porcelain" "bad-vector $IDM $VB"
	rm -f "$TRASH/N/.git/shared/inbox/$IDM/$VB"
done

# la data di un asse fermo non si tocca
DM=$(git cat-file blob "$TM:vector" | awk '{ print $3 }')
VB=$(hand "$TM 1 $((DM + 1))\nbig-bang 1 5\n" xd)
announce "$VB"
run git shared status
expect_eq "ingresso: data di un asse fermo cambiata, T non avanza" "$(tip)" "$TM"
rm -f "$TRASH/N/.git/shared/inbox/$IDM/$VB"

# una versione non valida sotto una valida: non passa nemmeno quella sopra
VB=$(hand "$TM 3 5\n" xs)
git -C "$TRASH/M" update-ref "refs/shared/$IDM" "$VB"
TM_OLD=$TM
TM=$VB
VG=$(hand ok xs2)
TM=$TM_OLD
announce "$VG"
run git shared status
expect_eq "ingresso: valida sopra una non valida, T non avanza" "$(tip)" "$TM"
expect_out "ingresso: valida sopra una non valida, status lo dice" \
	"has an invalid version vector"
rm -f "$TRASH/N/.git/shared/inbox/$IDM/$VG"

# link da una catena con un vettore che non vale
make_repo L
cd "$TRASH/L" || exit 1
put o.txt o
git -C "$TRASH/M" update-ref "refs/shared/$IDM" "$(hand "$TM 3 5\n" xl)"
run git shared link -c ../M/f.h
expect_rc "link da una catena non valida: errore" 1
expect_err "link da una catena non valida: lo dice" "invalid version vector"
expect_fail "link da una catena non valida: nessuna catena" \
	git rev-parse -q --verify "refs/shared/$IDM"

# una versione fatta a mano con il vettore giusto entra
cd "$TRASH/N" || exit 1
VG=$(hand ok xg)
announce "$VG"
run git shared status
expect_eq "ingresso: vettore giusto, T avanza" "$(tip)" "$VG"
expect_no_out "ingresso: vettore giusto, nessuna nota" "invalid version vector"

# --- una coordinata indica una versione sola -------------------------------------
# X1 e X2 nascono dallo stesso genitore e dichiarano lo stesso passo
# sull'asse di M (una repo copiata, o un asse usurpato). Ognuna da sola
# segue la regola; la seconda che arriva ha una coordinata che T contiene
# gia' in un'altra versione, e non entra.
AX=$TM
TM=$VG
X1=$(hand "$AX 2 5\n$VG 1 0\n" x1)
X2=$(hand "$AX 2 6\n$VG 1 0\n" x2)
announce "$X1"
GIT_TRACE="$TRASH/trace-ff" git shared status >/dev/null 2>&1
expect_eq "coordinata: la prima entra" "$(tip)" "$X1"
expect_eq "avanti dal vettore: nessun merge-base" \
	"$(grep -c 'merge-base' "$TRASH/trace-ff")" "0"
announce "$X2"
run git shared status
expect_eq "coordinata gia' usata da un'altra versione: T non avanza" "$(tip)" "$X1"
expect_out "coordinata gia' usata: status lo dice" \
	"version $(printf '%.10s' "$X2") from $TRASH/M repeats version 2 of the writer Test Author ($(printf '%.10s' "$AX")), which here is another version: a copied repository or a forged version, not taken"
expect_no_out "coordinata gia' usata: non e' un vettore non valido" \
	"invalid version vector"
announce "$X2"
run git shared status --porcelain
expect_out "coordinata gia' usata, porcelain" "dup-coordinate $IDM $X2 $AX 2 $TRASH/M"
expect_no_out "coordinata gia' usata, porcelain: niente bad-vector" "bad-vector $IDM"
expect_eq "coordinata gia' usata: niente da unire" \
	"$(git shared status 2>/dev/null | grep -c 'merge')" "0"

# La versione ripetuta sta sotto quella che arriva: X3 nasce da X2 con un
# asse suo, e segue la regola; e' X2, che porta con se', a ripetere.
TM=$X2
X3=$(hand "$AX 2 6\n$VG 1 0\nbig-bang 1 7\n" x3)
announce "$X3"
run git shared status
expect_eq "coordinata ripetuta sotto: T non avanza" "$(tip)" "$X1"
expect_out "coordinata ripetuta sotto: status lo dice per la versione arrivata" \
	"version $(printf '%.10s' "$X3") from $TRASH/M repeats version 2 of the writer"

# --- distanze da T all'ultima versione vista sull'autorita' (status) --------------
git config --global shared.heir false
mkdir "$TRASH/srv"
git init -q --bare -b main "$TRASH/srv/DA.git"
make_repo DA
cd "$TRASH/DA" || exit 1
git remote add origin "$TRASH/srv/DA.git"
lines d.h a b c d e
git add d.h
git commit -q -m d.h
git shared set -c d.h >/dev/null
IDD=$(shared_id d.h)
git shared push origin d.h >/dev/null 2>&1
URL_DA=$(git remote get-url origin)
run git shared status
expect_out "distanze: allineato con il creatore, nessun numero" "(same version"
run git shared status --porcelain
expect_no_out "distanze: allineato, nessuna riga distance" "distance $IDD"

make_repo DB
cd "$TRASH/DB" || exit 1
put o.txt o
git shared link -c "$URL_DA" "$(sid "$URL_DA" "$IDD")" d.h >/dev/null 2>&1

cd "$TRASH/DA" || exit 1
lines d.h A1 b c d e
git commit -q -a -m "d.h: A1"
git shared publish >/dev/null 2>&1
run git shared status
expect_out "distanze: avanti di una" "(1 version ahead: run 'git shared push'"
lines d.h A2 b c d e
git commit -q -a -m "d.h: A2"
git shared publish >/dev/null 2>&1
run git shared status
expect_out "distanze: avanti di due" "(2 versions ahead: run 'git shared push'"
run git shared status --porcelain
expect_out "distanze, porcelain: avanti" "distance $IDD 2 0"
git shared push >/dev/null 2>&1
run git shared status
expect_out "distanze: dopo il push di nuovo allineato" "(same version"

# DB scrive senza sapere delle due versioni, poi guarda l'autorita'
cd "$TRASH/DB" || exit 1
lines d.h a b c d B5
git commit -q -a -m "d.h: B5"
git shared publish >/dev/null 2>&1
run git shared status --remote
expect_out "distanze: divergente, una avanti e due indietro" \
	"(1 version ahead, 2 behind, diverged: run 'git shared update'"
run git shared status --porcelain
expect_out "distanze, porcelain: divergente" "distance $IDD 1 2"

# --- status --porcelain --vectors: il vettore di T per un programma ---------------
cd "$TRASH/DA" || exit 1
TDA=$(git rev-parse "refs/shared/$IDD")
run git shared status --porcelain
expect_no_out "vectors: senza l'opzione nessuna riga vector" "vector $IDD"
run git shared status --porcelain --vectors
expect_eq "vectors: una riga per asse, come la voce di T" \
	"$(printf '%s\n' "$OUT" | grep -c "^vector $IDD ")" \
	"$(git cat-file blob "$TDA:vector" | wc -l | tr -d ' ')"
AX1=$(git cat-file blob "$TDA:vector" | sed -n 1p)
expect_out "vectors: asse, contatore, data e autore" \
	"vector $IDD ${AX1%% *} $(printf '%s' "$AX1" | awk '{ print $2, $3 }') Test Author"
run git shared status --vectors
expect_rc "vectors senza --porcelain: accettata, codice 0" 0

done_testing
