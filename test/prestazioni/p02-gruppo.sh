#!/bin/bash
# p02-gruppo.sh - un file con il gruppo pieno: A e 32 peer (il limite di
# REQ-NF-011). Soglia di REQ-NF-007: pubblicazione verso 32 peer < 1 s.

. "$(dirname "$0")/lib-prest.sh"

GRUPPO=${GRUPPO:-32}

make_repo A
cd "$TRASH/A" || exit 1
printf 'a\nb\nc\nd\ne\n' >p.h
git add p.h
git commit -q -m init
git shared set -c p.h >/dev/null

cronometro
k=1
while [ "$k" -le "$GRUPPO" ]; do
	make_repo "P$k"
	cd "$TRASH/P$k" || exit 1
	put o.txt o
	_l0=$EPOCHREALTIME
	git shared link -c ../A/p.h >/dev/null
	_l1=$EPOCHREALTIME
	case "$k" in
	1 | 8 | 16 | "$GRUPPO") info "link -c del peer $k: $(((${_l1//[.,]/} - ${_l0//[.,]/}) / 1000)) ms" ;;
	esac
	k=$((k + 1))
done
info "preparazione: $GRUPPO peer collegati in $(ms_da) ms"

peers() { cd "$TRASH/$1" && git shared update --peers; }
stpeers() { cd "$TRASH/$1" && git shared status --peers; }

misura_dopo P21 "publish verso $GRUPPO peer" 1000 modifica_A pub A
misura_dopo P22 "update --peers, $GRUPPO peer da aggiornare" 1000 pubblica_A peers A
misura P23 "update --peers, $GRUPPO peer gia' allineati" 1000 peers A
misura P24 "status, file con $GRUPPO peer" 300 st A
misura P25 "status --peers, $GRUPPO peer" - stpeers A
misura_dopo P26 "status di un peer che riceve" 300 pubblica_A st P1
