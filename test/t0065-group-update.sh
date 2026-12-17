#!/bin/sh
# t0065-group-update.sh - git shared group update (D-155): ogni membro
# esattamente alla versione del gruppo, anche indietro, tutti o nessuno. E i
# comandi dei file danno la stessa uscita con e senza un gruppo (D-156).

. "$(dirname "$0")/lib.sh"

G=can.group
git config --global shared.heir false

porc() {
	git -C "$TRASH/$1" shared group status --porcelain
}
gstate() {
	porc "$1" | sed -n 's/^group [0-9a-f]* \([^ ]*\) .*/\1/p' | sed -n 1p
}
# stato <repo> <path>: lo stato del file in status --porcelain
stato() {
	git -C "$TRASH/$1" shared status --porcelain 2>/dev/null |
		sed -n "s|^file [^ ]* \([^ ]*\) [^ ]* $2\$|\1|p"
}
tip() { # <repo> <nome>
	git -C "$TRASH/$1" rev-parse "refs/shared/$(git -C "$TRASH/$1" config -f .gitshared "shared.$2.id")"
}
base() { # <repo> <nome>
	git -C "$TRASH/$1" config --blob HEAD:.gitshared "shared.$2.base"
}
pulita() {
	git -C "$TRASH/$1" status --porcelain
}
conta() { # <repo>: i commit
	git -C "$TRASH/$1" rev-list --count HEAD
}

make_repo A
cd "$TRASH/A" || exit 1
mkdir lib
put lib/can.h h1
put lib/can.c c1
run git shared group update
expect_rc "nessun gruppo: codice 1" 1
expect_err "nessun gruppo: lo dice" "no group in this repository"
run git shared group update a b
expect_rc "troppi argomenti: codice 129" 129
run git shared group update --label x
expect_rc "opzione di un altro comando: codice 129" 129
git shared set -c lib/can.h >/dev/null
git shared set -c lib/can.c >/dev/null
git shared group create lib/$G lib/can.h lib/can.c >/dev/null
run git shared group update
expect_err "gruppo non ancora committato" "created or linked but not committed yet"
git commit -q -m gruppo
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/lib/can.h can.h >/dev/null
git shared link -c ../A/lib/$G $G >/dev/null
# nessuna repo del gruppo ha il membro (A spostata): non si puo' collegare.
# Quando c'e', lo collega update (t0066)
mv "$TRASH/A" "$TRASH/A.via"
run git shared group update
expect_rc "membro non collegato: codice 1" 1
expect_err "membro non collegato: lo dice" "can.c: member of the group, not linked in this repository, nor in"
expect_err "membro non collegato: niente di fatto" "no file was changed"
mv "$TRASH/A.via" "$TRASH/A"
git shared link -c ../A/lib/can.c can.c >/dev/null
run git shared group update -c
expect_rc "gia' allineato: codice 0" 0
expect_eq "gia' allineato: una riga" "$OUT" "can.group: every file is at the version of the group"
H1=$(tip A can.h)

# --- avanti: il file del gruppo e i membri, un commit solo -----------------------------------
cd "$TRASH/A" || exit 1
put lib/can.h h2
put lib/can.c c2
git shared publish >/dev/null
git shared group publish -c --label v2 >/dev/null
H2=$(tip A can.h)
C2=$(tip A can.c)
put lib/can.h h3
git shared publish >/dev/null
H3=$(tip A can.h)
cd "$TRASH/B" || exit 1
N=$(conta B)
run git shared group status
expect_out "status: il comando da lanciare" "'git shared group update can.group' takes the new version of the group"
run git shared group publish
expect_err "publish sopra una versione nuova: il comando" "take it with 'git shared group update can.group'"
run git shared group update -c
expect_rc "avanti: codice 0" 0
expect_out "avanti: dice la versione" "can.group: the files are at the version of the group v2, committed:"
expect_out "avanti: il membro" "can.h: $(printf '%.7s' "$H1") -> $(printf '%.7s' "$H2")"
expect_no_out "avanti: nessuno torna indietro" "back to an older version"
expect_eq "avanti: la versione del gruppo, non l'ultima" "$(cat can.h)" h2
expect_eq "avanti: can.c" "$(cat can.c)" c2
expect_eq "avanti: aligned" "$(gstate B)" aligned
expect_eq "avanti: un commit solo" "$(conta B)" $((N + 1))
expect_eq "avanti: il messaggio" "$(git log -1 --format=%s)" "Update the group can.group: v2"
expect_eq "avanti: niente di sospeso" "$(pulita B)" ""
expect_eq "avanti: can.h ha il segno" "$(base B can.h)" "$H2 pinned $H3"
expect_eq "avanti: can.c no" "$(base B can.c)" "$C2"
run git shared group update -c
expect_eq "rilanciato: niente da fare" "$(conta B)" $((N + 1))

# --- indietro, anche in chi ha pubblicato la versione nuova (E5) --------------------------------
cd "$TRASH/A" || exit 1
expect_eq "A e' oltre il gruppo" "$(gstate A)" not-aligned
cd lib || exit 1
run git shared group update -c
cd ..
expect_rc "indietro: codice 0" 0
expect_out "indietro: lo dice" "lib/can.h: $(printf '%.7s' "$H3") -> $(printf '%.7s' "$H2"), back to an older version"
expect_eq "indietro: il contenuto" "$(cat lib/can.h)" h2
expect_eq "indietro: aligned" "$(gstate A)" aligned
expect_eq "indietro: non e' da pubblicare" "$(stato A lib/can.h)" to-apply
git shared publish >/dev/null 2>&1
expect_eq "indietro: publish non annulla h3" "$(tip A can.h)" "$H3"
git shared update -c >/dev/null
expect_eq "update del file: di nuovo oltre il gruppo (E4)" "$(gstate A)" not-aligned

# --- senza -c: in staging ---------------------------------------------------------------------
run git shared group update
expect_rc "senza -c: codice 0" 0
expect_out "senza -c: lo dice" "Commit to confirm"
expect_eq "senza -c: file e base in staging" "$(pulita A)" "M  .gitshared
M  lib/can.h"
run git shared group update -m "a v2"
expect_rc "senza -c, poi -m: codice 0" 0
expect_eq "senza -c, poi -m: committato" "$(git log -1 --format=%s)" "a v2"
expect_eq "senza -c, poi -m: niente di sospeso" "$(pulita A)" ""

# --- tutti o nessuno -----------------------------------------------------------------------------
git shared update -c >/dev/null
put lib/can.c c4
git shared publish >/dev/null
git shared group publish -c --label v4 >/dev/null
cd "$TRASH/B" || exit 1
git shared status >/dev/null
printf 'mio\n' >>can.c
run git shared group update -c
expect_rc "modifica locale: codice 1" 1
expect_err "modifica locale: lo dice" "'can.c' has local changes"
expect_err "modifica locale: niente di fatto" "no file was changed"
expect_eq "modifica locale: can.h non si muove" "$(cat can.h)" h2
expect_eq "modifica locale: solo quella" "$(pulita B)" " M can.c"
git commit -q -a -m mio 2>/dev/null
N=$(conta B)
run git shared group update -c
expect_rc "modifica non pubblicata: codice 1" 1
expect_err "modifica non pubblicata: lo dice" "can.c: the last commit has changes that are not published"
expect_eq "modifica non pubblicata: nessun commit" "$(conta B)" "$N"
expect_eq "modifica non pubblicata: niente di toccato" "$(pulita B)" ""
run git shared group update -f -c
expect_rc "-f: codice 0" 0
expect_eq "-f: alla versione del gruppo" "$(cat can.c)" c4
expect_eq "-f: aligned" "$(gstate B)" aligned

# un membro in conflitto
cd "$TRASH/A" || exit 1
put lib/can.c c5
git shared publish >/dev/null
git shared group publish -c --label v5 >/dev/null
cd "$TRASH/B" || exit 1
put can.c c5bis
git shared update can.c >/dev/null 2>&1
expect_eq "membro in conflitto" "$(stato B can.c)" merging
run git shared group update -c
expect_rc "membro in conflitto: codice 1" 1
expect_err "membro in conflitto: lo dice" "can.c: merge conflict"
git shared update --abort can.c >/dev/null 2>&1
git shared group update -f -c >/dev/null
expect_eq "abbandonato, con -f: aligned" "$(gstate B)" aligned

# il commit rifiutato da un hook: tutto in staging
cd "$TRASH/A" || exit 1
put lib/can.h h6
git shared publish >/dev/null
git shared group publish -c --label v6 >/dev/null
cd "$TRASH/B" || exit 1
mkdir -p .git/hooks
printf '#!/bin/sh\nexit 1\n' >.git/hooks/pre-commit
chmod +x .git/hooks/pre-commit
run git shared group update -c
expect_rc "hook: codice 1" 1
expect_err "hook: come rinunciare" "or give up with"
expect_no_out "hook: non dice committato" "committed"
rm .git/hooks/pre-commit
run git shared group update -c
expect_rc "hook tolto: codice 0" 0
expect_eq "hook tolto: aligned" "$(gstate B)" aligned
expect_eq "hook tolto: niente di sospeso" "$(pulita B)" ""

# --- la versione di un membro non ancora arrivata -------------------------------------------------
cd "$TRASH/A" || exit 1
put lib/can.h h7
git shared publish >/dev/null
git shared group publish -c --label v7 >/dev/null
cd "$TRASH/B" || exit 1
# l'avviso di can.h si perde: lo ritrova --scan, che group update aggiunge
rm -rf ".git/shared/inbox/$(shared_id can.h)"
run git shared group update -c
expect_rc "avviso perso: codice 0" 0
expect_eq "avviso perso: ricevuta" "$(cat can.h)" h7
# non e' da nessuna parte: la sorgente non risponde
cd "$TRASH/A" || exit 1
put lib/can.h h8
git shared publish >/dev/null
git shared group publish -c --label v8 >/dev/null
cd "$TRASH/B" || exit 1
rm -rf ".git/shared/inbox/$(shared_id can.h)"
git shared status >/dev/null 2>&1
mv "$TRASH/A" "$TRASH/A-via"
run git shared group update -c
expect_rc "non ricevuta: codice 1" 1
expect_err "non ricevuta: lo dice" "declared by the group, has not been received"
expect_eq "non ricevuta: niente di toccato" "$(pulita B)" ""
expect_eq "non ricevuta: can.h non si muove" "$(cat can.h)" h7
mv "$TRASH/A-via" "$TRASH/A"
git shared group update -c >/dev/null 2>&1
expect_eq "tornata la sorgente: aligned" "$(gstate B)" aligned

# --- dichiarazioni non valide ---------------------------------------------------------------------
cd "$TRASH/A" || exit 1
V=$(tip A can.h)
filtra lib/$G sed "s/$V/$(git rev-parse "$V^")/"
git commit -q -a -m "a mano" 2>/dev/null
run git shared group update -c
expect_rc "cambiato a mano: codice 1" 1
expect_err "cambiato a mano: lo dice" "nobody declared these versions"
git shared publish lib/$G >/dev/null
cd "$TRASH/B" || exit 1
run git shared group update -c
expect_rc "cambiato a mano altrove: codice 1" 1
expect_err "cambiato a mano altrove: lo dice" "nobody declared these versions"
expect_eq "cambiato a mano altrove: il file del gruppo resta" "$(pulita B)" ""
cd "$TRASH/A" || exit 1
git shared group publish -c --label v9 >/dev/null
cd "$TRASH/B" || exit 1
run git shared group update -c
expect_rc "dichiarata: codice 0" 0
expect_out "solo il file del gruppo: si committa" "version of the group v9, committed"

# una versione del gruppo dichiarata qui e non ancora pubblicata
git shared update --to "$H2" -c can.h >/dev/null
git shared group publish --label mia >/dev/null
run git shared group update
expect_rc "dichiarata e non committata: codice 1" 1
git commit -q -m mia 2>/dev/null
git shared update -c can.h >/dev/null
run git shared group update -c
expect_rc "dichiarata e non pubblicata: codice 0" 0
expect_eq "dichiarata e non pubblicata: vale quella di qui" "$(cat can.h)" h2
expect_eq "dichiarata e non pubblicata: il gruppo e' quello" "$(grep '^label' $G)" "label mia"

# due versioni del gruppo in parallelo
cd "$TRASH/A" || exit 1
git shared group publish -c --label daA >/dev/null
cd "$TRASH/B" || exit 1
run git shared group update -c
expect_rc "in parallelo: codice 1" 1
expect_err "in parallelo: lo dice" "published in parallel"
git shared update $G >/dev/null 2>&1
run git shared group update -c
expect_err "in conflitto: lo dice" "'git shared group status can.group' says how to choose"
git shared update --theirs -c $G >/dev/null
git shared group update -c >/dev/null
expect_eq "scelta una: aligned" "$(gstate B)" aligned

# --- un membro tolto dal gruppo -------------------------------------------------------------------
# group rm non c'e' ancora: la versione nuova si scrive con create in un'altra repo
cd "$TRASH/A" || exit 1
{
	echo "# git-shared group 1"
	grep 'can.c$' lib/$G >"$TRASH/righe"
	echo "check $(git hash-object --stdin <"$TRASH/righe")"
	cat "$TRASH/righe"
} >"$TRASH/nuovo"
cp "$TRASH/nuovo" lib/$G
git commit -q -a -m "senza can.h" 2>/dev/null
git shared publish lib/$G >/dev/null
cd "$TRASH/B" || exit 1
H=$(cat can.h)
run git shared group update -c
expect_rc "membro tolto: codice 0" 0
expect_out "membro tolto: lo dice" "can.h: no longer in the group, left as it is"
expect_eq "membro tolto: il file resta" "$(cat can.h)" "$H"

# --- i comandi dei file sono gli stessi con e senza gruppo ----------------------------------------
# scenario <cartella> <si|no>: due repo con f.h, e un gruppo se si; l'uscita
# dei comandi sul file, senza oid
scenario() {
	mkdir "$TRASH/$1"
	for r in X Y; do
		git init -q -b main "$TRASH/$1/$r"
	done
	cd "$TRASH/$1/X" || exit 1
	put f.h uno
	git shared set -c f.h >/dev/null 2>&1
	cd ../Y || exit 1
	put o.txt o
	git shared link -c ../X/f.h >/dev/null 2>&1
	cd ../X || exit 1
	if [ "$2" = si ]; then
		git shared group create -c f.group f.h >/dev/null 2>&1
		(cd ../Y && git shared link -c ../X/f.group) >/dev/null 2>&1
	fi
	{
		put f.h due
		git shared publish f.h
		[ "$2" = no ] || git shared group publish -c >/dev/null 2>&1
		put f.h tre
		git shared publish f.h
		cd ../Y || exit 1
		git shared status --porcelain | grep "$(shared_id f.h)"
		git shared update -c f.h
		echo "rc $?"
		git shared update --to "$(git rev-parse "refs/shared/$(shared_id f.h)^")" -c f.h
		git shared status --porcelain | grep "$(shared_id f.h)"
		git shared publish f.h
		echo "rc $?"
		git shared update -c f.h
		put f.h quattro
		git shared publish f.h
		git shared status --peers --porcelain | grep "$(shared_id f.h)"
		cd ../X || exit 1
		git shared update f.h
		git shared log f.h
		git commit -q -m quattro
		git shared verify f.h
	} 2>&1 | sed -e "s|$1|DIR|g" -e 's/[0-9a-f]\{7,64\}/OID/g' -e 's/[0-9-]\{10\} [0-9:]*/DATA/g' -e 's/ [0-9]\{10\}/ ORA/g'
}
scenario soli no >"$TRASH/soli.txt"
scenario gruppo si >"$TRASH/gruppo.txt"
expect_eq "comandi dei file: l'uscita e' quella senza gruppo" "$(cat "$TRASH/gruppo.txt")" "$(cat "$TRASH/soli.txt")"
expect_eq "comandi dei file: lo scenario ha girato" "$(grep -c '^rc' "$TRASH/soli.txt")" 2

# --- SHA-256, path con spazi, piu' gruppi ------------------------------------------------------------
git init -q -b main --object-format=sha256 "$TRASH/S"
cd "$TRASH/S" || exit 1
mkdir "con spazi"
put "con spazi/a.h" a1
put "con spazi/b.h" b1
git shared set -c "con spazi/a.h" >/dev/null
git shared set -c "con spazi/b.h" >/dev/null
git shared group create -c "con spazi/s.group" "con spazi/a.h" "con spazi/b.h" >/dev/null
put "con spazi/a.h" a2
put "con spazi/b.h" b2
git shared publish >/dev/null
run git shared group update -c
expect_rc "SHA-256, spazi: codice 0" 0
expect_eq "SHA-256, spazi: a.h" "$(cat "con spazi/a.h")" a1
expect_eq "SHA-256, spazi: b.h" "$(cat "con spazi/b.h")" b1
expect_eq "SHA-256, spazi: aligned" "$(gstate S)" aligned
git shared group create -c altro.group "con spazi/a.h" >/dev/null
run git shared group update
expect_rc "due gruppi: codice 1" 1
expect_err "due gruppi: chiede quale" "more than one group"
run git shared group update altro.group
expect_rc "due gruppi, quello indicato: codice 0" 0

done_testing
