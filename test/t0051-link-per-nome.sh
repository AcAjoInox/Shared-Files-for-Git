#!/bin/sh
# t0051-link-per-nome.sh - D-131: "git shared link <url> [<nome> [<dest>]]"
# e "git shared ls <url>". Un fetch a wildcard porta tutte le catene
# dell'URL; il nome viene dal messaggio delle versioni. La nascita si
# impara dalla catena solo se l'URL e' l'autorita' che la catena dichiara:
# da una copia link per nome si rifiuta e nomina l'autorita'. Senza nome
# vale l'unico file dell'URL; un nome con piu' catene e' un errore con gli
# ID firmati. ls mostra nome, ID firmato, creatore e autorita', segna le
# copie e conta le catene che non si possono collegare. In nessun caso
# restano ref temporanee nella repo.

. "$(dirname "$0")/lib.sh"

# tmp_refs: quante ref temporanee ha la repo corrente
tmp_refs() {
	git for-each-ref refs/shared-incoming | wc -l | tr -d ' '
}
tip() {
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$2"
}
# state <path>: lo stato del file in status --porcelain
state() {
	git shared status --porcelain | sed -n "s|^file [^ ]* \([^ ]*\) [^ ]* $1\$|\1|p"
}

git init -q --bare -b main "$TRASH/A.git"
git init -q --bare -b main "$TRASH/B.git"
git init -q --bare -b main "$TRASH/C.git"
git init -q --bare -b main "$TRASH/E.git"
git init -q --bare -b main "$TRASH/M.git"

# A: due file pubblicati sul creatore A.git, e il branch con .gitshared
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/A.git"
put p.h p1
put q.h q1
git shared set -c p.h >/dev/null
git shared set -c q.h >/dev/null
P=$(shared_id p.h)
Q=$(shared_id q.h)
git shared push origin p.h >/dev/null 2>&1
git shared push origin q.h >/dev/null 2>&1
git push -q origin main 2>/dev/null
A=$(git remote get-url origin)
PN=$(git rev-parse "refs/shared/$P")
QN=$(git rev-parse "refs/shared/$Q")

# B: un file solo, su B.git
make_repo B
cd "$TRASH/B" || exit 1
git remote add origin "$TRASH/B.git"
put solo.h s1
git shared set -c solo.h >/dev/null
S=$(shared_id solo.h)
git shared push origin solo.h >/dev/null 2>&1
B=$(git remote get-url origin)

# --- ls ----------------------------------------------------------------------------
make_repo R
cd "$TRASH/R" || exit 1
put o.txt o
run git shared ls "$TRASH/A.git"
expect_rc "ls: codice 0" 0
expect_out "ls: p.h con l'ID firmato e il creatore" "p.h  $P$PN  creator $A (authority)"
expect_out "ls: q.h con l'ID firmato e il creatore" "q.h  $Q$QN  creator $A (authority)"
expect_no_out "ls: nessuna catena saltata" "skipped"
expect_eq "ls: nessuna ref temporanea resta" "$(tmp_refs)" 0
expect_fail "ls: nessuna catena resta" git rev-parse -q --verify "refs/shared/$P"

run git shared ls --porcelain "$TRASH/A.git"
expect_rc "ls --porcelain: codice 0" 0
expect_out "ls --porcelain: intestazione" "# porcelain 1"
expect_out "ls --porcelain: l'URL" "# url $A"
expect_out "ls --porcelain: riga chain" "chain $P $PN authority p.h"
expect_out "ls --porcelain: riga creator" "creator $P $A"
expect_out "ls --porcelain: riga authority" "authority $Q $A"

run git shared ls "$TRASH/E.git"
expect_rc "ls di una repo senza file shared: codice 0" 0
expect_out "ls di una repo senza file shared: lo dice" "no shared file at $TRASH/E.git"
run git shared ls "file://$TRASH/non-esiste.git"
expect_rc "ls di una repo che non risponde: codice 1" 1
expect_err "ls di una repo che non risponde: lo dice" "cannot read the shared files of"
expect_eq "ls fallito: nessuna ref temporanea" "$(tmp_refs)" 0
run git shared ls
expect_rc "ls senza URL: uso" 129
run git shared ls "$A" altro
expect_rc "ls con due argomenti: uso" 129
expect_err "ls con due argomenti: lo dice" "too many arguments"
run git shared ls --boh "$A"
expect_rc "ls con un'opzione sconosciuta: uso" 129
run git shared ls -h
expect_out "ls -h: uso" "usage: git shared ls"
git remote add su "$TRASH/A.git"
run git shared ls su
expect_rc "ls con il nome di un remote: codice 0" 0
expect_out "ls con il nome di un remote: i file" "p.h  $P$PN"
( cd "$TRASH" && run git shared ls "$A"; echo "$RC" >"$TRASH/.rc" )
expect_eq "ls fuori da una repo: errore" "$(cat "$TRASH/.rc")" 128

# --- link per nome -----------------------------------------------------------------
run git shared link -c "$TRASH/A.git" p.h
expect_rc "link per nome: codice 0" 0
expect_eq "link per nome: il contenuto" "$(cat p.h)" p1
expect_eq "link per nome: l'ID" "$(shared_id p.h)" "$P"
expect_eq "link per nome: la nascita in .gitshared" \
	"$(git config -f .gitshared shared.p.h.birth)" "$PN"
expect_eq "link per nome: la catena" "$(tip R "$P")" "$PN"
expect_eq "link per nome: allineato" "$(state p.h)" aligned
expect_eq "link per nome: nessuna ref temporanea" "$(tmp_refs)" 0
expect_no_out "link per nome dal creatore: nessuna riga sull'autorita'" "crowned"

run git shared link -c "$TRASH/A.git" q.h inc/q.h
expect_rc "link per nome con destinazione: codice 0" 0
expect_eq "link per nome con destinazione: il file" "$(cat inc/q.h)" q1
expect_eq "link per nome con destinazione: il path" \
	"$(git config -f .gitshared shared.q.h.path)" inc/q.h

run git shared link -c "$TRASH/A.git" p.h altro.h
expect_rc "link per nome di un file gia' collegato: codice 1" 1
expect_err "link per nome di un file gia' collegato: lo dice" "is already shared here"
expect_eq "file gia' collegato: nessuna ref temporanea" "$(tmp_refs)" 0

# C-33: un errore dopo il fetch toglie la ref temporanea, per nome e con l'ID
put solo.h mio
git shared set -c solo.h >/dev/null 2>&1
SN=$(git -C "$TRASH/B" rev-parse "refs/shared/$S")
run git shared link "$TRASH/B.git" solo.h s.h
expect_rc "C-33: nome gia' usato: codice 1" 1
expect_err "C-33: nome gia' usato: lo dice" "a shared file named 'solo.h' already exists"
expect_eq "C-33: nome gia' usato: nessuna ref temporanea" "$(tmp_refs)" 0
run git shared link "$TRASH/B.git" "$S$SN" p.h
expect_rc "C-33: destinazione gia' shared: codice 1" 1
expect_eq "C-33: destinazione gia' shared: nessuna ref temporanea" "$(tmp_refs)" 0
run git shared link "$TRASH/B.git" "$S$SN" ../s.h
expect_rc "C-33: destinazione non valida: codice 1" 1
expect_eq "C-33: destinazione non valida: nessuna ref temporanea" "$(tmp_refs)" 0

# con il nome di un remote, e il pull dopo
make_repo R2
cd "$TRASH/R2" || exit 1
put o.txt o
git remote add su "$TRASH/A.git"
run git shared link -c su p.h
expect_rc "link per nome da un remote: codice 0" 0
expect_eq "link per nome da un remote: il contenuto" "$(cat p.h)" p1
( cd "$TRASH/A" && put p.h p2 && git shared publish >/dev/null 2>&1 &&
	git shared push >/dev/null 2>&1 )
run git shared pull -c p.h
expect_rc "dopo il link per nome, pull: codice 0" 0
expect_eq "dopo il link per nome, pull: la versione nuova" "$(cat p.h)" p2

# --- nome che non c'e', senza nome ----------------------------------------------------
make_repo R3
cd "$TRASH/R3" || exit 1
put o.txt o
run git shared link "$TRASH/A.git" zzz.h
expect_rc "nome che non c'e': codice 1" 1
expect_err "nome che non c'e': lo dice" "no shared file named 'zzz.h' at $TRASH/A.git"
expect_err "nome che non c'e': rimanda a ls" "git shared ls $TRASH/A.git"
expect_fail "nome che non c'e': niente .gitshared" test -f .gitshared
run git shared link "$TRASH/A.git"
expect_rc "senza nome, piu' file: codice 1" 1
expect_err "senza nome, piu' file: chiede il nome" \
	"$TRASH/A.git has more than one shared file: give its name"
run git shared link "$TRASH/E.git"
expect_rc "senza nome, nessun file: codice 1" 1
expect_err "senza nome, nessun file: lo dice" "no shared file at $TRASH/E.git"
run git shared link -c "$TRASH/B.git"
expect_rc "senza nome, un file solo: codice 0" 0
expect_eq "senza nome, un file solo: il contenuto" "$(cat solo.h)" s1
expect_eq "senza nome, un file solo: l'ID" "$(shared_id solo.h)" "$S"
expect_eq "prove d'errore: nessuna ref temporanea" "$(tmp_refs)" 0
run git shared link "file://$TRASH/non-esiste.git" p.h
expect_rc "URL che non risponde: codice 1" 1
expect_err "URL che non risponde: lo dice" "cannot read the shared files of"
run git shared link --from-copy "$TRASH/A.git" p.h
expect_rc "--from-copy con un nome: uso" 129
expect_err "--from-copy con un nome: lo dice" "--from-copy needs the signed ID"

# --- la forma locale resta com'e' -----------------------------------------------------
run git shared link ../A/p.h loc.h extra
expect_rc "forma locale con un argomento in piu': uso" 129
expect_err "forma locale con un argomento in piu': lo dice" "too many arguments"
run git shared link -c ../A/q.h loc/q.h
expect_rc "forma locale con destinazione: codice 0" 0
expect_ok "forma locale: A e' un peer" \
	sh -c "git config --get-all shared.$Q.peer | grep -q '/A\$'"

# --- la copia: per nome si rifiuta, e nomina l'autorita' ------------------------------
git -C "$TRASH/A" push -q "$TRASH/M.git" "refs/shared/$P:refs/shared/$P" 2>/dev/null
make_repo R4
cd "$TRASH/R4" || exit 1
put o.txt o
run git shared ls "$TRASH/M.git"
expect_out "ls di una copia: segnata" "creator $A: copy"
run git shared link -c "$TRASH/M.git" p.h
expect_rc "link per nome da una copia: codice 1" 1
expect_err "link per nome da una copia: non e' l'autorita'" \
	"$TRASH/M.git is not the authority of 'p.h'"
expect_err "link per nome da una copia: il comando giusto" \
	"the chain names $A. Run 'git shared link $A p.h'"
expect_fail "link per nome da una copia: niente .gitshared" test -f .gitshared
expect_fail "link per nome da una copia: niente file" test -f p.h
expect_eq "link per nome da una copia: nessuna ref" "$(tmp_refs)" 0
run git shared link "$TRASH/M.git"
expect_rc "senza nome da una copia: codice 1" 1
expect_err "senza nome da una copia: non e' l'autorita'" "is not the authority of 'p.h'"
# con l'ID firmato la copia serve da indirizzo, come prima (S-04)
PT=$(tip A "$P")
run git shared link -c "$TRASH/M.git" "$P$PN"
expect_rc "dalla copia con l'ID firmato: codice 0" 0
expect_eq "dalla copia con l'ID firmato: la catena dell'autorita'" "$(tip R4 "$P")" "$PT"

# --- catena falsa: stessi UUID e creatore dichiarato, altra nascita -------------------
# Per nome non passa: dichiara A come autorita', e l'URL e' un altro.
git init -q --bare -b main "$TRASH/X.git"
_c=$(printf 'evil\n' | git -C "$TRASH/X.git" hash-object -w --stdin)
_cr=$(printf '%s\n' "$A" | git -C "$TRASH/X.git" hash-object -w --stdin)
gx() {
	git -C "$TRASH/X.git" "$@"
}
_t=$(printf '100644 blob %s\tcontent\n100644 blob %s\tcreator\n' "$_c" "$_cr" |
	vtree -g gx)
_v=$(git -C "$TRASH/X.git" commit-tree "$_t" -m 'shared: p.h')
git -C "$TRASH/X.git" update-ref "refs/shared/$P" "$_v"
make_repo R5
cd "$TRASH/R5" || exit 1
put o.txt o
run git shared link -c "$TRASH/X.git" p.h
expect_rc "catena falsa per nome: codice 1" 1
expect_err "catena falsa per nome: non e' l'autorita'" "is not the authority of 'p.h'"
expect_fail "catena falsa per nome: il contenuto non entra" test -f p.h

# --- il sovrano: per nome si collega, e l'uscita dice chi comanda ---------------------
make_repo C
cd "$TRASH/C" || exit 1
git remote add origin "$TRASH/C.git"
put o.txt o
git shared link -c "$A" p.h >/dev/null 2>&1
git shared crown --yes origin p.h >/dev/null 2>&1
C=$(git remote get-url origin)
make_repo R6
cd "$TRASH/R6" || exit 1
put o.txt o
run git shared ls "$TRASH/C.git"
expect_out "ls dal sovrano: creatore e autorita'" "creator $A, authority $C"
expect_no_out "ls dal sovrano: non e' una copia" "copy"
run git shared link -c "$TRASH/C.git" p.h
expect_rc "link per nome dal sovrano: codice 0" 0
expect_out "link per nome dal sovrano: dice chi comanda" \
	"p.h: creator $A, authority $C (crowned)"
expect_eq "link per nome dal sovrano: la nascita e' quella del creatore" \
	"$(git config -f .gitshared shared.p.h.birth)" "$PN"
run git shared status
expect_out "link per nome dal sovrano: status mostra l'autorita'" "$C"
# il creatore, dopo il passaggio di consegne, non e' piu' l'autorita'
make_repo R7
cd "$TRASH/R7" || exit 1
put o.txt o
run git shared link -c "$TRASH/A.git" p.h
expect_rc "dal creatore dopo l'incoronazione: codice 1" 1
expect_err "dal creatore dopo l'incoronazione: nomina il sovrano" "the chain names $C"

# --- nome ambiguo: due catene con lo stesso nome e la stessa autorita' ----------------
make_repo D
cd "$TRASH/D" || exit 1
git remote add origin "$TRASH/C.git"
put p.h altro
git shared set -c p.h >/dev/null
D2=$(shared_id p.h)
git shared push origin p.h >/dev/null 2>&1
D2N=$(git rev-parse "refs/shared/$D2")
cd "$TRASH/R7" || exit 1
run git shared link -c "$TRASH/C.git" p.h
expect_rc "nome ambiguo: codice 1" 1
expect_err "nome ambiguo: lo dice" "$TRASH/C.git has 2 shared files named 'p.h'"
expect_err "nome ambiguo: il primo ID firmato" "$P$PN"
expect_err "nome ambiguo: il secondo ID firmato" "$D2$D2N"
expect_fail "nome ambiguo: niente .gitshared" test -f .gitshared
run git shared link -c "$TRASH/C.git" "$D2$D2N" mio.h
expect_rc "nome ambiguo: con l'ID firmato si collega" 0
expect_eq "nome ambiguo: il file scelto" "$(cat mio.h)" altro

# --- catene che non si possono collegare ----------------------------------------------
make_repo L
cd "$TRASH/L" || exit 1
put loc.h l1
git shared set -c loc.h >/dev/null
LID=$(shared_id loc.h)
git push -q "$TRASH/A.git" "refs/shared/$LID:refs/shared/$LID" 2>/dev/null
git push -q "$TRASH/A.git" "refs/shared/$LID:refs/shared/non-un-uuid" 2>/dev/null
cd "$TRASH/R7" || exit 1
run git shared ls "$TRASH/A.git"
expect_rc "ls con catene non valide: codice 0" 0
expect_out "ls con catene non valide: le conta" \
	"2 chains skipped: not published (no creator) or not valid"
expect_out "ls con catene non valide: le altre ci sono" "q.h  $Q$QN"
expect_no_out "ls con catene non valide: il file locale non compare" "loc.h  "
run git shared ls --porcelain "$TRASH/A.git"
expect_out "ls --porcelain: catena senza creatore" "skipped no-creator $LID"
expect_out "ls --porcelain: ref che non e' un UUID" "skipped invalid non-un-uuid"
run git shared link "$TRASH/A.git" loc.h
expect_rc "link per nome di una catena senza creatore: codice 1" 1
expect_err "link per nome di una catena senza creatore: non la trova" \
	"no shared file named 'loc.h'"
expect_eq "alla fine: nessuna ref temporanea" "$(tmp_refs)" 0

# --- ri-aggancio dopo un clone, per nome ----------------------------------------------
git clone -q "$TRASH/A.git" "$TRASH/K" 2>/dev/null
cd "$TRASH/K" || exit 1
expect_eq "clone: q.h scollegato" "$(state q.h)" unlinked
run git shared link "$TRASH/A.git" q.h
expect_rc "ri-aggancio per nome: codice 0" 0
expect_eq "ri-aggancio per nome: vale subito" "$(state q.h)" aligned
# la nascita scritta in .gitshared deve essere quella della catena
git clone -q "$TRASH/A.git" "$TRASH/K2" 2>/dev/null
cd "$TRASH/K2" || exit 1
git config -f .gitshared shared.q.h.birth "$FAKE_BIRTH"
run git shared link "$TRASH/A.git" q.h
expect_rc "ri-aggancio per nome con un'altra nascita in .gitshared: codice 1" 1
expect_err "ri-aggancio per nome con un'altra nascita: lo dice" \
	".gitshared says the birth is $FAKE_BIRTH"
expect_eq "ri-aggancio rifiutato: nessuna ref temporanea" "$(tmp_refs)" 0

done_testing
