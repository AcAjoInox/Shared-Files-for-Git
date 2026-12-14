#!/bin/sh
# t0059-maps-mutex.sh - il mutex nella mappa (D-148, REQ-F-043): la riga
# "# mutex-dir" di status --porcelain, la sezione MUTEX di git shared maps
# (chi tiene il mutex, fino a quando, la coda), il segno M nella tabella, e
# le anomalie che da una repo sola non si vedono: repo che si aspettano a
# vicenda, cartelle dei mutex diverse con due detentori insieme, repo fuori
# dalla mappa che tengono il mutex o aspettano in coda.

. "$(dirname "$0")/lib.sh"

# row <repo>: la riga della tabella di maps per quella repo, spazi compressi
row() {
	printf '%s\n' "$OUT" | sed -n '/^  REPOSITORY/,/^$/p' | tr -s ' ' | grep -F -- " $1 " | sed -n 1p
}

make_repo A
cd "$TRASH/A" || exit 1
put o.txt o
put p.h p
put q.h q
git shared set -c p.h >/dev/null
git shared set -c q.h >/dev/null
P=$(shared_id p.h)
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null
git shared link -c ../A/q.h >/dev/null
make_repo C
cd "$TRASH/C" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null

# --- status --porcelain: la cartella dei mutex -----------------------------
cd "$TRASH/A" || exit 1
run git shared status --porcelain
expect_out "status --porcelain: la cartella dei mutex nell'intestazione" "# mutex-dir $MUTEX_DIR"

# --- tutti liberi: niente sezione, niente segno ------------------------------
run git shared maps --local
expect_rc "mutex liberi: codice 0" 0
expect_no_out "mutex liberi: niente MUTEX" "MUTEX"
expect_no_out "mutex liberi: niente legenda del segno" "M: holds the mutex"

# --- un detentore e una coda ---------------------------------------------------
git shared lock p.h >/dev/null
(cd "$TRASH/B" && git shared lock p.h >/dev/null)
(cd "$TRASH/C" && git shared lock p.h >/dev/null)
run git shared maps --local
expect_rc "un mutex tenuto: codice 0" 0
expect_out "un mutex tenuto: sezione MUTEX" "MUTEX  1 file held"
expect_out "un mutex tenuto: chi lo tiene" "p.h  held by this repository for "
expect_out "un mutex tenuto: quanto resta" " min left)"
expect_out "un mutex tenuto: la coda in ordine" "queue: 1 ../B (waiting "
expect_out "un mutex tenuto: il secondo in coda" ", 2 ../C (waiting "
case "$(row .)" in
*" M "*) ok "un mutex tenuto: segno M nella riga di chi lo tiene" ;;
*) not_ok "un mutex tenuto: segno M nella riga di chi lo tiene" "riga: $(row .)" ;;
esac
case "$(row ../B)" in
*" M "* | *" M") not_ok "un mutex tenuto: nessun segno per chi aspetta" "riga: $(row ../B)" ;;
*) ok "un mutex tenuto: nessun segno per chi aspetta" ;;
esac
expect_out "un mutex tenuto: legenda del segno" "M: holds the mutex of the file (MUTEX)"
expect_out "un mutex tenuto: nessuna anomalia" "ANOMALIES  none"

# la stessa mappa vista da un'altra repo del gruppo
cd "$TRASH/C" || exit 1
run git shared maps --local
expect_out "da C: chi lo tiene, con il nome nella mappa" "p.h  held by ../A for "
expect_out "da C: C in coda e' questa repo" "2 this repository (waiting "

# --- passaggio: il mutex va al primo in coda ---------------------------------
cd "$TRASH/A" || exit 1
git shared unlock p.h >/dev/null
run git shared maps --local
expect_out "dopo unlock: lo tiene il primo in coda" "p.h  held by ../B for "
expect_out "dopo unlock: in coda resta C" "queue: 1 ../C (waiting "
(cd "$TRASH/C" && git shared unlock p.h >/dev/null)

# --- blocco incrociato: B tiene p.h e aspetta q.h, A tiene q.h e aspetta p.h --
git shared lock q.h >/dev/null
git shared lock p.h >/dev/null
(cd "$TRASH/B" && git shared lock q.h >/dev/null)
run git shared maps --local
expect_out "incrocio: due file tenuti" "MUTEX  2 files held"
expect_anomaly "incrocio: l'anomalia dice chi si aspetta" \
	"mutex: this repository and ../B wait for each other"
expect_anomaly "incrocio: e per quale file" \
	"this repository waits for p.h, held by ../B; ../B waits for q.h, held by this repository"
expect_anomaly "incrocio: e quando si scioglie" "Nobody moves until the first turn runs out, at "
cd "$TRASH/C" || exit 1
run git shared maps --local
expect_anomaly "incrocio visto da C: lo stesso ciclo, una volta" "wait for each other"
N=$(maps_anomalies | grep -c "wait for each other")
expect_eq "incrocio: il ciclo si dice una volta sola" "$N" 1
cd "$TRASH/A" || exit 1
git shared unlock p.h q.h >/dev/null
(cd "$TRASH/B" && git shared unlock p.h q.h >/dev/null)
run git shared maps --local
expect_no_out "tutti rilasciati: niente MUTEX" "MUTEX"

# --- cartelle dei mutex diverse -----------------------------------------------
cd "$TRASH/C" || exit 1
git config shared.mutexDir "$TRASH/.mutex2"
git shared lock p.h >/dev/null
cd "$TRASH/A" || exit 1
run git shared maps --local
expect_anomaly "cartelle diverse: anomalia" \
	"p.h: ../C looks at another mutex folder than this repository: its lock does not queue with theirs"
expect_out "cartelle diverse: un detentore solo" "p.h  held by ../C for "
# la vista di A si perde (una repo senza vista, B-50): A prende il mutex
# nella sua cartella, che per lei e' libera, e C lo tiene nella sua
rm -f "$TRASH/A/.git/shared/mutex/$P"
git shared lock p.h >/dev/null
run git shared maps --local
expect_out "due detentori: quello della cartella di questa repo" "p.h  held by this repository for "
expect_out "due detentori: l'altro, con la sua cartella" "also held by ../C, which looks at another mutex folder"
expect_anomaly "due detentori: anomalia" \
	"p.h: this repository and ../C hold the mutex at the same time"
git shared unlock p.h >/dev/null
(cd "$TRASH/C" && git shared unlock p.h >/dev/null && git config --unset shared.mutexDir)
run git shared maps --local
expect_no_out "stessa cartella di nuovo: nessuna anomalia della cartella" "another mutex folder"

# --- repo fuori dalla mappa: tiene il mutex, aspetta in coda -----------------
make_repo D
cd "$TRASH/D" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null
git shared lock p.h >/dev/null
make_repo E
cd "$TRASH/E" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null
git shared lock p.h >/dev/null
rm -rf "$TRASH/D" "$TRASH/E"
cd "$TRASH/A" || exit 1
run git shared maps --local
expect_out "repo cancellate: chi tiene il mutex resta detto" "p.h  held by ../D for "
expect_anomaly "repo cancellata che tiene il mutex" \
	"p.h: ../D holds the mutex but does not share the file in the map (removed, or pruned): the others wait until "
expect_anomaly "repo cancellata in coda" \
	"p.h: ../E is in the mutex queue but does not share the file in the map"

# --- solo la parte remota: niente MUTEX --------------------------------------
run git shared maps --remote
expect_no_out "maps --remote: niente MUTEX" "MUTEX"

done_testing
