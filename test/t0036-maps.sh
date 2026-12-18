#!/bin/sh
# t0036-maps.sh - git shared maps (git-shared-maps, D-123), status
# --no-receive (REQ-F-012, D-123) e il lancio degli strati come
# git-shared-<nome> dal PATH (D-124).

. "$(dirname "$0")/lib.sh"

top() {
	git -C "$TRASH/$1" rev-parse --show-toplevel
}
tip() { # <repo> <id>: refs/shared/<id>, "" se non c'e'
	git -C "$TRASH/$1" rev-parse -q --verify "refs/shared/$2"
}
short() { # <repo> <id>: le 7 cifre della versione, come la mappa
	tip "$1" "$2" | cut -c1-7
}
# row <testo>: la riga della matrice che contiene il testo, con gli spazi
# compressi (le colonne sono allineate)
row() {
	printf '%s\n' "$OUT" | tr -s ' ' | grep -F -- "$1" | sed -n 1p
}

# --- strati dal PATH (D-124) --------------------------------------------------------------
make_repo E
cd "$TRASH/E" || exit 1
put o.txt o
run git shared maps -h
expect_rc "git shared maps -h: codice 0" 0
expect_out "git shared maps -h: l'uso di maps" "usage: git shared maps [--all | --local | --remote]"
expect_out "git shared maps -h: le opzioni" "--local    only the repositories on this machine"
run git shared maps --boh
expect_rc "codice di uscita dello strato: 129" 129
expect_err "stderr dello strato" "unknown option: '--boh'"
expect_err "errore d'uso: rimanda a -h" "See 'git shared maps -h'"
run git shared-maps -h
expect_out "git shared-maps: lo lancia git" "usage: git shared maps"
run git shared nonce
expect_rc "sottocomando che non c'e': codice 129" 129
expect_err "sottocomando che non c'e': messaggio" "shared: 'nonce'"
run git shared Maps
expect_err "maiuscole: non e' uno strato" "shared: 'Maps'"
run git shared ../maps
expect_err "separatore: non e' uno strato" "shared: '../maps'"
run git shared -h
expect_out "uso generale: gli strati" "'git shared <name>' runs git-shared-<name>"
run git shared help
expect_out "manuale: gli strati" "maps       show the repositories that share files"
run git shared help maps
expect_rc "il manuale del core non ha la pagina di maps" 129
run git shared maps --help
expect_out "maps --help: la pagina di maps" "GIT-SHARED-MAPS(1)"
git config --global shared.lang it
run git shared maps --help
expect_out "maps --help in italiano" "mostra le repository che condividono file"
git config --global --unset shared.lang

# --- nessun file shared, fuori da una repo --------------------------------------------------
run git shared maps
expect_rc "nessun file: codice 0" 0
expect_out "nessun file: lo dice" "No shared files in this repository."
mkdir "$TRASH/fuori"
cd "$TRASH/fuori" || exit 1
run git shared maps
expect_rc "fuori da una repo: codice 128" 128
expect_err "fuori da una repo: lo dice status" "not a git repository"

# --- tre repo, due file ---------------------------------------------------------------------
make_repo "A dir"
cd "$TRASH/A dir" || exit 1
put common.h v1
put util.h u1
git shared set -c common.h >/dev/null
git shared set -c util.h >/dev/null
IDC=$(shared_id common.h)
IDU=$(shared_id util.h)
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c "../A dir/common.h" >/dev/null
make_repo C
cd "$TRASH/C" || exit 1
put o.txt o
git shared link -c "../A dir/common.h" >/dev/null
git shared link -c "../A dir/util.h" >/dev/null
TOP_A=$(top "A dir")
TOP_B=$(top B)

cd "$TRASH/A dir" || exit 1
run git shared maps
expect_rc "allineati: codice 0" 0
expect_out "intestazione" "LOCAL  3 repositories, 2 shared files, from $TOP_A"
expect_out "intestazione della tabella" "REPOSITORY"
expect_out "colonne" "common.h"
SC=$(short "A dir" "$IDC")
SU=$(short "A dir" "$IDU")
expect_eq "riga di questa repo" "$(row '* .')" "* . aligned $SC aligned $SU"
expect_eq "riga di B: util.h non c'e'" "$(row ' ../B')" " ../B aligned $SC -"
expect_eq "riga di C" "$(row ' ../C')" " ../C aligned $SC aligned $SU"
expect_out "nessuna anomalia" "ANOMALIES  none"
run git shared maps --local
expect_out "--local: la stessa mappa" "3 repositories, 2 shared files"
# colori (D-141): in una pipe solo se chiesti
ESC=$(printf '\033')
expect_no_out "pipe: niente colori" "$ESC"
run git shared maps --color=always
expect_out "--color=always: titolo in grassetto" "${ESC}[1mLOCAL${ESC}[m"
expect_out "--color=always: stato in verde" "${ESC}[32maligned${ESC}[m"
run git shared maps --color --no-color
expect_no_out "--no-color vince se viene dopo" "$ESC"
run git shared maps --color=boh
expect_rc "--color=boh: codice 129" 129
expect_err "--color=boh: messaggio" "--color: 'boh': use always, never or auto"
run git shared maps --no-pager
expect_out "--no-pager in una pipe: la stessa mappa" "LOCAL  3 repositories"

# --- una versione annunciata: maps non la riceve ---------------------------------------------
cd "$TRASH/B" || exit 1
put common.h v2
git shared publish >/dev/null
T_A=$(tip "A dir" "$IDC")
T_C=$(tip C "$IDC")
cd "$TRASH/A dir" || exit 1
run git shared maps
expect_rc "annunciata: codice 0" 0
expect_eq "B ha la versione nuova" "$(row ' ../B')" " ../B aligned $(short B "$IDC") -"
expect_eq "questa repo resta alla sua" "$(row '* .')" "* . aligned $SC aligned $SU"
expect_anomaly "anomalia: avviso fermo qui" "common.h: this repository has a version announced by ../B, not received yet (git shared update)"
expect_anomaly "anomalia: avviso fermo in C" "common.h: ../C has a version announced by ../B, not received yet"
expect_eq "maps non riceve in questa repo" "$(tip "A dir" "$IDC")" "$T_A"
expect_eq "maps non riceve nei peer" "$(tip C "$IDC")" "$T_C"
expect_ok "l'avviso resta nell'inbox" test -n "$(ls "$TRASH/A dir/.git/shared/inbox/$IDC" 2>/dev/null)"

# --- status --no-receive ------------------------------------------------------------------
run git shared status -h
expect_out "status -h: --no-receive" "--no-receive  change nothing here"
run git shared status --no-receive --remote
expect_rc "--no-receive con --remote: codice 129" 129
expect_err "--no-receive con --remote: messaggio" "--no-receive and --remote cannot be used together"
run git shared status --no-receive --porcelain
expect_rc "--no-receive: codice 0" 0
expect_out "--no-receive: stato rispetto alla T locale" "file $IDC aligned active common.h"
expect_out "--no-receive: riga announced" "announced $IDC $TOP_B"
expect_eq "--no-receive: T non avanza" "$(tip "A dir" "$IDC")" "$T_A"
run git shared status --no-receive
expect_out "--no-receive senza porcelain: la nota" "$TOP_B"
expect_eq "--no-receive senza porcelain: T non avanza" "$(tip "A dir" "$IDC")" "$T_A"
git config --unset shared.selfPath
git shared status --no-receive >/dev/null 2>&1
expect_fail "--no-receive: selfPath non scritto" git config --get shared.selfPath
run git shared status --porcelain
expect_out "status: riceve" "file $IDC to-apply active common.h"
expect_no_out "status: nessuna riga announced" "announced $IDC"
expect_ok "status: selfPath scritto" git config --get shared.selfPath
git shared update -c >/dev/null
cd "$TRASH/C" || exit 1
git shared update -c >/dev/null

# catena assente: --no-receive non la ricostruisce
git update-ref -d "refs/shared/$IDU"
run git shared status --no-receive --porcelain
expect_out "--no-receive: catena assente" "chain-missing $IDU"
expect_eq "--no-receive: catena non ricostruita" "$(tip C "$IDU")" ""
cd "$TRASH/A dir" || exit 1
run git shared maps
expect_anomaly "maps: catena mancante" "util.h: ../C is missing the version chain"
cd "$TRASH/C" || exit 1
git shared status >/dev/null 2>&1
expect_ok "status: catena ricostruita" test -n "$(tip C "$IDU")"

# --- da pubblicare, peer da una parte sola -----------------------------------------------------
put util.h u2
cd "$TRASH/A dir" || exit 1
run git shared maps
expect_out "C da pubblicare" "to-publish  $(short C "$IDU")"
git -C "$TRASH/B" config --fixed-value --unset "shared.$IDC.peer" "$TOP_A"
run git shared maps
expect_anomaly "peer da una parte sola" "common.h: this repository lists ../B as a peer, which does not list it back"
git -C "$TRASH/B" config --add "shared.$IDC.peer" "$TOP_A"
run git shared maps
expect_no_out "peer di nuovo nei due versi" "does not list it back"

# --- un peer spostato ------------------------------------------------------------------------
mv "$TRASH/C" "$TRASH/C2"
run git shared maps
expect_rc "peer sparito: codice 0" 0
expect_out "peer sparito: due repo" "2 repositories, 2 shared files"
expect_anomaly "peer sparito: anomalia" "common.h: this repository lists ../C as a peer, which no longer exists (git shared prune)"
expect_anomaly "peer sparito: anche da B" "common.h: ../B lists ../C as a peer, which no longer exists"
mv "$TRASH/C2" "$TRASH/C"

# --- da un'altra repo, da una sottocartella --------------------------------------------------
mkdir -p "$TRASH/B/sub"
cd "$TRASH/B/sub" || exit 1
run git shared maps
expect_out "da B: intestazione" "from $TOP_B"
expect_eq "da B: B e' questa repo" "$(row '* .')" "* . aligned $(short B "$IDC") -"
expect_eq "da B: A relativa a B" "$(row ' ../A dir')" " ../A dir aligned $(short B "$IDC") aligned $(short "A dir" "$IDU")"

# --- un'attesa da committare ------------------------------------------------------------------
cd "$TRASH/A dir" || exit 1
put x.h x
git shared set x.h >/dev/null
run git shared maps
expect_out "attesa: stato pending" "pending"
expect_anomaly "attesa: anomalia" "x.h: this repository is waiting for a commit"
git commit -q -m x
run git shared maps
expect_no_out "attesa completata dal commit" "waiting for a commit"

done_testing
