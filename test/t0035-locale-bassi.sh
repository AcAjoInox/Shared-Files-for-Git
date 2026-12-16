#!/bin/sh
# t0035-locale-bassi.sh - i problemi di gravita' bassa del locale
# (report/bug-aperti.md §6): .gitshared non condivisibile (B-36), limite
# dei peer (B-38), revert in staging protetto (B-43), sorgente non
# allineata (B-44), cartella degli hook (C-04), path con un a capo (C-08),
# attesa su due righe (C-09), PATH su Windows (C-10), maiuscole su Windows
# (C-12), path assoluti (C-13), messaggi dei peer e di ls-files (C-14),
# intestazione di .gitshared (C-18), link interrotto (C-21), argomenti dei
# testi della tabella dei messaggi (C-15, C-16), maiuscole nei path dei
# comandi e in mv su Windows (C-29), path di .gitshared fuori dalla repo o
# in .git (C-31), ref temporanea dopo un link fallito (C-33).

. "$(dirname "$0")/lib.sh"

make_repo A
cd "$TRASH/A" || exit 1
put p.h v1
put q.h q1
git shared set -c p.h >/dev/null
git shared set -c q.h >/dev/null
ID=$(shared_id p.h)

# --- C-18: .gitshared nasce gia' con l'intestazione, senza file temporanei --------
expect_fail "C-18: nessun .gitshared.new rimasto" test -e .gitshared.new
case "$(sed -n 1p .gitshared)" in
'#'*) ok "C-18: .gitshared comincia con l'intestazione" ;;
*) not_ok "C-18: .gitshared comincia con l'intestazione" "$(sed -n 1p .gitshared)" ;;
esac

# --- B-36: .gitshared non si condivide ---------------------------------------------
run git shared set .gitshared
expect_rc "B-36: set .gitshared: codice 1" 1
expect_err "B-36: lo dice" "cannot be shared itself"
expect_eq "B-36: nessuna attesa" "$(git config --get-regexp '^shared\..*\.pending' | wc -l | tr -d ' ')" "0"

# --- C-13: path assoluti dentro la repo, come per set -----------------------------
ABS=$(pwd -W 2>/dev/null || pwd)
run git shared update "$ABS/p.h"
expect_rc "C-13: update con il path assoluto: codice 0" 0
expect_out "C-13: update con il path assoluto: il file" "p.h"
run git shared log -n 1 "$ABS/p.h"
expect_rc "C-13: log con il path assoluto: codice 0" 0
run git shared update "$TRASH/altrove/p.h"
expect_rc "C-13: path assoluto fuori dalla repo: codice 1" 1
# Un path assoluto che passa da un collegamento alla repo (su macOS TMPDIR
# e' sotto /var -> /private/var): git da' la radice reale.
ln -s "$ABS" "$TRASH/via" 2>/dev/null
if [ -L "$TRASH/via" ]; then
	run git shared update "$TRASH/via/p.h"
	expect_rc "C-13: path assoluto da un collegamento: codice 0" 0
	expect_out "C-13: path assoluto da un collegamento: il file" "p.h"
else
	skip "C-13: path assoluto da un collegamento" "niente collegamenti simbolici"
	skip "C-13: path assoluto da un collegamento: il file" "niente collegamenti simbolici"
fi
rm -rf "$TRASH/via"

# --- C-14: path fuori dalla repo per set: errore, non "cannot run" ----------------
run git shared set ../fuori.h
expect_rc "C-14: set fuori dalla repo: codice 1" 1
expect_err "C-14: set fuori dalla repo: lo dice" "is not a path of this repository"

# --- B-44: link avvisa se la sorgente non e' l'ultima versione --------------------
make_repo B
cd "$TRASH/B" || exit 1
put x.txt x
run git shared link -c ../A/p.h
expect_rc "B-44: sorgente allineata: codice 0" 0
expect_err_none "B-44: sorgente allineata: nessun avviso" "not the latest published version"
cd "$TRASH/A" || exit 1
printf 'locale\n' >>q.h
make_repo B2
cd "$TRASH/B2" || exit 1
put x.txt x
run git shared link -c ../A/q.h
expect_rc "B-44: sorgente con una modifica: codice 0" 0
expect_err "B-44: sorgente con una modifica: avviso" "is not the latest published version"
expect_eq "B-44: scritta l'ultima versione" "$(cat q.h)" "q1"
(cd "$TRASH/A" && git checkout -q -- q.h)

# --- C-12: su Windows il nome della sorgente non distingue le maiuscole -----------
make_repo B3
cd "$TRASH/B3" || exit 1
put x.txt x
case "$(uname -s)" in
MINGW* | MSYS* | CYGWIN*)
	run git shared link -c ../A/P.H
	expect_rc "C-12: link ../A/P.H su Windows: codice 0" 0
	expect_ok "C-12: destinazione con il path dichiarato" test -n "$(git ls-files p.h)"
	;;
*)
	skip "C-12: link ../A/P.H su Windows" "solo Windows"
	skip "C-12: destinazione con il path dichiarato" "solo Windows"
	;;
esac

# --- C-21: un antenato della destinazione e' un file ------------------------------
make_repo C
cd "$TRASH/C" || exit 1
put a x
run git shared link ../A/p.h a/p.h
expect_rc "C-21: destinazione sotto un file: codice 1" 1
expect_err "C-21: lo dice" "a is a file, not a folder"
expect_fail "C-21: nessun .gitshared" test -e .gitshared
expect_eq "C-21: nessuna attesa" "$(pending_op "$ID")" ""
run git shared status
expect_no_out "C-21: nessun file shared" "p.h"

# --- B-36: link con destinazione .gitshared ---------------------------------------
run git shared link ../A/p.h .gitshared
expect_rc "B-36: link su .gitshared: codice 1" 1
expect_err "B-36: link su .gitshared: lo dice" "cannot be shared itself"

# --- B-38: al piu' 32 peer, controllato prima di scrivere -------------------------
make_repo M
cd "$TRASH/M" || exit 1
put m.h m
git shared set -c m.h >/dev/null
IDM=$(shared_id m.h)
k=1
while [ "$k" -le 32 ]; do
	git config --add "shared.$IDM.peer" "$TRASH/finto$k"
	k=$((k + 1))
done
make_repo D
cd "$TRASH/D" || exit 1
put x.txt x
run git shared link ../M/m.h
expect_rc "B-38: gruppo pieno: codice 1" 1
expect_err "B-38: lo dice" "too many peers (at most 32)"
expect_eq "B-38: nessuna attesa" "$(pending_op "$IDM")" ""
expect_fail "B-38: nessun .gitshared" test -e .gitshared

# --- B-43: un revert in staging a una versione vecchia e' protetto ----------------
cd "$TRASH/A" || exit 1
put p.h v2
git shared publish >/dev/null 2>&1
cd "$TRASH/B" || exit 1
git shared update -c p.h >/dev/null 2>&1
expect_eq "B-43: B alla v2" "$(cat p.h)" "v2"
cd "$TRASH/A" || exit 1
put p.h v3
git shared publish >/dev/null 2>&1
cd "$TRASH/B" || exit 1
printf 'v1\n' >p.h
git add p.h
run git shared update p.h
expect_rc "B-43: revert alla v1 in staging: update rifiuta" 1
expect_err "B-43: modifiche locali" "has local changes"
expect_eq "B-43: il revert resta" "$(cat p.h)" "v1"
run git shared update -f p.h
expect_rc "B-43: con -f: codice 0" 0
expect_eq "B-43: con -f arriva la v3" "$(cat p.h)" "v3"
expect_out "U-05: -f dice che ha buttato le modifiche" "p.h: local changes discarded (-f)"
git commit -q -m v3 2>/dev/null
# U-05: divergente, con un'altra modifica sopra; poi -f senza modifiche
put p.h "v3 di B"
cd "$TRASH/A" || exit 1
git shared update -c p.h >/dev/null 2>&1
put p.h v3bis
git shared publish >/dev/null 2>&1
cd "$TRASH/B" || exit 1
printf 'bozza\n' >p.h
run git shared update -f p.h
expect_rc "U-05: divergente con -f, conflitto: codice 1" 1
expect_out "U-05: divergente con -f: lo dice" "p.h: local changes discarded (-f)"
git shared update --theirs p.h >/dev/null 2>&1
git commit -q -m v3bis
cd "$TRASH/A" || exit 1
put p.h v3ter
git shared publish >/dev/null 2>&1
cd "$TRASH/B" || exit 1
run git shared update -f p.h
expect_rc "U-05: -f senza modifiche: codice 0" 0
expect_eq "U-05: -f senza modifiche: versione nuova" "$(cat p.h)" "v3ter"
expect_no_out "U-05: -f senza modifiche: niente da dire" "discarded"
git commit -q -m v3ter 2>/dev/null
# un update applicato e non committato resta "da committare" (D-076)
cd "$TRASH/A" || exit 1
put p.h v4
git shared publish >/dev/null 2>&1
cd "$TRASH/B" || exit 1
git shared update p.h >/dev/null 2>&1
run git shared update p.h
expect_rc "D-076: update ripetuto: codice 0" 0
expect_out "D-076: gia' applicata" "applied but not committed"
git commit -q -m v4 2>/dev/null

# --- C-14: un peer che c'e' ma non ha il file -------------------------------------
make_repo Z
cd "$TRASH/B" || exit 1
git config --add "shared.$ID.peer" "$TRASH/Z"
run git shared update --scan
expect_err "C-14: peer senza il file: lo dice" "peer $TRASH/Z does not have this file"
expect_err_none "C-14: peer senza il file: non 'not reachable'" "peer $TRASH/Z not reachable"
git config --unset "shared.$ID.peer" "$TRASH/Z"

# --- C-08: path con un a capo in .gitshared: voce non valida, gli altri a posto ---
cd "$TRASH/A" || exit 1
cp .gitshared "$TRASH/gitshared.bak"
git config -f .gitshared shared.rotto.id 0123456789abcdef0123456789abcdef
git config -f .gitshared shared.rotto.path "$(printf 'x\ny.h')"
run git shared status
expect_out "C-08: p.h a posto" "p.h"
expect_out "C-08: q.h a posto" "q.h"
expect_no_out "C-08: nessuno stato sbagliato" "diverged"
cp "$TRASH/gitshared.bak" .gitshared

# --- C-09: un'attesa scritta su due righe si chiude -------------------------------
put r.h r1
git shared set r.h >/dev/null 2>&1
IDR=$(shared_id r.h)
V=$(git config "shared.$IDR.pending")
git config --add "shared.$IDR.pending" "$V"
expect_eq "C-09: due righe" "$(git config --get-all "shared.$IDR.pending" | grep -c '^set$')" "2"
git commit -q -m "set r.h" 2>/dev/null
git shared status >/dev/null 2>&1
expect_eq "C-09: attesa chiusa, nessuna riga" "$(git config --get-all "shared.$IDR.pending")" ""

# --- C-04: senza la cartella degli hook si crea -----------------------------------
make_repo H
cd "$TRASH/H" || exit 1
rm -rf .git/hooks
put h.h h
run git shared set -c h.h
expect_rc "C-04: set senza cartella degli hook: codice 0" 0
expect_err_none "C-04: nessun avviso sugli hook" "hook"
expect_ok "C-04: post-merge installato" grep -q ">>> git shared >>>" .git/hooks/post-merge
expect_ok "C-04: post-checkout installato" grep -q ">>> git shared >>>" .git/hooks/post-checkout

# --- C-10: su Windows, senza PATH git non si cerca nella cartella corrente -------
case "$(uname -s)" in
MINGW* | MSYS* | CYGWIN*)
	cp "$BUILD_DIR/git-shared.exe" "$TRASH/H/git.exe"
	env -u PATH "$BUILD_DIR/git-shared.exe" status >"$TRASH/.out" 2>"$TRASH/.err"
	RC=$?
	ERR=$(cat "$TRASH/.err")
	if [ "$RC" -ne 0 ]; then
		ok "C-10: senza PATH: errore"
	else
		not_ok "C-10: senza PATH: errore" "codice 0"
	fi
	expect_err_none "C-10: il git.exe della cartella non e' partito" "is not a git command"
	rm -f "$TRASH/H/git.exe"
	;;
*)
	skip "C-10: senza PATH: errore" "solo Windows"
	skip "C-10: il git.exe della cartella non e' partito" "solo Windows"
	;;
esac

# --- C-31: path con "..", "." , vuoti o .git: voce non valida, link e mv rifiutano -
cd "$TRASH/A" || exit 1
cp .gitshared "$TRASH/gitshared.bak"
for v in ../fuori.h inc/../../fuori.h ./x.h inc//x.h inc/ .git/x.h inc/.GIT/x.h; do
	cp "$TRASH/gitshared.bak" .gitshared
	git config -f .gitshared shared.rotto.id 0123456789abcdef0123456789abcdef
	git config -f .gitshared shared.rotto.path "$v"
	run git shared status
	expect_rc "C-31: path $v: status, codice 0" 0
	expect_err "C-31: path $v: voce non valida" "ignoring invalid entry 'rotto'"
	expect_err_none "C-31: path $v: nessun errore di git" "fatal:"
	expect_out "C-31: path $v: gli altri file ci sono" "p.h"
done
cp "$TRASH/gitshared.bak" .gitshared
# nomi che somigliano ma vanno bene
for v in .github/x.h ..x.h inc/x..h .gitignore; do
	cp "$TRASH/gitshared.bak" .gitshared
	git config -f .gitshared shared.buono.id 0123456789abcdef0123456789abcdef
	git config -f .gitshared shared.buono.path "$v"
	run git shared status
	expect_err_none "C-31: path $v: voce valida" "ignoring invalid entry"
done
cp "$TRASH/gitshared.bak" .gitshared
run git shared mv q.h .git/q.h
expect_rc "C-31: mv in .git: codice 1" 1
expect_err "C-31: mv in .git: lo dice" "invalid destination path: '.git/q.h'"
make_repo L
cd "$TRASH/L" || exit 1
put x.txt x
for v in .git/q.h sub/.git/q.h; do
	run git shared link ../A/q.h "$v"
	expect_rc "C-31: link $v: codice 1" 1
	expect_eq "C-31: link $v: solo il nostro errore" "$ERR" \
		"error: invalid destination path: '$v'"
	expect_fail "C-31: link $v: nessun .gitshared" test -e .gitshared
done

# --- C-33: un link che fallisce dopo il fetch non lascia la ref temporanea --------
put q.h altro
run git shared link ../A/q.h
expect_rc "C-33: link locale senza base: codice 1" 1
expect_eq "C-33: link locale senza base: nessuna ref temporanea" \
	"$(git for-each-ref refs/shared-incoming)" ""
run git shared link --merge ../A/q.h
expect_rc "C-33: poi con --merge: codice 0" 0

# --- C-29: su Windows i comandi non distinguono le maiuscole dei path -------------
make_repo W
cd "$TRASH/W" || exit 1
mkdir inc
put inc/w.h w1
git shared set -c inc/w.h >/dev/null 2>&1
case "$(uname -s)" in
MINGW* | MSYS* | CYGWIN*)
	for c in publish update "log -n 1" branch verify; do
		run git shared $c INC/W.H
		expect_rc "C-29: $c INC/W.H: codice 0" 0
		expect_err_none "C-29: $c INC/W.H: trovato" "is not a shared file"
	done
	run git shared publish inc/altro.h
	expect_rc "C-29: un altro nome resta un errore" 1
	run git shared mv inc/w.h inc/W.h
	expect_rc "C-29: mv che cambia solo le maiuscole: codice 0" 0
	expect_eq "C-29: mv: il nome nuovo nell'index" "$(git ls-files inc)" "inc/W.h"
	expect_eq "C-29: mv: il path in .gitshared" \
		"$(git config -f .gitshared shared.w.h.path)" "inc/W.h"
	git commit -q -m mv 2>/dev/null
	run git shared status
	expect_out "C-29: mv committato: allineato" "aligned"
	# git commit --only rimetterebbe il nome vecchio: -c si rifiuta prima
	run git shared mv -c INC/w.h inc/w.H
	expect_rc "C-29: mv -c solo maiuscole: codice 1" 1
	expect_err "C-29: mv -c solo maiuscole: dice come fare" "without -c or -m, then 'git commit'"
	expect_eq "C-29: mv -c solo maiuscole: niente e' cambiato" "$(git status --porcelain)" ""
	# gia' rinominato e committato con git mv: -c committa solo .gitshared
	git mv inc/W.h inc/w.H
	git commit -q -m "git mv" 2>/dev/null
	run git shared mv -c inc/W.h inc/w.H
	expect_rc "C-29: mv -c dopo git mv committato: codice 0" 0
	expect_eq "C-29: mv -c dopo git mv: il nome in HEAD" \
		"$(git ls-tree -r --name-only HEAD inc)" "inc/w.H"
	expect_eq "C-29: mv -c dopo git mv: niente da committare" "$(git status --porcelain)" ""
	run git shared status
	expect_out "C-29: mv -c dopo git mv: allineato" "aligned"
	expect_out "C-29: mv -c dopo git mv: il path nuovo" "inc/w.H"
	put inc/x.h x1
	run git shared mv inc/w.H inc/X.H
	expect_rc "C-29: mv su un altro file che esiste: codice 1" 1
	expect_err "C-29: mv su un altro file che esiste: lo dice" "already exists"
	run git shared unlink -c INC/W.h
	expect_rc "C-29: unlink: codice 0" 0
	;;
*)
	run git shared publish INC/W.H
	expect_rc "C-29: altrove le maiuscole contano" 1
	;;
esac

# --- C-15, C-16: argomenti dei testi della tabella dei messaggi -------------------
SRC_DIR=$(cd "$TEST_DIR/.." && pwd)
run awk -f "$TEST_DIR/msgcheck.awk" "$SRC_DIR/src/msg.c" "$SRC_DIR"/src/*.c "$SRC_DIR"/utils/*.c
expect_rc "C-16: ogni chiamata ha gli argomenti del suo testo" 0
case "$OUT" in
"checked "[1-9][0-9][0-9]*) ok "C-16: controllate le chiamate (piu' di 100)" ;;
*) not_ok "C-16: controllate le chiamate (piu' di 100)" "$OUT" ;;
esac
C15=$(grep -n '"shared files"\|? "publish" : "update"' "$SRC_DIR"/src/*.c | grep -v '^.*msg\.c:')
expect_eq "C-15: testi fuori dalla tabella" "$C15" ""

done_testing
