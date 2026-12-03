#!/bin/sh
# t0049-fine-riga.sh - tutto in LF, anche su Windows (D-140).
#
# 1. L'output del programma, stdout e stderr, non ha mai CR: come git, gli
#    stessi byte su ogni sistema (prima solo --porcelain, D-119).
# 2. Con core.autocrlf=true (il default di Git for Windows) e
#    core.safecrlf=true, i comandi che scrivono .gitshared (in LF) e lo
#    committano riescono, senza l'avviso "LF will be replaced by CRLF":
#    git-shared mette nell'index e committa i file che scrive lui con
#    core.safecrlf=false. I file dell'utente qui sono in CRLF, come li
#    lascia un checkout con autocrlf.

. "$(dirname "$0")/lib.sh"

git config --global core.autocrlf true
git config --global core.safecrlf true

# prova <descrizione> <codice atteso> <comando...>: il codice, nessun CR in
# stdout e stderr, nessun avviso di git sul fine riga
prova() {
	_d=$1
	_c=$2
	shift 2
	"$@" >"$TRASH/.o" 2>"$TRASH/.e"
	_rc=$?
	expect_eq "$_d: codice $_c" "$_rc" "$_c"
	expect_eq "$_d: stdout e stderr senza CR" \
		"$(cat "$TRASH/.o" "$TRASH/.e" | tr -cd '\r' | wc -c | tr -d ' ')" 0
	expect_eq "$_d: nessun avviso sul fine riga" \
		"$(grep -c 'CRLF' "$TRASH/.e")" 0
}

# scrivi <file> <riga>: il file in CRLF, committato
scrivi() {
	printf '%s\r\n' "$2" >"$1"
	git add -- "$1"
	git commit -q -m "$1: $2" 2>/dev/null
}

make_repo A
cd "$TRASH/A" || exit 1
scrivi f.h a1
prova "set -c" 0 git shared set -c f.h

make_repo B
cd "$TRASH/B" || exit 1
scrivi o.txt o
prova "link -c" 0 git shared link -c ../A/f.h

cd "$TRASH/A" || exit 1
scrivi f.h a2
prova "publish" 0 git shared publish

cd "$TRASH/B" || exit 1
prova "update" 0 git shared update
prova "update -c" 0 git shared update -c
expect_eq "B: f.h in CRLF nel working tree, come vuole autocrlf" \
	"$(tr -cd '\r' <f.h | wc -c | tr -d ' ')" 1

# update --peers: B riceve e committa dal processo di A (fastpeer)
cd "$TRASH/A" || exit 1
scrivi f.h a3
prova "publish a3" 0 git shared publish
prova "update --peers" 0 git shared update --peers
expect_eq "update --peers: B ha committato a3" \
	"$(git -C ../B show HEAD:f.h)" a3

prova "branch -a" 0 git shared branch f.h -a dev
prova "branch --default -a -c" 0 git shared branch f.h --default -a rel -c
prova "mv -c" 0 git shared mv -c f.h g.h

prova "status" 0 git shared status
prova "status --porcelain" 0 git shared status --porcelain
prova "status --peers" 0 git shared status --peers
prova "log" 0 git shared log g.h
prova "log --porcelain" 0 git shared log --porcelain g.h
prova "verify" 0 git shared verify
prova "-h, come git" 129 git shared -h
prova "comando sconosciuto, su stderr" 129 git shared stauts
prova "lang" 0 git shared lang

# .gitshared in LF anche nei commit
for r in A B; do
	expect_eq "$r: .gitshared in HEAD senza CR" \
		"$(git -C "$TRASH/$r" cat-file blob HEAD:.gitshared | tr -cd '\r' | wc -c | tr -d ' ')" 0
done

done_testing
