#!/bin/sh
# t0062-live-http.sh - il server di git shared live (REQ-F-045, D-149,
# fase F3), con curl come client.
#
# Solo 127.0.0.1, solo GET, token in ogni richiesta, header Host
# controllato, nessun CORS; /, /state, /events con long polling
# (GIT_SHARED_TEST_LIVE_POLL lo accorcia a 2 s).

. "$(dirname "$0")/lib.sh"

if ! command -v curl >/dev/null 2>&1; then
	skip "curl non c'e'"
	done_testing
	exit 0
fi

LIVE_OUT="$TRASH/live.out"

edit() {
	printf '%s\n%s\n%s\n' "$1" "$2" "$3" >p.h
	git add p.h
	git commit -q -m "p.h: $1 $2 $3"
}

# get <url> [opzioni di curl]: CODE, BODY (file), HEAD (file)
get() {
	_u=$1
	shift
	CODE=$(curl -s -o "$TRASH/body" -D "$TRASH/head" -w '%{http_code}' "$@" "$_u")
	BODY=$(cat "$TRASH/body")
}

# n dello stato: il numero dell'ultima riga
state_n() {
	curl -s "$BASE/state?t=$TOK" | sed 's/^{"n":\([0-9]*\),.*/\1/'
}

# --- un file, due repo ---------------------------------------------------------
make_repo A
cd "$TRASH/A" || exit 1
edit a0 l2 l3
git shared set -c p.h >/dev/null
IDP=$(shared_id p.h)
make_repo B
cd "$TRASH/B" || exit 1
put o.txt o
git shared link -c ../A/p.h >/dev/null

# --- opzioni ----------------------------------------------------------------------
cd "$TRASH/A" || exit 1
run git shared live --port 70000
expect_rc "--port fuori misura: codice 129" 129
run git shared live --porcelain --port 1
expect_rc "--porcelain con --port: codice 129" 129
run git shared live --porcelain --no-browser
expect_rc "--porcelain con --no-browser: codice 129" 129

# --- avvio --------------------------------------------------------------------------
GIT_SHARED_TEST_LIVE_POLL=2 git shared live --no-browser --timeout 120 \
	>"$LIVE_OUT" 2>"$TRASH/live.err" &
LIVE_PID=$!
_i=0
while ! grep -q '^git shared live: ' "$LIVE_OUT" 2>/dev/null; do
	_i=$((_i + 1))
	[ $_i -gt 150 ] && break
	sleep 0.2
done
URL=$(sed -n 's/^git shared live: //p' "$LIVE_OUT")
BASE=${URL%%/\?*}
TOK=${URL##*t=}
PORT=${BASE##*:}
expect_ok "avvio: l'indirizzo su 127.0.0.1" \
	sh -c "printf '%s' '$URL' | grep -Eq '^http://127\\.0\\.0\\.1:[0-9]+/\\?t=[0-9a-f]{32}\$'"
expect_ok "avvio: come fermarlo" grep -q '^Ctrl-C to stop\.$' "$LIVE_OUT"
expect_eq "avvio: nessun errore" "$(cat "$TRASH/live.err")" ""

# --- la pagina ------------------------------------------------------------------------
get "$URL"
expect_eq "/: 200" "$CODE" 200
expect_ok "/: HTML" grep -qi '^content-type: text/html' "$TRASH/head"
expect_ok "/: Content-Security-Policy" grep -qi '^content-security-policy: default-src .none.' "$TRASH/head"
expect_ok "/: nessun Referer con il token" grep -qi '^referrer-policy: no-referrer' "$TRASH/head"
expect_ok "/: una richiesta per connessione" grep -qi '^connection: close' "$TRASH/head"
expect_fail "/: nessun header CORS" grep -qi '^access-control' "$TRASH/head"
expect_eq "/: la pagina incorporata, intera" "$(cksum <"$TRASH/body")" \
	"$(tr -d '\r' <"$TEST_DIR/../live/page.html" | cksum)"
expect_fail "/: il token non e' nella pagina" grep -q "$TOK" "$TRASH/body"

# --- difese -----------------------------------------------------------------------------
get "$BASE/state"
expect_eq "senza token: 403" "$CODE" 403
get "$BASE/state?t=0123456789abcdef0123456789abcdef"
expect_eq "token sbagliato: 403" "$CODE" 403
get "$BASE/state?t=${TOK}0"
expect_eq "token piu' lungo: 403" "$CODE" 403
get "$BASE/state?t=$TOK" -H "Host: evil.example:$PORT"
expect_eq "Host di un altro nome (DNS rebinding): 403" "$CODE" 403
get "$BASE/state?t=$TOK" -H "Host: 127.0.0.1:1"
expect_eq "Host con un'altra porta: 403" "$CODE" 403
get "$BASE/state?t=$TOK" -H "Host: localhost:$PORT"
expect_eq "Host localhost: 200" "$CODE" 200
get "$BASE/state?t=$TOK" -X POST
expect_eq "POST: 405" "$CODE" 405
expect_ok "POST: Allow" grep -qi '^allow: GET' "$TRASH/head"
get "$BASE/nope?t=$TOK"
expect_eq "percorso sconosciuto: 404" "$CODE" 404
get "$BASE/state?t=$TOK" -H "X-Big: $(printf '%9000s' '' | tr ' ' x)"
expect_eq "richiesta troppo grande: 431" "$CODE" 431

# --- /state -------------------------------------------------------------------------------
get "$BASE/state?t=$TOK"
expect_eq "/state: 200" "$CODE" 200
expect_ok "/state: JSON" grep -qi '^content-type: application/json' "$TRASH/head"
expect_ok "/state: le repo" grep -qF "\"repo 1 $(git rev-parse --show-toplevel)\"" "$TRASH/body"
expect_ok "/state: il file" grep -qF "\"file $IDP p.h\"" "$TRASH/body"
expect_ok "/state: i legami" grep -qF "\"link $IDP 2 aligned " "$TRASH/body"

# --- /events --------------------------------------------------------------------------------
get "$BASE/events?t=$TOK"
expect_eq "/events senza since: 400" "$CODE" 400
get "$BASE/events?t=$TOK&since=x"
expect_eq "/events con since non numerico: 400" "$CODE" 400
get "$BASE/events?t=$TOK&since=0"
expect_eq "/events dall'inizio: 200" "$CODE" 200
expect_ok "/events dall'inizio: le righe numerate" grep -qF "\"1 " "$TRASH/body"
get "$BASE/events?t=$TOK&since=999999"
expect_ok "/events da un numero che non c'e': reset" grep -qF '"reset":true' "$TRASH/body"
N=$(state_n)
get "$BASE/events?t=$TOK&since=$N"
expect_ok "/events senza novita': dopo l'attesa, vuoto" grep -qF '"lines":[]' "$TRASH/body"
curl -s "$BASE/events?t=$TOK&since=$N" >"$TRASH/poll" &
POLL=$!
sleep 0.5
(cd "$TRASH/B" && GIT_SHARED_ACTOR=agent-b git shared lock p.h >/dev/null)
wait "$POLL"
expect_ok "/events in attesa: arriva il lock di B" grep -qF " event 2 lock $IDP agent-b\"" "$TRASH/poll"

# --- un'altra live sulla stessa porta ----------------------------------------------------------
run git shared live --no-browser --port "$PORT" --timeout 1
expect_rc "porta occupata: codice 1" 1
expect_err "porta occupata: lo dice" "cannot listen on 127.0.0.1:$PORT"

# --- fine -----------------------------------------------------------------------------------------
kill "$LIVE_PID" 2>/dev/null
wait "$LIVE_PID" 2>/dev/null
expect_fail "fermata: la porta e' chiusa" curl -s -o /dev/null "$BASE/state?t=$TOK"
expect_eq "live non scrive nelle repo" "$(git -C "$TRASH/A" status --porcelain)" ""

done_testing
