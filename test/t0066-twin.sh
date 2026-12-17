#!/bin/sh
# t0066-twin.sh - git shared twin: un file C e un file Python si comportano
# allo stesso modo? twin/twin.c (guscio) e twin/engine.py (motore).
#
# Gli esempi sono una trama con CRC in coda: gli errori dietro al CRC si
# vedono solo se il motore costruisce trame valide. Serve Python 3.12 e
# gcov; senza, si prova solo il guscio.

. "$(dirname "$0")/lib.sh"

cd "$TRASH" || exit 1

# --- il guscio --------------------------------------------------------------
run git shared twin
expect_rc "senza argomenti: codice 129" 129
run git shared twin -h
expect_rc "-h: codice 0" 0
expect_out "-h: uso" "usage: git shared twin [-v | --porcelain [-z]] [--deep] [<option>...]"
expect_out "-h: avverte che esegue i due file" "It RUNS THE CODE OF BOTH FILES"
run git shared twin --help
expect_out "--help: la pagina" "git shared twin - tell how much a C file and a Python file behave"
git config --global shared.lang it
run git shared twin --help
expect_out "--help in italiano" "ESEGUE IL CODICE DI TUTTI E DUE I FILE"
git config --global --unset shared.lang
run git shared twin --engine
expect_eq "--engine: il motore com'e' nei sorgenti" "$OUT" "$(cat "$TEST_DIR/../twin/engine.py")"

printf 'int f(int x){ return x; }\n' >a.c
printf 'def f(x):\n    return x\n' >a.py
run git shared twin --nope a.c a.py
expect_rc "opzione sconosciuta: codice 129" 129
expect_err "opzione sconosciuta: errore" "unknown option: '--nope'"
run git shared twin a.c
expect_rc "un file solo: codice 129" 129
run git shared twin a.c a.c
expect_rc "due file C: codice 129" 129
run git shared twin --domain
expect_rc "opzione senza valore: codice 129" 129
run git shared twin --seed x a.c a.py
expect_rc "--seed non numerico: codice 129" 129
run git shared twin --pair f a.c a.py
expect_rc "--pair senza '=': codice 129" 129
run git shared twin nope.c a.py
expect_rc "file che non c'e': codice 128" 128
expect_err "file che non c'e': errore" "cannot read 'nope.c'"
run git shared twin --python git a.c a.py
expect_rc "--python che non e' Python: codice 128" 128

# --- il motore ----------------------------------------------------------------
# Il comando stesso sa se trova quello che gli serve.
run git shared twin a.c a.py
case "$ERR" in
*"not found"*)
	skip "motore" "$ERR"
	done_testing
	exit
	;;
esac
expect_rc "due file uguali: codice 0" 0
expect_out "due file uguali: 100%" "100% similar    1 of 1 function compared"

cat >frame.c <<'EOF'
#include <stdint.h>
#include <stddef.h>
#include <string.h>
static uint16_t crc(const uint8_t *d, size_t n)
{
    uint16_t c = 0xFFFF;
    while (n--) {
        c ^= (uint16_t)(*d++ << 8);
        for (int i = 0; i < 8; i++) {
            c = (c & 0x8000) ? (uint16_t)((c << 1) ^ 0x1021) : (uint16_t)(c << 1);
        }
    }
    return c;
}
int build_frame(uint8_t cmd, const uint8_t *data, size_t data_len,
                uint8_t *out, size_t *out_len)
{
    uint16_t c;
    if (data_len > 64) return 0;
    out[0] = 0xAA; out[1] = 0x55; out[2] = cmd; out[3] = (uint8_t)data_len;
    memcpy(out + 4, data, data_len);
    c = crc(out, data_len + 4);
    out[data_len + 4] = (uint8_t)(c >> 8);
    out[data_len + 5] = (uint8_t)c;
    *out_len = data_len + 6;
    return 1;
}
int parse_frame(const uint8_t *frame, size_t frame_len)
{
    size_t n;
    if (frame_len < 6 || frame[0] != 0xAA || frame[1] != 0x55) return -1;
    n = frame[3];
    if (frame_len != n + 6 ||
        crc(frame, n + 4) != ((frame[n + 4] << 8) | frame[n + 5])) return -1;
    switch (frame[2]) {
    case 0x10: return n == 2 ? ((frame[4] << 8) | frame[5]) : -3;
    case 0x21: return n >= 1 && frame[4] <= 100 ? frame[4] : -3;
    default: return -2;
    }
}
EOF
cat >frame.py <<'EOF'
def _crc(d):
    c = 0xFFFF
    for b in d:
        c ^= b << 8
        for _ in range(8):
            c = (c << 1 ^ 0x1021) & 0xFFFF if c & 0x8000 else c << 1
    return c


def build_frame(cmd, data):
    if len(data) > 64:
        return None
    f = bytes([0xAA, 0x55, cmd, len(data)]) + bytes(data)
    return f + _crc(f).to_bytes(2, "big")


def parse_frame(frame):
    if len(frame) < 6 or frame[0] != 0xAA or frame[1] != 0x55:
        return -1
    n = frame[3]
    if len(frame) != n + 6 or _crc(frame[: n + 4]) != (frame[n + 4] << 8 | frame[n + 5]):
        return -1
    if frame[2] == 0x10:
        return frame[4] << 8 | frame[5] if n == 2 else -3
    if frame[2] == 0x21:
        return frame[4] if n >= 1 and frame[4] <= 100 else -3
    return -2
EOF
run git shared twin frame.c frame.py
expect_rc "trama, stessi due file: codice 0" 0
expect_out "trama: 100% su 2 funzioni" "100% similar    2 of 2 functions compared"

# Un errore dietro al CRC: il confine e' 100 nel C e 99 nel Python.
sed 's/<= 100/<= 99/' frame.py >limite.py
run git shared twin -v frame.c limite.py
expect_rc "errore dietro al CRC: codice 1" 1
expect_out "errore dietro al CRC: la causa" "different numbers"
expect_out "errore dietro al CRC: l'uscita del C" "C       100"
expect_out "errore dietro al CRC: l'uscita del Python" "Python  -3"
git shared twin --porcelain frame.c limite.py >p1
git shared twin --porcelain frame.c limite.py >p2
if cmp -s p1 p2; then
	ok "stesso comando, stessa uscita"
else
	not_ok "stesso comando, stessa uscita"
fi
expect_eq "porcelain: prima riga" "$(head -n 1 p1)" "# porcelain 1"
# La chiamata e' pronta da eseguire: la risposta e' quella dichiarata.
call=$(sed -n 's/^call parse_frame 1 //p' p1)
out=$(sed -n 's/^python-output parse_frame 1 //p' p1)
py=python
command -v python >/dev/null 2>&1 || py=python3
expect_eq "porcelain: la chiamata si puo' eseguire" \
	"$($py -c "from limite import *; print($call)" | tr -d '\r')" "$out"
git shared twin -z frame.c limite.py | tr '\0' '\n' >p3
if cmp -s p1 p3; then
	ok "-z: le stesse righe, chiuse da NUL"
else
	not_ok "-z: le stesse righe, chiuse da NUL"
fi

# --- casi particolari -----------------------------------------------------------
mkdir "con spazi"
cp a.c a.py "con spazi"
# Un json.py nella cartella corrente non deve prendere il posto di quello vero.
echo 'raise SystemExit("json.py della cartella corrente")' >json.py
run git shared twin "con spazi/a.c" "con spazi/a.py"
expect_rc "path con spazi, json.py estraneo: codice 0" 0
rm json.py

printf 'int g(int x){ return x; }\n' >g.c
run git shared twin g.c a.py
expect_rc "nessuna funzione in comune: codice 2" 2
expect_out "nessuna funzione in comune: detto" "nothing to compare: 0 of 2 functions"
run git shared twin --pair g=f g.c a.py
expect_rc "--pair: codice 0" 0
run git shared twin --pair g=nope g.c a.py
expect_rc "--pair con un nome che non c'e': codice 128" 128
printf 'def f(:\n' >rotto.py
run git shared twin a.c rotto.py
expect_rc "Python non valido: codice 128" 128
expect_err "Python non valido: errore" "cannot read the Python file"
printf 'int f(int x){ return y; }\n' >rotto.c
run git shared twin rotto.c a.py
expect_rc "C che non compila: codice 128" 128
expect_err "C che non compila: errore" "the C file does not compile on its own"
printf '#ifdef ALTO\nint f(int x){ return x + 1; }\n#else\nint f(int x){ return x; }\n#endif\n' >ramo.c
run git shared twin ramo.c a.py
expect_rc "#ifdef, ramo spento: codice 0" 0
run git shared twin -DALTO ramo.c a.py
expect_rc "#ifdef, ramo scelto con -D: codice 1" 1

# Funzioni con i nomi che usa il programma di prova del motore.
cat >nomi.c <<'EOF'
#include <stdint.h>
#include <stddef.h>
int r(int a0){ return a0; }
int v(int x){ return x; }
int c(int x){ return x; }
int hex(const uint8_t *d, size_t len){ return len > 0 ? d[0] : -1; }
int str(const char *s){ return s[0]; }
int line(int x){ return x; }
EOF
cat >nomi.py <<'EOF'
def r(a0): return a0
def v(x): return x
def c(x): return x
def hex(d): return d[0] if d else -1
def str(s): return ord(s[0]) if s else 0
def line(x): return x
EOF
run git shared twin nomi.c nomi.py
expect_rc "funzioni che si chiamano r, v, c, hex, str, line: codice 0" 0
expect_out "funzioni con nomi corti: tutte confrontate" "100% similar    6 of 6 functions compared"

# --- cache ------------------------------------------------------------------------
# $TRASH non e' una repo: fin qui nessuna cache.
if [ -e .git ]; then
	not_ok "fuori da una repo: nessuna cache"
else
	ok "fuori da una repo: nessuna cache"
fi
git init -q repo
cd repo || exit 1
cp ../frame.c .
# Due errori: il limite e un comando che il Python non conosce.
sed -e 's/<= 100/<= 99/' -e 's/== 0x10/== 0x11/' ../frame.py >frame.py
run git shared twin frame.c frame.py
expect_rc "cache, primo confronto: codice 1" 1
expect_eq "cache: niente da committare in .git" \
	"$(git status --porcelain | tr '\n' ' ')" "?? frame.c ?? frame.py "
PRIMA=$OUT
run git shared twin frame.c frame.py
expect_eq "niente di cambiato: stessa risposta" "$OUT" "$PRIMA"
run git shared twin -v frame.c frame.py
expect_out "niente di cambiato, -v: lo dice" "nothing has changed since the last time"
sed 's/== 0x10/== 0x11/' ../frame.py >frame.py
run git shared twin frame.c frame.py
expect_out "un errore su due corretto: in parte" "partly solved         parse_frame"
cp ../frame.py frame.py
run git shared twin frame.c frame.py
expect_rc "corretti tutti: codice 0" 0
expect_out "corretti tutti: detto" "since the last time: 1 of 1 cause solved"
expect_out "corretti tutti: la percentuale e' del confronto intero" "100% similar    2 of 2 functions compared"
git shared twin --porcelain frame.c frame.py >../c1
git shared twin --no-cache --porcelain frame.c frame.py >../c2
if cmp -s ../c1 ../c2; then
	ok "dalla cache o no, la stessa risposta"
else
	not_ok "dalla cache o no, la stessa risposta" "$(diff ../c1 ../c2)"
fi
git shared twin frame.c frame.py >/dev/null
git shared twin -v frame.c frame.py | sed 1,2d >../c1
git shared twin --no-cache -v frame.c frame.py >../c2
if cmp -s ../c1 ../c2; then
	ok "dalla cache con -v: la stessa risposta"
else
	not_ok "dalla cache con -v: la stessa risposta" "$(diff ../c1 ../c2)"
fi
# Una differenza di prima che la ricerca nuova non puo' ritrovare: il valore
# non e' piu' scritto nel codice. Non si tace.
printf 'int raro(unsigned x){ return x == 777777u ? 1 : 0; }\n' >r.c
printf 'def raro(x):\n    return 0\n' >r.py
git shared twin r.c r.py >/dev/null
printf '#define R (777 * 1001)\nint raro(unsigned x){ return x == R ? 1 : 0; }\n' >r.c
run git shared twin r.c r.py
expect_rc "differenza di prima non ritrovata: codice 1" 1
expect_out "differenza di prima non ritrovata: detto" "a difference seen before is still there"
# Cambia solo un header, poi solo un modulo importato.
echo '#define K 1' >k.h
printf '#include "k.h"\nint f(int x){ return (x & 0xFF) + K; }\n' >h.c
echo 'K = 1' >kk.py
printf 'from kk import K\ndef f(x):\n    return (x & 0xFF) + K\n' >h.py
run git shared twin h.c h.py
expect_rc "header e modulo: codice 0" 0
echo '#define K 2' >k.h
run git shared twin h.c h.py
expect_rc "cambia l'header: si rifa', codice 1" 1
echo 'K = 2' >kk.py
run git shared twin h.c h.py
expect_rc "cambia il modulo: si rifa', codice 0" 0
for f in .git/shared-twin/*.json; do echo '{' >"$f"; done
run git shared twin h.c h.py
expect_rc "cache rovinata: vale come vuota" 0
cd ..

# --- dominio ----------------------------------------------------------------------
printf '#include <assert.h>\nint v(int ver){ assert(ver >= 1 && ver <= 40); return ver * 4 + 17; }\n' >v.c
printf 'def v(ver):\n    if not 1 <= ver <= 40:\n        raise ValueError\n    return ver * 4 + 17\n' >v.py
run git shared twin --draft-domain v.domain v.c v.py
expect_rc "bozza: codice 0" 0
if grep -q '^ver = 1\.\.40 ' v.domain; then
	ok "bozza: i limiti trovati"
else
	not_ok "bozza: i limiti trovati" "$(cat v.domain)"
fi
run git shared twin --draft-domain v.domain v.c v.py
expect_rc "bozza: un file che c'e' non si sovrascrive" 128
run git shared twin --domain v.domain v.c v.py
expect_out "dominio: percentuale sugli ingressi validi" "1 of 1 function compared, on the valid inputs"
expect_out "dominio: quelli fuori, a parte" "outside the domain, counted apart"
sed 's/1\.\.40/40..1/' v.domain >r.domain
run git shared twin --domain r.domain v.c v.py
expect_rc "dominio non valido: codice 128" 128
expect_err "dominio non valido: riga e motivo" "the minimum is above the maximum"
sed 's/int v(int ver)/int v(long ver)/' v.domain >r.domain
run git shared twin --domain r.domain v.c v.py
expect_out "dominio, prototipo cambiato: avviso" "the prototype of v has changed"

# --- la tolleranza di una struct ------------------------------------------------
printf 'typedef struct { double a, b; } ab;\nab g(int x){ ab r = { x * 0.5, x * 0.25 }; return r; }\n' >g.c
printf 'def g(x):\n    return x * 0.5 + 1e-4, x * 0.25 + 1e-4\n' >g.py
run git shared twin g.c g.py
expect_rc "struct: lo scarto si vede" 1
printf '[g]\nresult.tolerance = 1e-3\n' >g.domain
run git shared twin --domain g.domain g.c g.py
expect_rc "result.tolerance: vale per tutti i campi" 0
printf '[g]\nb.tolerance = 1e-6\nresult.tolerance = 1e-3\n' >g.domain
run git shared twin --domain g.domain g.c g.py
expect_rc "result.tolerance: un campo con la sua la tiene" 1
printf '[g]\nc.tolerance = 1e-3\n' >g.domain
run git shared twin --domain g.domain g.c g.py
expect_rc "tolleranza di un'uscita che non c'e': codice 128" 128

# --- un ponte: il codice vero sta in un modulo importato ----------------------------
printf 'int p(int x){ return x > 5 ? x + 1 : x; }\n' >p.c
printf 'def vero(x):\n    if x > 5:\n        return x + 1\n    if x == 2.5:\n        return 0\n    return x\n' >pmod.py
printf 'import pmod\ndef p(x): return pmod.vero(x)\n' >p.py
run git shared twin -v p.c p.py
expect_out "ponte: le righe del modulo si contano" "5 of 6 Python lines"
expect_out "ponte: quelle mai eseguite, con il modulo" "lines never run in Python, module pmod: 5"

# --- Python che si ferma prima di cominciare ------------------------------------------
mkdir rotto
echo 'raise RuntimeError("libreria sbagliata")' >rotto/random.py
PYTHONPATH="$PWD/rotto" run git shared twin --no-cache p.c p.py
expect_rc "Python non parte: codice 128" 128
expect_err "Python non parte: l'errore vero" "Python stops before calling any function: RuntimeError: libreria sbagliata"

done_testing
