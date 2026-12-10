#!/bin/sh
# t0015-status-peers.sh - git shared status --peers (REQ-F-012, D-086), e
# con i file dei peer letti in ogni forma (D-139).

. "$(dirname "$0")/lib.sh"

top() {
	git -C "$TRASH/$1" rev-parse --show-toplevel
}

# group <sorgente> <peer...>
group() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	put p.h v1
	git shared set -c p.h >/dev/null
	src=$1
	shift
	for R in "$@"; do
		make_repo "$R"
		cd "$TRASH/$R" || exit 1
		put o.txt o
		git shared link -c "../$src/p.h" >/dev/null
	done
}

group A B C
TOP_A=$(top A)
TOP_B=$(top B)
TOP_C=$(top C)

# --- argomenti ------------------------------------------------------------------------
cd "$TRASH/A" || exit 1
run git shared status --boh
expect_rc "opzione sconosciuta: codice 129" 129
run git shared status x
expect_rc "argomento: codice 129" 129
run git shared status -h
expect_out "uso: --peers" "--peers       also show whether each peer has the same version"
run git shared status --help
expect_out "manuale: --peers" "Also shows, for each peer"
run git shared status
expect_no_out "senza --peers: nessun peer" "peers"

# --- tutti allineati ---------------------------------------------------------------------
run git shared status --peers
expect_rc "--peers: codice 0" 0
expect_out "--peers: prima riga" "    peers  $TOP_B: same version"
expect_out "--peers: righe successive allineate" "           $TOP_C: same version"
expect_eq "--peers: niente scritto nei peer" "$(git -C ../B for-each-ref refs/shared-incoming)" ""

# --- peer indietro: manca l'ultima versione ------------------------------------------------
mv "$TRASH/C" "$TRASH/C.off"
put p.h v2
git shared publish >/dev/null 2>&1
run git shared status --peers
expect_out "irraggiungibile perche' spostato: non trovato" "$TOP_C: not found: if it was deleted, run 'git shared prune'"
mv "$TRASH/C.off" "$TRASH/C"
run git shared status --peers
expect_out "indietro: publish" "$TOP_C: older version: run 'git shared publish'"
expect_out "indietro: B annunciata, non ancora ricevuta" "$TOP_B: announced, not received yet: nothing to do"
git shared publish >/dev/null 2>&1
run git shared status --peers
expect_out "dopo publish: C annunciata" "$TOP_C: announced, not received yet: nothing to do"
for R in B C; do (cd "$TRASH/$R" && git shared status >/dev/null 2>&1); done # ricevono
run git shared status --peers
expect_out "dopo la ricezione: C allineato" "$TOP_C: same version"

# --- peer avanti: ha una versione che qui non c'e' --------------------------------------
mv "$TRASH/A" "$TRASH/A.off"
cd "$TRASH/B" || exit 1
git shared update -c >/dev/null 2>&1
put p.h v3
git shared publish >/dev/null 2>&1
mv "$TRASH/A.off" "$TRASH/A"
cd "$TRASH/A" || exit 1
run git shared status --peers
expect_out "avanti: update" "$TOP_B: newer or different version: run 'git shared update --scan'"
git shared update --scan -c >/dev/null 2>&1 # A era spostata: nessun avviso
run git shared status --peers
expect_out "dopo update: B allineato" "$TOP_B: same version"
expect_out "dopo update: C annunciata da B" "$TOP_C: announced, not received yet: nothing to do"

# --- divergenza tra peer: versione diversa ---------------------------------------------------
mv "$TRASH/A" "$TRASH/A.off"
cd "$TRASH/C" || exit 1
git shared update -c >/dev/null 2>&1
put p.h v4-c
git shared publish >/dev/null 2>&1
mv "$TRASH/A.off" "$TRASH/A"
cd "$TRASH/A" || exit 1
printf 'v4-a\n' >p.h
git commit -q -a -m "v4-a"
git shared publish >/dev/null 2>&1
git -C ../C fetch -q "$TOP_A" "+refs/shared/$(shared_id p.h):refs/tmp-a" 2>/dev/null
git fetch -q "$TOP_C" "+refs/shared/$(shared_id p.h):refs/tmp-c" 2>/dev/null
run git shared status --peers
expect_out "divergente (oggetto presente): update" "$TOP_C: newer or different version: run 'git shared update --scan'"

# --- peer uscito, nessuna versione, illeggibile -----------------------------------------------
group D E F G
ID=$(cd "$TRASH/D" && shared_id p.h)
mv "$TRASH/D" "$TRASH/D.off"
cd "$TRASH/E" || exit 1
git shared unlink -c p.h >/dev/null 2>&1
mv "$TRASH/D.off" "$TRASH/D"
git -C "$TRASH/F" update-ref -d "refs/shared/$ID"
TOP_G=$(top G)
cp "$TRASH/G/.git/config" "$TRASH/G.config"
printf 'non e[ un config valido\n' >"$TRASH/G/.git/config"
cd "$TRASH/D" || exit 1
run git shared status --peers
expect_out "uscito: prune" "$(top E): no longer shares the file: run 'git shared prune'"
expect_out "senza versione: publish" "$(top F): no version yet: run 'git shared publish'"
expect_out "illeggibile" "$TOP_G: cannot be read now"
cp "$TRASH/G.config" "$TRASH/G/.git/config"

# --- nessun peer, file in attesa --------------------------------------------------------------
make_repo S
cd "$TRASH/S" || exit 1
put o.txt o
put s.h s
git shared set -c s.h >/dev/null
put n.h n
git shared set n.h >/dev/null
run git shared status --peers
expect_out "senza peer: (none)" "    peers  (none)"
expect_eq "in attesa: nessuna riga peers per n.h" "$(git shared status --peers | grep -c peers)" "1"


# --- letture: i file dei peer in ogni forma (D-139) ---------------------------------
# I peer hanno le ref e la configurazione in tutte le forme che si possono
# trovare: ref sciolte e impacchettate (packed-refs), reftable, un peer
# che e' un worktree (.git e' un file), .git/config con commenti e CRLF, la
# sezione del file solo in un file incluso (git config --local non segue
# gli include: il peer e' uscito). Ogni peer deve dare lo stesso stato in
# ogni passo: same, behind (manca l'ultima versione, avviso tolto),
# announced, newer (status --no-receive). Lo stato visto con git e' il
# riferimento: scritto prima di leggere i file dei peer in C. Repo in
# $TRASH/l.
L=$TRASH/l
mkdir "$L"

make_repo l/A
cd "$L/A" || exit 1
put f.h a1
git shared set -c f.h >/dev/null
ID=$(shared_id f.h)

# collega <repo>: una repo che collega f.h di A
collega() {
	cd "$L/$1" || exit 1
	put o.txt o
	git shared link -c ../A/f.h >/dev/null
}

make_repo l/B # normale
collega B
make_repo l/P # ref impacchettate
collega P
git init -q -b main --ref-format=reftable "$L/R" # reftable
collega R
make_repo l/M # W e' un suo worktree
cd "$L/M" || exit 1
put o.txt o
git worktree add -q "$L/W" -b wt
cd "$L/W" || exit 1
git shared link -c ../A/f.h >/dev/null
make_repo l/K # .git/config con commenti e CRLF
collega K
make_repo l/N # la sezione solo in un file incluso
collega N

# .git/config di K: commenti, righe vuote, CRLF; uguale per git
cd "$L/K" || exit 1
{ printf '# configurazione di K\n\n'; sed 's/^\(\[shared .*\]\)$/\1 ; la sezione del file/'; } \
	<.git/config | sed 's/$/\r/' >.git/config.nuovo && mv .git/config.nuovo .git/config
expect_eq "K: git legge ancora la sezione" \
	"$(git config --local --get-regexp "^shared\.$ID\." | wc -l | tr -d ' ')" \
	"$(git -C ../B config --local --get-regexp "^shared\.$ID\." | wc -l | tr -d ' ')"

# N: la sezione spostata in un file incluso
cd "$L/N" || exit 1
git config --local --get-regexp "^shared\.$ID\." | while read -r k v; do
	git config -f .git/incluso.cfg --add "$k" "$v"
done
git config --remove-section "shared.$ID"
git config include.path incluso.cfg

# impacchetta: le ref di P in packed-refs
impacchetta() {
	git -C "$L/P" pack-refs --all
	expect_ok "P: la ref di f.h e' impacchettata" \
		test ! -f "$L/P/.git/refs/shared/$ID"
}

# stati <atteso> <descrizione> [<opzioni> [<atteso per W>]]: B, P, R, K
# nello stato atteso, W nel suo (default lo stesso); N sempre uscito. W, il
# worktree, dove gli altri sono indietro o annunciati risulta allineato: e'
# il comportamento di oggi per un peer worktree (B-50), e qui conta solo che
# resti lo stesso.
stati() {
	cd "$L/A" || exit 1
	git shared status --peers --porcelain $3 >"$TRASH/porc" 2>/dev/null
	for r in B P R K; do
		expect_eq "$2: $r $1" \
			"$(sed -n "s|^peer $ID \([a-z]*\) .*/$r\$|\1|p" "$TRASH/porc")" "$1"
	done
	expect_eq "$2: W ${4:-$1}" \
		"$(sed -n "s|^peer $ID \([a-z]*\) .*/W\$|\1|p" "$TRASH/porc")" "${4:-$1}"
	expect_eq "$2: N uscito (include non seguito)" \
		"$(sed -n "s|^peer $ID \([a-z]*\) .*/N\$|\1|p" "$TRASH/porc")" left
}

# --- letture: tutti allineati --------------------------------------------------------------------
impacchetta
stati same "allineati"

# --- letture: indietro: A pubblica, gli avvisi si tolgono ---------------------------------------
cd "$L/A" || exit 1
put f.h a2
git shared publish >/dev/null 2>&1
T2=$(git rev-parse "refs/shared/$ID")
for r in B P R W K N; do
	rm -f "$L/$r/.git/shared/inbox/$ID/$T2"
	rm -f "$L/M/.git/shared/inbox/$ID/$T2"
done
stati behind "indietro" "" same

# --- letture: annunciata: A pubblica ancora, gli avvisi restano ---------------------------------
put f.h a3
git shared publish >/dev/null 2>&1
stati announced "annunciata" "" same

# --- letture: di nuovo allineati, con la ref di P di nuovo impacchettata ------------------------
for r in B P R W K; do
	(cd "$L/$r" && git shared update -c) >/dev/null 2>&1
done
impacchetta
stati same "di nuovo allineati"

# --- letture: piu' avanti: ogni peer pubblica una versione che A non ha ricevuto ---------------
for r in B P R W K; do
	cd "$L/$r" || exit 1
	printf '%s\n' "da $r" >f.h
	git commit -q -a -m "da $r"
	git shared publish >/dev/null 2>&1
	# A non riceve: l'avviso si toglie, come se non fosse arrivato
	for n in $(ls "$L/A/.git/shared/inbox/$ID" 2>/dev/null); do
		rm -f "$L/A/.git/shared/inbox/$ID/$n"
	done
done
impacchetta
stati newer "piu avanti" --no-receive

# --- U-01: un'unione committata resta da pubblicare ----------------------------------------------
# L'unione nasce in T con update: dopo il commit il file e' allineato, ma
# nessun peer ha la versione unita. Status lo dice finche' publish non la
# annuncia, o finche' i peer non l'hanno presa da soli.
U=$TRASH/u
mkdir "$U"
make_repo u/A
cd "$U/A" || exit 1
printf 'l1\nl2\nl3\n' >q.h
git add q.h
git commit -q -m q.h
git shared set -c q.h >/dev/null
IDU=$(shared_id q.h)
for R in B C; do
	make_repo "u/$R"
	cd "$U/$R" || exit 1
	put o.txt o
	git shared link -c ../A/q.h >/dev/null
done
# unione <riga 1> <riga 3>: A cambia la prima riga e pubblica, B cambia la
# terza, unisce con update e committa
unione() {
	cd "$U/A" || exit 1
	filtra q.h sed "1s/.*/$1/"
	git commit -q -a -m "$1"
	git shared publish >/dev/null 2>&1
	cd "$U/B" || exit 1
	filtra q.h sed "3s/.*/$2/"
	git commit -q -a -m "$2"
	git shared update >/dev/null 2>&1
	git commit -q -a -m unione
}
unione A1 B3
expect_eq "U-01: l'unione ha le due righe" "$(tr '\n' ' ' <q.h)" "A1 l2 B3 "
expect_eq "U-01: il segno e' la versione unita" \
	"$(git config "shared.$IDU.toAnnounce")" "$(git rev-parse "refs/shared/$IDU")"
run git shared status
expect_out "U-01: unione committata: da pubblicare" "    state  to publish"
run git shared status --porcelain
expect_out "U-01: porcelain: to-publish" "file $IDU to-publish active q.h"
run git shared publish
expect_rc "U-01: publish: codice 0" 0
expect_out "U-01: publish annuncia l'unione" "q.h: 2 of 2 peers notified"
expect_no_out "U-01: publish non crea un'altra versione" "new version created"
expect_eq "U-01: publish toglie il segno" "$(git config "shared.$IDU.toAnnounce")" ""
run git shared status
expect_out "U-01: dopo publish: allineato" "    state  aligned"
for R in A C; do
	(cd "$U/$R" && git shared update -c) >/dev/null 2>&1
done
# I peer prendono l'unione da soli (update --scan): niente da annunciare,
# anche se il segno c'e' ancora.
unione A1b B3b
run git shared status
expect_out "U-01: seconda unione: da pubblicare" "    state  to publish"
for R in A C; do
	(cd "$U/$R" && git shared update --scan -c) >/dev/null 2>&1
done
cd "$U/B" || exit 1
run git shared status
expect_out "U-01: i peer l'hanno gia' presa: allineato" "    state  aligned"

done_testing
