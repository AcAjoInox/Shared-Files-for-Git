#!/bin/bash
# p04-remoto.sh - il remoto con il trasporto file di git (repo bare in
# $TRASH/srv): misura il lavoro di git shared, non la rete. Verso GitHub
# un comando di rete costa 2-7 s (stato.md §6).

. "$(dirname "$0")/lib-prest.sh"

mkdir "$TRASH/srv"
git init -q --bare -b main "$TRASH/srv/A.git"

make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/srv/A.git"
printf 'a\nb\nc\nd\ne\n' >p.h
git add p.h
git commit -q -m init
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
git shared push origin p.h >/dev/null 2>&1
SRV=$(git remote get-url origin)
SID=$(sid "$SRV" "$ID")

make_repo C
cd "$TRASH/C" || exit 1
put o.txt o
git shared link -c "$SRV" "$SID" >/dev/null 2>&1

push_a() { cd "$TRASH/A" && git shared push; }
pull_c() { cd "$TRASH/C" && git shared pull -c; }
strem() { cd "$TRASH/$1" && git shared status --remote; }
pubblica_e_push() {
	pubblica_A
	push_a
}
nuova_repo() {
	K=$((K + 1))
	make_repo "L$K" && cd "$TRASH/L$K" && put o.txt o
}
link_r() { cd "$TRASH/L$K" && git shared link -c "$SRV" "$SID"; }

misura P41 "status, file con creatore (senza rete)" 300 st C
misura_dopo P42 "push di una versione al creatore" - pubblica_A push_a
misura_dopo P43 "pull -c di una versione dal creatore" - pubblica_e_push pull_c
misura P44 "status --remote" - strem C
misura_dopo P45 "link -c remoto dal creatore" - nuova_repo link_r
