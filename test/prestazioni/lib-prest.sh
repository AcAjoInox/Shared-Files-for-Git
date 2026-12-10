# lib-prest.sh - funzioni comuni dei test di prestazioni.
#
# Uso, in testa a ogni p*.sh:   . "$(dirname "$0")/lib-prest.sh"
#
# Si lanciano con bash, uno alla volta (run.sh): i tempi si prendono da
# $EPOCHREALTIME, senza processi. Un "date" dentro l'intervallo costerebbe
# ~20 ms, quanto meta' di un comando.
#
# Ambiente isolato come test/lib.sh e test/uso/lib-uso.sh: $TRASH, HOME,
# nessuna configurazione git dell'utente. L'eseguibile: $GS_BUILD se
# impostata (cartella con git-shared), altrimenti build/ della repo.
#
# Ogni misura stampa una riga leggibile e una riga per run.sh:
#   RIS <tab> id <tab> nome <tab> processi <tab> mediana <tab> min <tab> max
#       <tab> soglia <tab> rc
# processi: processi git avviati oltre al comando misurato, contati con
# trace2 in una corsa a parte, non cronometrata (git-shared.exe non si
# conta: trace2 non lo vede). Tempi in ms su $N corse.

TEST_DIR=$(cd "$(dirname "$0")" && pwd)
BUILD_DIR=${GS_BUILD:-$TEST_DIR/../../build}
BUILD_DIR=$(cd "$BUILD_DIR" 2>/dev/null && pwd) || {
	echo "manca build/: lanciare 'make' (o impostare GS_BUILD)"
	exit 1
}
PATH="$BUILD_DIR:$PATH"
export PATH

TRASH=$(mktemp -d "${TMPDIR:-/tmp}/git-shared-prest.XXXXXX")
trap 'rm -rf "$TRASH"' EXIT
# Su Windows in forma C:/..., quella di git.exe (come test/lib.sh)
TRASH=$(cd "$TRASH" && { pwd -W 2>/dev/null || pwd; })

HOME="$TRASH"
GIT_CEILING_DIRECTORIES=$(cd "$(dirname "$TRASH")" &&
	{ pwd -W 2>/dev/null || pwd; })
export GIT_CEILING_DIRECTORIES
GIT_CONFIG_NOSYSTEM=1
GIT_AUTHOR_NAME="Test Author"
GIT_AUTHOR_EMAIL="author@example.com"
GIT_COMMITTER_NAME="Test Committer"
GIT_COMMITTER_EMAIL="committer@example.com"
GIT_TERMINAL_PROMPT=0
GCM_INTERACTIVE=never
export HOME GIT_CONFIG_NOSYSTEM GIT_AUTHOR_NAME GIT_AUTHOR_EMAIL \
	GIT_COMMITTER_NAME GIT_COMMITTER_EMAIL GIT_TERMINAL_PROMPT GCM_INTERACTIVE

# make_repo <nome>: repo git vuota in $TRASH/<nome>, branch iniziale main
make_repo() {
	git init -q -b main "$TRASH/$1"
}

# put <file> <contenuto>: scrive il file e lo committa
put() {
	printf '%s\n' "$2" >"$1"
	git add -- "$1"
	git commit -q -m "$1: $2" 2>/dev/null
}

# shared_id <nome>: id della voce <nome> in .gitshared (repo corrente)
shared_id() {
	git config -f .gitshared "shared.$1.id"
}

# sid <url> <id>: l'ID firmato <id><nascita> (D-130), come in test/lib.sh
sid() {
	[ -d "$TRASH/.sid" ] || git init -q --bare "$TRASH/.sid"
	_sid_b=
	if git --git-dir="$TRASH/.sid" fetch -q "$1" "+refs/shared/$2:refs/sid" 2>/dev/null; then
		for _sid_c in $(git --git-dir="$TRASH/.sid" rev-list refs/sid); do
			if git --git-dir="$TRASH/.sid" cat-file -e "$_sid_c:creator" 2>/dev/null &&
				! git --git-dir="$TRASH/.sid" cat-file -e "$_sid_c^:creator" 2>/dev/null; then
				_sid_b=$_sid_c
			fi
		done
	fi
	printf '%s%s' "$2" "$_sid_b"
}

N=${N:-7}
K=0

# _traccia <comando...>: una corsa con trace2; _proc e _rc
_traccia() {
	_tf="$TRASH/.trace"
	rm -f "$_tf"
	export GIT_TRACE2_EVENT="$_tf"
	"$@" </dev/null >"$TRASH/.prest.out" 2>&1
	_rc=$?
	unset GIT_TRACE2_EVENT
	if [ -f "$_tf" ]; then
		_proc=$(($(grep -c '"event":"start"' "$_tf") - 1))
		# run.sh: la traccia resta, per scomponi.sh
		[ -z "$PREST_TRACCE" ] || cp "$_tf" "$PREST_TRACCE/$_id.json"
	else
		_proc=0
	fi
}

# _corsa <comando...>: una corsa cronometrata, aggiunge il tempo a _tempi
_corsa() {
	_t0=$EPOCHREALTIME
	"$@" </dev/null >/dev/null 2>&1
	_r=$?
	_t1=$EPOCHREALTIME
	_tempi="$_tempi $(((${_t1//[.,]/} - ${_t0//[.,]/}) / 1000))"
	[ "$_r" -eq 0 ] || _rc=$_r
}

# _risultato: stampa la misura (_id, _nome, _soglia, _proc, _tempi, _rc)
_risultato() {
	set -- $(printf '%s\n' $_tempi | sort -n |
		awk '{ a[NR] = $1 } END { print a[1], a[int((NR + 1) / 2)], a[NR] }')
	_esito=
	[ "$_rc" -eq 0 ] || _esito=" ERRORE (codice $_rc): $(head -c 200 "$TRASH/.prest.out" | tr '\n' ' ')"
	case "$_soglia" in
	-) ;;
	*) [ "$2" -le "$_soglia" ] || _esito="$_esito SOPRA SOGLIA" ;;
	esac
	printf '  %-4s %-48s %4s proc %6s ms  (%s-%s)  soglia %s%s\n' \
		"$_id" "$_nome" "$_proc" "$2" "$1" "$3" "$_soglia" "$_esito"
	printf 'RIS\t%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n' \
		"$_id" "$_nome" "$_proc" "$2" "$1" "$3" "$_soglia" "$_rc"
}

# misura <id> <nome> <soglia ms|-> <comando...>: un comando che non cambia
# lo stato, ripetuto N volte
misura() {
	_id=$1 _nome=$2 _soglia=$3
	shift 3
	_traccia "$@"
	_tempi=
	_n=0
	while [ "$_n" -lt "$N" ]; do
		_corsa "$@"
		_n=$((_n + 1))
	done
	_risultato
}

# misura_dopo <id> <nome> <soglia ms|-> <prepara> <comando...>: un comando
# che cambia lo stato; prima di ogni corsa <prepara>, non cronometrato
misura_dopo() {
	_id=$1 _nome=$2 _soglia=$3 _prep=$4
	shift 4
	$_prep >/dev/null 2>&1
	_traccia "$@"
	_tempi=
	_n=0
	while [ "$_n" -lt "$N" ]; do
		$_prep >/dev/null 2>&1
		_corsa "$@"
		_n=$((_n + 1))
	done
	_risultato
}

# info <testo>: riga di contorno (tempi di preparazione)
info() {
	echo "  $*"
	printf 'INFO\t%s\n' "$*"
}

# cronometro / ms_da: tempo di una preparazione, per info
cronometro() {
	_c0=$EPOCHREALTIME
}
ms_da() {
	_c1=$EPOCHREALTIME
	echo $(((${_c1//[.,]/} - ${_c0//[.,]/}) / 1000))
}

# --- scenari comuni: A condivide p.h (5 righe), B lo collega ----------------------

# coppia: A e B, allineate
coppia() {
	make_repo A
	cd "$TRASH/A" || exit 1
	printf 'a\nb\nc\nd\ne\n' >p.h
	git add p.h
	git commit -q -m init
	git shared set -c p.h >/dev/null
	ID=$(shared_id p.h)
	make_repo B
	cd "$TRASH/B" || exit 1
	put o.txt o
	git shared link -c ../A/p.h >/dev/null
}

# riga <n> <testo>: riscrive la riga <n> di p.h nella repo corrente e
# committa. A cambia solo la riga 1, B solo la 5: le unioni restano pulite.
riga() {
	# senza sed -i: su macOS (sed BSD) vuole un argomento
	sed "$1s/.*/$2/" p.h >p.h.nuovo && mv p.h.nuovo p.h
	git commit -q -a -m "p.h: riga $1 $2"
}

# Comandi misurati: entrano nella repo e lanciano il comando
st() { cd "$TRASH/$1" && git shared status; }
stp() { cd "$TRASH/$1" && git shared status --porcelain; }
upd() { cd "$TRASH/$1" && git shared update -c; }
pub() { cd "$TRASH/$1" && git shared publish; }

# Preparazioni
modifica_A() {
	K=$((K + 1))
	cd "$TRASH/A" && riga 1 "a$K"
}
pubblica_A() {
	modifica_A
	git shared publish
}
# diverge: riallinea A e B, poi A pubblica la riga 1 e B committa la riga 5
diverge() {
	cd "$TRASH/B" && git shared publish
	cd "$TRASH/A" && git shared update -c
	pubblica_A
	cd "$TRASH/B" && riga 5 "e$K"
}
