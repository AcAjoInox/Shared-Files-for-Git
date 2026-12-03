#!/bin/sh
# t0048-status-peers-letture.sh - status --peers con i file dei peer letti
# in modi diversi (REQ-F-012, D-086).
#
# I peer hanno le ref e la configurazione in tutte le forme che si possono
# trovare: ref sciolte e impacchettate (packed-refs), reftable, un peer
# che e' un worktree (.git e' un file), .git/config con commenti e CRLF, la
# sezione del file solo in un file incluso (git config --local non segue
# gli include: il peer e' uscito). Ogni peer deve dare lo stesso stato in
# ogni passo: same, behind (manca l'ultima versione, avviso tolto),
# announced, newer (status --no-receive). Lo stato visto con git e' il
# riferimento: scritto prima di leggere i file dei peer in C.

. "$(dirname "$0")/lib.sh"

make_repo A
cd "$TRASH/A" || exit 1
put f.h a1
git shared set -c f.h >/dev/null
ID=$(shared_id f.h)

# collega <repo>: una repo che collega f.h di A
collega() {
	cd "$TRASH/$1" || exit 1
	put o.txt o
	git shared link -c ../A/f.h >/dev/null
}

make_repo B # normale
collega B
make_repo P # ref impacchettate
collega P
git init -q -b main --ref-format=reftable "$TRASH/R" # reftable
collega R
make_repo M # W e' un suo worktree
cd "$TRASH/M" || exit 1
put o.txt o
git worktree add -q "$TRASH/W" -b wt
cd "$TRASH/W" || exit 1
git shared link -c ../A/f.h >/dev/null
make_repo K # .git/config con commenti e CRLF
collega K
make_repo N # la sezione solo in un file incluso
collega N

# .git/config di K: commenti, righe vuote, CRLF; uguale per git
cd "$TRASH/K" || exit 1
{ printf '# configurazione di K\n\n'; sed 's/^\(\[shared .*\]\)$/\1 ; la sezione del file/'; } \
	<.git/config | sed 's/$/\r/' >.git/config.nuovo && mv .git/config.nuovo .git/config
expect_eq "K: git legge ancora la sezione" \
	"$(git config --local --get-regexp "^shared\.$ID\." | wc -l | tr -d ' ')" \
	"$(git -C ../B config --local --get-regexp "^shared\.$ID\." | wc -l | tr -d ' ')"

# N: la sezione spostata in un file incluso
cd "$TRASH/N" || exit 1
git config --local --get-regexp "^shared\.$ID\." | while read -r k v; do
	git config -f .git/incluso.cfg --add "$k" "$v"
done
git config --remove-section "shared.$ID"
git config include.path incluso.cfg

# impacchetta: le ref di P in packed-refs
impacchetta() {
	git -C "$TRASH/P" pack-refs --all
	expect_ok "P: la ref di f.h e' impacchettata" \
		test ! -f "$TRASH/P/.git/refs/shared/$ID"
}

# stati <atteso> <descrizione> [<opzioni> [<atteso per W>]]: B, P, R, K
# nello stato atteso, W nel suo (default lo stesso); N sempre uscito. W, il
# worktree, dove gli altri sono indietro o annunciati risulta allineato: e'
# il comportamento di oggi per un peer worktree (B-50), e qui conta solo che
# resti lo stesso.
stati() {
	cd "$TRASH/A" || exit 1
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

# --- tutti allineati --------------------------------------------------------------------
impacchetta
stati same "allineati"

# --- indietro: A pubblica, gli avvisi si tolgono ---------------------------------------
cd "$TRASH/A" || exit 1
put f.h a2
git shared publish >/dev/null 2>&1
T2=$(git rev-parse "refs/shared/$ID")
for r in B P R W K N; do
	rm -f "$TRASH/$r/.git/shared/inbox/$ID/$T2"
	rm -f "$TRASH/M/.git/shared/inbox/$ID/$T2"
done
stati behind "indietro" "" same

# --- annunciata: A pubblica ancora, gli avvisi restano ---------------------------------
put f.h a3
git shared publish >/dev/null 2>&1
stati announced "annunciata" "" same

# --- di nuovo allineati, con la ref di P di nuovo impacchettata ------------------------
for r in B P R W K; do
	(cd "$TRASH/$r" && git shared update -c) >/dev/null 2>&1
done
impacchetta
stati same "di nuovo allineati"

# --- piu' avanti: ogni peer pubblica una versione che A non ha ricevuto ---------------
for r in B P R W K; do
	cd "$TRASH/$r" || exit 1
	printf '%s\n' "da $r" >f.h
	git commit -q -a -m "da $r"
	git shared publish >/dev/null 2>&1
	# A non riceve: l'avviso si toglie, come se non fosse arrivato
	for n in $(ls "$TRASH/A/.git/shared/inbox/$ID" 2>/dev/null); do
		rm -f "$TRASH/A/.git/shared/inbox/$ID/$n"
	done
done
impacchetta
stati newer "piu avanti" --no-receive

done_testing
