#!/bin/sh
# t0064-update-to.sh - git shared update --to <versione> (D-159) e il segno
# "pinned" nella base di .gitshared (D-160).
#
# Il caso che ha chiesto il segno: una repo pubblica v2 e v3 e torna a v2.
# Senza, il file tornato indietro sembra una modifica da pubblicare, e
# publish annulla v3 a tutti. Con il segno e' "da applicare".

. "$(dirname "$0")/lib.sh"

git config --global shared.heir false

# stato <repo> [<path>]: lo stato del file in status --porcelain
stato() {
	git -C "$TRASH/$1" shared status --porcelain 2>/dev/null |
		sed -n "s/^file [^ ]* \([^ ]*\) [^ ]* ${2:-f.h}\$/\1/p"
}
base_wt() {
	git -C "$TRASH/$1" config -f .gitshared "shared.${2:-f.h}.base"
}
base_head() {
	git -C "$TRASH/$1" config --blob HEAD:.gitshared "shared.${2:-f.h}.base"
}
tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/${2:-$ID}"
}
# pubblica <repo> <riga>: aggiunge la riga in fondo a f.h, commit e publish
pubblica() {
	cd "$TRASH/$1" || exit 1
	printf '%s\n' "$2" >>f.h
	git commit -q -a -m "f.h: $2"
	git shared publish >/dev/null 2>&1
}
ultima() {
	tail -n 1 "$TRASH/$1/${2:-f.h}"
}
pulita() {
	git -C "$TRASH/$1" status --porcelain
}
corto() {
	git -C "$TRASH/A" rev-parse --short=7 "$1"
}

make_repo A
cd "$TRASH/A" || exit 1
seq 1 20 >f.h
git add f.h
git commit -q -m init
git shared set -c f.h >/dev/null 2>&1
git shared status >/dev/null 2>&1
ID=$(shared_id f.h)
make_repo B
cd "$TRASH/B" || exit 1
git commit -q --allow-empty -m init
git shared link -c "$TRASH/A/f.h" >/dev/null 2>&1
V1=$(tip A)
pubblica A v2
V2=$(tip A)
pubblica A v3
V3=$(tip A)
(cd "$TRASH/B" && git shared update -c) >/dev/null 2>&1

# --- chi ha pubblicato v2 e v3 torna a v2 ------------------------------------------
cd "$TRASH/A" || exit 1
run git shared update --to "$(corto "$V2")" -c
expect_rc "ritorno: riesce" 0
expect_out "ritorno: dice la versione" "f.h: now at version $(corto "$V2"), committed."
expect_out "ritorno: dice l'ultima" "the latest version is $(corto "$V3")"
expect_eq "ritorno: il contenuto" "$(ultima A)" v2
expect_eq "ritorno: la base con il segno" "$(base_head A)" "$V2 pinned $V3"
expect_eq "ritorno: niente di sospeso" "$(pulita A)" ""
expect_eq "ritorno: da applicare, non da pubblicare" "$(stato A)" to-apply
run git shared publish
expect_rc "ritorno: publish si ferma" 1
expect_eq "ritorno: la catena e' la stessa" "$(tip A)" "$V3"
run git shared status
expect_out "ritorno: status dice perche'" \
	"kept at version $(corto "$V2") with 'git shared update --to'"
run git shared status --porcelain
expect_out "ritorno: status --porcelain" "pinned $ID $V2"
expect_eq "ritorno: la base di compare e' v2" \
	"$(git shared compare --porcelain f.h base latest | sed -n 's/^version \([^ ]*\) .*/\1/p' | head -n 1)" "$V2"
run git shared update --to "$V2" -c
expect_rc "ritorno ripetuto: riesce" 0
expect_out "ritorno ripetuto: lo dice" "f.h: already at version $(corto "$V2")"
expect_eq "ritorno ripetuto: niente di nuovo" "$(pulita A)" ""

# update --peers da B non toglie il file dalla versione scelta
cd "$TRASH/B" || exit 1
run git shared update --peers
expect_rc "peer: non e' un errore" 0
expect_out "peer: lo dice" "kept at an older version there"
expect_eq "peer: A resta a v2" "$(ultima A)" v2

# una versione nuova di B: A resta da applicare
pubblica B v4
V4=$(tip B)
expect_eq "versione nuova: A da applicare" "$(stato A)" to-apply
cd "$TRASH/B" || exit 1
git shared update --peers >/dev/null 2>&1
expect_eq "versione nuova: --peers lascia A a v2" "$(ultima A)" v2

# l'hook di checkout non dice di fare update
cd "$TRASH/A" || exit 1
run git shared hook post-checkout HEAD HEAD 1
expect_no_err "hook: niente da dire su un ritorno voluto" "new version to apply"

# update riporta all'ultima e toglie il segno
run git shared update -c
expect_rc "update dopo: riesce" 0
expect_eq "update dopo: il contenuto" "$(ultima A)" v4
expect_eq "update dopo: la base senza segno" "$(base_head A)" "$V4"
expect_eq "update dopo: allineato" "$(stato A)" aligned
pubblica A v5
V5=$(tip A)
expect_eq "update dopo: si pubblica come prima" \
	"$(git rev-parse "$V5^")" "$V4"

# --- chi ha solo ricevuto --------------------------------------------------------------
cd "$TRASH/B" || exit 1
git shared update -c >/dev/null 2>&1
run git shared update --to "$V1" -c -m "B torna alla prima"
expect_rc "chi riceve: riesce" 0
expect_eq "chi riceve: il messaggio" "$(git log -1 --format=%s)" "B torna alla prima"
expect_eq "chi riceve: il contenuto" "$(ultima B)" 20
expect_eq "chi riceve: da applicare" "$(stato B)" to-apply
run git shared update --to latest -c
expect_rc "latest: riesce" 0
expect_eq "latest: la base senza segno" "$(base_head B)" "$V5"
expect_eq "latest: allineato" "$(stato B)" aligned

# --- una modifica sopra la versione vecchia: divergente -----------------------------------
cd "$TRASH/A" || exit 1
git shared update --to "$V2" -c >/dev/null 2>&1
sed 's/^1$/uno/' f.h >x && mv x f.h
git commit -q -a -m "modifica su v2"
expect_eq "modifica su v2: divergente" "$(stato A)" diverged
run git shared publish
expect_rc "modifica su v2: publish si ferma" 1
run git shared update --to "$V3"
expect_rc "modifica su v2: --to rifiuta" 1
expect_err "modifica su v2: lo dice" "f.h: the last commit has changes that are not published"
expect_eq "modifica su v2: niente di toccato" "$(pulita A)" ""
run git shared update -c
expect_rc "modifica su v2: si unisce" 0
expect_eq "modifica su v2: l'unione ha la modifica" "$(head -n 1 f.h)" uno
expect_eq "modifica su v2: e l'ultima versione" "$(ultima A)" v5
expect_eq "modifica su v2: segno tolto" "$(base_head A)" "$(tip A)"
git shared publish >/dev/null 2>&1

# --- --ours dopo un ritorno: la base resta scritta, conta la versione nata dopo ---------
V6=$(tip A)
git shared update --to "$V2" -c >/dev/null 2>&1
sed 's/^v2$/v2 mia/' f.h >x && mv x f.h
git commit -q -a -m "conflitto su v2"
git shared update >/dev/null 2>&1
expect_eq "--ours: c'e' un conflitto" "$(stato A)" merging
run git shared update --ours -c
expect_rc "--ours: riesce" 0
expect_eq "--ours: il segno e' ancora quello" "$(base_head A)" "$V2 pinned $V6"
expect_eq "--ours: il contenuto e' il mio" "$(ultima A)" "v2 mia"
git shared publish >/dev/null 2>&1
printf 'dopo\n' >>f.h
git commit -q -a -m "dopo"
expect_eq "--ours: la modifica dopo e' da pubblicare" "$(stato A)" to-publish
run git shared publish
expect_rc "--ours: e si pubblica" 0
(cd "$TRASH/B" && git shared update -c) >/dev/null 2>&1
expect_eq "--ours: B la riceve" "$(ultima B)" dopo
ULT=$(tip A)

# --- senza commit ---------------------------------------------------------------------
cd "$TRASH/A" || exit 1
run git shared update --to "$V3"
expect_rc "senza -c: riesce" 0
expect_out "senza -c: lo dice" "now at version $(corto "$V3"). Commit it to confirm."
expect_eq "senza -c: file e .gitshared in staging" "$(pulita A)" "M  .gitshared
M  f.h"
run git shared update --to "$V2"
expect_rc "senza -c: poi un'altra versione, senza -f" 0
expect_eq "senza -c: il contenuto" "$(ultima A)" v2
run git shared update
expect_rc "senza -c: update torna all'ultima" 0
expect_eq "senza -c: come HEAD, base compresa" "$(pulita A)" ""
git shared update --to "$V2" >/dev/null 2>&1
run git shared update --to latest
expect_rc "senza -c: --to latest torna a HEAD" 0
expect_eq "senza -c: --to latest, come HEAD" "$(pulita A)" ""
git shared update --to "$V2" >/dev/null 2>&1
git commit -q -m "a mano"
expect_eq "senza -c: commit a mano, da applicare" "$(stato A)" to-apply
git shared update -c >/dev/null 2>&1

# il commit rifiutato da un hook: tutto in staging, e si rinuncia (B-62)
mkdir -p .git/hooks
printf '#!/bin/sh\nexit 1\n' >.git/hooks/pre-commit
chmod +x .git/hooks/pre-commit
run git shared update --to "$V2" -c
expect_rc "hook: errore" 1
expect_err "hook: dice come rinunciare" "or give up with"
expect_eq "hook: in staging" "$(pulita A)" "M  .gitshared
M  f.h"
rm .git/hooks/pre-commit
git restore -s HEAD -SW -- f.h .gitshared
expect_eq "hook: rinuncia, allineato" "$(stato A)" aligned

# --- revert fatto con git: --to mette solo la base -------------------------------------
git show "$V2:content" >f.h
git commit -q -a -m "torno a mano"
expect_eq "revert: da pubblicare" "$(stato A)" to-publish
run git shared update --to "$V2" -c
expect_rc "revert: riesce" 0
expect_eq "revert: ora e' voluto" "$(stato A)" to-apply
expect_eq "revert: solo .gitshared nel commit" \
	"$(git diff --name-only HEAD~1 HEAD)" .gitshared
git shared update -c >/dev/null 2>&1

# --- il segno tolto a mano: publish non si fida della base (controllo 2) ---------------
git shared update --to "$V2" -c >/dev/null 2>&1
git config -f .gitshared shared.f.h.base "$ULT"
git commit -q -m "base a mano" -- .gitshared
run git shared publish
expect_rc "segno tolto a mano: publish rifiuta" 1
expect_err "segno tolto a mano: lo dice" "never in this file's history"
expect_eq "segno tolto a mano: la catena e' la stessa" "$(tip A)" "$ULT"
git reset -q --hard HEAD~1
git shared update -c >/dev/null 2>&1
expect_eq "segno: di nuovo allineato" "$(stato A)" aligned

# --- cio' che rifiuta -------------------------------------------------------------------
printf 'locale\n' >>f.h
run git shared update --to "$V2"
expect_rc "modifica locale: rifiuta" 1
expect_err "modifica locale: lo dice" "'f.h' has local changes"
expect_eq "modifica locale: resta" "$(ultima A)" locale
run git shared update --to "$V2" -f
expect_rc "modifica locale: con -f riesce" 0
expect_out "modifica locale: dice che l'ha buttata" "f.h: local changes discarded (-f)"
expect_eq "modifica locale: il contenuto" "$(ultima A)" v2
git restore -s HEAD -SW -- f.h .gitshared
run git shared update --to "$(git rev-parse HEAD)"
expect_rc "un commit che non e' una versione: rifiuta" 1
expect_err "un commit che non e' una versione: lo dice" "is not a version of f.h"
run git shared update --to zzz
expect_rc "un nome qualunque: rifiuta" 1
run git shared update --to
expect_rc "senza versione: uso" 129
for opt in --peers --ours --theirs --abort; do
	run git shared update --to "$V2" "$opt"
	expect_rc "con $opt: uso" 129
done
run git shared update --to - f.h
expect_rc "da stdin con un path: uso" 129
expect_eq "rifiuti: niente di toccato" "$(pulita A)" ""

# --- un'altra repo ------------------------------------------------------------------------
run git shared update --to "$V3" -c ../B f.h
expect_rc "altra repo: riesce" 0
expect_eq "altra repo: il contenuto" "$(ultima B)" v3
(cd "$TRASH/B" && git shared update -c) >/dev/null 2>&1

# --- piu' file da stdin, tutti o nessuno -----------------------------------------------
mkdir -p "dir con spazi"
printf 'g1\n' >"dir con spazi/g.h"
git add .
git commit -q -m g
git shared set -c "dir con spazi/g.h" >/dev/null 2>&1
git shared status >/dev/null 2>&1
IDG=$(shared_id g.h)
G1=$(tip A "$IDG")
printf 'g2\n' >>"dir con spazi/g.h"
git commit -q -a -m g2
git shared publish >/dev/null 2>&1
G2=$(tip A "$IDG")
run git shared update --to "$V2"
expect_rc "due file, nessun path: chiede quale" 1
PRIMA=$(git rev-parse HEAD)
printf '%s f.h\n%s dir con spazi/g.h\n' "$V2" 0123456789 >../righe
run git shared update --to - -c <../righe
expect_rc "stdin: una riga sbagliata" 1
expect_err "stdin: dice che non ha toccato niente" "no file was changed"
expect_eq "stdin: f.h non e' cambiato" "$(ultima A)" dopo
expect_eq "stdin: niente di sospeso" "$(pulita A)" ""
expect_eq "stdin: nessun commit" "$(git rev-parse HEAD)" "$PRIMA"
printf '%s f.h\n%s f.h\n' "$V2" "$V3" >../righe
run git shared update --to - <../righe
expect_rc "stdin: lo stesso file due volte" 1
expect_err "stdin: lo dice" "f.h: named more than once"
printf 'solouna\n' >../righe
run git shared update --to - <../righe
expect_rc "stdin: riga senza file" 1
printf '%s f.h\n\n%s %s\n' "$V2" "$G1" "$IDG" >../righe
run git shared update --to - -c <../righe
expect_rc "stdin: path e id" 0
expect_eq "stdin: f.h" "$(ultima A)" v2
expect_eq "stdin: g.h" "$(ultima A "dir con spazi/g.h")" g1
expect_eq "stdin: un commit solo" "$(git rev-parse HEAD~1)" "$PRIMA"
expect_eq "stdin: la base di g.h" "$(base_head A g.h)" "$G1 pinned $G2"
expect_eq "stdin: niente di sospeso dopo" "$(pulita A)" ""
run git shared update --to - -c </dev/null
expect_rc "stdin vuoto: niente da fare" 0
git shared update -c >/dev/null 2>&1
expect_eq "stdin: update riporta f.h" "$(stato A)" aligned
expect_eq "stdin: update riporta g.h" "$(stato A "dir con spazi\/g.h")" aligned

# --- verify --base: avviso, errore con --strict ------------------------------------------
mkdir "$TRASH/srv"
git init -q --bare -b main "$TRASH/srv/A.git"
git remote add origin "$TRASH/srv/A.git"
git push -q origin main
git shared push origin f.h >/dev/null 2>&1
git commit -q -a -m nascita
git switch -q -c indietro
git shared update --to "$V2" -c f.h >/dev/null 2>&1
run git shared verify --base main f.h
expect_rc "verify: un ritorno voluto non e' rosso" 0
expect_err "verify: avvisa" "f.h: taken back on purpose"
run git shared verify --strict --base main f.h
expect_rc "verify --strict: rosso" 1
git config -f .gitshared shared.f.h.base "$V2"
git commit -q -m "senza segno" -- .gitshared
run git shared verify --base main f.h
expect_rc "verify: senza segno resta rosso" 1
expect_err "verify: senza segno lo dice" "went back from"

# link --to da un remoto: la versione precedente, con il segno
make_repo L4
cd "$TRASH/L4" || exit 1
put o.txt o
run git shared link --to "$V2" -c "$TRASH/srv/A.git" f.h
expect_rc "link --to da un URL: codice 0" 0
expect_eq "link --to da un URL: il contenuto" "$(ultima L4)" v2
expect_eq "link --to da un URL: la base con il segno" "$(base_head L4)" "$V2 pinned $(tip L4)"
expect_eq "link --to da un URL: da applicare" "$(stato L4)" to-apply
cd "$TRASH/A" || exit 1

# un segno scritto male non vale
git config -f .gitshared shared.f.h.base "$V2 pinned zzz"
git commit -q -m "segno rotto" -- .gitshared
expect_eq "segno rotto: incoerente" "$(stato A)" inconsistent

# --- link --to (D-161): il file entra gia' a una versione precedente ----------------------
make_repo L
cd "$TRASH/L" || exit 1
put o.txt o
run git shared link --to "$V2" -c ../A/f.h
expect_rc "link --to: codice 0" 0
expect_eq "link --to: il contenuto" "$(ultima L)" v2
expect_eq "link --to: la base con il segno" "$(base_head L)" "$V2 pinned $(tip L)"
expect_eq "link --to: da applicare" "$(stato L)" to-apply
expect_eq "link --to: niente di sospeso" "$(pulita L)" ""
make_repo L2
cd "$TRASH/L2" || exit 1
put f.h mio
run git shared link --to nonce ../A/f.h altro.h
expect_rc "link --to, versione che non c'e': codice 1" 1
expect_eq "link --to, versione che non c'e': niente di cambiato" "$(pulita L2)" ""
expect_eq "link --to, versione che non c'e': nessuna attesa" \
	"$(git config --local --get-regexp '^shared\..*pending')" ""
run git shared link --to "$V2" ../A/f.h
expect_rc "link --to su un file che c'e': codice 1" 1
expect_err "link --to su un file che c'e': lo dice" "use --to with -f"
run git shared link --to "$V2" -f -c ../A/f.h
expect_rc "link --to -f: codice 0" 0
expect_eq "link --to -f: il contenuto" "$(ultima L2)" v2
git clone -q "$TRASH/L" "$TRASH/L3"
cd "$TRASH/L3" || exit 1
run git shared link --to "$V2" ../A/f.h
expect_err "link --to in un clone: non si usa" "-f, --merge, --adopt and --to are not used"

# --- SHA-256 e fine riga CRLF nel working tree ------------------------------------------
git init -q -b main --object-format=sha256 "$TRASH/S"
cd "$TRASH/S" || exit 1
git config core.autocrlf true
printf 'uno\r\n' >f.h
git add f.h 2>/dev/null
git commit -q -m init
git shared set -c f.h >/dev/null 2>&1
git shared status >/dev/null 2>&1
ID=$(shared_id f.h)
S1=$(tip S)
printf 'due\r\n' >>f.h
git commit -q -a -m due 2>/dev/null
git shared publish >/dev/null 2>&1
run git shared update --to "$S1" -c
expect_rc "SHA-256 e CRLF: riesce" 0
expect_eq "SHA-256 e CRLF: da applicare" "$(stato S)" to-apply
expect_eq "SHA-256 e CRLF: niente di sospeso" "$(pulita S)" ""
expect_eq "SHA-256 e CRLF: il file ha CRLF" "$(tr '\r' 'R' <f.h)" unoR
run git shared update -c
expect_rc "SHA-256 e CRLF: update torna all'ultima" 0
expect_eq "SHA-256 e CRLF: allineato" "$(stato S)" aligned

done_testing
