#!/bin/sh
# t0067-group-add.sh - git shared group add e rm (D-163): una versione nuova
# del gruppo con l'elenco dei membri cambiato.

. "$(dirname "$0")/lib.sh"

G=can.group
git config --global shared.heir false

# gruppo <repo>: lo stato del gruppo e dei membri, su una riga
gruppo() {
	git -C "$TRASH/$1" shared group status --porcelain 2>/dev/null |
		sed -n 's/^group [0-9a-f]* \([^ ]*\) .*/\1/p; s/^member [0-9a-f]* [0-9a-f]* \([^ ]*\) .*/\1/p' |
		sort | tr '\n' ' '
}
# membri <file del gruppo>: i path, in ordine
membri() {
	sed -n 's/^member [0-9a-f]* [0-9a-f]* [0-9a-f]* [0-9a-f]* //p' "$1" | sort | tr '\n' ' '
}
# versione <file del gruppo> <path>
versione() {
	sed -n "s|^member [0-9a-f]* [0-9a-f]* \([0-9a-f]*\) [0-9a-f]* $2\$|\1|p" "$1"
}
tip() { # <repo> <nome>
	git -C "$TRASH/$1" rev-parse "refs/shared/$(git -C "$TRASH/$1" config -f .gitshared "shared.$2.id")"
}
pulita() {
	git -C "$TRASH/$1" status --porcelain
}

make_repo A
cd "$TRASH/A" || exit 1
mkdir -p lib/src fuori
put lib/can.h h1
put lib/src/can.c c1
put lib/tx.h t1
put lib/rx.h r1
put fuori/x.h x1
put lib/solo.h s1
for f in lib/can.h lib/src/can.c lib/tx.h lib/rx.h fuori/x.h; do
	git shared set -c $f >/dev/null
done
git shared group create -c lib/$G lib/can.h lib/src/can.c >/dev/null
git shared group publish -c --label v1 --note prova >/dev/null 2>&1
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared group link -c ../A/lib/$G >/dev/null

# --- uso ed errori: niente scritto ----------------------------------------------------------
cd "$TRASH/A" || exit 1
H0=$(git rev-parse HEAD)
run git shared group add lib/$G
expect_rc "add senza file: codice 129" 129
run git shared group rm lib/$G
expect_rc "rm senza file: codice 129" 129
run git shared group add -f lib/$G lib/tx.h
expect_rc "opzione di un altro comando: codice 129" 129
run git shared group add -c lib/tx.h lib/rx.h
expect_rc "il primo non e' un gruppo: codice 1" 1
expect_err "il primo non e' un gruppo: lo dice" "'lib/tx.h' is not a group file"
run git shared group add -c lib/$G lib/tx.h lib/solo.h fuori/x.h lib/can.h lib/$G
expect_rc "add sbagliato: codice 1" 1
expect_err "add: un file non shared" "'lib/solo.h' is not a shared file"
expect_err "add: un file fuori dalla cartella" "'fuori/x.h' is outside the folder of the group file"
expect_err "add: un file che c'e' gia'" "'lib/can.h' is already in the group"
expect_err "add: il file del gruppo" "'lib/can.group' is the group file itself"
run git shared group add -c lib/$G lib/tx.h lib/tx.h
expect_err "add: due volte lo stesso" "'lib/tx.h' is already in the group, or is given twice"
run git shared group rm -c lib/$G lib/can.h lib/tx.h
expect_rc "rm di un file che non e' un membro: codice 1" 1
expect_err "rm di un file che non e' un membro: lo dice" "'lib/tx.h' is not in the group"
run git shared group rm -c lib/$G lib/can.h lib/src/can.c
expect_rc "rm di tutti: codice 1" 1
expect_err "rm di tutti: lo dice" "a group needs at least one file"
expect_eq "errori: nessun commit" "$(git rev-parse HEAD)" "$H0"
expect_eq "errori: niente di scritto" "$(pulita A)" ""

# --- add in un passo ------------------------------------------------------------------------
T0=$(tip A $G)
run git shared group add -c --label v2 lib/$G lib/tx.h
expect_rc "add -c: codice 0" 0
expect_out "add -c: il membro nuovo" "    tx.h: $(printf %.7s "$(tip A tx.h)"), new in the group"
expect_out "add -c: pubblicata" "lib/can.group: new version created"
expect_eq "add -c: i membri" "$(membri lib/$G)" "can.h src/can.c tx.h "
expect_eq "add -c: il messaggio" "$(git log -1 --format=%s)" "Add tx.h to the group lib/can.group: v2"
expect_eq "add -c: il commit ha solo il file del gruppo" \
	"$(git show --format= --name-only HEAD)" lib/$G
expect_eq "add -c: la versione nasce da quella di prima" "$(git rev-parse "$(tip A $G)^")" "$T0"
expect_eq "add -c: label e nota nuove" "$(sed -n '/^label/p; /^note/p' lib/$G)" "label v2"
expect_eq "add -c: allineato" "$(gruppo A)" "aligned aligned aligned aligned "
cd "$TRASH/B" || exit 1
git shared group update -c >/dev/null 2>&1
expect_eq "chi riceve collega il membro nuovo" "$(cat lib/tx.h)" t1
expect_eq "chi riceve: allineato" "$(gruppo B)" "aligned aligned aligned aligned "

# --- gli altri membri entrano alla versione che hanno qui, e lo dice ------------------------
cd "$TRASH/A" || exit 1
echo h2 >lib/can.h
run git shared group add -c lib/$G lib/rx.h
expect_rc "un altro membro non committato: codice 1" 1
expect_err "un altro membro non committato: lo dice" "lib/can.h: changes not committed"
expect_eq "un altro membro non committato: niente di scritto" "$(pulita A)" " M lib/can.h"
git commit -q -a -m "lib/can.h: h2" 2>/dev/null
H1=$(versione lib/$G can.h)
# da una sottocartella, in due passi
cd lib || exit 1
run git shared group add $G rx.h
expect_rc "add in due passi: codice 0" 0
expect_out "add in due passi: il membro nuovo" "rx.h: "
expect_eq "add in due passi: can.h pubblicato da add" \
	"$(git shared status --porcelain | grep -c 'aligned active lib/can.h')" 1
expect_out "add in due passi: can.h va avanti" \
	"can.h: $(printf %.7s "$H1") -> $(printf %.7s "$(tip A can.h)")"
expect_out "add in due passi: committare" "Commit it, then run 'git shared group publish can.group' to send it"
expect_eq "add in due passi: in staging" "$(pulita A)" "M  lib/can.group"
# senza commit, un'altra modifica si somma
run git shared group rm $G tx.h
expect_out "rm dopo add: i due insieme" "tx.h: no longer in the group"
expect_out "rm dopo add: quello di prima resta" "rx.h: "
expect_eq "rm dopo add: i membri" "$(membri $G)" "can.h rx.h src/can.c "
git commit -q -m "rx al posto di tx" 2>/dev/null
run git shared group publish
expect_out "poi publish la invia" "new version created"
expect_eq "poi: allineato" "$(gruppo A)" "aligned aligned aligned aligned "
cd "$TRASH/B" || exit 1
run git shared group update -c
expect_out "chi riceve: tx.h resta, e lo dice" "lib/tx.h: no longer in the group, left as it is"
expect_eq "chi riceve: rx.h" "$(cat lib/rx.h)" r1
expect_eq "chi riceve: tx.h c'e' ancora" "$(cat lib/tx.h)" t1

# --- rm ---------------------------------------------------------------------------------------
# add e rm dello stesso file: si torna alla versione di HEAD, label compresa
cd "$TRASH/A" || exit 1
git shared group publish -c --label v3 >/dev/null 2>&1
git shared group add lib/$G lib/tx.h >/dev/null
run git shared group rm lib/$G lib/tx.h
expect_rc "add e poi rm: codice 0" 0
expect_eq "add e poi rm: niente da committare" "$(pulita A)" ""
expect_eq "add e poi rm: la label resta" "$(grep '^label' lib/$G)" "label v3"
# un membro che qui non e' piu' collegato
git shared unlink -c lib/rx.h >/dev/null 2>&1
git rm -q lib/rx.h
git commit -q -m "via rx.h"
run git shared group rm -c --note "rx.h non serve" lib/$G lib/rx.h
expect_rc "rm di un membro scollegato: codice 0" 0
expect_eq "rm di un membro scollegato: i membri" "$(membri lib/$G)" "can.h src/can.c "
expect_eq "rm di un membro scollegato: la nota" "$(grep '^note' lib/$G)" "note rx.h non serve"
expect_eq "rm: il messaggio" "$(git log -1 --format=%s)" "Remove rx.h from the group lib/can.group"
expect_eq "rm: allineato" "$(gruppo A)" "aligned aligned aligned "
# un membro che qui sta a un altro path si nomina con quello, o con quello
# del gruppo se li' non c'e' un altro file shared
make_repo D
cd "$TRASH/D" || exit 1
put o.txt o
git shared link -c ../A/lib/can.h include/can.h >/dev/null
git shared group link -c ../A/lib/$G >/dev/null
run git shared group rm lib/$G lib/can.h
expect_out "un altro path: con quello del gruppo" "can.h: no longer in the group"
git checkout -q HEAD -- lib/$G
run git shared group rm -c -m "via can.h" lib/$G include/can.h
expect_rc "un altro path: codice 0" 0
expect_eq "un altro path: i membri" "$(membri lib/$G)" "src/can.c "
expect_eq "un altro path: -m" "$(git log -1 --format=%s)" "via can.h"

# --- due versioni in parallelo, una con un membro in piu' -------------------------------------
cd "$TRASH/A" || exit 1
rm -rf ".git/shared/inbox/$(shared_id $G)"
git shared group add -c lib/$G lib/tx.h >/dev/null 2>&1
cd "$TRASH/D" || exit 1
git shared update --scan -c lib/$G >/dev/null 2>&1
run git shared group add -c lib/$G include/can.h
expect_rc "in parallelo: codice 1" 1
expect_err "in parallelo: prima si sceglie" "two versions of the group in parallel"

done_testing
