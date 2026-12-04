#!/bin/sh
# t0050-ricezione-senza-fetch.sh - ricevere le versioni di un peer locale
# senza git fetch (REQ-F-005, REQ-NF-007).
#
# La versione del peer si legge dai suoi file e gli oggetti si copiano con
# il lettore dei contenuti; T avanza con la sessione delle ref; i "From"
# delle versioni si leggono dai commit. Il riferimento e' la strada di
# prima (git fetch, merge-base, update-ref, git log), che resta il ripiego
# e si forza con GIT_SHARED_TEST_NO_DIRECT: ogni situazione si prova da
# una copia della repo con tutte e due, e deve dare lo stesso status
# --porcelain, la stessa T e una repo sana (git fsck).

. "$(dirname "$0")/lib.sh"

# traccia <comando...>: esegue con trace2; conta <parola> = processi git
# della traccia con quell'argomento
traccia() {
	rm -f "$TRASH/.tr"
	GIT_TRACE2_EVENT="$TRASH/.tr" "$@" >"$TRASH/.tr.out" 2>"$TRASH/.tr.err"
}
conta() {
	grep '"event":"start"' "$TRASH/.tr" | grep -c "\"$1\""
}

# gruppo <A> <B>: A condivide f.h, B lo collega
gruppo() {
	make_repo "$1"
	cd "$TRASH/$1" || exit 1
	printf 'a\nb\nc\nd\ne\n' >f.h
	git add f.h
	git commit -q -m init
	git shared set -c f.h >/dev/null
	make_repo "$2"
	cd "$TRASH/$2" || exit 1
	put o.txt o
	git shared link -c "../$1/f.h" >/dev/null
}

# pubblica <repo> <riga> <testo>: cambia una riga di f.h, committa, pubblica
pubblica() {
	cd "$TRASH/$1" || exit 1
	filtra f.h sed "$2s/.*/$3/"
	git commit -q -a -m "f.h: riga $2 $3"
	git shared publish >/dev/null 2>&1
}

# due_strade <descrizione> <repo>: lo status di <repo> che riceve, dalla
# stessa situazione con le due strade; confronta uscita, T e fsck. Alla
# fine la repo e' quella della strada nuova. $ID = id del file.
due_strade() {
	rm -rf "$TRASH/.copia"
	cp -R "$TRASH/$2" "$TRASH/.copia"
	cd "$TRASH/$2" || exit 1
	GIT_SHARED_TEST_NO_DIRECT=1 git shared status --porcelain >"$TRASH/.vecchia" 2>"$TRASH/.vecchia.err"
	_t_vecchia=$(git rev-parse "refs/shared/$ID")
	rm -rf "$TRASH/$2"
	mv "$TRASH/.copia" "$TRASH/$2"
	cd "$TRASH/$2" || exit 1
	traccia git shared status --porcelain
	read_file "$TRASH/.vecchia"
	_atteso=$_rf
	read_file "$TRASH/.tr.out"
	expect_eq "$1: stesso status --porcelain delle due strade" "$_rf" "$_atteso"
	expect_eq "$1: stessa T" "$(git rev-parse "refs/shared/$ID")" "$_t_vecchia"
}
sana() {
	expect_ok "$1: repo sana (git fsck)" git fsck --strict --no-dangling
}

# --- 1. una versione, poi tre di seguito -------------------------------------------
gruppo A B
cd "$TRASH/A" || exit 1
ID=$(shared_id f.h)
T0=$(git rev-parse "refs/shared/$ID")

pubblica A 1 a1
TA=$(git -C "$TRASH/A" rev-parse "refs/shared/$ID")
due_strade "una versione" B
sana "una versione"
expect_eq "una versione: T di B e' quella di A" "$(git rev-parse "refs/shared/$ID")" "$TA"
expect_eq "una versione: nessun fetch" "$(conta fetch)" 0
expect_eq "una versione: nessun merge-base" "$(conta merge-base)" 0
expect_eq "una versione: nessun git log" "$(conta log)" 0
expect_eq "una versione: una sola sessione update-ref" "$(conta update-ref)" 1
expect_eq "una versione: nessuna ref temporanea" \
	"$(git for-each-ref refs/shared-incoming | wc -l | tr -d ' ')" 0
expect_eq "una versione: il contenuto ricevuto e' quello di A" \
	"$(git cat-file blob "refs/shared/$ID:content")" "$(git -C "$TRASH/A" cat-file blob HEAD:f.h)"
run git shared update -c
expect_rc "una versione: update la applica" 0
expect_eq "una versione: file aggiornato" "$(sed -n 1p f.h)" a1

pubblica A 2 b1
pubblica A 3 c1
pubblica A 4 d1
TA=$(git -C "$TRASH/A" rev-parse "refs/shared/$ID")
due_strade "tre versioni" B
sana "tre versioni"
expect_eq "tre versioni: T di B e' quella di A" "$(git rev-parse "refs/shared/$ID")" "$TA"
expect_eq "tre versioni: nessun fetch" "$(conta fetch)" 0
expect_eq "tre versioni: tutta la storia, come in A" \
	"$(git rev-list "refs/shared/$ID" | tr '\n' ' ')" \
	"$(git -C "$TRASH/A" rev-list "refs/shared/$ID" | tr '\n' ' ')"
(git shared update -c) >/dev/null 2>&1

# --- 2. peer con oggetti e ref impacchettati ---------------------------------------
pubblica A 1 a2
git -C "$TRASH/A" gc -q 2>/dev/null
git -C "$TRASH/A" pack-refs --all
TA=$(git -C "$TRASH/A" rev-parse "refs/shared/$ID")
due_strade "peer impacchettato" B
sana "peer impacchettato"
expect_eq "peer impacchettato: T di B e' quella di A" "$(git rev-parse "refs/shared/$ID")" "$TA"
expect_eq "peer impacchettato: nessun fetch" "$(conta fetch)" 0
(git shared update -c) >/dev/null 2>&1

# --- 3. versioni che divergono: da unire -------------------------------------------
# B pubblica mentre A non si raggiunge; poi A pubblica senza sapere di B.
mv "$TRASH/A" "$TRASH/A.via"
pubblica B 5 e-b
TB=$(git -C "$TRASH/B" rev-parse "refs/shared/$ID")
mv "$TRASH/A.via" "$TRASH/A"
pubblica A 1 a3
TA=$(git -C "$TRASH/A" rev-parse "refs/shared/$ID")
due_strade "da unire" B
sana "da unire"
expect_eq "da unire: T di B resta la sua" "$(git rev-parse "refs/shared/$ID")" "$TB"
expect_eq "da unire: nessun fetch" "$(conta fetch)" 0
expect_ok "da unire: la versione di A e' arrivata" git cat-file -e "$TA^{commit}"
run git shared update -c
expect_rc "da unire: update unisce" 0
expect_eq "da unire: riga di A" "$(sed -n 1p f.h)" a3
expect_eq "da unire: riga di B" "$(sed -n 5p f.h)" e-b
(cd "$TRASH/B" && git shared publish) >/dev/null 2>&1
(cd "$TRASH/A" && git shared update -c) >/dev/null 2>&1

# --- 4. un oggetto del peer che non e' il suo nome ---------------------------------
# Il blob dell'ultima versione di A sostituito con un altro oggetto. La
# copia lo rifiuta (il nome non e' l'hash del contenuto) e lascia il peer
# al fetch: il risultato e' quello della strada di prima, qualunque sia.
pubblica A 2 b4
cd "$TRASH/A" || exit 1
BLOB=$(git rev-parse "refs/shared/$ID:content")
ALTRO=$(git rev-parse "HEAD^{tree}")
F_BLOB=".git/objects/$(printf '%s' "$BLOB" | cut -c1-2)/$(printf '%s' "$BLOB" | cut -c3-)"
F_ALTRO=".git/objects/$(printf '%s' "$ALTRO" | cut -c1-2)/$(printf '%s' "$ALTRO" | cut -c3-)"
if [ -f "$F_BLOB" ] && [ -f "$F_ALTRO" ]; then
	cp "$F_BLOB" "$TRASH/.blob.buono"
	chmod u+w "$F_BLOB"
	cp "$F_ALTRO" "$F_BLOB"
	due_strade "oggetto guasto" B
	expect_eq "oggetto guasto: la copia rinuncia, resta il fetch" "$(conta fetch)" 1
	expect_fail "oggetto guasto: il blob non e' entrato in B" git cat-file -e "$BLOB"
	cp "$TRASH/.blob.buono" "$TRASH/A/$F_BLOB"
else
	skip "oggetto guasto" "gli oggetti di A non sono sciolti"
fi

# --- 5. dove la copia non si puo' fare resta il fetch ------------------------------
# Il peer e' un worktree collegato (.git e' un file): si legge solo con git.
make_repo M
cd "$TRASH/M" || exit 1
put o.txt o
git worktree add -q "$TRASH/W" -b wt
cd "$TRASH/W" || exit 1
printf 'w\n' >w.h
git add w.h
git commit -q -m w.h
git shared set -c w.h >/dev/null
IDW=$(shared_id w.h)
make_repo C
cd "$TRASH/C" || exit 1
put o.txt o
git shared link -c ../W/w.h >/dev/null
cd "$TRASH/W" || exit 1
printf 'w2\n' >w.h
git commit -q -a -m w2
git shared publish >/dev/null 2>&1
cd "$TRASH/C" || exit 1
traccia git shared status
expect_eq "peer worktree: T di C e' quella del peer" "$(git rev-parse "refs/shared/$IDW")" \
	"$(git -C "$TRASH/W" rev-parse "refs/shared/$IDW")"
expect_eq "peer worktree: con un fetch" "$(conta fetch)" 1
expect_eq "peer worktree: nessuna ref temporanea rimasta" \
	"$(git for-each-ref refs/shared-incoming | wc -l | tr -d ' ')" 0
(git shared update -c) >/dev/null 2>&1

# Chi riceve e' un worktree collegato: gli oggetti stanno nella repo
# principale, e non si scrivono da qui.
cd "$TRASH/C" || exit 1
printf 'w3\n' >w.h
git commit -q -a -m w3
git shared publish >/dev/null 2>&1
cd "$TRASH/W" || exit 1
traccia git shared status
expect_eq "riceve un worktree: T e' quella di C" "$(git rev-parse "refs/shared/$IDW")" \
	"$(git -C "$TRASH/C" rev-parse "refs/shared/$IDW")"
expect_ok "riceve un worktree: repo sana" git fsck --strict --no-dangling

# --- 6. molti file da un peer: i processi non crescono con i file ------------------
make_repo P
cd "$TRASH/P" || exit 1
put o.txt o
for k in 1 2 3 4 5; do
	printf 'p%s\n' "$k" >"p$k.h"
	git add "p$k.h"
	git commit -q -m "p$k.h"
	git shared set -c "p$k.h" >/dev/null
done
make_repo Q
cd "$TRASH/Q" || exit 1
put o.txt o
for k in 1 2 3 4 5; do
	git shared link -c "../P/p$k.h" >/dev/null
done
cd "$TRASH/P" || exit 1
for k in 1 2 3 4 5; do
	printf 'p%s-nuovo\n' "$k" >"p$k.h"
done
git commit -q -a -m "tutti i file"
git shared publish >/dev/null 2>&1
cd "$TRASH/Q" || exit 1
traccia git shared status
PROC=$(($(grep -c '"event":"start"' "$TRASH/.tr") - 1))
expect_eq "cinque file: nessun fetch" "$(conta fetch)" 0
expect_eq "cinque file: un solo lettore dei contenuti" "$(conta --batch)" 1
expect_eq "cinque file: una sola sessione update-ref" "$(conta update-ref)" 1
expect_eq "cinque file: nessun merge-base, nessun git log" "$(($(conta merge-base) + $(conta log)))" 0
if [ "$PROC" -le 6 ]; then
	ok "cinque file: al piu' 6 processi git ($PROC)"
else
	not_ok "cinque file: al piu' 6 processi git" "processi: $PROC"
fi
for k in 1 2 3 4 5; do
	IDK=$(shared_id "p$k.h")
	expect_eq "cinque file: T di p$k.h e' quella di P" "$(git rev-parse "refs/shared/$IDK")" \
		"$(git -C "$TRASH/P" rev-parse "refs/shared/$IDK")"
done
expect_ok "cinque file: repo sana" git fsck --strict --no-dangling
run git shared update -c
expect_rc "cinque file: update li applica" 0
expect_eq "cinque file: contenuto dell'ultimo" "$(cat p5.h)" p5-nuovo

# --- 7. il "From" delle versioni: letto dal commit come lo legge git ---------------
# B pubblica una versione sua e poi cambia ancora il file: lo stato dipende
# dal "From" di quella versione (D-137, regola 3). Il messaggio della
# versione riscritto in forme diverse deve dare lo stesso stato che da'
# git log, qualunque esso sia.
gruppo F G
cd "$TRASH/G" || exit 1
IDF=$(shared_id f.h)
filtra f.h sed '5s/.*/e-g/'
git commit -q -a -m "f.h: riga 5"
git shared publish >/dev/null 2>&1
TG=$(git rev-parse "refs/shared/$IDF")
HG=$(git rev-parse HEAD)
filtra f.h sed '4s/.*/d-g/'
git commit -q -a -m "f.h: riga 4"
run git shared status --porcelain
BUONO=$OUT

# riscrive <descrizione> <messaggio>: la versione TG con un altro messaggio
riscrive() {
	{
		git cat-file commit "$TG" | sed '/^$/q'
		printf '%b' "$2"
	} >"$TRASH/.commit"
	_nuovo=$(git hash-object -t commit -w "$TRASH/.commit")
	git update-ref "refs/shared/$IDF" "$_nuovo"
	run env GIT_SHARED_TEST_NO_DIRECT=1 git shared status --porcelain
	_atteso=$(printf '%s' "$OUT" | sed "s/$_nuovo/T/g")
	run git shared status --porcelain
	expect_eq "From, $1: come git log" "$(printf '%s' "$OUT" | sed "s/$_nuovo/T/g")" "$_atteso"
}

riscrive "la forma di publish" "shared: f.h\n\nFrom: $HG\n"
expect_eq "From, la forma di publish: lo stato di prima" \
	"$(printf '%s' "$OUT" | sed "s/$_nuovo/T/g")" "$(printf '%s' "$BUONO" | sed "s/$TG/T/g")"
riscrive "nessun From" "shared: f.h\n"
riscrive "altri trailer intorno" "shared: f.h\n\nSigned-off-by: Uno <uno@example.com>\nFrom: $HG\nReviewed-by: Due <due@example.com>\n"
riscrive "chiave minuscola" "shared: f.h\n\nfrom: $HG\n"
riscrive "spazio prima dei due punti" "shared: f.h\n\nFrom : $HG\n"
riscrive "senza spazio dopo i due punti" "shared: f.h\n\nFrom:$HG\n"
riscrive "due From" "shared: f.h\n\nFrom: $HG\nFrom: $HG\n"
riscrive "From nel titolo" "From: $HG\n"
riscrive "From in un paragrafo di mezzo" "shared: f.h\n\nFrom: $HG\n\nfine\n"
riscrive "riga non trailer prima" "shared: f.h\n\nuna nota\nFrom: $HG\n"
riscrive "riga continuata" "shared: f.h\n\nFrom: $HG\n continua\n"
riscrive "valore che non e' un commit" "shared: f.h\n\nFrom: non-un-oid\n"
riscrive "righe vuote in testa" "\nFrom: $HG\n"
riscrive "ritorno carrello" "shared: f.h\r\n\r\nFrom: $HG\r\n"
riscrive "paragrafo dopo una riga di spazi" "shared: f.h\n  \nFrom: $HG\n"
riscrive "trattini prima" "shared: f.h\n\n---\nFrom: $HG\n"

done_testing
