# lib.sh - funzioni comuni dei test di git shared.
#
# Uso, in testa a ogni t*.sh:   . "$(dirname "$0")/lib.sh"
#
# Ogni test gira in una cartella temporanea ($TRASH), cancellata alla fine,
# con l'eseguibile di build/ in testa al PATH e senza la configurazione git
# dell'utente o del sistema. Output nel formato TAP ("ok N - ...").

TEST_DIR=$(cd "$(dirname "$0")" && pwd)
BUILD_DIR=$(cd "$TEST_DIR/../build" && pwd) || {
	echo "Bail out! manca build/: lanciare 'make'"
	exit 1
}
PATH="$BUILD_DIR:$PATH"
export PATH

TRASH=$(mktemp -d "${TMPDIR:-/tmp}/git-shared-test.XXXXXX")
trap 'rm -rf "$TRASH"' EXIT
# Su Windows $TRASH in forma C:/..., quella di git.exe e di git shared
# (pwd -W, solo in MSYS). Lanciato da make (MinGW, nativo) sh riceve
# TMPDIR come /c/...: un path che arriva al programma come argomento viene
# convertito in C:/..., uno scritto in un oggetto o in un file no, e i due
# non sono piu' lo stesso URL (t0034 S-12, t0035 C-14).
# Altrove il path reale (pwd -P), quello che scrive git: su macOS TMPDIR
# e' sotto /var, un collegamento a /private/var. I collegamenti si provano
# apposta (t0035 C-13).
TRASH=$(cd "$TRASH" && { pwd -W 2>/dev/null || pwd -P; })

# Ambiente isolato e riproducibile.
HOME="$TRASH"
# git non risale oltre la cartella di $TRASH: se TMPDIR sta dentro una repo,
# le cartelle "fuori da una repo" dei test restano tali. Su Windows il path
# in forma C:/..., quella che legge git.exe (pwd -W, solo in MSYS).
GIT_CEILING_DIRECTORIES=$(cd "$(dirname "$TRASH")" &&
	{ pwd -W 2>/dev/null || pwd -P; })
export GIT_CEILING_DIRECTORIES
GIT_CONFIG_NOSYSTEM=1
GIT_AUTHOR_NAME="Test Author"
GIT_AUTHOR_EMAIL="author@example.com"
GIT_COMMITTER_NAME="Test Committer"
GIT_COMMITTER_EMAIL="committer@example.com"
export HOME GIT_CONFIG_NOSYSTEM GIT_AUTHOR_NAME GIT_AUTHOR_EMAIL \
	GIT_COMMITTER_NAME GIT_COMMITTER_EMAIL

# Niente manutenzione automatica di git: dopo ogni commit e ogni fetch git
# lancerebbe "git maintenance run --auto", un processo in piu' (~30 ms su
# Windows, ~4% dei processi della suite) che in repo di prova non serve
# mai. Scritto nel file, senza un processo git. Chi la vuole (t0029) la
# riaccende con git config --global maintenance.auto true.
printf '[maintenance]\n\tauto = false\n' >"$HOME/.gitconfig"

# La cartella dei mutex (git shared lock, D-147) dentro $TRASH, non in
# quella dell'utente: esiste solo mentre un test tiene un mutex.
MUTEX_DIR="$TRASH/.mutex"
printf '[shared]\n\tmutexDir = %s\n' "$MUTEX_DIR" >>"$HOME/.gitconfig"

n_test=0
n_fail=0

ok() {
	n_test=$((n_test + 1))
	echo "ok $n_test - $1"
}

not_ok() {
	n_test=$((n_test + 1))
	n_fail=$((n_fail + 1))
	echo "not ok $n_test - $1"
	shift
	for line in "$@"; do
		echo "#   $line"
	done
}

# skip <descrizione> <motivo>: test che qui non ha senso (direttiva TAP)
skip() {
	n_test=$((n_test + 1))
	echo "ok $n_test - $1 # SKIP $2"
}

# has_exec_bit: il filesystem conserva il bit di esecuzione. Su Windows no:
# Git Bash considera eseguibile ogni file che comincia con "#!".
has_exec_bit() {
	printf '#!/bin/sh\n' >"$TRASH/.exec"
	chmod 644 "$TRASH/.exec"
	! [ -x "$TRASH/.exec" ]
}

# filtra <file> <comando...>: riscrive il file con l'output del comando
# che lo legge da stdin; es. filtra f.h sed '5s/.*/E/'. Al posto di
# "sed -i", che e' diverso tra GNU sed e BSD sed (macOS).
filtra() {
	_fi_f=$1
	shift
	"$@" <"$_fi_f" >"$TRASH/.filtra" && mv "$TRASH/.filtra" "$_fi_f"
}

nl='
'

# read_file <file>: il contenuto del file in $_rf, come $(cat <file>)
# (senza gli a capo finali), ma senza processi: in MSYS ogni $(...) con
# un comando esterno e' un fork emulato. Non toglie i \r: l'output e' in
# LF anche su Windows (D-140), e un CR fa fallire il confronto. Per output
# di testo: i byte NUL non sono garantiti.
read_file() {
	_rf=
	while IFS= read -r _rf_l; do
		_rf=$_rf$_rf_l$nl
	done <"$1"
	_rf=$_rf$_rf_l
	while :; do
		case $_rf in
		*"$nl") _rf=${_rf%"$nl"} ;;
		*) break ;;
		esac
	done
}

# run <comando...>: esegue e salva codice di uscita, stdout e stderr
# in $RC, $OUT, $ERR.
run() {
	"$@" >"$TRASH/.out" 2>"$TRASH/.err"
	RC=$?
	read_file "$TRASH/.out"
	OUT=$_rf
	read_file "$TRASH/.err"
	ERR=$_rf
}

# expect_rc <descrizione> <codice atteso>
expect_rc() {
	if [ "$RC" -eq "$2" ]; then
		ok "$1"
	else
		not_ok "$1" "codice di uscita $RC, atteso $2" "stderr: $ERR"
	fi
}

# expect_out <descrizione> <testo>: stdout contiene il testo
expect_out() {
	case "$OUT" in
	*"$2"*) ok "$1" ;;
	*) not_ok "$1" "stdout non contiene: $2" "stdout: $OUT" ;;
	esac
}

# maps_anomalies: la sezione ANOMALIES di git shared maps in $OUT, una
# anomalia per riga, come "<testa>: <testo> (<comando>)" (D-141)
maps_anomalies() {
	printf '%s\n' "$OUT" | awk '
		function flush() { if (line != "") print line; line = "" }
		/^ANOMALIES/ { on = 1; next }
		!on { next }
		/^  ! / { flush(); h = substr($0, 5); next }
		/^      -> / { line = line " (" substr($0, 10) ")"; next }
		/^    [^ ]/ { flush(); line = h ": " substr($0, 5); next }
		END { flush() }'
}

# expect_anomaly <descrizione> <testo>: un'anomalia di maps contiene il testo
expect_anomaly() {
	case "$(maps_anomalies)" in
	*"$2"*) ok "$1" ;;
	*) not_ok "$1" "anomalie senza: $2" "stdout: $OUT" ;;
	esac
}

# expect_err <descrizione> <testo>: stderr contiene il testo
expect_err() {
	case "$ERR" in
	*"$2"*) ok "$1" ;;
	*) not_ok "$1" "stderr non contiene: $2" "stderr: $ERR" ;;
	esac
}

# expect_no_out <descrizione> <testo>: stdout NON contiene il testo
expect_no_out() {
	case "$OUT" in
	*"$2"*) not_ok "$1" "stdout contiene: $2" ;;
	*) ok "$1" ;;
	esac
}

# expect_no_err <descrizione> <testo>: stderr NON contiene il testo
expect_no_err() {
	case "$ERR" in
	*"$2"*) not_ok "$1" "stderr contiene: $2" ;;
	*) ok "$1" ;;
	esac
}

# make_repo <nome>: repo git vuota in $TRASH/<nome>, branch iniziale main
make_repo() {
	git init -q -b main "$TRASH/$1"
}

# expect_eq <descrizione> <ottenuto> <atteso>
# stderr senza il testo
expect_err_none() {
	case "$ERR" in
	*"$2"*) not_ok "$1" "stderr: $ERR" ;;
	*) ok "$1" ;;
	esac
}

expect_eq() {
	if [ "$2" = "$3" ]; then
		ok "$1"
	else
		not_ok "$1" "ottenuto: '$2'" "atteso:   '$3'"
	fi
}

# expect_ok <descrizione> <comando...>: il comando termina con 0
expect_ok() {
	desc=$1
	shift
	if "$@" >/dev/null 2>&1; then
		ok "$desc"
	else
		not_ok "$desc" "comando fallito: $*"
	fi
}

# expect_fail <descrizione> <comando...>: il comando termina con errore
expect_fail() {
	desc=$1
	shift
	if "$@" >/dev/null 2>&1; then
		not_ok "$desc" "comando riuscito: $*"
	else
		ok "$desc"
	fi
}

# put <file> <contenuto>: scrive il file e lo committa. L'output degli
# hook (avvisi, pubblicazione) e' scartato: lo verifica t0006-hooks.sh.
put() {
	printf '%s\n' "$2" >"$1"
	git add -- "$1"
	git commit -q -m "$1: $2" 2>/dev/null
}

# shared_id <nome>: id della voce <nome> in .gitshared (repo corrente)
shared_id() {
	git config -f .gitshared "shared.$1.id"
}

# pending_op <id> [<repo>]: operazione in attesa, la prima riga della
# chiave shared.<id>.pending ("" se nessuna, D-113)
pending_op() {
	git -C "${2:-.}" config "shared.$1.pending" 2>/dev/null | sed -n 1p
}

# pending_field <id> <campo>: campo dell'attesa (path, branch, remote,
# commit, source), una riga della chiave; la sorgente e' il resto (D-113)
pending_field() {
	case "$2" in
	path) _pf=2p ;;
	branch) _pf=3p ;;
	remote) _pf=4p ;;
	commit) _pf=5p ;;
	*) _pf='6,$p' ;;
	esac
	git config "shared.$1.pending" 2>/dev/null | sed -n "$_pf"
}

# Una nascita valida che nessuna catena ha (D-130): per le prove d'errore.
FAKE_BIRTH=0000000000000000000000000000000000000001

# sid <url|remote> <id>: l'ID firmato <id><nascita> del file nella repo
# all'URL (D-130): la catena scaricata in una repo d'appoggio, la nascita e'
# la versione con "creator" il cui genitore non ce l'ha. Vuota se l'URL non
# ha la catena.
sid() {
	_sid_u=$1
	if git remote get-url "$1" >/dev/null 2>&1; then
		_sid_u=$(git remote get-url "$1")
	fi
	[ -d "$TRASH/.sid" ] || git init -q --bare "$TRASH/.sid"
	_sid_b=
	if git --git-dir="$TRASH/.sid" fetch -q "$_sid_u" "+refs/shared/$2:refs/sid" 2>/dev/null; then
		for _sid_c in $(git --git-dir="$TRASH/.sid" rev-list refs/sid); do
			if git --git-dir="$TRASH/.sid" cat-file -e "$_sid_c:creator" 2>/dev/null &&
				! git --git-dir="$TRASH/.sid" cat-file -e "$_sid_c^:creator" 2>/dev/null; then
				_sid_b=$_sid_c
			fi
		done
	fi
	printf '%s%s' "$2" "$_sid_b"
}

# vtree [-g <git>] [<genitore> ...]: come "git mktree" sulle voci lette
# dallo stdin, piu' la voce "vector" (D-142) di una versione nuova con quei
# genitori: il massimo per asse dei loro vettori e un asse nuovo
# ("big-bang 1 0"), come farebbe una repo che scrive per la prima volta.
# Per le versioni costruite a mano con il plumbing. -g: il comando git da
# usare (una funzione del test, per un'altra repo).
vtree() {
	_vg=git
	if [ "$1" = -g ]; then
		_vg=$2
		shift 2
	fi
	{
		cat
		printf '100644 blob %s\tvector\n' "$(
			{
				for _vp in "$@"; do
					"$_vg" cat-file blob "$_vp:vector" 2>/dev/null |
						sed "s/^big-bang /$("$_vg" rev-parse "$_vp") /"
				done
			} | awk '
				!($1 in n) { order[++k] = $1 }
				!($1 in n) || ($2 + 0) > n[$1] || (($2 + 0) == n[$1] && ($3 + 0) > at[$1]) {
					n[$1] = $2 + 0
					at[$1] = $3 + 0
				}
				END {
					for (i = 1; i <= k; i++) print order[i], n[order[i]], at[order[i]]
					print "big-bang 1 0"
				}' | "$_vg" hash-object -w --stdin
		)"
	} | "$_vg" mktree
}

# vretree <genitore>: il tree di una versione nuova con le stesse voci del
# genitore e il vettore che le spetta (vtree).
vretree() {
	git ls-tree "$1" | grep -v "$(printf '\tvector')\$" | vtree "$1"
}

# done_testing: piano TAP; codice di uscita 1 se un test e' fallito
done_testing() {
	echo "1..$n_test"
	[ "$n_fail" -eq 0 ]
}
