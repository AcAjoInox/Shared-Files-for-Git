#!/bin/bash
# p01-locale.sh - i comandi di tutti i giorni, in locale, gruppo di due.

. "$(dirname "$0")/lib-prest.sh"

MOLTI=${MOLTI:-20}

coppia

# --- riferimento: un processo git che non fa nulla --------------------------------
misura P00 "riferimento: git --version" - git --version

# --- status -----------------------------------------------------------------------
make_repo V
cd "$TRASH/V" || exit 1
put v.txt v
misura P01 "status, nessun file shared (avvio)" 300 st V
misura P02 "status, 1 file allineato" 300 st B
misura P03 "status --porcelain, 1 file allineato" 300 stp B

make_repo M
cd "$TRASH/M" || exit 1
cronometro
k=1
while [ "$k" -le "$MOLTI" ]; do
	printf 'm%s\n' "$k" >"f$k.h"
	git add "f$k.h"
	git commit -q -m "f$k.h"
	git shared set -c "f$k.h" >/dev/null
	k=$((k + 1))
done
info "preparazione: $MOLTI file shared con set -c in $(ms_da) ms"
misura P04 "status, $MOLTI file allineati" 300 st M

# Ricezione di molti file: R collega tutti i file di M; M li cambia tutti e
# li pubblica, poi lo status di R li riceve. Oggi un fetch per file
# (receive.c, fetch_from), anche se il peer e' uno solo.
make_repo R
cd "$TRASH/R" || exit 1
put o.txt o
cronometro
k=1
while [ "$k" -le "$MOLTI" ]; do
	git shared link -c "../M/f$k.h" >/dev/null
	k=$((k + 1))
done
info "preparazione: $MOLTI file collegati con link -c in $(ms_da) ms"
# Prima R applica la versione di prima: ogni corsa riceve una versione
# nuova per file, non una storia che si allunga.
pubblica_M() {
	K=$((K + 1))
	(cd "$TRASH/R" && git shared update -c)
	cd "$TRASH/M" || return 1
	_k=1
	while [ "$_k" -le "$MOLTI" ]; do
		printf 'm%s-%s\n' "$_k" "$K" >"f$_k.h"
		_k=$((_k + 1))
	done
	git commit -q -a -m "tutti i file, $K"
	git shared publish
}
misura_dopo P16 "status che riceve $MOLTI file da un peer" 300 pubblica_M st R
# R applica l'ultima versione: M non resta con avvisi di ritorno
(cd "$TRASH/R" && git shared update -c) >/dev/null 2>&1

misura_dopo P05 "status che riceve una versione" 300 pubblica_A st B
misura P06 "status, 1 file da applicare" 300 st B

# --- publish, update, unione ------------------------------------------------------
misura_dopo P07 "update -c, 1 versione da 1 peer" - pubblica_A upd B
misura_dopo P08 "publish verso 1 peer" - modifica_A pub A
upd B >/dev/null 2>&1
misura_dopo P09 "update -c con unione pulita" - diverge upd B

# D-137, controllo 2: publish dopo un update e una modifica. La base viene
# dal .gitshared scritto da update, e publish controlla che sia entrata con
# il file (git log -1 -S): il caso in cui il controllo costa.
aggiorna_e_modifica_b() {
	(cd "$TRASH/A" && git shared update -c) >/dev/null 2>&1
	pubblica_A
	upd B
	K=$((K + 1))
	cd "$TRASH/B" && riga 5 "b$K"
}
misura_dopo P15 "publish dopo update e modifica (controllo 2)" - aggiorna_e_modifica_b pub B
(cd "$TRASH/A" && git shared update -c) >/dev/null 2>&1

# --- set, link --------------------------------------------------------------------
make_repo X
cd "$TRASH/X" || exit 1
put x.txt x
nuovo_file() {
	K=$((K + 1))
	cd "$TRASH/X" && printf 'x%s\n' "$K" >"x$K.h" && git add "x$K.h" &&
		git commit -q -m "x$K.h"
}
set_x() { cd "$TRASH/X" && git shared set -c "x$K.h"; }
misura_dopo P10 "set -c di un file" - nuovo_file set_x

make_repo S
cd "$TRASH/S" || exit 1
put s.h s
git shared set -c s.h >/dev/null
nuova_repo() {
	K=$((K + 1))
	make_repo "L$K" && cd "$TRASH/L$K" && put o.txt o
}
link_l() { cd "$TRASH/L$K" && git shared link -c ../S/s.h; }
misura_dopo P11 "link -c a un gruppo piccolo" - nuova_repo link_l

# --- git con gli hook di git shared -----------------------------------------------
modifica_o() {
	K=$((K + 1))
	cd "$TRASH/B" && echo "$K" >o.txt && git add o.txt
}
commit_b() { cd "$TRASH/B" && git commit -q -m "o $K"; }
misura_dopo P12 "git commit in una repo con file shared" - modifica_o commit_b

cd "$TRASH/B" && git branch altro
RAMO=main
cambia_b() {
	if [ "$RAMO" = main ]; then RAMO=altro; else RAMO=main; fi
	cd "$TRASH/B" && git switch -q "$RAMO"
}
misura P13 "git switch (hook post-checkout)" - cambia_b
cd "$TRASH/B" && git switch -q main

lg() { cd "$TRASH/$1" && git shared log; }
misura P14 "log, catena di p.h dopo P05-P09" - lg B
