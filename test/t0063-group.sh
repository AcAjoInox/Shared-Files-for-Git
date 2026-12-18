#!/bin/sh
# t0063-group.sh - git shared group (git-shared-group): il file del gruppo,
# create, publish, status (D-150...D-154, D-157, D-158). In locale.

. "$(dirname "$0")/lib.sh"

G=can.group

# porc <repo>: le righe di group status --porcelain
porc() {
	git -C "$TRASH/$1" shared group status --porcelain
}
# gstate <repo>: lo stato del primo gruppo
gstate() {
	porc "$1" | sed -n 's/^group [0-9a-f]* \([^ ]*\) .*/\1/p' | sed -n 1p
}
# mstate <repo> <path>: lo stato di un membro
mstate() {
	porc "$1" | sed -n "s|^member [0-9a-f]* [0-9a-f]* \([a-z]*\) [0-9a-f]* [0-9a-f]* $2\$|\1|p"
}
# check_of <file>: il check scritto, e quello che git calcola
check_of() {
	sed -n 's/^check //p' "$1"
}
check_want() {
	grep '^member ' "$1" | git hash-object --stdin
}
tip() { # <repo> <nome>: refs/shared/<id>
	git -C "$TRASH/$1" rev-parse "refs/shared/$(git -C "$TRASH/$1" config -f .gitshared "shared.$2.id")"
}

# --- uso ----------------------------------------------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
mkdir lib
put lib/can.h h1
put lib/can.c c1
put fuori.h f1
run git shared group
expect_rc "senza comando: codice 129" 129
expect_err "senza comando: l'uso" "usage: git shared group create"
run git shared group boh
expect_rc "comando sconosciuto: codice 129" 129
expect_err "comando sconosciuto: lo dice" "unknown command: 'boh'"
expect_err "comando sconosciuto: rimanda a -h" "See 'git shared group -h'"
run git shared group lib/$G lib/can.h
expect_rc "senza comando, un file del gruppo: codice 129" 129
expect_err "senza comando, un file del gruppo: il comando va prima" "'lib/$G' is not a command: the command comes first, as in 'git shared group create lib/$G <file>...'"
run git shared group fuori.h lib/can.h
expect_err "un file che non e' un gruppo al posto del comando" "unknown command: 'fuori.h'"
run git shared group create lib/$G
expect_rc "create senza file: codice 129" 129
run git shared group create lib/can.grp lib/can.h
expect_rc "create, nome senza .group: codice 1" 1
expect_err "create, nome senza .group: lo dice" \
	"'lib/can.grp': the name of a group file must end in .group"
run git shared group create lib/can.GROUP lib/can.h
expect_err "create, .GROUP maiuscolo: rifiutato" "must end in .group"
run git shared group create lib/.group lib/can.h
expect_err "create, solo .group: rifiutato" "must end in .group"
expect_eq "create rifiutati: nessun file" "$(ls lib)" "$(printf 'can.c\ncan.h')"
run git shared group publish --porcelain
expect_err "opzione di un altro comando" "unknown option: '--porcelain'"
run git shared group publish --label
expect_err "opzione senza valore" "option '--label' requires a value"
run git shared group -h
expect_rc "-h: codice 0" 0
run git shared group status --help
expect_out "--help: la pagina" "GIT-SHARED-GROUP(1)"
expect_out "--help: senza -c o -m resta in staging" "Without -c or -m the changes are left staged"
git config --global shared.lang it
run git shared group --help
expect_out "--help in italiano" "tiene insieme i file shared che cambiano insieme"
git config --global --unset shared.lang
run git shared group status
expect_rc "nessun gruppo: codice 0" 0
expect_out "nessun gruppo: lo dice" "No groups in this repository."
run git shared group publish
expect_err "publish senza gruppi" "no group in this repository"
mkdir "$TRASH/fuori"
cd "$TRASH/fuori" || exit 1
run git shared group status
expect_rc "fuori da una repo: codice 128" 128
expect_err "fuori da una repo: lo dice status" "not a git repository"

# --- create: i rifiuti, che non scrivono niente -------------------------------------------
cd "$TRASH/A" || exit 1
run git shared group create lib/$G lib/can.h lib/can.c
expect_rc "file non shared: codice 1" 1
expect_err "file non shared: lo dice" "'lib/can.h' is not a shared file"
expect_err "file non shared: tutti insieme" "'lib/can.c' is not a shared file"
for f in lib/can.h lib/can.c fuori.h; do
	git shared set -c "$f" >/dev/null
done
run git shared group create lib/$G lib/can.h fuori.h
expect_err "membro fuori dalla cartella del gruppo" "'fuori.h' is outside the folder of the group file"
run git shared group create lib/$G lib/can.h lib/can.h
expect_err "membro dato due volte" "'lib/can.h' is given twice"
echo x >lib/esiste.group
run git shared group create lib/esiste.group lib/can.c
expect_err "il file c'e' gia'" "'lib/esiste.group' already exists"
rm lib/esiste.group
run git shared group create ../$G lib/can.c
expect_err "gruppo fuori dalla repo" "'../can.group' cannot be a group file"
echo h1bis >lib/can.h
run git shared group create lib/$G lib/can.h lib/can.c
expect_err "membro non committato" "lib/can.h: changes not committed"
git commit -q -a -m h1bis 2>/dev/null
echo c1bis >lib/can.c
run git shared group create lib/$G lib/can.h lib/can.c
expect_err "un membro non committato: lo dice" "lib/can.c: changes not committed: commit them, or discard them"
expect_eq "un membro non committato: l'altro non si pubblica" \
	"$(git shared status --porcelain | grep -c 'to-publish active lib/can.h')" 1
git checkout -q -- lib/can.c
expect_eq "rifiuti: niente di scritto" "$(git status --porcelain)" ""
git shared publish >/dev/null

# --- create ----------------------------------------------------------------------------------
run git shared group create lib/$G lib/can.h lib/can.c
expect_rc "create: codice 0" 0
expect_eq "create: una riga" "$OUT" "lib/can.group: group of 2 files. Commit it to confirm."
expect_eq "prima del commit: not-aligned" "$(gstate A)" not-aligned
run git shared group status
expect_out "prima del commit: lo dice" "commit it: the group is not created yet"
run git shared group publish
expect_err "publish prima del commit" "created but not committed yet"
git commit -q -m gruppo
expect_eq "dopo il commit: aligned" "$(gstate A)" aligned
expect_eq "prima riga" "$(sed -n 1p lib/$G)" "# git-shared group 1"
expect_eq "check: il blob delle righe member" "$(check_of lib/$G)" "$(check_want lib/$G)"
expect_eq "righe in ordine di id" "$(grep '^member' lib/$G)" "$(grep '^member' lib/$G | LC_ALL=C sort)"
expect_eq "la nascita (zeri: mai inviato), la versione, il blob e il path relativo" \
	"$(grep 'can.h$' lib/$G)" \
	"member $(shared_id can.h) $(tip A can.h | tr '0-9a-f' '0') $(tip A can.h) $(git rev-parse HEAD:lib/can.h) can.h"
expect_eq "e' un file shared come gli altri" \
	"$(git shared status --porcelain | grep -c "aligned active lib/$G")" 1

# -c: un commit solo, senza cio' che era in staging
echo altro >altro.txt
git add altro.txt
git shared group create -c tutto.group lib/can.h fuori.h >/dev/null
expect_eq "create -c: un commit con i suoi file" \
	"$(git show --format=%s --name-only HEAD | tr '\n' ' ')" \
	"Create the group tutto.group  .gitshared tutto.group "
expect_eq "create -c: cio' che era in staging ci resta" "$(git diff --cached --name-only)" altro.txt
git rm -q -f altro.txt
run git shared group status
expect_out "un file in due gruppi: il primo" "lib/can.group"
expect_out "un file in due gruppi: il secondo" "tutto.group"
run git shared group publish
expect_err "due gruppi: publish chiede quale" "more than one group in this repository"
run git shared group status fuori.h
expect_err "status di un file che non e' un gruppo" "'fuori.h' is not a group file"
run git shared group status nonce.group
expect_err "status di un file che non c'e'" "'nonce.group' is not a shared file"
run git shared group status lib/can.h
expect_err "status: un nome che non finisce in .group" \
	"'lib/can.h' is not a group file: the name of a group file ends in .group"
git shared unlink -c tutto.group >/dev/null
git rm -q -f tutto.group
git commit -q -m via 2>/dev/null

# D-165: chi cerca i gruppi guarda solo i nomi .group, e poi il contenuto
cp lib/$G copia.txt
put finto.group "non un gruppo"
git add copia.txt
git commit -q -m copie
git shared set -c copia.txt >/dev/null
git shared set -c finto.group >/dev/null
run git shared group status
expect_no_out "un gruppo in un file che non finisce in .group: ignorato" "copia.txt"
expect_no_out "un .group che non e' un gruppo: ignorato" "finto.group"
run git shared group status finto.group
expect_err "un .group che non e' un gruppo: lo dice" "'finto.group' is not a group file"
git shared unlink -c copia.txt >/dev/null
git shared unlink -c finto.group >/dev/null
git rm -q -f copia.txt finto.group
git commit -q -m via 2>/dev/null

# --- un'altra repo lo riceve ---------------------------------------------------------------
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/lib/can.h can.h >/dev/null
git shared link -c ../A/lib/$G $G >/dev/null
expect_eq "membro non collegato: not-aligned" "$(gstate B)" not-aligned
expect_eq "membro non collegato: missing" "$(mstate B can.c)" missing
expect_eq "l'altro e' aligned" "$(mstate B can.h)" aligned
run git shared group status
expect_out "membro non collegato: che cosa fare" "links the missing files"
run git shared group publish
expect_err "publish con un membro non collegato" "can.c: member of the group, not linked in this repository"
git shared link ../A/lib/can.c can.c >/dev/null
expect_eq "collegato e non committato: pending" "$(mstate B can.c)" pending
git commit -q -m link
expect_eq "tutti collegati: aligned" "$(gstate B)" aligned

# --- publish in due passi -------------------------------------------------------------------
cd "$TRASH/A/lib" || exit 1
echo h2 >can.h
git commit -q -a -m h2 2>/dev/null
expect_eq "modifica non pubblicata: modified" "$(mstate A lib/can.h)" modified
HEAD0=$(git rev-parse HEAD)
run git shared group publish --label v1.1 --note "HIL ok, build 412"
expect_rc "primo passo: codice 0" 0
expect_out "primo passo: pubblica prima il membro" "lib/can.h: new version created"
expect_eq "pubblicata: ahead" "$(mstate A lib/can.h)" ahead
expect_out "primo passo: che cosa cambia" "can.h: "
expect_out "primo passo: committare" "Commit it, then run 'git shared group publish' again"
expect_eq "primo passo: nessun commit" "$(git rev-parse HEAD)" "$HEAD0"
expect_eq "primo passo: in staging" "$(git diff --cached --name-only | tr '\n' ' ')" "lib/can.group "
run git shared group status
expect_out "dopo il primo passo: committare" "the file is changed and not committed"
git commit -q -m v1.1 -- $G 2>/dev/null
run git shared group status
expect_out "committata: non ancora pubblicata" "not published yet: 'git shared group publish can.group'"
run git shared group publish
expect_rc "secondo passo: codice 0" 0
expect_out "secondo passo: versione nuova" "lib/can.group: new version created"
expect_eq "label" "$(sed -n 3p $G)" "label v1.1"
expect_eq "note" "$(sed -n 4p $G)" "note HIL ok, build 412"
expect_eq "check" "$(check_of $G)" "$(check_want $G)"
T0=$(tip A $G)
run git shared group publish
expect_out "rilanciato: gia' pubblicata" "already published"
expect_eq "rilanciato: nessuna versione nuova" "$(tip A $G)" "$T0"

# --- B: la versione nuova del gruppo ---------------------------------------------------------
cd "$TRASH/B" || exit 1
expect_eq "versione nuova: to-apply" "$(gstate B)" to-apply
run git shared group publish
expect_err "publish sopra una versione nuova" "a newer version of the group exists"
git shared update $G >/dev/null
expect_eq "applicata e non committata: to-apply" "$(gstate B)" to-apply
run git shared group publish
expect_err "publish sopra una non committata" "applied but not committed"
git commit -q -m gruppo
expect_eq "il gruppo e' avanti: not-aligned" "$(gstate B)" not-aligned
expect_eq "il membro e' indietro: behind" "$(mstate B can.h)" behind
run git shared group status
expect_out "status: la label" "label  v1.1"
expect_out "status: la nota" "note   HIL ok, build 412"
expect_out "indietro: che cosa fare" "'git shared group update can.group' takes the files to the declared versions"
git shared update -c >/dev/null
expect_eq "aggiornato il membro: aligned" "$(gstate B)" aligned

# --- un membro tenuto a una versione piu' vecchia ----------------------------------------------
cd "$TRASH/A" || exit 1
put lib/can.h h3
git shared publish lib/can.h >/dev/null
cd "$TRASH/B" || exit 1
put can.c c2
git shared publish can.c >/dev/null
run git shared group publish -c
expect_rc "publish -c: codice 0" 0
expect_out "publish -c: pubblicata" "can.group: new version created"
expect_eq "dichiara la versione in HEAD, non l'ultima" \
	"$(sed -n 's/^member [0-9a-f]* [0-9a-f]* \([0-9a-f]*\) .* can.h$/\1/p' $G)" "$(git rev-parse "$(tip A can.h)^")"
expect_eq "per il gruppo e' aligned" "$(gstate B)" aligned
expect_eq "per il file c'e' una versione nuova" \
	"$(git shared status --porcelain | grep -c 'to-apply active can.h')" 1
expect_eq "label e note non passano alla versione dopo" "$(grep -c '^label\|^note' $G)" 0
expect_eq "-c: un commit con il solo file del gruppo" \
	"$(git show --format=%s --name-only HEAD | tr '\n' ' ')" "New version of the group can.group  can.group "
git shared group publish -m "con nome" --label v1.2 >/dev/null
expect_eq "solo la label: stessi membri" "$(sed -n 3p $G)" "label v1.2"
expect_eq "-m: il messaggio" "$(git log -1 --format=%s)" "con nome"
git shared group publish -c --label "" >/dev/null
expect_eq "label vuota: tolta" "$(grep -c '^label' $G)" 0
run git shared group publish --note "due
righe"
expect_err "nota su due righe: rifiutata" "--note: one line"

# --- due versioni del gruppo in parallelo -----------------------------------------------------
cd "$TRASH/A" || exit 1
git shared update -c >/dev/null
expect_eq "A e' oltre la versione del gruppo" "$(mstate A lib/can.h)" ahead
cd "$TRASH/B" || exit 1
git shared update -c >/dev/null
put can.c c3
git shared publish can.c >/dev/null
git shared group publish -c --label daB >/dev/null
cd "$TRASH/A" || exit 1
# A non ha ancora ricevuto: la sua versione nasce dalla stessa di prima
rm -rf ".git/shared/inbox/$(shared_id $G)"
git shared group publish -c --label daA lib/$G >/dev/null
cd "$TRASH/B" || exit 1
run git shared update -c $G
expect_rc "in parallelo: sempre un conflitto" 1
expect_eq "in conflitto: not-aligned" "$(gstate B)" not-aligned
run git shared group status
expect_out "in conflitto: che cosa fare" "two versions of the group in parallel"
cp $G "$TRASH/conflitto"
git shared update --theirs -c $G >/dev/null
expect_eq "--theirs: la versione di A" "$(grep '^label' $G)" "label daA"
expect_eq "--theirs: una dichiarazione valida" "$(check_of $G)" "$(check_want $G)"

# di nuovo in parallelo, chiuso da group publish
git shared publish >/dev/null
cd "$TRASH/A" || exit 1
git shared update -c >/dev/null
put lib/can.h h4
git shared publish lib/can.h >/dev/null
git shared group publish -c >/dev/null
cd "$TRASH/B" || exit 1
put can.c c4
git shared publish can.c >/dev/null
rm -rf ".git/shared/inbox/$(shared_id $G)"
git shared group publish -c >/dev/null
git shared update -c can.h >/dev/null
git shared update --scan -c $G >/dev/null 2>&1
expect_eq "di nuovo in conflitto" "$(porc B | sed -n 's/^file [0-9a-f]* //p')" merging
run git shared group publish -c --label unita
expect_rc "publish chiude l'unione: codice 0" 0
expect_eq "unita: aligned" "$(gstate B)" aligned
expect_eq "unita: le versioni di qui" "$(sed -n 's/^member [0-9a-f]* [0-9a-f]* \([0-9a-f]*\) .* can.h$/\1/p' $G)" "$(tip A can.h)"
expect_eq "unita: check" "$(check_of $G)" "$(check_want $G)"
expect_eq "unita: due genitori" "$(git rev-list --parents -1 "$(tip B $G)" | wc -w | tr -d ' ')" 3
cd "$TRASH/A" || exit 1
git shared update -c >/dev/null
expect_eq "A la riceve senza conflitti" "$(gstate A)" aligned

# --- un file del gruppo cambiato a mano ---------------------------------------------------------
cd "$TRASH/B" || exit 1
V=$(tip B can.h)
filtra $G sed "s/$V/$(git rev-parse "$V^")/"
git commit -q -a -m "a mano" 2>/dev/null
expect_eq "cambiato a mano: il check non torna" "$(porc B | sed -n 's/^check [0-9a-f]* //p')" mismatch
expect_eq "cambiato a mano: not-aligned" "$(gstate B)" not-aligned
run git shared group status
expect_out "cambiato a mano: lo dice" "nobody declared these versions"
git shared group publish -c >/dev/null
expect_eq "group publish lo rimette a posto" "$(gstate B)" aligned

# --- dati non fidati: cio' che non e' nella forma esatta si rifiuta --------------------------
git tag buono
ID1=00000000000000000000000000000001
ID2=00000000000000000000000000000002
O=$(git rev-parse HEAD)
# cattivo <descrizione> <motivo> <righe dopo check, con | per gli a capo>
cattivo() {
	{
		printf '# git-shared group 1\ncheck %s\n' "$O"
		printf '%s\n' "$3" | tr '|' '\n'
	} >$G
	git commit -q -a -m cattivo 2>/dev/null
	run git shared group status
	case "$OUT" in
	*"not a valid group file: $2"*) ok "rifiutato: $1" ;;
	*) not_ok "rifiutato: $1" "stdout: $OUT" "stderr: $ERR" ;;
	esac
}
cattivo "path che esce" "line 3: path not allowed" "member $ID1 $O $O $O ../x"
cattivo "path assoluto" "line 3: path not allowed" "member $ID1 $O $O $O /etc/x"
cattivo "path con il disco" "line 3: path not allowed" "member $ID1 $O $O $O C:/x"
cattivo "path in .git" "line 3: path not allowed" "member $ID1 $O $O $O a/.GIT/config"
cattivo "barra rovescia" "line 3: path not allowed" "member $ID1 $O $O $O a\\\\x"
cattivo "path vuoto" "line 3: path not allowed" "member $ID1 $O $O $O "
cattivo "id due volte" "line 4: members not in order" "member $ID1 $O $O $O a|member $ID1 $O $O $O b"
cattivo "ordine sbagliato" "line 4: members not in order" "member $ID2 $O $O $O a|member $ID1 $O $O $O b"
cattivo "stesso path, maiuscole diverse" "line 4: two members with the same path" "member $ID1 $O $O $O a|member $ID2 $O $O $O A"
cattivo "oid troncato" "line 3: malformed member" "member $ID1 $O 1234 $O a"
cattivo "riga sconosciuta" "line 3: unexpected line" "boh|member $ID1 $O $O $O a"
cattivo "label dopo i membri" "line 4: unexpected line" "member $ID1 $O $O $O a|label x"
cattivo "nessun membro" "line 4: no members" "label x"
printf '# git-shared group 2\n' >$G
git commit -q -a -m nuovo 2>/dev/null
run git shared group status
expect_out "formato piu' nuovo: lo dice" "line 1: format of a newer git shared"
expect_eq "non valido: malformed" "$(porc B | sed -n 's/^check [0-9a-f]* //p')" malformed
run git shared group publish
expect_rc "publish di un file non valido: codice 1" 1
expect_err "publish di un file non valido: il motivo" "not a valid group file: line 1"
# la sequenza di escape di una label non arriva al terminale
git checkout -q buono -- $G
filtra $G sed "3s/^/label $(printf '\033')[31mrosso\\
/"
git commit -q -a -m esc 2>/dev/null
run git shared group status
expect_no_out "label con una sequenza di escape: ripulita" "$(printf '\033')"
git checkout -q buono -- $G
git commit -q -m buono 2>/dev/null
expect_eq "rimesso quello buono" "$(gstate B)" aligned

# --- fine riga, clone, SHA-256 ----------------------------------------------------------------
git config core.autocrlf true
rm $G
git checkout -q -- $G
expect_eq "CRLF nel working tree" "$(tr -cd '\r' <$G | wc -c | tr -d ' ')" "$(wc -l <$G | tr -d ' ')"
git shared group publish -c --label crlf >/dev/null 2>"$TRASH/.err"
expect_eq "CRLF: pubblicata" "$(git show HEAD:$G | sed -n 3p)" "label crlf"
expect_eq "CRLF: nessun avviso" "$(grep -ci crlf "$TRASH/.err")" 0
git config --unset core.autocrlf

git clone -q "$TRASH/B" "$TRASH/C" 2>/dev/null
cd "$TRASH/C" || exit 1
expect_eq "in un clone: missing" "$(mstate C can.h)" missing
run git shared group status
expect_out "in un clone: collegare il file del gruppo" "link the file"

git init -q -b main --object-format=sha256 "$TRASH/S"
cd "$TRASH/S" || exit 1
put a.h a
git shared set -c a.h >/dev/null
run git shared group create -c s.group a.h
expect_rc "repo SHA-256: create" 0
expect_eq "repo SHA-256: check" "$(check_of s.group)" "$(check_want s.group)"
expect_eq "repo SHA-256: aligned" "$(gstate S)" aligned

# --- group publish pubblica i membri committati e non pubblicati --------------------------------
make_repo P
cd "$TRASH/P" || exit 1
put a.h a1
put b.h b1
put c.h c1
git shared set -c a.h >/dev/null
git shared set -c b.h >/dev/null
git shared set -c c.h >/dev/null
git shared group create -c p.group a.h b.h c.h >/dev/null
git shared group publish >/dev/null 2>&1
put a.h a2
put b.h b2
echo c2 >c.h
run git shared group publish -c
expect_rc "un membro non committato: codice 1" 1
expect_err "un membro non committato: lo dice" "c.h: changes not committed"
expect_eq "un membro non committato: nessuno pubblicato" \
	"$(git shared status --porcelain | grep -c 'to-publish active [ab].h')" 2
git checkout -q -- c.h
run git shared group publish -c --label v2
expect_rc "membri da pubblicare: codice 0" 0
expect_out "membri da pubblicare: a.h pubblicato" "a.h"
expect_out "membri da pubblicare: il gruppo inviato" "new version created"
expect_eq "membri da pubblicare: tutti allineati" \
	"$(git shared status --porcelain | grep -c 'aligned active')" 4
expect_eq "membri da pubblicare: il gruppo li dichiara" "$(gstate P)" aligned
expect_eq "membri da pubblicare: la versione nuova di a.h" \
	"$(sed -n 's/^member [0-9a-f]* [0-9a-f]* \([0-9a-f]*\) [0-9a-f]* a.h$/\1/p' p.group)" "$(tip P a.h)"
expect_eq "membri da pubblicare: niente in sospeso" "$(git status --porcelain)" ""

# --- maps: la sezione GROUPS (D-167) ----------------------------------------------------------
run git shared maps --local --no-pager --no-color
expect_out "maps: la sezione" "GROUPS  1 group of files"
expect_out "maps: il gruppo, i file, le repo" "p.group  3 files, in 1 repository"
expect_out "maps: le colonne" "GROUP       a.h       b.h       c.h"
expect_out "maps: la repo, la versione del gruppo, i file" \
	"* .           v2 $(tip P p.group | cut -c1-7)  declared  declared  declared"
put a.h a3
git shared unlink -c c.h >/dev/null
run git shared maps --local --no-pager --no-color
expect_out "maps: un altro contenuto, un file scollegato" "v2 $(tip P p.group | cut -c1-7)  other  declared  missing"
expect_eq "maps: non cambia niente" "$(git status --porcelain)" ""

done_testing
