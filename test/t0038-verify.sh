#!/bin/sh
# t0038-verify.sh - git shared verify per la CI (A-03, D-129).
#
# La CI e' un clone appena fatto della repo del progetto: nessun file
# collegato, nessun peer, nessuna configurazione di git shared. Le repo
# "su GitHub" sono repo bare in $TRASH/srv, come in t0021. A e' l'editore
# (srv/A.git e' il creatore), C e' il progetto con la CI, che ha collegato
# il file dal creatore e ne tiene la copia della catena su srv/C.git.

. "$(dirname "$0")/lib.sh"

# Gli eredi (D-114) cambierebbero le versioni: qui non servono.
git config --global shared.heir false

# ci <nome> [<opzioni di clone>]: clone della repo bare srv/C.git in
# $TRASH/ci-<nome>, e ci si entra
ci() {
	ci_da "$SRV_C" "$@"
}

# ci_da <url> <nome> [<opzioni di clone>]: come ci, da un'altra repo.
# Non "SRV=<url> ci ...": con /bin/sh di macOS (bash 3.2 in modo POSIX)
# un'assegnazione davanti a una funzione resta anche dopo la chiamata.
ci_da() {
	_u=$1
	_n=$2
	shift 2
	git clone -q "$@" "$_u" "$TRASH/ci-$_n" 2>/dev/null
	cd "$TRASH/ci-$_n" || exit 1
}

# edit <riga> [<file>]: una riga in piu', committata
edit() {
	printf '%s\n' "$1" >>"${2:-inc/p.h}"
	git add -- "${2:-inc/p.h}"
	git commit -q -m "edit: $1" 2>/dev/null
}

mkdir "$TRASH/srv"
for R in A C D S L; do
	git init -q --bare -b main "$TRASH/srv/$R.git"
done

# --- l'editore: srv/A.git diventa il creatore -------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
git remote add origin "$TRASH/srv/A.git"
printf 'l1\nl2\nl3\n' >p.h
git add p.h
git commit -q -m p.h
git shared set -c p.h >/dev/null
ID=$(shared_id p.h)
git shared push origin p.h >/dev/null 2>&1
git push -q origin main 2>/dev/null
SRV_A=$(git remote get-url origin)

# --- il progetto C: link dal creatore, copia della catena su srv/C.git ------------
make_repo C
cd "$TRASH/C" || exit 1
git remote add origin "$TRASH/srv/C.git"
put c.txt c
git shared link -c "$SRV_A" "$(sid "$SRV_A" "$ID")" inc/p.h >/dev/null 2>&1
git shared push >/dev/null 2>&1
git push -q origin main 2>/dev/null
SRV_C=$(git remote get-url origin)

# --- uso e opzioni ----------------------------------------------------------------
run git shared verify -h
expect_rc "-h: codice 129" 129
expect_out "-h: uso" "usage: git shared verify"
run git shared verify --boh
expect_rc "opzione sconosciuta: codice 129" 129
expect_err "opzione sconosciuta: errore" "unknown option: '--boh'"
run git shared verify --creator
expect_rc "--creator senza valore: codice 129" 129
expect_err "--creator senza valore: errore" "option '--creator' requires a value"
run git shared verify c.txt
expect_rc "path non shared: codice 1" 1
expect_err "path non shared: errore" "'c.txt' is not a file declared in .gitshared"
run git shared verify --creator "nessuno" inc/p.h
expect_rc "--creator non valido: codice 1" 1
expect_err "--creator non valido: errore" "'nessuno' is neither a remote"

make_repo vuota
cd "$TRASH/vuota" || exit 1
put x x
run git shared verify
expect_rc "nessun file shared: codice 0" 0
expect_out "nessun file shared: messaggio" "no shared file here"

# --- allineato, nel clone della CI ------------------------------------------------
ci allineato
run git shared verify
expect_rc "allineato: codice 0" 0
expect_out "allineato: messaggio" "inc/p.h: ok, the latest version"
expect_eq "allineato: nessun avviso" "$ERR" ""
expect_eq "non scrive: nessuna ref di git shared" \
	"$(git for-each-ref --format='%(refname)' 'refs/shared*')" ""
expect_fail "non scrive: nessuna configurazione" git config --local --get-regexp '^shared\.'
expect_eq "non scrive: working tree pulito" "$(git status --porcelain)" ""
run git shared verify inc/p.h
expect_rc "allineato, con il path: codice 0" 0
run git shared verify --strict
expect_rc "allineato, --strict: codice 0" 0

# La repo del creatore: origin e' gia' l'autorita'.
ci_da "$SRV_A" creatore
run git shared verify
expect_rc "clone del creatore: codice 0" 0
expect_out "clone del creatore: allineato" "p.h: ok, the latest version"

# --- da pubblicare: la pull request normale ---------------------------------------
cd "$TRASH/C" || exit 1
git checkout -q -b modifica 2>/dev/null
edit c1
git push -q origin modifica 2>/dev/null
git checkout -q main 2>/dev/null
ci da-pubblicare -b modifica
run git shared verify
expect_rc "da pubblicare: codice 0" 0
expect_err "da pubblicare: avviso (D-130)" "this change modifies the shared file"
run git shared verify --strict
expect_rc "da pubblicare, --strict: codice 1 (D-130)" 1
run git shared verify
expect_no_out "da pubblicare: non piu' il vecchio messaggio" \
	"inc/p.h: ok, changed on the latest version: publish it after the merge"

# --- l'editore pubblica: C e' indietro --------------------------------------------
# L'editore cambia la prima riga, C aggiunge in fondo: si uniscono.
cd "$TRASH/A" || exit 1
sed 's/^l1$/l1 a2/' p.h >p.tmp && mv p.tmp p.h
git add p.h
git commit -q -m a2
git shared publish >/dev/null 2>&1
git shared push >/dev/null 2>&1

ci indietro
run git shared verify
expect_rc "da applicare: codice 0" 0
expect_err "da applicare: avviso" \
	"warning: inc/p.h: not changed here, but $SRV_A has a newer version: run 'git shared pull'"
run git shared verify --strict
expect_rc "da applicare, --strict: codice 0" 0

# Il branch modifica parte dalla versione di prima: ora e' divergente.
ci divergente -b modifica
run git shared verify
expect_rc "divergente: codice 1" 1
expect_err "divergente: errore" \
	"error: inc/p.h: changed on an old version, not on the latest of $SRV_A"
expect_eq "divergente: nulla su stdout" "$OUT" ""

# Clone superficiale: la base non si trova, e lo si dice.
ci superficiale -b modifica --depth 1 --no-local
expect_ok "superficiale: il clone lo e'" test -f .git/shallow
run git shared verify
expect_rc "superficiale: codice 1" 1
expect_err "superficiale: errore con il rimedio" "fetch-depth: 0"
expect_no_err "superficiale: non dice divergente" "changed on an old version"

# Dopo pull -c l'unione e' una versione nuova, solo nella catena di C:
# senza push, per la CI il file e' ancora divergente, e il rimedio lo dice.
cd "$TRASH/C" || exit 1
git checkout -q modifica 2>/dev/null
git shared pull -c >/dev/null 2>&1
git push -q origin modifica 2>/dev/null
git checkout -q main 2>/dev/null
ci unito -b modifica
run git shared verify
expect_rc "unione senza push: codice 1" 1
expect_err "unione senza push: il rimedio dice push" \
	"run 'git shared pull -c' (it merges), then 'git shared push'"

# C non ha i permessi sul creatore: push copia l'unione su srv/C.git, ma
# il creatore la rifiuta. La copia e' piu' avanti dell'autorita': il file
# e' costruito sull'ultima versione.
cat >"$TRASH/srv/A.git/hooks/pre-receive" <<'EOF'
#!/bin/sh
# solo per il test: chi ha GS_TEST_READONLY non ha i permessi di scrittura
test -z "$GS_TEST_READONLY"
EOF
chmod +x "$TRASH/srv/A.git/hooks/pre-receive"
cd "$TRASH/C" || exit 1
git checkout -q modifica 2>/dev/null
GS_TEST_READONLY=1 git shared push >/dev/null 2>&1
git checkout -q main 2>/dev/null
expect_eq "copia avanti: su srv/C.git l'unione" \
	"$(git --git-dir="$TRASH/srv/C.git" rev-parse "refs/shared/$ID")" \
	"$(git rev-parse "refs/shared/$ID")"
ci copia-avanti -b modifica
run git shared verify
expect_rc "copia avanti: codice 0" 0
expect_out "copia avanti: costruito sull'ultima versione" \
	"inc/p.h: ok, built on the latest version; $SRV_A does not have it yet: run 'git shared push'"
rm -f "$TRASH/srv/A.git/hooks/pre-receive"

# --- file dichiarato ma assente nel commit ----------------------------------------
cd "$TRASH/C" || exit 1
git checkout -q -b rotto 2>/dev/null
git rm -q inc/p.h
git commit -q -m rotto 2>/dev/null
git push -q origin rotto 2>/dev/null
git checkout -q main 2>/dev/null
ci rotto -b rotto
run git shared verify
expect_rc "assente: codice 1" 1
expect_err "assente: errore" "inc/p.h: declared in .gitshared but not in the commit"

# --- nessuna copia su origin: avviso, --strict, --creator -------------------------
make_repo D
cd "$TRASH/D" || exit 1
git remote add origin "$TRASH/srv/D.git"
put d.txt d
git shared link -c "$SRV_A" "$(sid "$SRV_A" "$ID")" p.h >/dev/null 2>&1
git push -q origin main 2>/dev/null
SRV_D=$(git remote get-url origin)

ci_da "$SRV_D" senza-copia
run git shared verify
expect_rc "senza copia: codice 0" 0
expect_err "senza copia: avviso" \
	"warning: p.h: no version chain on $SRV_D, so the creator is not known: run 'git shared push' once, or use --creator <url>"
run git shared verify --strict
expect_rc "senza copia, --strict: codice 1" 1
expect_err "senza copia, --strict: errore" "error: p.h: no version chain on $SRV_D"
run git shared verify --strict --creator "$SRV_A"
expect_rc "--creator: codice 0" 0
expect_out "--creator: allineato" "p.h: ok, the latest version"
run git shared verify --creator="$SRV_A"
expect_rc "--creator=: codice 0" 0

# A mano nella repo D: la catena locale al posto della copia.
cd "$TRASH/D" || exit 1
run git shared verify
expect_rc "a mano, catena locale: codice 0" 0
expect_out "a mano, catena locale: allineato" "p.h: ok, the latest version"

# --- autorita' irraggiungibile ----------------------------------------------------
ci irraggiungibile
run git shared verify --creator "$TRASH/srv/non-esiste.git"
expect_rc "--creator irraggiungibile: codice 0" 0
expect_err "--creator irraggiungibile: avviso" \
	"the version of the file is not guaranteed to be the latest"
mv "$TRASH/srv/A.git" "$TRASH/srv/A-via.git"
run git shared verify
expect_rc "creatore sparito: codice 0" 0
expect_err "creatore sparito: avviso" \
	"warning: inc/p.h: cannot download the version chain from $SRV_A: the version of the file is not guaranteed to be the latest"
run git shared verify --strict
expect_rc "creatore sparito, --strict: codice 1" 1
expect_err "creatore sparito, --strict: errore" "error: inc/p.h: cannot download"
mv "$TRASH/srv/A-via.git" "$TRASH/srv/A.git"

# --- file solo locale -------------------------------------------------------------
make_repo L
cd "$TRASH/L" || exit 1
put l.h l
git shared set -c l.h >/dev/null
run git shared verify
expect_rc "solo locale: codice 0" 0
expect_out "solo locale: non controllato" \
	"l.h: shared only between local repositories: not checked"

# --- cambio di autorita': verify lo segue -----------------------------------------
cd "$TRASH/A" || exit 1
git remote add sov "$TRASH/srv/S.git"
git shared crown --yes sov p.h >/dev/null 2>&1
SRV_S=$(git remote get-url sov)
sed 's/^l2$/l2 a3/' p.h >p.tmp && mv p.tmp p.h
git add p.h
git commit -q -m a3
git shared publish >/dev/null 2>&1
git shared push >/dev/null 2>&1
expect_eq "crown: la versione nuova e' sul sovrano" \
	"$(git --git-dir="$TRASH/srv/S.git" rev-parse "refs/shared/$ID")" \
	"$(git rev-parse "refs/shared/$ID")"

ci sovrano
run git shared verify
expect_rc "cambio di autorita': codice 0" 0
expect_err "cambio di autorita': confronto con il sovrano" \
	"inc/p.h: not changed here, but $SRV_S has a newer version"
expect_err "cambio di autorita': avviso da decidere" \
	"inc/p.h: checked against $SRV_S, the new authority, which replaces $SRV_A and is not accepted here"
expect_err "cambio di autorita': come decidere" "'git shared crown --accept'"

ci sovrano-divergente -b modifica
run git shared verify
expect_rc "cambio di autorita', divergente: codice 1" 1
expect_err "cambio di autorita', divergente: errore" \
	"changed on an old version, not on the latest of $SRV_S"

# Accettato nella repo C: a mano, nessun avviso sul cambio.
cd "$TRASH/C" || exit 1
git shared pull >/dev/null 2>&1
git shared crown --yes --accept inc/p.h >/dev/null 2>&1
run git shared verify
expect_no_err "accettato: nessun avviso sul cambio" "not accepted here"

done_testing
