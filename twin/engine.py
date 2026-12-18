"""engine.py - il motore di git-shared-twin: quanto si somigliano un file C
e un file Python?

Incorporato nell'eseguibile da tools/embed.c (come la pagina di live) e
lanciato da twin.c, che ha gia' controllato le opzioni e trovato Python e
gcc. Si puo' anche lanciare da solo: python engine.py [opzioni] <a> <b>.

Trova le funzioni con lo stesso nome (anche metodi), ricava gli ingressi
dai tipi del C, ne cerca altri seguendo le righe percorse nel Python,
esegue entrambe e confronta le uscite. ATTENZIONE: esegue il codice dei due
file. Stesso comando, stesso numero: ingressi da un seme fisso, limiti sul
numero di righe eseguite e sulla CPU, mai sull'orologio.

Solo libreria standard, Python 3.12 (sys.monitoring). Commenti in italiano,
testi per chi lo usa in inglese, come nel resto del progetto.

Uscita: 0 nessuna differenza, 1 almeno una (anche fuori dal dominio),
2 niente da confrontare, 128 errore.
"""

import ast, difflib, enum, errno, hashlib, json, math, os, random, re, shutil, subprocess, sys, tempfile, threading, time, types, zlib
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from itertools import permutations, product, zip_longest

# Il testo di questo programma, quando arriva dall'eseguibile e non da un file:
# i processi che eseguono il Python da confrontare lo rileggono da una
# cartella temporanea privata (main).
SORGENTE = globals().get("SOURCE")
MOTORE = [None if SORGENTE else os.path.abspath(__file__)]
SEED = 11
ATTESA = 60  # secondi di orologio per chi e' fermo senza usare la CPU
LUNGO = 500000  # elementi di un vettore in scrittura che dichiara la sua misura
CAP, TIMEOUT = 200000, 10  # byte di ogni buffer in scrittura; secondi per i programmi di servizio
# casi a caso, collegati, giri, casi per giro, giri a vuoto, righe per caso, righe in tutto, secondi fermo su un caso.
# 'tetto' e' il totale delle righe di Python da eseguire, diviso tra le funzioni: limita il tempo senza dipendere dal computer.
VELOCE = dict(
    n=250,
    link=250,
    giri=16,
    largo=60,
    vuoti=5,
    righe=8000,
    tetto=2500000,
    fermo=1,
    tutto=False,
    riprova=2,
)
A_FONDO = dict(
    n=5000,
    link=3000,
    giri=80,
    largo=400,
    vuoti=12,
    righe=400000,
    tetto=400000000,
    fermo=10,
    tutto=True,
    riprova=10,
)
KEY = set("if for while switch return sizeof do else".split())
QUAL = r"\b(static|inline|extern|const|volatile|register|restrict|__inline__|__inline)\b"
LEN = re.compile(r"len|size|count|cnt|max|^n$", re.I)
EXTRA = {"I": [], "con": []}
TEMPI = []
SINGOLI = {}  # per ogni funzione, le uscite che nel C sono float a 32 bit
REL, REL32 = (
    1e-9,
    4 * 2.0**-23,
)  # scarto relativo accettato: double, e 4 passi dell'ultima cifra per i float
os.environ["PYTHONDONTWRITEBYTECODE"] = "1"


class Skip(Exception):
    """La funzione non si puo' confrontare: il messaggio dice perche'."""


class TroppoLungo(BaseException):
    """Il caso ha percorso troppe righe: si scarta, allo stesso modo su ogni computer."""


def die(m):
    sys.stdout.flush()
    print("error: " + m, file=sys.stderr)
    sys.exit(128)


def tempo(nome, _t=[time.perf_counter()]):
    t = time.perf_counter()
    TEMPI.append((nome, t - _t[0]))
    _t[0] = t


# ---------------------------------------------------------------- nomi


def tok(s):
    return [t.lower() for t in re.findall(r"[A-Z]?[a-z]+|[A-Z]+(?![a-z])|\d+", s)]


def score(a, b):
    """Pezzi di nome in comune, uno a uno: reference.lat ~ referenceLatitude."""
    a, b = tok(a)[:6], tok(b)[:6]
    m = lambda x, y: x == y or min(len(x), len(y)) > 1 and (x.startswith(y) or y.startswith(x))
    if len(a) > len(b):
        a, b = b, a
    return max((sum(m(x, y) for x, y in zip(a, p)) for p in permutations(b, len(a))), default=0)


def match(want, have):
    """Per ogni nome di want l'indice in have, o None se non e' chiaro."""
    res = []
    for w in want:
        s = [score(w, h) for h in have]
        top = max(s, default=0)
        res.append(s.index(top) if top and s.count(top) == 1 else None)
    return res if None not in res and len(set(res)) == len(res) else None


# ---------------------------------------------------------------- lato C


def c_functions(src):
    """Definizioni al livello zero: {nome: (tipo di ritorno, [(tipo, nome)])}."""
    s = re.sub(r"/\*.*?\*/|//[^\n]*", " ", src, flags=re.S)
    s = re.sub(r'"(\\.|[^"\\])*"|\'(\\.|[^\'\\])*\'', "0", s)
    s = re.sub(r"(?m)^[ \t]*#(?:[^\n\\]|\\.|\\\n)*", "", s)
    s = re.sub(
        r"\bextern\s+0\s*\{", " ", s
    )  # extern "C" {: non e' un corpo, e la sua graffa finale resta spaiata
    top, depth = [], 0
    for ch in s:
        if ch == "}" and depth == 0:
            continue
        if ch == "{":
            if depth == 0:
                top.append("{")
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                top.append(";")
        elif depth == 0:
            top.append(ch)
    out = {}
    for m in re.finditer(r"([\w\s\*]+?)\b(\w+)\s*\(([^()]*)\)\s*\{", "".join(top)):
        ret, name, par = m.group(1).strip(), m.group(2), m.group(3).strip()
        if name in KEY or not ret:
            continue
        ps = []
        for p in ([] if par in ("", "void") else par.split(",")):
            p = p.strip()
            arr = "[" in p
            p = re.sub(r"\[.*", "", p).strip()
            q = re.match(r"(.*[\s\*])(\w+)$", p, re.S)
            t, n = (q.group(1).strip(), q.group(2)) if q else (p, "")
            ps.append((t + (" *" if arr else ""), n))
        out[name] = (ret, ps)
    return out


def gcc_args(path, defs):
    return [
        "-w",
        *[x for d in [os.path.dirname(path), *EXTRA["I"]] for x in ("-I", d)],
        *["-D" + d for d in defs],
    ]


def gcc_start(code, exe, path, defs, cov):
    """Compila in sottofondo, mentre il Python cerca gli ingressi."""
    with open(exe + ".c", "w", encoding="utf8") as f:
        f.write(code)
    return subprocess.Popen(
        [
            "gcc",
            "-O0",
            *(["--coverage"] if cov else []),
            *gcc_args(path, defs),
            exe + ".c",
            *EXTRA["con"],
            "-o",
            exe,
            "-lm",
        ],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        cwd=os.path.dirname(exe),
    )


def gcc_end(p):
    e = p.communicate()[1].decode(errors="replace")
    if p.returncode:
        return "\n".join(
            [l for l in e.split("\n") if "error" in l or "undefined" in l][:5] or [e[:500]]
        )


def gcc(code, exe, path, defs):
    e = gcc_end(gcc_start(code, exe, path, defs, False))
    if e:
        die(
            "the C file does not compile on its own (other files: --with, folders: -I, macros: -D):\n"
            + e
        )


def preproc(path, defs):
    return subprocess.run(
        ["gcc", "-E", "-P", *gcc_args(path, defs), path],
        capture_output=True,
        text=True,
        errors="replace",
    ).stdout


def attivo(path, defs):
    """Il sorgente del solo file, senza i rami #if spenti e con le macro lasciate come sono. Se gcc non ci riesce, il testo com'e'."""
    p = subprocess.run(
        ["gcc", "-E", "-fdirectives-only", *gcc_args(path, defs), path],
        capture_output=True,
        text=True,
        encoding="utf8",
        errors="replace",
    )
    out, dentro = [], False
    if p.returncode:
        return open(path, encoding="utf8", errors="replace").read()
    for l in p.stdout.split("\n"):
        m = re.match(r'#\s*(?:line\s+)?\d+\s+"((?:[^"\\]|\\.)*)"', l)
        if m:
            dentro = os.path.normcase(
                os.path.abspath(m[1].replace("\\\\", "/"))
            ) == os.path.normcase(os.path.abspath(path))
            continue
        if dentro:
            out.append(l)
    return "\n".join(out)


def c_structs(src):
    """{tipo: [(tipo, campo)]} delle struct piatte, dal sorgente dopo il preprocessore."""
    out = {}
    for m in re.finditer(r"(typedef\s+)?struct\s*(\w*)\s*\{([^{}]*)\}\s*(\w*)\s*;", src):
        fs = []
        for d in filter(None, (x.strip() for x in m.group(3).split(";"))):
            q = re.match(r"([\w\s]+?)\s+(\w+(?:\s*,\s*\w+)*)$", d)
            if not q:
                fs = None
                break  # puntatori, vettori, bit: non gestiti
            fs += [(re.sub(QUAL, "", q.group(1)).strip(), n.strip()) for n in q.group(2).split(",")]
        if fs:
            if m.group(1) and m.group(4):
                out[m.group(4)] = fs
            if m.group(2):
                out["struct " + m.group(2)] = fs
    return out


def c_enums(src):
    """{tipo: [(nome, valore)]} delle enumerazioni, dal sorgente dopo il preprocessore."""
    out, known = {}, {}
    for tag, body, name in re.findall(r"enum\s*(\w*)\s*\{([^}]*)\}\s*(\w*)\s*;", src):
        v, items = -1, []
        for x in filter(None, (x.strip() for x in body.split(","))):
            n, _, e = (y.strip() for y in x.partition("="))
            if e:
                e = re.sub(r"\b[A-Za-z_]\w*", lambda m: str(known.get(m[0], m[0])), e)
                e = re.sub(r"\b(0[xX][0-9a-fA-F]+|\d+)[uUlL]*\b", r"\1", e)
                if not re.fullmatch(r"(0[xX][0-9a-fA-F]+|[\d\s()<>|+*~-])+", e):
                    items = []
                    break
                try:
                    v = int(eval(e, {"__builtins__": {}}))
                except Exception:
                    items = []
                    break
            else:
                v += 1
            known[n] = v
            items.append((n, v))
        for t in (name, tag and "enum " + tag):
            if t:
                out[t] = items
    return out


def py_enums(path):
    """{classe: {nome: valore}} delle classi Enum del file; valore None se non e' un intero scritto."""
    out = {}
    for c in ast.parse(open(path, encoding="utf8").read()).body:
        if not isinstance(c, ast.ClassDef) or not any(
            ast.unparse(b).split(".")[-1] in ("Enum", "IntEnum", "Flag", "IntFlag") for b in c.bases
        ):
            continue
        d = out.setdefault(c.name, {})
        for a in c.body:
            if (
                isinstance(a, ast.Assign)
                and isinstance(a.targets[0], ast.Name)
                and a.targets[0].id[:1] != "_"
            ):
                try:
                    v = ast.literal_eval(a.value)
                except ValueError:
                    v = None
                d[a.targets[0].id] = v if type(v) is int else None
    return out


def pair_enums(ce, pe):
    """{tipo C: (classe, [(nome C, valore C, nome Python)], indovinati, nomi C rimasti soli)}. Prima per nome;
    i rimasti per valore, solo se anche i nomi dei due tipi si somigliano. Chi non ha coppia vale None.
    """
    norm = lambda x: x.replace("_", "").lower()
    out = {}
    for t, items in ce.items():
        out[t] = None
        best = (0, False)
        pre = os.path.commonprefix([n for n, _ in items]) if len(items) > 1 else ""
        pre = pre[: pre.rfind("_") + 1]
        for cls, mem in pe.items():
            by = {norm(m): m for m in mem}
            got = {n: by[k] for n, _ in items for k in (norm(n[len(pre) :]), norm(n)) if k in by}
            kin = norm(cls) in norm(t)
            if not (len(got) > 1 or got and kin) or (len(got), kin) <= best:
                continue
            best = (len(got), kin)
            guess = []
            for n, v in items if kin else ():
                m = [m for m, w in mem.items() if w == v and m not in got.values()]
                if n not in got and m:
                    got[n] = m[0]
                    guess.append("%s ~ %s" % (n, m[0]))
            out[t] = (
                cls,
                [(n, v, got[n]) for n, v in items if n in got],
                guess,
                [n for n, _ in items if n not in got],
            )
    return out


def py_classes(path):
    """{classe: (parametri del costruttore [(nome, tipo, obbligatorio)], attributi pubblici {nome: tipo})}, senza eseguire."""
    out = {}
    for c in ast.parse(open(path, encoding="utf8").read()).body:
        if not isinstance(c, ast.ClassDef):
            continue
        f = next(
            (f for f in c.body if isinstance(f, ast.FunctionDef) and f.name == "__init__"), None
        )
        at = {}
        if f:
            a = (f.args.posonlyargs + f.args.args)[1:]
            k = len(a) - len(f.args.defaults)
            ps = [(x.arg, x.annotation, i < k) for i, x in enumerate(a)]
            ann = {n: t for n, t, _ in ps}
            for n in ast.walk(f):
                for t in (
                    n.targets
                    if isinstance(n, ast.Assign)
                    else [n.target] if isinstance(n, ast.AnnAssign) else ()
                ):
                    if (
                        isinstance(t, ast.Attribute)
                        and isinstance(t.value, ast.Name)
                        and t.value.id == "self"
                        and t.attr[:1] != "_"
                    ):
                        at.setdefault(
                            t.attr,
                            getattr(n, "annotation", None)
                            or (ann.get(n.value.id) if isinstance(n.value, ast.Name) else None),
                        )
        elif any("dataclass" in ast.unparse(d) for d in c.decorator_list) or any(
            ast.unparse(b).endswith("NamedTuple") for b in c.bases
        ):
            ps = [
                (a.target.id, a.annotation, a.value is None)
                for a in c.body
                if isinstance(a, ast.AnnAssign)
            ]
            at = {n: t for n, t, _ in ps}
        else:
            continue
        out[c.name] = (ps, at)
    return out


class Objects:
    """Le struct del C che nel Python sono oggetti: come costruire la stessa cosa dai due lati."""

    norm = staticmethod(lambda x: x.replace("_", "").lower())

    def __init__(self, path, cf, S, enums, defs):
        self.C, self.S, self.enums = py_classes(path), S, enums
        b = lambda t: re.sub(r"\s+", " ", re.sub(QUAL, "", t)).strip()
        self.fac = {
            f: (b(r), [(b(t), n) for t, n in ps])
            for f, (r, ps) in cf.items()
            if b(r) in S
            and ps
            and all(
                b(t) in ("double", "float", "int", "long", "unsigned", "unsigned int")
                for t, _ in ps
            )
        }
        self.sig = {q: (a, r) for q, (_, _, a, r) in defs.items()}

    def cls(self, ann, ct=None):
        """La classe scritta nel tipo (anche Optional[X], X | None, 'X'); senza tipo, dal nome della struct."""
        if ann is not None:
            w = set(re.findall(r"\w+", ast.unparse(ann))) - {"Optional", "Union", "None", "typing"}
            return next(iter(w)) if len(w) == 1 and w <= set(self.C) else None
        c = [c for c in self.C if ct and self.norm(c) in self.norm(ct)]
        return max(c, key=len) if c else None

    def build(self, ct, cls, name, leaves, deep=0):
        """(come nel C, come nel Python). Prima una funzione del C con gli stessi parametri del costruttore: riempie
        anche i campi interni; se no campo per campo. Aggiunge a leaves i valori semplici [(nome, tipo)].
        """
        n = self.norm
        ps = self.C[cls][0]
        by = {n(p): (p, a) for p, a, _ in ps}
        need = {n(p) for p, _, r in ps if r}
        leaf = lambda m, t: (leaves.append((name + "." + m, t)), len(leaves) - 1)[1]
        if deep > 4 or not ps:
            raise Skip("class '%s' cannot be built from plain values" % cls)
        f = [
            (len(q), f, q)
            for f, (r, q) in self.fac.items()
            if r == ct and need <= {n(x) for _, x in q} <= set(by)
        ]
        if f:
            _, f, q = max(f, key=lambda x: (x[0], x[1]))
            ix = [leaf(x, t) for t, x in q]
            return ("fac", ct, f, ix), {
                "cls": cls,
                "args": [[by[n(x)][0], i] for (_, x), i in zip(q, ix)],
            }
        cs, py = [], []
        for t, x in self.S[ct]:
            if n(x) not in by:
                if t in self.enums and not self.enums[t]:
                    continue  # un esito: resta a zero
                raise Skip("field '%s' of '%s' has no counterpart in '%s'" % (x, ct, cls))
            p, a = by[n(x)]
            if t in self.S:
                c = self.cls(a, t)
                if not c:
                    raise Skip("field '%s' of '%s' has no class in Python" % (x, ct))
                u, v = self.build(t, c, name + "." + x, leaves, deep + 1)
            else:
                u = v = leaf(x, t)
            cs.append((x, u))
            py.append([p, v])
        if need - {n(p) for p, _ in py}:
            raise Skip("the constructor of '%s' needs data that '%s' does not have" % (cls, ct))
        return ("str", ct, cs), {"cls": cls, "args": py}

    def out(self, ct, cls, cpath="", ppath=(), deep=0):
        """Le uscite in comune: ([(campo C, attributi Python)], campi solo del C)."""
        at = {self.norm(a): (a, t) for a, t in self.C[cls][1].items()}
        ok, lost = [], []
        for t, x in self.S[ct]:
            a = at.get(self.norm(x))
            if not a:
                lost.append(cpath + x)
                continue
            if t not in self.S:
                ok.append((cpath + x, [*ppath, a[0]]))
                continue
            c = self.cls(a[1], t) if deep < 5 else None
            if not c:
                lost.append(cpath + x)
                continue
            u, v = self.out(t, c, cpath + x + ".", (*ppath, a[0]), deep + 1)
            ok += u
            lost += v
        sub = [(t, x) for t, x in self.S[ct] if not (t in self.enums and not self.enums[t])]
        if not ok and not deep and len(sub) == 1 and sub[0][0] in self.S:
            return self.out(sub[0][0], cls, sub[0][1] + ".", (), 1)  # {esito, oggetto}
        return ok, lost


def flat(t, S, T):
    """I campi scalari di una struct, in ordine: [(percorso, tipo)]."""
    if t not in S:
        raise Skip("type '%s' is not supported" % t)
    out = []
    for ft, fn in S[t]:
        if T.get(ft, ("",))[0] in ("int", "float"):
            out.append((fn, ft))
        else:
            out += [(fn + "." + p, x) for p, x in flat(ft, S, T)]
    return out


def c_types(path, funs, S, tmp, defs):
    """Chiede al compilatore che cosa sono i tipi: {testo: (classe, byte, con segno, char)}."""
    texts = set()
    for ret, ps in funs.values():
        for t in [ret] + [p[0] for p in ps]:
            t = re.sub(QUAL, "", t).strip()
            texts.add(t)
            if t.endswith("*"):
                texts.add(t[:-1].strip())
    todo = [t for t in texts if t in S]
    while todo:
        for ft, _ in S[todo.pop()]:
            if ft not in texts:
                texts.add(ft)
                todo += [ft] if ft in S else []
    texts = sorted(t for t in texts if t and t != "void")
    body = "".join(
        'printf("%%d %%d %%d %%d\\n",__builtin_classify_type(*(%s*)0),(int)sizeof(%s),'
        "_Generic(*(%s*)0,char:(char)-1<0,signed char:1,short:1,int:1,long:1,long long:1,default:0),_Generic(*(%s*)0,char:1,default:0));\n"
        % (t, t, t, t)
        for t in texts
    )
    exe = os.path.join(tmp, "tipi.exe")
    gcc(
        '#define main twin_user_main\n#include "%s"\n#undef main\n#include <stdio.h>\nint main(void){%s return 0;}\n'
        % (path, body),
        exe,
        path,
        defs,
    )
    lines = subprocess.run([exe], capture_output=True, text=True, timeout=TIMEOUT).stdout.split(
        "\n"
    )
    kinds = {1: "int", 3: "int", 4: "int", 8: "float", 5: "ptr"}
    res = {"void": ("void", 0, 0, 0)}
    for t, l in zip(texts, lines):
        k, size, sg, ch = map(int, l.split())
        res[t] = (kinds.get(k, "struct"), size, sg, ch)
    return res


def types_table(src, funs, S, macro, enums):
    """Gli stessi dati di c_types senza compilare: tipi del linguaggio e typedef. None se non bastano."""
    alias = {b: a for a, b in re.findall(r"typedef\s+([A-Za-z_][\w\s]*?)\s+(\w+)\s*;", src)}
    alias = {
        **{b: "int" for b in re.findall(r"typedef\s+enum\s*\w*\s*\{[^}]*\}\s*(\w+)\s*;", src)},
        **macro,
        **alias,
    }
    L = 4 if os.name == "nt" else 8
    opache = set(re.findall(r"\}\s*(\w+)\s*;", src)) - set(enums)
    fptr = set(
        re.findall(r"typedef[^;{}]*\(\s*\*\s*(\w+)\s*\)", src)
    )  # struct con vettori, puntatori a funzione

    def one(t, deep=0):
        t = re.sub(r"\s+", " ", re.sub(QUAL, "", t)).strip()
        if t == "void":
            return ("void", 0, 0, 0)
        if t in S:
            return ("struct", 0, 0, 0)
        if t in enums:
            return ("int", 4, 1, 0)
        if t.endswith("*") or t in fptr:
            return ("ptr", 8, 0, 0)
        if t in opache:
            return ("struct", 0, 0, 0)
        if t in ("float", "double"):
            return ("float", 4 if t == "float" else 8, 0, 0)
        if t in ("bool", "_Bool"):
            return ("int", 1, 0, 0)
        w = t.split(" ")
        if t and set(w) <= {"char", "short", "int", "long", "signed", "unsigned"}:
            size = (
                1
                if "char" in w
                else 2 if "short" in w else 8 if w.count("long") == 2 else L if "long" in w else 4
            )
            return ("int", size, 0 if "unsigned" in w else 1, int(t == "char"))
        return one(alias[t], deep + 1) if t in alias and deep < 8 else None

    T, todo = {"void": ("void", 0, 0, 0)}, [
        x for ret, ps in funs.values() for x in [ret] + [t for t, _ in ps]
    ]
    seen = set()
    while todo:
        t = re.sub(r"\s+", " ", re.sub(QUAL, "", todo.pop())).strip()
        if not t or t in seen:
            continue
        seen.add(t)
        T[t] = one(t)
        if T[t] is None:
            return None
        if t.endswith("*"):
            todo.append(t[:-1])
        if t in S:
            todo += [ft for ft, _ in S[t]]
    return T


def shape(ret, ps, T, S, enums, obj, pyf, fissi={}):
    """Dai parametri C: ingressi (text = char e lunghezza, bytes, str, int, float) con i nomi, come
    passarli, e le uscite [(classe, nome)]. Un puntatore senza const e' un'uscita, azzerata prima.
    """
    base = lambda t: re.sub(r"\s+", " ", re.sub(QUAL, "", t)).strip()
    num = lambda t: (
        ("float",)
        if T[t][0] == "float"
        else (
            "int",
            -(1 << (8 * T[t][1] - 1)) if T[t][2] else 0,
            (1 << (8 * T[t][1] - (1 if T[t][2] else 0))) - 1,
        )
    )
    sh, names, ops, spec, i = [], [], [], [], 0
    entry, sig = [], obj.sig[pyf]
    presi = set()
    fields = None
    persi = []
    brevi = set()
    pyha = lambda n: any(obj.norm(p) == obj.norm(n) for p in sig[0])

    def leaf(n, b):
        if b in enums and not enums[b]:
            raise Skip("enumeration '%s' has no counterpart in Python" % b)
        sh.append(
            ("int", 0, len(enums[b][1]) - 1, [x[2] for x in enums[b][1]], enums[b][0])
            if b in enums
            else num(b)
        )
        names.append(n)
        return [x[1] for x in enums[b][1]] if b in enums else None

    def as_object(b, n):
        """Il parametro Python, di una classe, che fa la parte di questa struct: prima per nome, poi per tipo."""
        c = {
            p: obj.cls(a, b)
            for p, a in sig[0].items()
            if p not in presi and (a is not None or obj.norm(p) == obj.norm(n))
        }
        c = {p: k for p, k in c.items() if k}
        return next(((p, k) for p, k in c.items() if obj.norm(p) == obj.norm(n)), None) or next(
            ((p, k) for p, k in c.items() if obj.norm(k) in obj.norm(b)), None
        )

    for t in [ret] + [t for t, _ in ps]:
        if (
            t is not ret
            and not any(x is t and n in fissi for x, n in ps)
            and base(t).rstrip("* ") in enums
            and not enums[base(t).rstrip("* ")]
        ):
            raise Skip("enumeration '%s' has no counterpart in Python" % base(t).rstrip("* "))
    r = base(ret)
    rk = T[r][0]
    rb = T.get(r[:-1].strip(), ("", 0)) if r.endswith("*") else ("", 0)
    if rk == "ptr" and rb[:2] != ("int", 1):
        raise Skip("returns '%s', not supported" % r)
    scrive = (
        lambda t: "const" not in t
        and T[base(t)][0] == "ptr"
        and (base(t)[:-1].strip() in S or T.get(base(t)[:-1].strip(), ("",))[0] in ("int", "float"))
    )
    tutti = (
        rk == "void" and ps and sig[0] and all(scrive(t) for t, _ in ps)
    )  # void f(T *x): se ci sono solo questi, entrano ed escono
    while i < len(ps):
        t, n = ps[i]
        b = base(t)
        k = T[b][0]
        p = b[:-1].strip()
        con = "const" in t
        one = k == "ptr" and (p == "void" or T.get(p, ("", 0))[:2] == ("int", 1))
        nt, nn = ps[i + 1] if i + 1 < len(ps) else ("void", "")
        nb = base(nt)
        np = T.get(nb[:-1].strip(), ("", 0)) if nb.endswith("*") else ("", 0)
        ln = T[nb][0] == "int" and LEN.search(nn)
        lp = "const" not in nt and np[0] == "int" and np[1] > 1 and LEN.search(nn)
        ch = p != "void" and one and T[p][3]
        if n in fissi:
            ops.append(("fisso", fissi[n]))
            i += 1
            continue
        largo = np[1] if np[0] == "int" else 0
        nch = largo == 1 and np[3]
        if (
            k == "int"
            and LEN.search(n)
            and not pyha(n)
            and largo in (1, 4)
            and "const" in nt
            and not (
                i + 2 < len(ps) and LEN.search(ps[i + 2][1]) and T[base(ps[i + 2][0])][0] == "int"
            )
        ):  # prima la lunghezza, poi il vettore
            sh.append(("punti" if largo == 4 else "text" if nch else "bytes",))
            names.append(nn)
            ops.append(("lbuf", b, nb[:-1].strip()))
            entry.append((nn, len(sh) - 1, None))
            i += 2
            continue
        if (
            scrive(t)
            and T[p][0] == "int"
            and T[p][1] > 1
            and LEN.search(n)
            and largo in (1, 4)
            and "const" not in nt
        ):  # prima dove va la lunghezza, poi dove vanno i dati
            ops.append(("lbufout", p, nb[:-1].strip()))
            spec.append(("punti" if largo == 4 else "str" if nch else "bytes", nn))
            i += 2
            continue
        was = len(sh)
        q = p if k == "ptr" else b
        o = as_object(q, n) if q in S else None
        if o:
            leaves = []
            c, py = obj.build(q, o[1], n, leaves)
            shift = lambda e: (
                e + was
                if isinstance(e, int)
                else {**e, "args": [[x, shift(y)] for x, y in e["args"]]}
            )
            ops.append(("obj", c, k == "ptr", [(x, leaf(m, x)) for m, x in leaves]))
            entry.append((n, shift(py), o[0]))
            presi.add(o[0])
            i += 1
            continue
        if scrive(t) and (tutti or re.search(r"in_?out", n, re.I)):
            if p in S:
                fs = flat(p, S, T)
                ops.append(("io", p, fs))
                spec += [("num", f) for f, _ in fs]
                sh += [num(x) for _, x in fs]
                names += [n + "." + f for f, _ in fs]
            elif T[p][3]:
                sh.append(("str",))
                names.append(n)
                ops.append(("iostr",))
                spec.append(("str", n))
            else:
                sh.append(num(p))
                names.append(n)
                ops.append(("io", p, None))
                spec.append(("num", n))
            entry += [(names[x], x, None) for x in range(was, len(sh))]
            i += 1
            continue
        if b in enums:
            ops.append(("enum", b, leaf(n, b)))
        elif k in ("int", "float"):
            sh.append(("int", 0, 1024) if n in brevi else num(b))
            names.append(n)
            ops.append(("num", b))
        elif one and con and ln:
            sh.append(("text" if ch else "bytes",))
            names.append(n)
            ops.append(("buf", True))
            i += 1
        elif one and con and ch:
            sh.append(("str",))
            names.append(n)
            ops.append(("buf", False))
        elif one and con:
            raise Skip(
                "parameter '%s %s': bytes without their length (if it can be missing: --arg <function>.%s=NULL)"
                % (t, n, n)
            )
        elif one and lp:
            ops.append(("bufoutn", nb[:-1].strip()))
            spec.append(("bytes", n))
            i += 1
        elif one and ln and pyha(nn):
            ops.append(("bufw", False))
            spec.append(("bytes", n))
            brevi.add(nn)  # quanti byte, lo chiede chi chiama anche nel Python
        elif one and ln and rk == "void" and not ch:
            ops.append(("bufw", True))
            spec.append(("bytes", n))
            i += 1
        elif one and ln:
            ops.append(("bufout", True, ch))
            spec.append(("str" if ch else "bytes", n))
            i += 1
        elif one and ch:
            ops.append(("bufout", False, ch))
            spec.append(("str", n))
        elif one:
            ops.append(("bufw", False))
            spec.append(("bytes", n))
        elif k in ("ptr", "struct") and (p if k == "ptr" else b) in S:
            q = p if k == "ptr" else b
            fs = flat(q, S, T)
            if (k == "struct" or con) and any(enums.get(x) for _, x in fs):
                raise Skip("parameter '%s %s': enumeration inside a struct" % (t, n))
            if k == "struct" or con:
                sh += [num(x) for _, x in fs]
                names += [n + "." + f for f, _ in fs]
                ops.append(("in", q, fs, k))
            else:
                ops.append(("out", q, fs))
                spec += [("num", f) for f, _ in fs]
        elif k == "ptr" and not con and T.get(p, ("",))[0] in ("int", "float"):
            ops.append(("numout", p))
            spec.append(("num", n))
        else:
            raise Skip("parameter '%s %s' is not supported" % (t, n))
        entry += [(names[x], x, None) for x in range(was, len(sh))]
        i += 1
    raw = [o for o in ops if o[0] == "bufout" and not o[2]]
    how = "stato" if spec else "valore"
    lenf = statf = None
    prima = len(spec)
    if rk == "struct":
        fs = flat(r, S, T)
        lenf = next((f for f, _ in fs if LEN.search(f)), None) if raw else None
        statf = next((f for f, t in fs if f != lenf and T[t][0] == "int"), None) if raw else None
        if raw and not lenf:
            raise Skip("it is not known how many bytes it writes")
        if not raw:  # un'enumerazione che il Python non ha e' l'esito, non un'uscita
            statf = next((f for f, t in fs if "." not in f and t in enums and not enums[t]), None)
            rc = obj.cls(sig[1]) if sig[1] is not None else None
            if rc:
                ok, persi = obj.out(r, rc)
                persi = [x for x in persi if x != statf and not x.endswith("." + (statf or " "))]
                fields = [x for x, _ in ok]
                spec += [("num", x, y) for x, y in ok]
                if not ok:
                    raise Skip("no field in common between '%s' and '%s'" % (r, rc))
            else:
                spec += [("num", f) for f, _ in fs if f != statf]
            if not spec:
                raise Skip("returns only a status")
        how = "struct"
    if any(o[0] == "bufw" for o in ops) and (
        any(o[0] in ("io", "iostr") for o in ops) or rk == "struct"
    ):
        raise Skip("it is not known how many bytes it writes")
    if how == "struct":
        pass
    elif raw and rk != "int":
        raise Skip("it is not known how many bytes it writes")
    elif spec and rk == "float" and not raw:
        spec.insert(0, ("num", "ret"))
        how = "reale"  # double f(x, double *resto): due uscite
    elif spec and rk == "ptr":
        raise Skip("returns '%s' and also writes its parameters" % r)
    if r in enums and not spec and not enums[r]:
        raise Skip("enumeration '%s' has no counterpart in Python" % r)
    if r in enums and spec and enums[r]:
        spec.append(("num", "ret"))
        how = "enum"  # esito e uscita insieme
    if not sh:
        w = [n for (t, n), _ in zip(ps, ps) if base(t).endswith("*") and "const" not in t]
        raise Skip(
            "no input"
            + (
                ": '%s' is writable, so it is taken as an output; if it is an input, const is missing in C"
                % w[0]
                if w
                else ""
            )
        )
    if rk == "void" and not spec:
        raise Skip("returns nothing")
    spec = Uscite(spec)
    spec.ritorno = [
        i for i, x in enumerate(spec) if x[1] == "ret" or how == "struct" and i >= prima
    ]
    return sh, names, ops, spec, (how, lenf, statf, fields), entry, persi


def c_body(name, ret, ops, how, T, S, enums, presunti=False):
    """Legge un caso, chiama la funzione, scrive 'ritorno uscite...'. Con delle uscite il ritorno e' l'esito."""
    rd, call, after, ini = [], [], [], []
    doppio = any(o[0] == "bufw" for o in ops)
    how, lenf, statf, fields = how
    get = lambda t: "(%s)%s" % (
        t,
        (
            "strtod(tw_tok(),0)"
            if T[t][0] == "float"
            else "strtoll(tw_tok(),0,10)" if T[t][2] else "strtoull(tw_tok(),0,10)"
        ),
    )

    def put(t, e):
        return (
            'fprintf(twO," %s%%a",(double)(%s));' % ("F" if T[t][1] == 4 else "f", e)
            if T[t][0] == "float"
            else 'fprintf(twO," %s",(%s)(%s));'
            % (("%lld", "long long", e) if T[t][2] else ("%llu", "unsigned long long", e))
        )

    for k, o in enumerate(ops):
        if o[0] == "fisso":
            call.append("(%s)" % o[1])
        elif o[0] == "lbuf":
            rd.append(
                "size_t n%d; unsigned char *q%d=tw_unhex(tw_tok(),&n%d); %s *a%d=(%s*)(malloc)((n%d+1)*sizeof(%s)); for(size_t i=0;i<=n%d;i++)a%d[i]=(%s)q%d[i];"
                % (k, k, k, o[2], k, o[2], k, o[2], k, k, o[2], k)
            )
            call += ["(%s)n%d" % (o[1], k), "a%d" % k]
        elif o[0] == "lbufout":
            rd.append("static %s *a%d; %s n%d;" % (o[2], k, o[1], k))
            ini.append(
                "free(a%d); a%d=(%s*)(calloc)(%d,sizeof(%s)); n%d=%d;"
                % (k, k, o[2], LUNGO + 1, o[2], k, LUNGO)
            )
            call += ["&n%d" % k, "a%d" % k]
            after.append(
                "%s((const void*)a%d,n%d==%d?0:(size_t)n%d);"
                % ("tw_hexu" if T[o[2]][1] == 4 else "tw_hex", k, k, LUNGO, k)
            )
        elif (
            o[0] == "bufw"
        ):  # due chiamate con due riempimenti diversi: dove i due buffer restano diversi, il C non ha scritto
            rd.append("static unsigned char a%d[%d],b%d[%d];" % (k, CAP, k, CAP))
            ini.append("memset(a%d,0xA5,%d); memset(b%d,0x5A,%d);" % (k, CAP, k, CAP))
            call.append("(void*)@%d@" % k)
            if o[1]:
                call.append(str(CAP - 1))
            after.append(
                "{size_t w=%d; while(w&&a%d[w-1]!=b%d[w-1])w--; tw_hex(a%d,w);}" % (CAP, k, k, k)
            )
        elif o[0] == "num":
            rd.append("%s a%d=%s;" % (o[1], k, get(o[1])))
            call.append("a%d" % k)
        elif o[0] == "obj":
            for q, (t, vals) in enumerate(o[3]):
                rd.append(
                    (
                        "static const long long e%d_%d[]={%s}; %s l%d_%d=(%s)e%d_%d[strtoll(tw_tok(),0,10)];"
                        % (k, q, ",".join(map(str, vals)), t, k, q, t, k, q)
                    )
                    if vals
                    else "%s l%d_%d=%s;" % (t, k, q, get(t))
                )
            cnt = [0]

            def make(u):
                if isinstance(u, int):
                    return "l%d_%d" % (k, u)
                cnt[0] += 1
                v = "a%d_%d" % (k, cnt[0])
                if u[0] == "fac":
                    rd.append(
                        "%s %s=tw_f_%s(%s);" % (u[1], v, u[2], ",".join(make(x) for x in u[3]))
                    )
                else:
                    q = [(f, make(x)) for f, x in u[2]]
                    rd.append(
                        "%s %s; memset(&%s,0,sizeof %s);" % (u[1], v, v, v)
                        + "".join("%s.%s=%s;" % (v, f, e) for f, e in q)
                    )
                return v

            call.append(("&" if o[2] else "") + make(o[1]))
        elif o[0] == "enum":
            rd.append(
                "static const long long e%d[]={%s}; %s a%d=(%s)e%d[strtoll(tw_tok(),0,10)];"
                % (k, ",".join(map(str, o[2])), o[1], k, o[1], k)
            )
            call.append("a%d" % k)
        elif o[0] == "buf":
            rd.append("size_t n%d; unsigned char *a%d=tw_unhex(tw_tok(),&n%d);" % (k, k, k))
            call.append("(void*)a%d" % k)
            if o[1]:
                call.append("n%d" % k)
            if presunti:
                rd.append(
                    "unsigned char *c%d=(malloc)(n%d+1); memcpy(c%d,a%d,n%d+1);" % (k, k, k, k, k)
                )
                after.append('if(memcmp(a%d,c%d,n%d+1))fprintf(twO," MODIFICATO");' % (k, k, k))
        elif o[0] in ("bufout", "bufoutn"):
            rd.append("static unsigned char a%d[%d];" % (k, CAP))
            ini.append("memset(a%d,0,sizeof a%d);" % (k, k))
            call.append("(void*)a%d" % k)
            if o[0] == "bufoutn":
                rd.append("%s n%d;" % (o[1], k))
                ini.append("n%d=%d;" % (k, CAP - 1))
                call.append("&n%d" % k)
                after.append("tw_hex(a%d,n%d==%d?0:(size_t)n%d);" % (k, k, CAP - 1, k))
            else:
                if o[1]:
                    call.append(str(CAP - 1))
                after.append(
                    "tw_str(a%d);" % k
                    if o[2]
                    else "tw_hex(a%d,(size_t)(%s));" % (k, "r." + lenf if lenf else "r>0?r:0")
                )
        elif o[0] == "io":
            rd.append("%s a%d; memset(&a%d,0,sizeof a%d);" % (o[1], k, k, k))
            call.append("&a%d" % k)
            for f, t in o[2] or [("", o[1])]:
                e = "a%d%s" % (k, f and "." + f)
                rd.append("%s=%s;" % (e, get(t)))
                after.append(put(t, e))
        elif o[0] == "iostr":
            rd.append(
                "static unsigned char a%d[%d]; size_t n%d; {unsigned char *q=tw_unhex(tw_tok(),&n%d); if(n%d>=sizeof a%d)n%d=sizeof a%d-1; memcpy(a%d,q,n%d); a%d[n%d]=0; free(q);}"
                % (k, CAP, *[k] * 10)
            )
            call.append("(void*)a%d" % k)
            after.append("tw_str(a%d);" % k)
        elif o[0] == "numout":
            rd.append("%s a%d;" % (o[1], k))
            ini.append("a%d=0;" % k)
            call.append("&a%d" % k)
            after.append(put(o[1], "a%d" % k))
        else:
            rd.append("%s a%d; memset(&a%d,0,sizeof a%d);" % (o[1], k, k, k))
            call.append("a%d" % k if o[-1] == "struct" else "&a%d" % k)
            if o[0] == "out":
                ini.append("memset(&a%d,0,sizeof a%d);" % (k, k))
            if o[0] == "in":
                rd += ["a%d.%s=%s;" % (k, f, get(t)) for f, t in o[2]]
            else:
                after += [put(t, "a%d.%s" % (k, f)) for f, t in o[2]]
    r = re.sub(r"\s+", " ", re.sub(QUAL, "", ret)).strip()
    cl = "tw_f_%s(%s)" % (name, ",".join(call))
    rd += ini
    if doppio:
        rd += [
            re.sub(r"@(\d+)@", r"b\1", cl) + ";",
            re.sub(r"memset\((a\d+),0xA5,\d+\); memset\(b\d+,0x5A,\d+\);", "", "".join(ini)),
        ]
        cl = re.sub(r"@(\d+)@", r"a\1", cl)
    if how == "struct":
        do = "%s r=%s;" % (r, cl) + (
            'fprintf(twO," %%lld",(long long)r.%s);' % statf if statf else 'fprintf(twO," 1");'
        )
        after += (
            []
            if lenf
            else [
                put(t, "r." + f)
                for f, t in flat(r, S, T)
                if (f in fields if fields is not None else f != statf)
            ]
        )
    elif how == "reale":
        do = '%s r=%s;fprintf(twO," 1");%s' % (r, cl, put(r, "r"))
    elif how == "enum":
        do = '%s r=%s;fprintf(twO," %%d",%s);' % (
            r,
            cl,
            "||".join("r==(%s)%d" % (r, v) for _, v, _ in enums[r][1]),
        )
        after.append(put(r, "r"))
    elif T[r][0] == "void":
        do = cl + ';fprintf(twO," 1");'
    elif T[r][0] == "ptr" and not T[r[:-1].strip()][3]:
        do = (
            'const void *r=(const void*)%s;if(r){size_t z=tw_dim(r);if(z+1)tw_hex(r,z);else tw_str(r);}else fprintf(twO," NULL");'
            % cl
        )
    elif T[r][0] == "ptr":
        do = 'const void *r=(const void*)%s;if(r)tw_str(r);else fprintf(twO," NULL");' % cl
    else:
        do = "%s r=%s;%s" % (r, cl, put(r, "r"))
    return "{%s{%s%s}}" % ("".join(rd), do, "".join(after))


# per chi restituisce un blocco allocato: la misura chiesta, presa al momento della richiesta
MISURE = """#include <stdlib.h>
static struct{const void*p;size_t n;}twM[256];static unsigned twK;
static void*tw_nota(void*p,size_t n){twM[twK%256].p=p;twM[twK++%256].n=n;return p;}
static size_t tw_dim(const void*p){unsigned i;for(i=1;i<=256&&i<=twK;i++)if(twM[(twK-i)%256].p==p)return twM[(twK-i)%256].n;return (size_t)-1;}
static void*tw_malloc(size_t n){return tw_nota(malloc(n),n);}
static void*tw_calloc(size_t a,size_t b){return tw_nota(calloc(a,b),a*b);}
static void*tw_realloc(void*p,size_t n){return tw_nota(realloc(p,n),n);}
#define malloc tw_malloc
#define calloc tw_calloc
#define realloc tw_realloc
"""


def c_code(path, jobs, init):
    return r"""#define _assert tw_assert
#define _wassert tw_wassert
#define __assert_fail tw_assert_fail
#define main twin_user_main
%s#include "%s"
#undef main
#undef malloc
#undef calloc
#undef realloc
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
static jmp_buf twJ; static FILE *twO; static char *twL; static char *tw_tok(void){char *p=strtok(twL," \n");twL=0;return p;}
static unsigned char *tw_unhex(const char *h,size_t *n){size_t i;*n=(strlen(h)-1)/2;unsigned char *b=malloc(*n+1);const char *d="0123456789abcdef";
 for(i=0;i<*n;i++)b[i]=(unsigned char)((strchr(d,h[1+2*i])-d)*16+(strchr(d,h[2+2*i])-d));b[*n]=0;return b;}
static void tw_hex(const unsigned char *p,size_t n){size_t i;fprintf(twO," s");for(i=0;i<n&&i<%d;i++)fprintf(twO,"%%02x",p[i]);}
static void tw_hexu(const unsigned *p,size_t n){size_t i;fprintf(twO," u");for(i=0;i<n;i++)fprintf(twO,"%%08x",p[i]);}
static void tw_str(const unsigned char *p){tw_hex(p,strlen((const char*)p));}
void tw_assert(const char*a,const char*b,unsigned c){longjmp(twJ,1);}
void tw_wassert(const wchar_t*a,const wchar_t*b,unsigned c){longjmp(twJ,1);}
void tw_assert_fail(const char*a,const char*b,unsigned c,const char*d){longjmp(twJ,1);}
%s
int main(int tw_c,char **tw_v){static char tw_line[400000];FILE *tw_I=fopen(tw_v[1],"rb");twO=fopen(tw_v[2],"wb");(void)tw_c;
%s
while(fgets(tw_line,sizeof tw_line,tw_I)){twL=tw_line;if(setjmp(twJ))fprintf(twO," ASSERT");else switch(atoi(tw_tok())){
%s
}fputc('\n',twO);fflush(twO);}
fclose(twO);return 0;}
""" % (
        MISURE if any("tw_dim(" in j["body"] for j in jobs) else "",
        path,
        CAP,
        # le funzioni del file si chiamano con un altro nome: una che si chiama r,
        # v o a1 sparirebbe dietro alle variabili di questo programma
        "\n".join(
            "static __typeof__(%s) *const tw_f_%s = %s;" % (f, f, f)
            for f in dict.fromkeys(
                [*init, *re.findall(r"\btw_f_(\w+)", " ".join(j["body"] for j in jobs))]
            )
        ),
        "".join("tw_f_%s();" % f for f in init),
        "\n".join("case %d:%s break;" % (j["i"], j["body"]) for j in jobs),
    )


def cpu(p):
    """Secondi di CPU usati finora dal processo p: non dipendono da quanto e' carico il computer."""
    if os.name == "nt":
        import ctypes

        t = [ctypes.c_ulonglong() for _ in range(4)]
        ctypes.windll.kernel32.GetProcessTimes(
            ctypes.c_void_p(int(p._handle)), *map(ctypes.byref, t)
        )
        return (t[2].value + t[3].value) / 1e7
    with open("/proc/%d/stat" % p.pid) as f:
        v = f.read().rsplit(")", 1)[1].split()
    return (int(v[11]) + int(v[12])) / os.sysconf("SC_CLK_TCK")


def c_run(exe, lines, tmp, fermo, solo=False):
    """Le uscite, una per riga. Se cade o si ferma su un caso, la lista e' piu' corta."""
    ci, co = os.path.join(tmp, "c.in"), os.path.join(tmp, "c.out")
    with open(ci, "w", newline="\n") as f:
        f.write("\n".join(lines) + "\n")
    open(co, "w").close()
    p = subprocess.Popen(
        [exe, ci, co],
        stdin=subprocess.DEVNULL,
        stdout=subprocess.DEVNULL,
        stderr=subprocess.DEVNULL,
        cwd=tmp,
        env={**os.environ, "GCOV_PREFIX": tmp, "GCOV_PREFIX_STRIP": "99"} if solo else None,
    )
    size, t0, c0 = (
        0,
        time.monotonic(),
        0,
    )  # da solo: copertura a parte, se no i processi si aspettano un secondo l'un l'altro
    while True:
        try:
            p.wait(fermo / 4)
            break
        except subprocess.TimeoutExpired:
            with open(co, "rb") as q:
                now = q.seek(0, 2)
            if now != size:
                size, t0, c0 = now, time.monotonic(), cpu(p)
            elif cpu(p) - c0 > fermo or time.monotonic() - t0 > ATTESA:
                p.kill()
                p.wait()
                break
    out = [x.strip() for x in open(co, encoding="utf8", errors="replace").read().split("\n")[:-1]]
    for n, (l, x) in enumerate(zip(lines, out)):
        if "F" in x and re.search(r"(?<!\S)F-?(0x|inf|nan)", x):
            t = x.split(" ")
            SINGOLI.setdefault(int(l.split(" ", 1)[0]), set()).update(
                q for q, v in enumerate(t) if v[:1] == "F" and v != "FALSE"
            )
            out[n] = " ".join("f" + v[1:] if v[:1] == "F" else v for v in t)
    return out


def c_cover(path, names, tmp):
    """Righe eseguibili e righe percorse, nelle funzioni del file entrate in gioco."""
    g = [f for f in os.listdir(tmp) if f.endswith(".gcda")]
    tot = {}
    p = (
        subprocess.run(
            ["gcov", "-j", "-t", *g], cwd=tmp, capture_output=True, text=True, errors="replace"
        )
        if g
        else None
    )
    for l in p.stdout.split("\n") if p else []:
        if not l.startswith("{"):
            continue
        for f in json.loads(l)["files"]:
            if os.path.basename(f["file"].replace("\\", "/")) != os.path.basename(path):
                continue
            for x in f["lines"]:
                d = tot.setdefault(x.get("function_name"), {})
                d[x["line_number"]] = d.get(x["line_number"], 0) + x["count"]
    live = [d for fn, d in tot.items() if fn and (fn in names or any(d.values()))]
    return {n for d in live for n in d}, {n for d in live for n, c in d.items() if c}


# ---------------------------------------------------------------- ingressi


def alphabet(*paths):
    """I caratteri delle costanti brevi dei due file: un testo a caso tra 127 caratteri
    e' quasi sempre non valido, e due funzioni che rispondono sempre no sembrano uguali."""
    cs = set()
    for p in paths:
        src = open(p, encoding="utf8", errors="replace").read()
        if p.endswith(".py"):
            lit = [
                n.value
                for n in ast.walk(ast.parse(src))
                if isinstance(n, ast.Constant) and isinstance(n.value, str)
            ]
        else:
            lit = [
                a or b
                for a, b in re.findall(
                    r'"((?:[^"\\\n]|\\.)*)"|\'([^\'\\])\'',
                    re.sub(r"/\*.*?\*/|//[^\n]*", " ", src, flags=re.S),
                )
            ]
        for l in lit:
            if len(l) <= 40 and not re.search(r"\s|\\", l):
                cs.update(c for c in l if " " < c < "\x7f")
    return bytes(sorted(map(ord, cs)))


def words(*paths):
    """Le parole scritte nei due file ("reset", "OK"): un confronto con una parola intera a caso non riesce mai."""
    out = set()
    for p in paths:
        src = open(p, encoding="utf8", errors="replace").read()
        if p.endswith(".py"):
            lit = [
                n.value
                for n in ast.walk(ast.parse(src))
                if isinstance(n, ast.Constant) and isinstance(n.value, str)
            ]
        else:
            lit = re.findall(
                r'"((?:[^"\\\n])*)"', re.sub(r"/\*.*?\*/|//[^\n]*", " ", src, flags=re.S)
            )
        out |= {
            l for l in lit if 1 < len(l) <= 24 and l.isascii() and l.isprintable() and "%" not in l
        }
    return sorted(out)[:60]


def numbers(C, P):
    """I numeri scritti nei due file: 90, 180, 8000... sono spesso i bordi veri."""
    py = {
        n.value
        for n in ast.walk(ast.parse(open(P, encoding="utf8").read()))
        if isinstance(n, ast.Constant) and type(n.value) in (int, float)
    }
    src = re.sub(
        r"/\*.*?\*/|//[^\n]*", " ", open(C, encoding="utf8", errors="replace").read(), flags=re.S
    )
    c = set()
    for x in re.findall(
        r"(?<![\w.])(0[xX][0-9a-fA-F]+|\d+(?:\.\d+)?(?:[eE][-+]?\d+)?)[uUlLfF]*(?![\w.])", src
    ):
        try:
            c.add(
                int(x, 16)
                if x[:2].lower() == "0x"
                else float(x) if re.search(r"[.eE]", x) else int(x)
            )
        except ValueError:
            pass
    return sorted({x for x in py | c if abs(x) < 2**64})


def pezzi(C, P):
    """Cio' che il codice cerca dentro un vettore di byte: (confrontati, altri), come byte. Valori singoli, coppie e terne scritte di seguito
    (0xAA e poi 0x55), numeri a 16 e 32 bit nei due ordini. Le tabelle lunghe si saltano: sono dati, non cose da cercare.
    """
    cfr, altri = [], []

    def metti(v, dove):
        if 0 <= v < 256:
            dove.append(bytes([v]))
        elif 0 < v < 1 << 16:
            dove += [v.to_bytes(2, "big"), v.to_bytes(2, "little")]
        elif 0 < v < 1 << 32:
            dove += [v.to_bytes(4, "big"), v.to_bytes(4, "little")]

    src = re.sub(
        r"/\*.*?\*/|//[^\n]*", " ", open(C, encoding="utf8", errors="replace").read(), flags=re.S
    )
    src = re.sub(r"\{[^{};]*\}", lambda m: " " if m[0].count(",") > 16 else m[0], src)
    src = re.sub(r"(?m)^[ \t]*#[ \t]*include.*", "", src)
    K = r"(0[xX][0-9a-fA-F]+|\d+)[uUlL]*(?![\w.])|'([^'\\])'"
    fila = []
    for m in re.finditer(r"(==|!=|\bcase\b)?\s*(?<![\w.'])(?:" + K + ")", src):
        v = (
            ord(m[3])
            if m[3]
            else (
                int(m[2], 0)
                if not re.fullmatch(r"0\d+", m[2])
                else int(m[2], 8) if re.fullmatch("[0-7]+", m[2]) else 0
            )
        )
        metti(v, cfr if m[1] else altri)
        if m[1] in ("==", "!="):
            fila.append((m.start(), v))
    for (a, v), (b, w) in zip(fila, fila[1:]):  # due confronti vicini: un'intestazione
        if b - a < 60 and v < 256 and w < 256:
            cfr.append(bytes([v, w]))
    for (a, v), _, (b, w) in zip(fila, fila[1:], fila[2:]):
        if b - a < 100 and v < 256 and _[1] < 256 and w < 256:
            cfr.append(bytes([v, _[1], w]))
    lunghe = set()
    for n in ast.walk(ast.parse(open(P, encoding="utf8").read())):
        if (
            isinstance(n, (ast.List, ast.Tuple, ast.Set, ast.Dict))
            and len(getattr(n, "elts", None) or getattr(n, "keys", [])) > 16
        ):
            lunghe |= {id(x) for x in ast.walk(n)}
        if isinstance(n, ast.Compare):
            for x in [n.left, *n.comparators]:
                if isinstance(x, ast.Constant):
                    (
                        metti(x.value, cfr)
                        if type(x.value) is int
                        else (
                            cfr.append(x.value)
                            if isinstance(x.value, bytes) and 0 < len(x.value) <= 8
                            else None
                        )
                    )
        elif isinstance(n, ast.Constant) and id(n) not in lunghe:
            (
                metti(n.value, altri)
                if type(n.value) is int
                else (
                    altri.append(n.value)
                    if isinstance(n.value, bytes) and 0 < len(n.value) <= 8
                    else None
                )
            )
    cfr = list(dict.fromkeys(cfr))
    return cfr[:60], [x for x in dict.fromkeys(altri) if x not in set(cfr)][:60]


def posti(C, P):
    """I valori che il codice cerca in una posizione scritta: d[0] != 0xA5, switch (d[1]) {case 0x10: ...}. Ogni confronto porta con se'
    quelli appena prima: se si cerca un comando, l'intestazione deve gia' essere giusta. -> [{posizione: valore}]
    """
    num = r"(0[xX][0-9a-fA-F]+|\d+)"
    val = lambda n, c: ord(c) if c else int(n, 16) if n[:2].lower() == "0x" else int(n)
    fila = []
    src = re.sub(
        r"/\*.*?\*/|//[^\n]*", " ", open(C, encoding="utf8", errors="replace").read(), flags=re.S
    )
    dove = None
    for m in re.finditer(
        r"(\w+)\s*\[\s*(\d+)\s*\]\s*(?:==|!=)\s*(?:"
        + num
        + r"|'([^'\\])')|switch\s*\(\s*(\w+)\s*\[\s*(\d+)\s*\]\s*\)|\bswitch\b|\bcase\s+(?:"
        + num
        + r"|'([^'\\])')\s*:",
        src,
    ):
        if m[1]:
            fila.append((m.start(), int(m[2]), val(m[3], m[4])))
        elif m[0][:6] == "switch":
            dove = int(m[6]) if m[6] else None
        elif dove is not None:
            fila.append((m.start(), dove, val(m[7], m[8])))
    k = 1 << 40
    for n in ast.walk(ast.parse(open(P, encoding="utf8").read())):
        if not isinstance(n, ast.Compare):
            continue
        a, b = n.left, n.comparators[0]
        a, b = (b, a) if isinstance(a, ast.Constant) else (a, b)
        if (
            isinstance(a, ast.Subscript)
            and isinstance(a.slice, ast.Constant)
            and type(a.slice.value) is int
            and a.slice.value >= 0
            and isinstance(b, ast.Constant)
        ):
            v = (
                b.value
                if type(b.value) is int
                else ord(b.value) if isinstance(b.value, str) and len(b.value) == 1 else -1
            )
            fila.append((k + n.lineno * 80 + n.col_offset, a.slice.value, v))
    fila = sorted(x for x in fila if 0 <= x[2] < 256 and x[1] < 256)
    out = []
    for i, (a, q, v) in enumerate(fila):
        d = {q: v}
        out.append(d)
        d = dict(d)
        for b, w, u in fila[max(0, i - 12) : i][::-1]:
            if a - b < 400 and w not in d and len(d) < 6:
                d[w] = u
                out.append(dict(d))
    return [dict(x) for x in dict.fromkeys(tuple(sorted(d.items())) for d in out)][:200]


def farciti(sh, base, pz, nums, n, po=()):
    """Vettori di byte con dentro i valori che il codice cerca: ognuno in ognuna delle prime posizioni, poi piu' d'uno insieme."""
    r = random.Random(SEED + 8)
    cfr, altri = pz
    B = [k for k, s in enumerate(sh) if s[0] == "bytes"]
    out = []
    for k, s in enumerate(sh):  # prima i valori di cui si conosce il posto, anche nei testi
        if s[0] not in ("bytes", "str", "text"):
            continue
        lu = sorted({int(x) + d for x in nums if x == int(x) and 0 < x <= 256 for d in (0, 1)})
        for d in po:
            if s[0] != "bytes" and not all(0 < v < 128 for v in d.values()):
                continue
            m = max(d) + 1
            giuste = [x for x in lu if x >= m]
            for l in (m, m + r.randint(1, 8), r.choice(giuste) if giuste else m + 4):
                v = bytearray(
                    r.getrandbits(8) if s[0] == "bytes" else r.randint(48, 122) for _ in range(l)
                )
                for q, x in d.items():
                    v[q] = x
                c = r.choice(base)
                out.append(c[:k] + (bytes(v),) + c[k + 1 :])
    if not B or not cfr + altri:
        return out
    lun = [int(x) + d for x in nums if x == int(x) and 0 < x <= 64 for d in (0, 0, 1)]
    scelta = lambda: r.choice(cfr if cfr and (not altri or r.random() < 0.75) else altri)

    def fondo(l):
        m = r.randrange(3)
        return (
            bytearray(l)
            if m == 0
            else (
                bytearray(r.getrandbits(8) for _ in range(l))
                if m == 1
                else bytearray((b"".join(scelta() for _ in range(l)))[:l])
            )
        )

    def misura():
        return r.choice(lun) if lun and r.random() < 0.5 else r.randint(1, 16)

    def caso(k, v):
        c = r.choice(base)
        return c[:k] + (bytes(v),) + c[k + 1 :]

    coppie = [(x, p) for p in range(8) for x in cfr + altri]
    if len(coppie) > n:
        coppie = [(x, p) for x, p in coppie if x in set(cfr)][:n]
    for k in B:
        for x, p in coppie:
            v = fondo(max(misura(), p + len(x)))
            v[p : p + len(x)] = x
            out.append(caso(k, v))
        for _ in range(n):
            v = fondo(misura())
            q = r.randint(0, 2) if r.random() < 0.5 else 0
            for _ in range(r.randint(1, 4)):
                x = scelta()
                v[q : q + len(x)] = x[: max(0, len(v) - q)]
                q = q + len(x) if r.random() < 0.6 else r.randrange(len(v))
            if r.random() < 0.25:
                x = scelta()
                v[-len(x) :] = x[: len(v)]  # in coda: fine trama
            out.append(caso(k, v))
    return out


def costanti_vicine(C, P):
    """[(nome e valore nel C, nome e valore nel Python)] dei decimali scritti con cifre diverse nei due file: 903.2962962 e 903.296296296."""
    c, p = {}, {}
    src = re.sub(
        r"/\*.*?\*/|//[^\n]*", " ", open(C, encoding="utf8", errors="replace").read(), flags=re.S
    )
    for m in re.finditer(
        r"(?:(\w+)\s*=\s*)?(?<![\w.])(\d+\.\d*(?:[eE][-+]?\d+)?|\.\d+(?:[eE][-+]?\d+)?|\d+[eE][-+]?\d+)",
        src,
    ):
        c.setdefault(float(m[2]), "") or c.update({float(m[2]): m[1] or ""})
    tree = ast.parse(open(P, encoding="utf8").read())
    nomi = {
        id(n.value): ast.unparse(n.targets[0]) for n in ast.walk(tree) if isinstance(n, ast.Assign)
    }
    for n in ast.walk(tree):
        if isinstance(n, ast.Constant) and type(n.value) is float:
            p.setdefault(n.value, "") or p.update({n.value: nomi.get(id(n), "")})
    piene = (
        lambda x: len(re.sub(r"e.*|[.-]|^[0.]+", "", repr(x))) >= 6
    )  # con poche cifre la somiglianza e' un caso
    sc, out = sorted(x for x in c if x not in p and x and piene(x)), []
    for y in p:
        if y in c or not y or not piene(y):
            continue
        x = min(sc, key=lambda x: abs(x - y), default=None)
        if x is not None and abs(x - y) <= 1e-6 * abs(y):
            out.append(((c[x], x), (p[y], y)))
    return sorted(out, key=lambda q: -abs(q[0][1] / q[1][1] - 1))


def make_cases(sh, n, alfa, nums, full, parole=()):
    """Prima i casi limite dei tipi e delle costanti, poi quelli a caso dal seme."""
    r = random.Random(SEED)
    ints = [int(x) for x in nums if x == int(x)]
    lens = sorted(
        {max(0, x + d) for x in ints for d in (-1, 0, 1, 2) if abs(x) <= (2000 if full else 300)}
    )
    pw = range(1, 64) if full else (7, 8, 15, 16, 31, 32, 63)

    def edge(s):
        if s[0] == "int":
            lo, hi = s[1:3]
            v = (
                [0, 1, -1, 2, 3, 5, lo, lo + 1, hi, hi - 1]
                + [x + d for k in pw for x in (1 << k,) for d in (-1, 0, 1)]
                + [x + d for x in ints for d in (0, -1, 1)]
            )
            return (
                list(dict.fromkeys(x for x in v if lo <= x <= hi))
                if len(s) == 3
                else list(range(lo, hi + 1))
            )
        if s[0] == "float":
            return [0.0, 1.0, -1.0, 0.5, -0.5, 1e-9, 1e9, -1e9] + [
                float(x * k) for x in nums for k in (1, -1)
            ]
        one = range(1, 128) if s[0] in ("str", "text") else range(1 if s[0] == "punti" else 0, 256)
        if not full:
            one = sorted(
                {1, 9, 10, 13, 32, 127, *(alfa or b"")}
                if s[0] != "bytes"
                else {0, 1, 2, 127, 128, 254, 255}
            )
        big = [
            bytes((i * 7 + 1) % 127 + 1 for i in range(k))
            for k in dict.fromkeys(
                [2, 8, 255, 256, 257, *lens, *((65535, 65536, 65537) if full else ())]
            )
        ]
        return (
            [b""]
            + ([w.encode() for w in parole] if s[0] != "bytes" else [])
            + [bytes([i]) for i in one]
            + big
        )

    def rnd(s):
        if s[0] == "int":
            lo, hi = s[1:3]
            if len(s) > 3:
                return r.randint(lo, hi)
            if r.random() < 0.3:
                return max(lo, min(hi, r.choice([r.randint(0, 20), r.choice(ints or [0])])))
            w = r.randint(1, max(1, hi.bit_length()))
            return max(lo, min(hi, r.getrandbits(w) * (r.choice((1, -1)) if lo else 1)))
        if s[0] == "float":
            x = float(r.choice(nums or [1.0]))
            return r.choice(
                [
                    r.uniform(-1, 1) * 10 ** r.randint(-3, 6),
                    r.uniform(-x, x),
                    round(r.uniform(-x, x), r.randint(0, 6)),
                ]
            )
        if s[0] == "punti":
            k = r.randint(0, 24)
            return bytes(
                r.choice(alfa or b"a") if r.random() < 0.6 else r.randint(1, 255) for _ in range(k)
            )
        if (
            s[0] != "bytes" and alfa and r.random() < 0.7
        ):  # un alfabeto ristretto, pescato dalle costanti
            few = [r.choice(alfa) for _ in range(r.randint(2, 6))]
            return bytes(r.choice(few) for _ in range(r.randint(1, 16)))
        k = (
            r.choice(lens or [0])
            if r.random() < 0.15
            else r.randint(0, 64) if r.random() < 0.95 else r.randint(65, 1024 if full else 300)
        )
        m = r.randrange(3)
        return bytes(
            (
                r.randint(1, 127)
                if s[0] in ("str", "text")
                else (
                    r.getrandbits(8)
                    if m == 0
                    else r.randint(1, 255) if m == 1 else r.choice((0, 255, r.getrandbits(8)))
                )
            )
            for _ in range(k)
        )

    E = [edge(s) for s in sh]
    out = []
    for i, e in enumerate(E):
        for v in e if full else e[:120]:
            out.append(tuple(v if j == i else r.choice(E[j][:20]) for j in range(len(sh))))
    return out + [tuple(rnd(s) for s in sh) for _ in range(n)]


def linked(sh, names, rec, cases, n):
    """Casi presi da una chiamata gia' vista di un'altra funzione: prima per nome, poi per tipo.
    Cosi' decode riceve cio' che encode ha prodotto, con gli stessi altri argomenti."""
    r = random.Random(SEED + 2)
    out = []
    cl = {"punti": "t", "text": "t", "str": "t", "bytes": "b", "int": "i", "float": "f"}
    if not rec:
        return out
    for _ in range(n):
        R = r.choice(rec)
        c = []
        for k, (s, nm) in enumerate(zip(sh, names)):
            q = cl[s[0]]
            v = [x for t, m, x in R if t == q and m == nm] or [x for t, _, x in R[::-1] if t == q]
            x = v[0] if v and r.random() < 0.9 else r.choice(cases)[k]
            if s[0] == "int":
                x = max(s[1], min(s[2], x))
            if q == "t" and v and r.random() < 0.15:
                x = x.upper() if r.random() < 0.5 else x.lower()
            c.append(x)
        out.append(tuple(c))
    return out


def casi_limite(sh, buoni, nums):
    """Da casi che il Python ha accettato, un ingresso per volta portato al limite e il resto valido: se no un altro controllo
    scarta il caso prima, e il limite non si prova. -> (quelli che si provano sempre, quelli se c'e' posto)
    """
    ints = [int(x) for x in nums if x == int(x)]
    giri = []
    for c in buoni:
        per = []
        for k, s in enumerate(sh):
            v = c[k]
            if len(s) > 3:
                q = list(range(s[1], s[2] + 1))
            elif s[0] == "int":
                lo, hi = s[1:3]
                q = [
                    0,
                    -1,
                    1,
                    lo,
                    hi,
                    v - 256,
                    v + 256,
                    v - 65536,
                    v + 65536,
                    v - (1 << 32),
                    v + (1 << 32),
                    -v,
                ] + [x + d for x in ints if abs(x) < 1 << 33 for d in (0, 1, -1)][:60]
                q = [x for x in q if lo <= x <= hi]
            elif s[0] == "float":
                q = [0.0, -float(v), 1.0, -1.0, 1e9, -1e9] + [
                    float(x * z) for x in nums if abs(x) < 1e9 for z in (1, -1)
                ][:30]
            else:
                L = len(v)
                p = v or b"a"
                q = [
                    b"",
                    v[:1],
                    v[:-1],
                    v + p[-1:],
                    v + v,
                    v[1:],
                    (p * 300)[:256],
                    (p * 300)[:257],
                ] + [(p * (x + 2))[: x + d] for x in ints if 0 < x <= 300 for d in (0, 1, -1)][:40]
                if s[0] != "bytes":
                    q[5:5] = [
                        v.upper(),
                        v.lower(),
                        b" " + v,
                        v + b"\x01",
                        v[: L // 2] + b"\x7f" + v[L // 2 :],
                    ]
            per.append([c[:k] + (x,) + c[k + 1 :] for x in dict.fromkeys(q) if x != v])
        giri.append(
            [x for riga in zip_longest(*per) for x in riga if x is not None]
        )  # un limite per ingresso alla volta, cosi' nessuno resta ultimo
    if not giri:
        return [], []
    n = 14 * len(sh)
    sempre = list(dict.fromkeys(giri[0][:n]))
    gia = set(sempre)
    return sempre, [
        x for x in dict.fromkeys(x for g in [giri[0][n:], *giri[1:]] for x in g) if x not in gia
    ]


def mutate(r, s, v, nums, alfa, pz=((), ())):
    if len(s) > 3:
        return r.randint(s[1], s[2])
    if s[0] == "int":
        return max(
            s[1],
            min(
                s[2],
                r.choice([v + r.choice((-1, 1)), r.randint(0, 20), int(r.choice(nums or [0])), -v]),
            ),
        )
    if s[0] == "float":
        x = float(r.choice(nums or [0.0]))
        return r.choice([v + r.uniform(-1, 1), -v, x, -x, x + r.uniform(-1, 1), r.uniform(-x, x)])
    b = bytearray(v[:40])
    al = (
        (alfa or b"") + bytes(range(128, 256, 9))
        if s[0] == "punti"
        else (alfa or bytes(range(1, 128))) if s[0] != "bytes" else bytes(range(256))
    )
    for _ in range(r.choice((1, 1, 2, 4))):
        p = r.randint(0, len(b))
        op = r.random()
        if s[0] == "bytes" and (pz[0] or pz[1]) and r.random() < 0.35:
            x = r.choice(pz[0] or pz[1])
            b[p : p + len(x)] = x
            continue
        if op < 0.35:
            b[p:p] = bytes([r.choice(al)])
        elif op < 0.55:
            del b[p : p + r.randint(1, 3)]
        elif op < 0.75 and b:
            b[p % len(b)] = r.choice(al)
        elif op < 0.9 and b:
            q = p % len(b)
            b[q:q] = b[q : q + 2]  # raddoppia un pezzo
        elif b:
            q = r.randrange(len(b))
            b[q], b[p % len(b)] = b[p % len(b)], b[q]
    return bytes(b)


def enc(sh, c):
    return " ".join(
        str(v) if s[0] == "int" else float(v).hex() if s[0] == "float" else "x" + v.hex()
        for s, v in zip(sh, c)
    )


def dec(sh, l):
    return tuple(
        int(t) if s[0] == "int" else float.fromhex(t) if s[0] == "float" else bytes.fromhex(t[1:])
        for s, t in zip(sh, l.split(" "))
    )


# ---------------------------------------------------------------- lato Python


def py_defs(path):
    """{nome o Classe.nome: (parametri, quanti obbligatori, {parametro: tipo}, tipo del risultato)}, senza eseguire il file.
    Di un metodo normale il primo parametro e' del tipo della classe. Vale anche g = avvolgi(f): i parametri sono quelli di f.
    """
    out = {}

    def one(q, f, cls=None):
        a = f.args.posonlyargs + f.args.args
        ann = {x.arg: x.annotation for x in a}
        d = {ast.unparse(x) for x in f.decorator_list}
        if cls and "classmethod" in d:
            a = a[1:]
        elif cls and "staticmethod" not in d:
            if d or not a:
                return  # property e simili
            ann[a[0].arg] = ast.Name(cls)
        out[q] = ([x.arg for x in a], len(a) - len(f.args.defaults), ann, f.returns)

    for n in ast.parse(open(path, encoding="utf8").read()).body:
        if isinstance(n, ast.FunctionDef):
            one(n.name, n)
        elif isinstance(n, ast.ClassDef):
            for m in n.body:
                if isinstance(m, ast.FunctionDef) and not re.fullmatch("__.*__", m.name):
                    one(n.name + "." + m.name, m, n.name)
        elif isinstance(n, ast.Assign) and isinstance(n.targets[0], ast.Name):
            v = n.value
            a = v.args[0] if isinstance(v, ast.Call) and len(v.args) == 1 else v
            if isinstance(a, ast.Name) and a.id in out:
                out[n.targets[0].id] = out[a.id]
    return out


def trova(g, q):
    """L'oggetto chiamabile di 'nome' o 'Classe.nome', anche con il nome nascosto da __."""
    c, _, m = q.rpartition(".")
    return g[m] if not c else getattr(g[c], "_%s%s" % (c.lstrip("_"), m) if m[:2] == "__" else m)


BUF = ("bytes", "str", "text")


class Untouchable:
    """Al posto di un parametro che il C non ha: se la funzione lo usa, non si confronta."""

    def __init__(self, n):
        object.__setattr__(self, "_n", n)

    def _no(self, *a, **k):
        raise Skip(object.__getattribute__(self, "_n"))

    __getattribute__ = __setattr__ = __call__ = __len__ = __iter__ = __bool__ = __eq__ = __add__ = (
        __radd__
    ) = __getitem__ = __index__ = __lt__ = __str__ = _no


ENUM = {}  # (classe, nome) -> valore nel C


def values(r):
    """Il risultato come valori in fila: numeri, testi, tuple, campi di un oggetto."""
    if isinstance(r, enum.Enum) and (type(r).__name__, r.name) in ENUM:
        return [str(ENUM[type(r).__name__, r.name])]
    if isinstance(r, enum.Enum) and not isinstance(r, int):
        return ["?" + type(r).__name__ + "." + str(r.name)]
    if isinstance(r, (int, float)):
        return [("f" + r.hex()) if isinstance(r, float) else str(int(r))]
    if isinstance(r, (str, bytes)):
        return ["s" + (r.encode("latin1", "replace") if isinstance(r, str) else r).hex()]
    if r is None:
        return ["NULL"]
    if isinstance(r, (tuple, list)):
        return [v for x in r for v in values(x)]
    if getattr(r, "__dict__", None):
        return [v for x in vars(r).values() for v in values(x)]
    return ["?" + type(r).__name__]


def named(r, spec):
    """Il risultato nell'ordine delle uscite del C: per posizione (tuple) o per nome (oggetti)."""
    if not spec:
        return values(r)
    if r is None or isinstance(r, (tuple, list)) and r and all(x is None for x in r):
        return ["NULL"]
    if len(spec[0]) == 3:  # un oggetto, attributo per attributo
        out = []
        for _, _, path in spec:
            x = r
            for a in path:
                x = getattr(x, a) if x is not None else None
            v = values(x)
            out.append(v[0] if len(v) == 1 else "?" + type(x).__name__)
        return out
    if len(spec) == 1 and (isinstance(r, enum.Enum) or not getattr(r, "__dict__", None)):
        r = [r]
    if not isinstance(r, (tuple, list)):
        d = getattr(r, "__dict__", None)
        if not d:
            return values(r)
        ix = match([n for _, n, *_ in spec], list(d))
        r = [list(d.values())[i] for i in ix] if ix else list(d.values())[: len(spec)]
    if len(r) != len(spec):
        return [v for x in r for v in values(x)]
    out = []
    for (k, *_), x in zip(spec, r):
        out += (
            ["u" + "".join("%08x" % (ord(c) if isinstance(c, str) else c) for c in x)]
            if k == "punti" and isinstance(x, (str, list, tuple))
            else (
                ["s" + bytes(x).hex()]
                if k == "bytes" and isinstance(x, (list, tuple, bytearray, memoryview))
                else values(x)
            )
        )
    return out


def worker(job, out):
    """Un solo programma per tutte le funzioni. Carica solo import, funzioni, classi e assegnamenti:
    cicli e stampe del file non partono. Scrive una riga di JSON per funzione."""
    o = json.load(open(job, encoding="utf8"))
    path, cfg, alfa, nums = o["path"], o["cfg"], bytes.fromhex(o["alfa"]), o["nums"]
    cur = [None, 0, ""]
    ENUM.update({(c, m): v for c, m, v in o["enum"]})
    O = open(out, "a", encoding="utf8", newline="\n")
    say = lambda d: (O.write(json.dumps(d) + "\n"), O.flush())

    def segna():
        try:
            open(out + ".vivo", "w").write(json.dumps(cur))
        except OSError:
            pass

    def battito():  # se il contatore si ferma, chi ci ha lanciati sa dove
        while True:
            try:
                open(out + ".vivo", "w").write(json.dumps(cur))
            except OSError:
                pass
            time.sleep(0.2)

    threading.Thread(target=battito, daemon=True).start()
    try:
        tree = ast.parse(open(path, encoding="utf8").read())
        tree.body = [
            n
            for n in tree.body
            if isinstance(
                n,
                (
                    ast.Import,
                    ast.ImportFrom,
                    ast.FunctionDef,
                    ast.ClassDef,
                    ast.Assign,
                    ast.AnnAssign,
                    ast.Try,
                ),
            )
        ]
        if o.get("costanti"):  # prova: il Python con le costanti del C
            K = {y: x for y, x in o["costanti"]}
            for n in ast.walk(tree):
                if isinstance(n, ast.Constant) and type(n.value) is float and n.value in K:
                    n.value = K[n.value]
        d, pkg = os.path.dirname(path), []
        sys.argv = [path]
        while os.path.exists(os.path.join(d, "__init__.py")):
            d, q = os.path.split(d)
            pkg.insert(0, q)
        sys.path[:0] = [d, os.path.dirname(path)]
        m = types.ModuleType("twin_py")
        sys.modules["twin_py"] = m
        g = m.__dict__
        g["__package__"] = ".".join(pkg)
        sys.stdout = open(os.devnull, "w")
        code = compile(tree, path, "exec")
        exec(code, g)
    except Exception as e:
        say(dict(errore="the Python file does not load: %s: %s" % (type(e).__name__, str(e)[:150])))
        return
    std, qui, mie = os.path.normcase(os.path.dirname(os.__file__)), os.path.normcase(__file__), {}

    def mio(f):
        """Codice da contare: il file, e i moduli che importa; non la libreria di Python ne' questo programma."""
        if f not in mie:
            q = os.path.normcase(f)
            mie[f] = f == path or (
                os.path.isabs(f) and ("site-packages" in q or not q.startswith(std)) and q != qui
            )
        return mie[f]

    mon = sys.monitoring
    mon.use_tool_id(1, "twin")
    corse = {}  # (file, funzione) -> righe eseguite
    seen, left = {}, [0]

    def line(c, n):
        if mio(c.co_filename):
            corse.setdefault((c.co_filename, c), set()).add(n)
        return mon.DISABLE

    def parte(c, _):
        if mio(c.co_filename):
            corse.setdefault((c.co_filename, c), set())
        return mon.DISABLE

    mon.register_callback(1, mon.events.LINE, line)
    mon.register_callback(1, mon.events.PY_START, parte)

    def righe():
        """Le righe delle funzioni chiamate, e quelle eseguite: [modulo, riga]; modulo vuoto per il file."""
        nomi = {getattr(x, "__file__", None): n for n, x in list(sys.modules.items())}
        al, done = set(), set()
        for (f, c), h in corse.items():
            if not c.co_flags & 1:
                continue  # il corpo di un modulo o di una classe, non una funzione
            t = {n for _, _, n in c.co_lines() if n and n != c.co_firstlineno}
            if not t:  # tutta su una riga
                t = h = {c.co_firstlineno}
            m = "" if f == path else nomi.get(f) or os.path.basename(f)
            al |= {(m, n) for n in t}
            done |= {(m, n) for n in h & t}
        return sorted(al), sorted(done)

    def conta(
        c, n
    ):  # quali righe, e quante volte; solo nel codice del file, il resto va a velocita' piena
        seen[n] = seen.get(n, 0) + 1
        left[0] -= 1
        if left[0] < 0:
            raise TroppoLungo()

    mon.use_tool_id(2, "twin-cerca")
    mon.register_callback(2, mon.events.LINE, conta)
    codici = []

    def figli(c):
        for k in c.co_consts:
            if isinstance(k, types.CodeType):
                codici.append(k)
                figli(k)

    figli(code)

    def osserva(si):
        for c in codici:
            mon.set_local_events(2, c, mon.events.LINE if si else 0)

    rec, comuni, scrittori = o["rec"], {}, []
    for j in o["jobs"]:
        sh, spec, plan = [tuple(s) for s in j["sh"]], j["spec"], j["plan"]
        cur[:] = [j["i"], 0, ""]
        segna()

        def call(
            c, mode, j=j, sh=sh, spec=spec, plan=plan
        ):  # i valori di adesso: piu' avanti la richiama chi legge cio' che questa scrive
            a = []

            def arg(i):
                if isinstance(i, dict) and "tupla" in i:
                    return tuple(arg(x) for x in i["tupla"])
                if isinstance(i, dict):
                    return g[i["cls"]](**{p: arg(x) for p, x in i["args"]})
                v, k = c[i], sh[i][0]
                return (
                    getattr(g[sh[i][4]], sh[i][3][v])
                    if len(sh[i]) > 3
                    else (
                        list(v)
                        if k == "bytes" and mode[0] == "list"
                        else (
                            v.decode("latin1")
                            if k == "punti" or k in ("str", "text") and mode[1] == "str"
                            else v
                        )
                    )
                )

            try:
                for i, p in zip(plan, j["pnames"]):
                    a.append(
                        j["fissi"][p]
                        if i is None and p in j["fissi"]
                        else Untouchable(p) if i is None else arg(j["entry"][i])
                    )
                return " ".join(named(trova(g, j["py"])(*a), spec))
            except Skip as e:
                return "!" + str(e)
            except RecursionError:
                return "ERecursionError"
            except Exception as e:
                return "E" + type(e).__name__

        if o.get("soli"):  # riconferma: ogni caso da solo, con il modulo ricaricato
            r = []
            if o.get("sonda"):
                osserva(True)
            for c in j["soli"]:
                cur[1] += 1
                left[0] = 1 << 60
                if not o.get("sonda"):
                    exec(code, g)
                    r.append(call(dec(sh, c), j["modo"]))
                    continue
                left[0] = cfg[
                    "righe"
                ]  # in cerca di un limite: niente ricarica, ma chi dura troppo si lascia perdere
                try:
                    r.append(call(dec(sh, c), j["modo"]))
                except TroppoLungo:
                    r.append("LUNGO")
                    left[0] = 1 << 60
                    exec(code, g)
            say(dict(i=j["i"], soli=r))
            continue

        def prova(c, mode, righe=cfg["righe"]):
            cur[1] += 1
            cur[2] = enc(sh, c)[:300]
            seen.clear()
            left[0] = righe
            try:
                return call(c, mode)
            except TroppoLungo:
                pass
            left[0] = 1 << 60
            exec(code, g)
            left[0] = (
                -1
            )  # interrotto a meta': una memoria interna puo' essere rimasta riempita in parte, si riparte puliti

        osserva(True)
        base = make_cases(sh, cfg["n"], alfa, nums, cfg["tutto"], o.get("parole", []))
        base = list(dict.fromkeys(linked(sh, j["names"], rec, base, cfg["link"]) + base))
        pz = [[bytes.fromhex(x) for x in v] for v in o.get("pezzi", ([], []))]
        base = list(
            dict.fromkeys(
                base
                + farciti(
                    sh,
                    base,
                    pz,
                    nums,
                    cfg["n"],
                    [{int(q): v for q, v in d.items()} for d in o.get("posti", [])],
                )
            )
        )
        kinds = {s[0] for s in sh}
        best = None
        few = [c for c in base if all(not isinstance(v, bytes) or len(v) <= 300 for v in c)][
            :: max(1, len(base) // 60)
        ]
        if not kinds & {"bytes", "str", "text"}:
            few = []  # solo numeri: un modo solo, niente da scegliere
        for mode in product(
            ("bytes", "list") if "bytes" in kinds else ("bytes",),
            ("str", "bytes") if kinds & {"str", "text"} else ("str",),
        ):  # il modo con meno errori di tipo
            e = sum(prova(c, mode) in ("ETypeError", "EAttributeError") for c in few)
            if best is None or e < best[0]:
                best = (e, mode)
            if not e:
                break
        mode = best[1]
        r = random.Random(SEED + 1)
        res, pool, sigs, lunghi, vuoti, batch = {}, [], set(), 0, 0, base
        quota = cfg["tetto"] // o["quante"]
        usate = 0
        random.Random(SEED + 4).shuffle(batch)
        firma = repr(sh)
        batch = list(dict.fromkeys(comuni.get(firma, []) + batch))
        dom = j.get("dom")
        if dom:  # due casi validi ogni caso qualunque
            D = casi_validi(sh, dom, base, 2 * cfg["n"])
            it = iter(casi_invalidi(sh, dom, D) + batch)
            batch = list(
                dict.fromkeys(
                    [c for k, v in enumerate(D) for c in ([v, next(it, v)] if k % 2 else [v])]
                    + list(it)
                )
            )
        sempre, limiti_fatti, firme = set(), [0, 0], {}
        impronta = lambda x: zlib.crc32(
            repr(
                (
                    x[:1] == "E" and x,
                    sorted((k, v if v < 4 else 2 + v.bit_length()) for k, v in seen.items()),
                )
            ).encode()
        )
        for giro in range(
            cfg["giri"] + 2
        ):  # cerca ingressi che percorrono righe nuove e riparte da quelli
            new = 0
            for c in batch:
                if c in res:
                    continue
                if giro == 1 and c in sempre:
                    limiti_fatti[1] += 1
                if usate > (
                    quota * 6 // 10
                    if giro == 0
                    else (
                        quota * 8 // 10
                        if giro == 1 and c not in sempre
                        else quota * 2 if giro == 1 else quota
                    )
                ):
                    if giro == 1 and c in sempre:
                        continue  # si contano quelli rimasti fuori
                    break  # i casi di partenza lasciano spazio alla ricerca
                if giro == 1 and c in sempre:
                    limiti_fatti[0] += 1
                x = prova(c, mode)
                usate += cfg["righe"] - left[0]
                if x is None:
                    lunghi += 1
                    continue
                res[c] = x
                s = firme[c] = impronta(x)
                if s not in sigs:
                    sigs.add(s)
                    new += 1
                    if all(not isinstance(v, bytes) or len(v) <= 40 for v in c):
                        pool.append(c)
            if giro == 0:  # il secondo giro e' dei limiti, qualunque cosa abbia trovato il primo
                acc = sorted(
                    (
                        c
                        for c, x in res.items()
                        if x[:1] != "E"
                        and x != "NULL"
                        and all(not isinstance(v, bytes) or len(v) <= 100 for v in c)
                    ),
                    key=lambda c: (len(enc(sh, c)), c),
                ) or sorted(res, key=lambda c: (len(enc(sh, c)), c))
                a, b = casi_limite(
                    sh,
                    (
                        list(dict.fromkeys(acc[int(len(acc) * q)] for q in (0.5, 0.2, 0.8, 0.95)))
                        if acc
                        else []
                    ),
                    nums,
                )
                sempre = set(a)
                batch = a + b
                if batch:
                    continue
            vuoti = 0 if new else vuoti + 1
            if vuoti >= cfg["vuoti"] or not pool or usate > quota:
                break
            batch = []
            for _ in range(cfg["largo"]):
                c = list(
                    pool[-1 - int(len(pool) * r.random() ** 2)]
                )  # preferisce gli ultimi trovati
                for k in r.sample(range(len(c)), r.randint(1, len(c))):
                    c[k] = mutate(r, sh[k], c[k], nums, alfa, pz)
                batch.append(porta(r, c, dom, sh) if dom and r.random() < 0.67 else tuple(c))
        catena = []
        solita = Counter(res.values()).most_common(1)[0] if res else ("", 0)
        solita = (
            solita[0] if 2 * solita[1] > len(res) else None
        )  # un -1 quasi sempre: e' il suo modo di rifiutare
        si = lambda x: x[:1] not in "E!" and x != "NULL" and x != solita
        if any(s[0] in BUF for s in sh) and 2 * sum(map(si, res.values())) < len(
            res
        ):  # chi legge rifiuta quasi tutto: gli si da' cio' che scrive un altro
            soliti = {x for x, n in Counter(res.values()).items() if n > 2}
            strada = lambda x: (
                x if x[:1] in "E-" or x in soliti else "",
                frozenset(seen),
            )  # righe percorse e tipo di risposta: un -3 e' un'altra strada anche se sta sulla stessa riga
            for W in scrittori:
                usate = 0
                nomi = j["names"]
                fissa = {}
                resto = [k for k, s in enumerate(sh) if s[0] in BUF]
                c0 = next((c for c, x in res.items() if si(x)), next(iter(res), None))
                for k, (s, n) in enumerate(zip(sh, nomi)):
                    q = [
                        i
                        for i, (t, m) in enumerate(zip(W["sh"], W["names"]))
                        if m == n and (t[0] in BUF) == (s[0] in BUF)
                    ]
                    if q and s[0] == W["sh"][q[0]][0] and s[1:] == W["sh"][q[0]][1:]:
                        fissa[k] = q[0]
                        resto = [x for x in resto if x != k] or resto[-1:]
                if c0 is None or not resto:
                    continue
                meta = resto[0]
                fissa.pop(meta, None)
                memo = {}

                def esame(w):
                    """Da un ingresso di chi scrive: (impronta, accettato) di chi legge il risultato; None se il caso non si forma."""
                    nonlocal usate
                    if w in memo:
                        return memo[w]
                    memo[w] = None
                    left[0] = cfg["righe"]
                    try:
                        y = W["call"](w, W["mode"])
                    except TroppoLungo:
                        left[0] = 1 << 60
                        exec(code, g)
                        usate += cfg["righe"]
                        return None
                    usate += cfg["righe"] - left[0]
                    y = (
                        next((t for t in y.split(" ") if re.fullmatch("s([0-9a-f]{2})*", t)), None)
                        if y[:1] not in "E!"
                        else None
                    )
                    if y is None:
                        return None
                    y = bytes.fromhex(y[1:])
                    c = list(c0)
                    c[meta] = y
                    if sh[meta][0] != "bytes" and (not y.isascii() or 0 in y):
                        return None
                    for k, q in fissa.items():
                        c[k] = w[q]
                    c = tuple(c)
                    if c not in res:
                        x = prova(c, mode)
                        usate += cfg["righe"] - left[0]
                        if x is None:
                            return None
                        res[c] = x
                        sigs.add(impronta(x))
                        strade[c] = strada(x)
                        fatti.append(c)
                    elif c not in strade:
                        prova(c, mode)
                        usate += cfg["righe"] - left[0]
                        strade[c] = strada(res[c])
                    memo[w] = (strade[c], si(res[c]))
                    return memo[w]

                fatti = []
                strade = {}
                prima = set(sigs)
                B = W["buoni"]
                smontati = [
                    w
                    for w in dict.fromkeys(linked(W["sh"], W["names"], rec, B, 120))
                    if all(not isinstance(v, bytes) or len(v) <= 100 for v in w)
                ]  # i pezzi che un'altra funzione ha ricavato: decode(x) -> encode
                prove = [(w, esame(w)) for w in [*B[:: max(1, len(B) // 24)], *smontati[:40]]]
                prove = [(w, e) for w, e in prove if e]
                if not any(e[1] for _, e in prove) and len({e[0] for _, e in prove}) < 3:
                    for c in fatti:
                        del res[c]  # non e' un formato che questa funzione legge
                    sigs.clear()
                    sigs.update(prima)
                    continue
                vivi = {}  # punti di partenza: uno per strada diversa, prima quelli accettati
                for w, e in sorted(prove, key=lambda q: (not q[1][1], len(enc(W["sh"], q[0])))):
                    vivi.setdefault(e[0], w)

                def stringi(a, b):
                    """Tra due ingressi che differiscono in un punto e prendono strade diverse: il confine esatto."""
                    k = next(i for i, (x, y) in enumerate(zip(a, b)) if x != y)
                    x, y = a[k], b[k]
                    ea = esame(a)
                    for _ in range(40):
                        if type(x) is int:
                            m = (x + y) // 2
                        elif isinstance(x, bytes) and len(x) != len(y):
                            L, C = (x, y) if len(x) > len(y) else (y, x)
                            n = (len(x) + len(y)) // 2
                            m = C + L[len(C) : n] if L.startswith(C) else L[:n]
                        elif isinstance(
                            x, bytes
                        ):  # stessa lunghezza: prima si isola il byte che decide, poi se ne cerca la soglia
                            q = [i for i in range(len(x)) if x[i] != y[i]]
                            if not q:
                                break
                            h = q[len(q) // 2]
                            m = (
                                y[:h] + x[h:]
                                if len(q) > 1
                                else x[:h] + bytes([(x[h] + y[h]) // 2]) + x[h + 1 :]
                            )
                        else:
                            break
                        if m in (x, y):
                            break
                        if esame(a[:k] + (m,) + a[k + 1 :]) == ea:
                            x = m
                        else:
                            y = m

                noti = [
                    bytes(sorted({b for c in B for b in c[q]})) if t[0] in BUF else b""
                    for q, t in enumerate(W["sh"])
                ]  # i byte che chi scrive ha accettato

                def cambia(c):
                    c = list(c)
                    for q in r.sample(range(len(c)), min(len(c), r.choice((1, 1, 2)))):
                        c[q] = mutate(r, W["sh"][q], c[q], nums, alfa, pz)
                        if noti[q] and r.random() < 0.9:
                            c[q] = bytes(b if b in noti[q] else r.choice(noti[q]) for b in c[q])
                    return tuple(c)

                strette = {}
                fine = quota
                visti = set()
                tetto = 3 * cfg["n"]  # oltre, i casi si somigliano
                while usate < fine and len(fatti) < tetto:
                    coda = [
                        a
                        for e, a in sorted(vivi.items(), key=lambda q: not esame(q[1])[1])
                        if a not in visti
                    ][
                        :2
                    ]  # i limiti di ogni strada nuova, prima le accettate
                    for a in coda:
                        visti.add(a)
                        ea = esame(a)
                        u, v = casi_limite(W["sh"], [a], nums)
                        z = []
                        for q, t in enumerate(
                            W["sh"]
                        ):  # allungare con zeri lascia giusti i bit di riempimento
                            if t[0] == "bytes":
                                z += [
                                    a[:q] + ((a[q] + bytes(300))[: n + d],) + a[q + 1 :]
                                    for n in sorted(
                                        {int(x) for x in nums if x == int(x) and 0 < x <= 128}
                                    )
                                    for d in (0, 1, -1)
                                    if n + d > len(a[q])
                                ]
                        for b in dict.fromkeys(u + z + v[:80]):
                            if usate >= fine or len(fatti) >= tetto:
                                break
                            e = esame(b)
                            if e and e != ea:
                                vivi.setdefault(e[0], b)
                                stringi(a, b)
                    prove = 0
                    for _ in range(cfg["largo"]):
                        if usate >= fine or len(fatti) >= tetto:
                            break
                        a = r.choice(list(vivi.values()))
                        w = cambia(a)
                        e = esame(w)
                        prove += w not in visti
                        ea = esame(a)
                        if e and e[0] not in vivi:
                            vivi[e[0]] = w
                        if e and ea and e != ea and sum(x != y for x, y in zip(a, w)) == 1:
                            z = (ea, e)
                            strette[z] = strette.get(z, 0) + 1
                            if strette[z] <= 4:
                                stringi(a, w)  # quattro volte per ogni coppia di strade
                    if not coda and not prove:
                        break
                catena.append((W["py"], len(fatti), sum(si(res[c]) for c in fatti)))
        comuni[firma] = list(dict.fromkeys(pool[::-1] + list(res)))
        osserva(False)
        corse.clear()
        mon.restart_events()
        mon.set_events(1, mon.events.LINE | mon.events.PY_START)
        again = []  # altro ordine: stato nascosto? Intanto conta le righe
        for c in reversed(list(res)):
            cur[1] += 1
            cur[2] = enc(sh, c)[:300]
            again.append(call(c, mode))
        mon.set_events(1, 0)
        al, done = righe()
        b = list(res.values())
        good = [
            (c, y)
            for c, y in res.items()
            if y[:1] not in "E!"
            and y != "NULL"
            and "?" not in y
            and all(not isinstance(v, bytes) or len(v) <= 100 for v in c)
        ]
        for c, y in random.Random(SEED + 3).sample(good, min(cfg["link"], len(good))):
            R = [
                ({"int": "i", "float": "f", "bytes": "b"}.get(s[0], "t"), n, v)
                for s, n, v in zip(sh, j["names"], c)
            ]
            for (k, n, *_), v in zip(spec or [("num", "r")], y.split(" ")):
                R += (
                    []
                    if v == "NULL" or v[0] == "u"
                    else [
                        (
                            ("b" if k == "bytes" else "t", n, bytes.fromhex(v[1:]))
                            if v[0] == "s"
                            else ("f", n, float.fromhex(v[1:])) if v[0] == "f" else ("i", n, int(v))
                        )
                    ]
                )
            rec.append(R)
        if any(v[:1] == "s" for _, y in good[:20] for v in y.split(" ")):
            scrittori.append(
                dict(
                    py=j["py"],
                    sh=sh,
                    names=j["names"],
                    mode=mode,
                    call=call,
                    buoni=sorted((c for c, _ in good), key=lambda c: (len(enc(sh, c)), c)),
                )
            )
        say(
            dict(
                i=j["i"],
                catena=catena,
                limiti=limiti_fatti,
                modo=mode,
                casi=[enc(sh, c) for c in res],
                out=b,
                stabile=again[::-1] == b,
                percorsi=len(sigs),
                lunghi=lunghi,
                righe=al,
                fatte=done,
            )
        )
    O.close()
    moduli = {getattr(x, "__file__", None) for x in list(sys.modules.values())}
    moduli = {f for f in moduli if f and f != path and mio(f)}
    with open(out + ".moduli", "w", encoding="utf8") as f:
        json.dump(sorted(moduli), f)


def py_run(job, tmp, fermo, nome="py"):
    """Lancia il worker; se una funzione lo blocca la salta e riparte dalla successiva."""
    out, jf = os.path.join(tmp, nome + ".out"), os.path.join(tmp, nome + ".json")
    todo, bad, errore = job["jobs"], {}, None
    open(out, "w").close()
    while todo:
        if os.path.exists(out + ".vivo"):
            os.remove(out + ".vivo")  # del worker di prima
        json.dump({**job, "jobs": todo, "rec": []}, open(jf, "w", encoding="utf8"))
        err = open(os.path.join(tmp, nome + ".err"), "wb")
        p = subprocess.Popen(
            [sys.executable, MOTORE[0], "--worker", jf, out],
            stdin=subprocess.DEVNULL,
            stdout=subprocess.DEVNULL,
            stderr=err,
            cwd=tmp,
        )
        last, t0, c0, ucciso = None, time.monotonic(), 0, False
        while True:
            try:
                p.wait(0.1)
                break
            except subprocess.TimeoutExpired:
                pass
            try:
                now = json.load(open(out + ".vivo"))
            except (OSError, ValueError):
                now = last
            if now != last:
                last, t0, c0 = now, time.monotonic(), cpu(p)
            elif (
                now and now[0] is not None and cpu(p) - c0 > fermo or time.monotonic() - t0 > ATTESA
            ):
                ucciso = True
                p.kill()
                p.wait()
                break  # fermo si conta in CPU, dalla prima funzione in poi
        err.close()
        try:
            last = json.load(open(out + ".vivo"))
        except (OSError, ValueError):
            pass
        res = [json.loads(l) for l in open(out, encoding="utf8") if l.endswith("\n")]
        errore = next((r["errore"] for r in res if "errore" in r), None)
        if errore:
            break
        done = {r["i"] for r in res}
        rest = [j for j in todo if j["i"] not in done]
        if p.returncode == 0 or not rest:
            break
        with open(os.path.join(tmp, nome + ".err"), encoding="utf8", errors="replace") as f:
            detto = [x.strip()[:200] for x in f if x.strip()]
        if not last or last[0] is None:  # nessuna funzione e' stata chiamata: il guaio e' prima
            errore = (
                "the Python file takes too long to load"
                if ucciso
                else "Python stops before calling any function: "
                + (detto[-1] if detto else "exit code %d" % p.returncode)
            )
            break
        fatale = next((x for x in detto if re.match(r"(Windows )?fatal ", x, re.I)), None)
        bad[rest[0]["i"]] = (
            "Python crashes or hangs"
            + (" with (%s)" % last[2] if last[0] == rest[0]["i"] else "")
            + (": " + fatale if fatale and not ucciso else "")
        )
        todo = rest[1:]
    return {r["i"]: r for r in res if "i" in r} if not errore else {}, bad, errore


# ---------------------------------------------------------------- confronto


class Uscite(list):
    """Le uscite di una funzione, piu' cio' che serve a confrontarle: quali sono a 32 bit, quale scarto ha accettato l'utente."""

    singoli, scarti = frozenset(), {}
    muta = False  # nel C e' void, quindi non c'e' un esito da dedurre
    ritorno = ()  # quali vengono dal valore di ritorno: tutti i campi, se e' una struct


def vicino(x, y, k=0, spec=None):
    """Lo zero e' uguale solo a zero: una tolleranza assoluta renderebbe uguali due valori piccoli qualunque."""
    return (x != x and y != y) or math.isclose(
        x,
        y,
        rel_tol=REL32 if k in getattr(spec, "singoli", ()) else REL,
        abs_tol=getattr(spec, "scarti", {}).get(k, 0),
    )


def same(a, b, k=0, spec=None):
    if a == b:
        return not a.startswith("CADUTO")
    num = lambda x: (
        float.fromhex(x[1:]) if x[:1] == "f" else float(x) if x.lstrip("-").isdigit() else None
    )
    if "f" not in (a[:1], b[:1]):
        return False
    x, y = num(a), num(b)
    return x is not None and y is not None and vicino(x, y, k, spec)


def show(sh, c):
    return ", ".join(
        (
            s[3][v]
            if len(s) > 3
            else (
                str(v)
                if s[0] in ("int", "float")
                else (
                    repr(v.decode("latin1"))
                    if s[0] != "bytes" and len(v) <= 40
                    else ("%d bytes " % len(v) + (v[:12].hex() + ("..." if len(v) > 12 else "")))
                )
            )
        )
        for s, v in zip(sh, c)
    )


ESITI = [
    ("not 0", lambda x: x != 0),
    ("greater than 0", lambda x: x > 0),
    ("0", lambda x: x == 0),
    ("always", lambda x: True),
]


def rifiuta(y):
    return y[:1] == "E" or y in ("NULL", "ASSERT")


def uguali(x, y, spec, ok):
    """Un caso: stessa uscita nel C (x) e nel Python (y)? ok dice quando il ritorno del C vuol dire 'riuscito'."""
    if x[:6] == "CADUTO" or y[:6] == "CADUTO":
        return False
    if x == "ASSERT":
        return rifiuta(y)
    if not spec:
        return x == "NULL" and rifiuta(y) or " " not in x + y and same(x, y, 0, spec)
    if getattr(spec, "muta", False) and y == "NULL" and set(x.split(" ")[1:]) <= {"s", "u"}:
        return True  # il C non ha scritto nulla, il Python da' None
    x = x.split(" ")
    good = ok(int(x[0]))
    y2 = y.split(" ")
    return (
        good
        and not rifiuta(y)
        and len(y2) == len(x) - 1
        and all(same(u, v, k, spec) for k, (u, v) in enumerate(zip(x[1:], y2)))
        or not good
        and rifiuta(y)
    )


def compare(a, b, spec):
    """Gli indici diversi. Con delle uscite il ritorno del C e' un esito: quale valore vuol dire
    'riuscito' lo si prende dall'interpretazione che va piu' d'accordo con il Python."""
    best = None
    for name, ok in (
        (ESITI[-1:] if getattr(spec, "muta", False) else ESITI) if spec else [("", None)]
    ):
        d = [i for i, (x, y) in enumerate(zip(a, b)) if not uguali(x, y, spec, ok)]
        if best is None or len(d) < len(best[0]):
            best = (d, name)
    return best


# ---------------------------------------------------------------- cause


def dentro(a, b):
    """a si ottiene da b togliendo dei caratteri?"""
    it = iter(b)
    return all(c in it for c in a)


def limiti(righe, n):
    """Per ogni uscita il minimo e il massimo, solo se ci si ferma spesso (almeno 5 volte): e' il segno di un taglio."""
    out = []
    for k in range(n):
        v = [
            float.fromhex(r[k][1:])
            for r in righe
            if len(r) == n and r[k][:1] == "f" and r[k] != "fnan"
        ]
        m = [min(v), max(v)] if v and min(v) < max(v) else []
        out.append([x if v.count(x) >= 5 else None for x in m] or [None, None])
    return out


def cifre(righe, n):
    """Per ogni uscita a quanti decimali e' arrotondata (3-12), se lo e' sempre; None se no."""
    out = []
    for k in range(n):
        v = {
            float.fromhex(r[k][1:])
            for r in righe
            if len(r) == n and r[k][:1] == "f" and "n" not in r[k]
        }
        v = [x for x in v if x != round(x, 2)]
        out.append(
            next((d for d in range(3, 13) if all(round(x, d) == x for x in v)), None)
            if len(v) >= 10
            else None
        )
    return out


def forma(x, y, spec, ok, lim=None, cif=None, sc=None):
    """Come differiscono le due uscite di un caso: (gravita', descrizione, campi, scarto). Descrive, non giudica."""
    if x[:6] == "CADUTO":
        return 9, "C crashes", (), 0
    if y[:6] == "CADUTO":
        return 9, "Python crashes", (), 0
    if x == "ASSERT":
        return 8, "C stops at an assert, Python does not", (), 0
    names = [n for _, n, *_ in spec] if spec else [""]
    xs = x.split(" ")
    good = ok(int(xs[0])) if spec else x != "NULL"
    xs = xs[1:] if spec else xs
    ys = y.split(" ")
    if not good:
        return 8, "C rejects, Python does not", (), 0
    if rifiuta(y):
        v = leggi(x) if not spec and (x[:1] != "s" or x == "s") else ""
        v = v if v in ("0", "0.0", "-0.0", "-1", "-1.0", "nan", "''") else "a value"
        return (
            8,
            "Python %s, C gives %s" % ("returns None" if y == "NULL" else "raises " + y[1:], v),
            (),
            0,
        )
    if len(xs) != len(ys):
        return 9, "different number of outputs", (), 0
    isf = lambda t: t[:1] == "f"
    n = lambda t: float.fromhex(t[1:]) if isf(t) else float(t)
    isn = lambda t: isf(t) or t.lstrip("-").isdigit()
    out = []
    for k, (u, v, name) in enumerate(zip(xs, ys, names)):
        if same(u, v, k, spec):
            continue
        if v == "NULL" or u == "NULL":
            out.append(
                (
                    3,
                    "missing value: %s in C, %s in Python"
                    % tuple(
                        (
                            "None"
                            if t == "NULL"
                            else (
                                "nan"
                                if t == "fnan"
                                else "zero" if isn(t) and n(t) == 0 else "a value"
                            )
                        )
                        for t in (u, v)
                    ),
                    name,
                    0,
                )
            )
        elif isn(u) and isn(v):
            fu, fv = n(u), n(v)
            d = abs(fu - fv)
            if not isf(u) and not isf(v):
                w = next((w for w in (32, 16, 8) if (int(u) - int(v)) % (1 << w) == 0), 0)
                out.append(
                    (6, "integer cut to %d bits" % w, name, 0)
                    if w
                    else (7, "different numbers", name, 0)
                )
            elif lim and any(
                l is not None and q == l and (o < l if j == 0 else o > l)
                for w, q, o in ((0, fu, fv), (1, fv, fu))
                for j, l in enumerate(lim[w][k])
            ):
                w = next(
                    w
                    for w, q, o in ((0, fu, fv), (1, fv, fu))
                    for j, l in enumerate(lim[w][k])
                    if l is not None and q == l and (o < l if j == 0 else o > l)
                )
                out.append(
                    (5, "only %s clamps the values" % ("C" if w == 0 else "Python"), name, 0)
                )
            elif (
                cif
                and math.isfinite(d)
                and any(
                    q[k] and abs(round(g, q[k]) - h) <= 1.01 * 10.0 ** -q[k]
                    for q, g, h in ((cif[0], fv, fu), (cif[1], fu, fv))
                )
            ):
                r, w = next(
                    (q[k], w)
                    for q, g, h, w in ((cif[0], fv, fu, "C"), (cif[1], fu, fv, "Python"))
                    if q[k] and abs(round(g, q[k]) - h) <= 1.01 * 10.0 ** -q[k]
                )
                out.append((4, "%s rounds to %d decimals" % (w, r), name, 0))
            elif not math.isfinite(d):
                out.append((6, "nan or infinity on one side only", name, 0))
            elif sc and d <= 1e-7 * sc[k] and max(abs(fu), abs(fv)) <= 1e-5 * sc[k]:
                out.append((1, "almost zero", name, d))
            elif d <= 1e-5 * max(abs(fu), abs(fv)):
                out.append((2, "close numbers", name, d))
            else:
                out.append((7, "different numbers", name, 0))
        elif u[:1] == v[:1] == "u":
            out.append((7, "different text", name, 0))
        elif u[:1] == v[:1] == "s":
            a, b = bytes.fromhex(u[1:]).decode("latin1"), bytes.fromhex(v[1:]).decode("latin1")
            f = "different text"
            if a.lower() == b.lower():
                f = "equal except for case"
            elif "".join(a.split()) == "".join(b.split()):
                f = "equal except for spaces"
            elif (
                a and b and (dentro(a, b) or dentro(b, a))
            ):  # un testo e' l'altro con qualcosa in piu': che cosa, e da che parte
                q = "".join(
                    sorted(Counter(b) - Counter(a) if len(b) > len(a) else Counter(a) - Counter(b))
                )
                f = ("Python" if len(b) > len(a) else "C", q) if len(q) <= 4 else f
            elif sorted(a) == sorted(b):
                f = "same characters in another order"
            out.append((7, f, name, 0))
        else:
            out.append((9, "different types", name, 0))
    g = max(o[0] for o in out)
    f = next(o[1] for o in out if o[0] == g)
    hit = [o for o in out if o[1] == f]
    return g, f, tuple(o[2] for o in hit if o[2]), max(o[3] for o in hit)


def gruppi(diff, a, b, spec, ok):
    """Le differenze raccolte per forma, dalla piu' frequente: [dict(forma, campi, scarto, casi)]."""
    G = {}
    buoni = [i for i in range(len(a)) if not rifiuta(a[i]) and not rifiuta(b[i])]
    n = len(spec) if spec else 1
    lim = [
        limiti([r[i].split(" ")[w:] for i in buoni], n) for r, w in ((a, 1 if spec else 0), (b, 0))
    ]
    cif = [
        cifre([r[i].split(" ")[w:] for i in buoni], n) for r, w in ((a, 1 if spec else 0), (b, 0))
    ]
    num = lambda t: abs(float.fromhex(t[1:])) if t[:1] == "f" and "n" not in t else 0.0
    sc = [
        max(
            (
                num(a[i].split(" ")[k + (1 if spec else 0)])
                for i in buoni
                if len(a[i].split(" ")) == n + (1 if spec else 0)
            ),
            default=0.0,
        )
        for k in range(n)
    ]  # la scala serve solo a dare un nome, mai a dire 'uguali'
    for i in diff:
        _, f, campi, d = forma(a[i], b[i], spec, ok, lim, cif, sc)
        g = G.setdefault(f, dict(forma=f, campi=[], scarto=0, casi=[]))
        g["casi"].append(i)
        g["scarto"] = max(g["scarto"], d)
        g["campi"] += [c for c in campi if c not in g["campi"]]
    for f in [
        f for f in G if str(f).startswith("integer cut")
    ]:  # pochi accanto a tanti numeri diversi: e' un caso su 256, non una causa
        if len(G[f]["casi"]) < len(G.get("different numbers", {"casi": []})["casi"]):
            G["different numbers"]["casi"] += G.pop(f)["casi"]
    for f in sorted(
        (f for f in G if isinstance(f, tuple)), key=lambda f: -len(f[1])
    ):  # piu' pezzi insieme: non e' una forma nuova se gli altri gruppi, uniti, la spiegano
        o = [
            x
            for x in G
            if isinstance(x, tuple) and x != f and x[0] == f[0] and set(x[1]) < set(f[1])
        ]
        if o and set().union(*(x[1] for x in o)) == set(f[1]):
            G[max(o, key=lambda x: len(G[x]["casi"]))]["casi"] += G.pop(f)["casi"]
    for g in G.values():
        g["tipo"] = g["forma"]
        if isinstance(g["forma"], tuple):
            g["forma"] = "text with extra %s in %s" % (
                ", ".join(map(repr, g["forma"][1])),
                g["forma"][0],
            )
        if g["forma"] in ("close numbers", "almost zero"):
            g["forma"] += " (off by up to %.0e)" % g["scarto"]
        if g["campi"]:
            g["forma"] += " [%s%s]" % (
                ", ".join(g["campi"][:4]),
                ", ..." if len(g["campi"]) > 4 else "",
            )
    return sorted(G.values(), key=lambda g: -len(g["casi"]))


def quando(sh, names, D, U):
    """Che cosa hanno in comune gli ingressi diversi (D) e mai, o quasi, quelli uguali (U): [(descrizione, casi)].
    Se una cosa sola non li spiega tutti, fino a tre. Servono almeno 3 casi: con meno e' fortuna."""
    if len(D) < 3 or len(U) < 3:
        return []
    T = []
    add = lambda t, p: T.append((t, p))
    for k, (s, n) in enumerate(zip(sh, names)):
        d, u = [c[k] for c in D], [c[k] for c in U]
        n = n or "input"
        if len(s) > 3:
            v = sorted(set(d) - set(u))
            if v:
                add(
                    "%s = %s"
                    % (n, ", ".join(s[3][x] for x in v[:6]) + (", ..." if len(v) > 6 else "")),
                    lambda c, k=k, v=frozenset(v): c[k] in v,
                )
        elif len(U) < 10:
            continue
        elif s[0] in ("int", "float"):
            add("%s = 0" % n, lambda c, k=k: c[k] == 0)
            add("%s negative" % n, lambda c, k=k: c[k] < 0)
            add("%s above %s" % (n, max(u)), lambda c, k=k, m=max(u): c[k] > m)
            add("%s below %s" % (n, min(u)), lambda c, k=k, m=min(u): c[k] < m)
        else:
            add("%s empty" % n, lambda c, k=k: not c[k])
            add(
                "%s longer than %d" % (n, max(map(len, u))),
                lambda c, k=k, m=max(map(len, u)): len(c[k]) > m,
            )
            if len(set(map(len, d))) == 1 and d[0]:
                add("%s of length %d" % (n, len(d[0])), lambda c, k=k, m=len(d[0]): len(c[k]) == m)
            if (
                s[0] == "bytes"
            ):  # gli stessi byte nelle stesse posizioni: un'intestazione, un comando
                q = {i: d[0][i] for i in range(min(map(len, d))) if len({x[i] for x in d}) == 1}
                if 0 < len(q) <= 4:
                    add(
                        ", ".join("%s[%d] = 0x%02x" % (n, i, v) for i, v in q.items()),
                        lambda c, k=k, q=q: all(
                            len(c[k]) > i and c[k][i] == v for i, v in q.items()
                        ),
                    )
            if s[0] == "bytes":
                m = max((max(x) for x in u if x), default=0)
                add("bytes above %d in %s" % (m, n), lambda c, k=k, m=m: any(x > m for x in c[k]))
            else:
                add("uppercase in %s" % n, lambda c, k=k: c[k] != c[k].lower())
                add(
                    "spaces or control characters in %s" % n,
                    lambda c, k=k: any(x < 33 or x > 126 for x in c[k]),
                )
                low = [x.lower() for x in d]
                e = os.path.commonprefix([x[::-1] for x in low])[::-1][-4:]
                if e:
                    add(
                        "%s ending with %r" % (n, e.decode("latin1")),
                        lambda c, k=k, e=e: c[k].lower().endswith(e),
                    )
                for ch in sorted(set(low[0]).intersection(*low[1:])):
                    add("%r in %s" % (chr(ch), n), lambda c, k=k, ch=ch: ch in c[k].lower())
    for i in range(len(sh)):
        for j in range(i):
            if sh[i] == sh[j] and len(U) >= 10:
                add("%s = %s" % (names[j], names[i]), lambda c, i=i, j=j: c[i] == c[j])
    V = [(t, [p(c) for c in D], sum(map(p, U)) / len(U)) for t, p in T]
    tutti = [(q, t) for t, d, q in V if q <= 0.1 and all(d)]
    if tutti:
        q, t = min(tutti, key=lambda x: x[0])
        return [(t + ("" if not q else ", rare in the equal cases"), len(D))]
    out, resto = [], set(range(len(D)))
    while (
        len(out) < 3 and resto
    ):  # nessuna li spiega tutti: la piu' ampia, poi quella che spiega di piu' di cio' che resta
        t, d = max(
            ((t, {i for i in resto if d[i]}) for t, d, q in V if q <= 0.01),
            key=lambda x: len(x[1]),
            default=("", ()),
        )
        if len(d) < 3:
            break
        out.append((t, len(d)))
        resto -= d
    return out


def da_soli(prove, jobs, modi, job, exe, tmp, cfg, nome="soli"):
    """Riesegue ogni caso (i, testo) da solo, a stato pulito: un processo C per caso, il Python ricaricato ogni volta."""
    prove = list(dict.fromkeys(prove))
    per = {}
    cart = tempfile.mkdtemp(dir=tmp)
    for i, c in prove:
        per.setdefault(i, []).append(c)

    def c_solo(q):
        n, (i, c) = q
        d = os.path.join(cart, str(n))
        os.mkdir(d)
        o = c_run(exe, ["%d %s" % (i, c)], d, max(5, cfg["fermo"]), True)
        return o[0] if o else "CADUTO"

    with ThreadPoolExecutor(9) as ex:  # il C e il Python insieme
        py = ex.submit(
            py_run,
            {
                **job,
                "soli": True,
                "jobs": [
                    {
                        **{k: v for k, v in j.items() if k not in ("body", "dentro")},
                        "modo": modi[j["i"]],
                        "soli": per[j["i"]],
                    }
                    for j in jobs
                    if j["i"] in per
                ],
            },
            tmp,
            max(5, cfg["fermo"]),
            nome,
        )
        C = dict(zip(prove, ex.map(c_solo, enumerate(prove))))
        R = py.result()[0]
    P = {(i, c): y for i, r in R.items() for c, y in zip(per[i], r["soli"])}
    return {q: (C[q], P.get(q, "CADUTO")) for q in prove}


# ---------------------------------------------------------------- cache


class Cache:
    """Cio' che si ricorda di due file tra un lancio e l'altro, in un file JSON dentro .git, mai versionato.

    risposte: il risultato intero, valido solo se non e' cambiato niente di cio' da cui dipende: i due file, gli
        header, i moduli importati, le opzioni, Python, gcc e questo programma. Dalla cache o no, la risposta e' la stessa.
    noti: i casi che hanno mostrato una differenza. Servono a dire subito se c'e' ancora; non entrano mai nella
        percentuale, che altrimenti dipenderebbe da che cosa si e' lanciato prima.

    Un file che manca, rotto o di un'altra versione vale come vuoto; se non si riesce a scrivere si va avanti senza.
    """

    FORMATO, RISPOSTE, FILE = 1, 4, 200  # versione; risposte per coppia; coppie ricordate

    def __init__(self, cartella, C, P, opzioni):
        self.cartella, self.C, self.P = cartella, C, P
        coppia = json.dumps([C, P, opzioni], sort_keys=True)
        self.path = os.path.join(
            cartella, hashlib.sha256(coppia.encode()).hexdigest()[:24] + ".json"
        )
        self.d = {"formato": self.FORMATO, "noti": [], "risposte": []}
        try:
            with open(self.path, encoding="utf8") as f:
                d = json.load(f)
            if d["formato"] == self.FORMATO and isinstance(d["noti"], list):
                self.d = d
        except (OSError, ValueError, KeyError, TypeError):
            pass

    @staticmethod
    def impronta(path):
        """Il contenuto; per i pacchetti installati, che possono essere tanti, bastano misura e data."""
        try:
            if "site-packages" in path:
                q = os.stat(path)
                return "%d %d" % (q.st_size, q.st_mtime_ns)
            with open(path, "rb") as f:
                return hashlib.sha256(f.read()).hexdigest()
        except OSError:
            return None

    def chiave(self, defs, domf, fondo):
        """Tutto cio' che cambia la risposta, tranne i moduli importati (moduli). None se il C non passa il preprocessore."""
        h = hashlib.sha256()
        gcc = shutil.which("gcc") or ""
        programma = SORGENTE or open(MOTORE[0], encoding="utf8").read()
        for x in (programma, sys.version, gcc, self.impronta(gcc), repr((SEED, fondo))):
            h.update(str(x).encode() + b"\0")
        for f in [self.C, self.P, *EXTRA["con"], *([domf] if domf else [])]:
            h.update(str(self.impronta(f)).encode() + b"\0")
        for f in [self.C, *EXTRA["con"]]:  # gli header: quello che il compilatore vede davvero
            p = subprocess.run(["gcc", "-E", "-P", *gcc_args(f, defs), f], capture_output=True)
            if p.returncode:
                return None
            h.update(p.stdout + b"\0")
        return h.hexdigest()

    def risposta(self, chiave):
        for r in self.d["risposte"]:
            if chiave and r["chiave"] == chiave:
                if all(self.impronta(f) == q for f, q in r["moduli"].items()):
                    return r["esito"]
        return None

    def scrivi(self, chiave, moduli, esito, noti):
        self.d["noti"] = noti
        if chiave:
            r = dict(chiave=chiave, moduli={f: self.impronta(f) for f in moduli}, esito=esito)
            altre = [x for x in self.d["risposte"] if x["chiave"] != chiave]
            self.d["risposte"] = [r, *altre][: self.RISPOSTE]
        try:
            os.makedirs(self.cartella, exist_ok=True)
            fd, t = tempfile.mkstemp(dir=self.cartella, suffix=".tmp")
            with os.fdopen(fd, "w", encoding="utf8") as f:
                json.dump(self.d, f)
            os.replace(t, self.path)
            vecchi = [os.path.join(self.cartella, x) for x in os.listdir(self.cartella)]
            for x in sorted(vecchi, key=os.path.getmtime)[: -self.FILE]:
                os.remove(x)
        except OSError:
            pass


def riprova_noti(noti, jobs, job, exe, tmp, cfg):
    """I casi che l'altra volta erano diversi, di nuovo da soli: [(noto, stato)], con stato present, partly (solo alcuni casi), solved o unknown."""
    per = {j["c"]: j for j in jobs}
    prove, modi = [], {}
    for k in noti:
        j = per.get(k["c"])
        if j and j["py"] == k["py"] and repr(j["sh"]) == k["sh"]:
            modi[j["i"]] = k["modo"]
            prove += [(j["i"], c) for c in k["casi"]]
    S = da_soli(prove, jobs, modi, job, exe, tmp, cfg, "noti") if prove else {}
    out = []
    for k in noti:
        j = per.get(k["c"])
        if not j or j["i"] not in modi or repr(j["sh"]) != k["sh"]:
            out.append((k, "unknown"))
            continue
        spec = j["spec"]
        spec.muta = re.sub(QUAL, "", j["ret"]).strip() == "void"
        spec.singoli = {q - bool(spec) for q in SINGOLI.get(j["i"], ())}
        ok = dict(ESITI).get(k["esito"])
        diversi = [c for c in k["casi"] if not uguali(*S[j["i"], c], spec, ok)]
        stato = (
            "solved" if not diversi else "partly" if len(diversi) < len(k["casi"]) else "present"
        )
        out.append((k, stato))
    return out


# ---------------------------------------------------------------- dominio


def semplice(a, b):
    """Il decimale piu' corto tra a (accettato) e b (rifiutato), vicinissimi: 89.99999999 e 90.0000001 -> 90.0."""
    return next(
        (
            round(a, k)
            for k in range(13)
            if min(a, b) - 1e-9 * max(1, abs(a)) <= round(a, k) <= max(a, b)
        ),
        a,
    )


def s_numero(s, c, k, sh):
    """Parte da un valore accettato e cerca, sopra e sotto, il primo rifiutato; poi stringe. -> ((min, chi), (max, chi))."""
    con = lambda v: c[:k] + (v,) + c[k + 1 :]
    intero = s[0] == "int"
    v0 = c[k]
    if intero:
        P = {
            x
            for x in [
                v0,
                s[1],
                s[2],
                0,
                *[q * (1 << i) + d for i in range(64) for q in (1, -1) for d in (-1, 0, 1)],
                *range(-20, 21),
            ]
            if s[1] <= x <= s[2]
        }
    else:
        P = {v0, 0.0, *[q * m * 10.0**i for i in range(-3, 9) for m in (1, 2, 5) for q in (1, -1)]}
    P = sorted(P)
    F = dict(zip(P, (yield [con(v) for v in P])))
    out = []
    for lato in (-1, 1):
        L = [v for v in P[::lato] if (v - v0) * lato > 0]
        a, b = v0, None
        for v in L:
            if F[v] is None:
                break
            if F[v]:
                b, chi = v, F[v]
                break
            a = v
        if b is None:
            out.append((None, ""))
            continue
        for _ in range(14):
            if abs(b - a) <= (1 if intero else 1e-9 * max(1, abs(a))):
                break
            m = sorted(
                {a + (b - a) * i // 48 if intero else a + (b - a) * i / 48 for i in range(1, 48)}
                - {a, b},
                reverse=lato < 0,
            )
            R = yield [con(v) for v in m]
            for v, r in zip(m, R):
                if r:
                    b, chi = v, r
                    break
                if r is None:
                    break
                a = v
        while (
            intero and abs(b - v0) < 1 << 40
        ):  # il primo rifiutato va bene se cambia anche un altro ingresso? (versione 0: solo 20 o 32 byte)
            q = con(b)
            m = [
                q[:i] + (x,) + q[i + 1 :]
                for i, t in enumerate(sh)
                if i != k and t[0] == "bytes"
                for x in (((q[i] or b"a") * 64)[:n] for n in range(65))
            ] + [
                q[:i] + (x,) + q[i + 1 :]
                for i, t in enumerate(sh)
                if i != k and t[0] == "int"
                for x in range(65)
                if t[1] <= x <= t[2]
            ]
            if not m or "" not in (yield m):
                break
            a, b = b, b + lato
            if not s[1] <= b <= s[2] or abs(a - v0) > 1000:
                break
        out.append((a if intero else semplice(a, b), chi))
    (lo, _), (hi, _) = out
    lo, hi = s[1] if intero and lo is None else lo, s[2] if intero and hi is None else hi
    if (
        lo is not None and hi is not None and lo < hi
    ):  # dentro si accetta davvero quasi sempre? se no non e' un intervallo
        m = sorted(
            {lo + (hi - lo) * i // 30 if intero else lo + (hi - lo) * i / 30 for i in range(31)}
        )
        R = yield [con(v) for v in m]
        if sum(not r for r in R) < 0.9 * len(m):
            return None
    return tuple(out)


def s_lunghezza(s, c, k, sh):
    v = c[k] or b"a"
    R = yield [c[:k] + ((v * (n // len(v) + 1))[:n],) + c[k + 1 :] for n in range(301)]
    return {n for n, r in enumerate(R) if r == ""}


def s_caratteri(s, c, k, sh):
    v = c[k]
    m = len(v) // 2
    R = yield [c[:k] + (v[:m] + bytes([x]) + v[m:],) + c[k + 1 :] for x in range(1, 128)]
    return {x for x, r in enumerate(R, 1) if r == ""}


def s_nomi(s, c, k, sh):
    R = yield [c[:k] + (x,) + c[k + 1 :] for x in range(len(s[3]))]
    return {x if r == "" else ~x for x, r in enumerate(R) if not r}  # ~x: troppo lungo, non si sa


def sonda(visti, R, jobs, job, exe, tmp, cfg):
    """{funzione C: {ingresso: (limite, spiegazione)}}: tutte le ricerche avanzano insieme, un giro di C e di Python per volta."""
    info = {j["i"]: (j, ok) for j, _, _, _, ok, _ in visti}
    vive, fatte, presi = [], {}, {}

    def chi(i, x, y):
        j, ok = info[i]
        if y in ("LUNGO", "CADUTO") or x == "CADUTO" and not rifiuta(y):
            return None if y == "LUNGO" else "C" if x == "CADUTO" else "Python"
        c = x in ("NULL", "ASSERT", "CADUTO") or bool(j["spec"]) and not ok(int(x.split(" ")[0]))
        return "both" if c and rifiuta(y) else "C" if c else "Python" if rifiuta(y) else ""

    for j, a, b, _, ok, _ in visti:
        i, sh = j["i"], j["sh"]
        buoni = sorted(
            (k for k in range(len(b)) if chi(i, a[k], b[k]) == ""),
            key=lambda k: (len(R[i]["casi"][k]), k),
        )
        presi[i] = [dec(sh, R[i]["casi"][k]) for k in buoni]
        for k in dict.fromkeys(
            buoni[int(len(buoni) * q)] for q in (0, 0.1, 0.3, 0.5, 0.7, 0.9) if buoni
        ):  # sei punti di partenza diversi
            c = dec(sh, R[i]["casi"][k])
            for n, s in enumerate(sh):
                for tipo, f in (
                    (("nomi", s_nomi),)
                    if len(s) > 3
                    else (
                        (("numero", s_numero),)
                        if s[0] in ("int", "float")
                        else (("length", s_lunghezza),)
                        + ((("chars", s_caratteri),) if s[0] != "bytes" else ())
                    )
                ):
                    g = f(s, c, n, sh)
                    vive.append([i, n, tipo, g, next(g)])
    while vive:
        tutti = list(
            dict.fromkeys((i, enc(info[i][0]["sh"], c)) for i, _, _, _, cs in vive for c in cs)
        )
        per = {}
        for i, c in tutti:
            per.setdefault(i, []).append(c)
        C, resto = {}, tutti
        for _ in range(60):  # chi fa cadere il C si segna, e si continua dal caso dopo
            o = c_run(exe, ["%d %s" % q for q in resto], tmp, cfg["fermo"])
            C.update(zip(resto, o))
            resto = resto[len(o) :]
            if not resto:
                break
            C[resto[0]] = "CADUTO"
            resto = resto[1:]
        r = py_run(
            {
                **job,
                "soli": True,
                "sonda": True,
                "jobs": [
                    {
                        **{k: v for k, v in j.items() if k not in ("body", "dentro")},
                        "modo": R[j["i"]]["modo"],
                        "soli": per[j["i"]],
                    }
                    for j in jobs
                    if j["i"] in per
                ],
            },
            tmp,
            max(5, cfg["fermo"]),
            "sonda",
        )[0]
        P = {(i, c): y for i, x in r.items() for c, y in zip(per[i], x["soli"])}
        dopo = []
        for i, n, tipo, g, cs in vive:
            try:
                dopo.append(
                    [
                        i,
                        n,
                        tipo,
                        g,
                        g.send(
                            [
                                chi(i, C.get(q, "CADUTO"), P.get(q, "LUNGO"))
                                for q in ((i, enc(info[i][0]["sh"], c)) for c in cs)
                            ]
                        ),
                    ]
                )
            except StopIteration as e:
                fatte.setdefault((i, n, tipo), []).append(e.value)
        vive = dopo
    out = {}
    for (i, n, tipo), v in fatte.items():
        j = info[i][0]
        s, nome = j["sh"][n], j["names"][n]
        d = out.setdefault(j["c"], {})
        v = [x for x in v if x is not None]
        dip = "; it changes with the other inputs, this is the widest"
        if not v:
            continue
        visto = [
            c[n] for c in presi[i]
        ]  # un valore accettato nelle prove non puo' restare fuori: allarga
        if tipo == "numero":
            lo, hi = [[x[q] for x in v] for q in (0, 1)]
            mi = None if any(x[0] is None for x in lo) else min(lo, key=lambda x: x[0])
            ma = None if any(x[0] is None for x in hi) else max(hi, key=lambda x: x[0])
            if mi and min(visto) < mi[0]:
                mi = (min(visto), mi[1])
                lo.append(mi)
            if ma and max(visto) > ma[0]:
                ma = (max(visto), ma[1])
                hi.append(ma)
            if mi or ma:
                d[nome] = (
                    "%s..%s" % (mi[0] if mi else "", ma[0] if ma else ""),
                    "; ".join(
                        "%s rejects %s"
                        % ({"C": "C", "Python": "Python", "both": "each of them"}[x[1]], t)
                        for x, t in ((mi, "below"), (ma, "above"))
                        if x
                    )
                    + (
                        dip
                        if len(set(x[0] for x in lo)) > 1
                        and mi
                        or len(set(x[0] for x in hi)) > 1
                        and ma
                        else ""
                    ),
                )
        else:
            oss = {
                "nomi": lambda: set(visto),
                "length": lambda: {len(x) for x in visto if len(x) <= 300},
                "chars": lambda: {y for x in visto for y in x},
            }[tipo]()
            if tipo != "nomi" and any(len(x) < 2 for x in v):
                d[nome] = (
                    "?",
                    "the content matters (a check, a structure): no limit can be found from here",
                )
                continue
            if tipo == "length" and any(len(x) != max(x) - min(x) + 1 for x in v):
                continue
            if tipo == "chars" and d.get(nome, ("",))[0] == "?":
                continue
            u = set().union(*v, oss)
            pieno = {"nomi": len(s[3]) if len(s) > 3 else 0, "length": 301, "chars": 127}[tipo]
            diversi = dip if len(set(map(frozenset, v))) > 1 else ""
            if len(u) == pieno or not u:
                continue
            if tipo == "nomi":
                u, ns = {x for x in u if x >= 0}, {~x for x in u if x < 0}
                ns -= u
                if len(u | ns) < pieno:
                    d[nome] = (
                        ", ".join(s[3][x] for x in sorted(u | ns)),
                        "the others are rejected"
                        + (
                            "; too slow to try, left in: " + ", ".join(s[3][x] for x in sorted(ns))
                            if ns
                            else ""
                        )
                        + diversi,
                    )
            elif tipo == "length":
                d[nome + ".length"] = (
                    "%d..%s" % (min(u), max(u) if max(u) < 300 else ""),
                    "rejected outside" + diversi,
                )
            elif len(u) > 1:
                d[nome + ".chars"] = (classe(u), "the others are rejected" + diversi)
    return out


def classe(u):
    """{48..57, 95} -> '0-9 _'"""
    out, u = [], sorted(u)
    while u:
        n = next((k for k in range(1, len(u)) if u[k] != u[0] + k), len(u))
        a, b = ("\\x%02x" % x if x < 33 or x > 126 or x == 35 else chr(x) for x in (u[0], u[n - 1]))
        out += [a + "-" + b] if n > 2 else [a, b][:n]
        u = u[n:]
    return " ".join(out)


def tagli(testo):
    """{nome: (min, max, funzione)} dalle righe del C come '*ph = CLAMP(x, 0.0, 360.0)': cio' che una funzione produce, un'altra lo riceve."""
    num = r"\s*(-?[\d.]+(?:[eE]-?\d+)?)[fFuUlL]*\s*"
    out, f = {}, ""
    for m in re.finditer(
        r"(?m)^(?:[\w\s*]*?\b)?(\w+)\s*\([^;{}]*\)\s*\{|\*?\b(\w+)\s*=\s*\w*(?:clamp|clip|constrain)\w*\s*\([^;]*?,"
        + num
        + ","
        + num
        + r"\)\s*;",
        testo,
        re.I,
    ):
        if m[1]:
            f = m[1]
        else:
            out.setdefault(m[2].lower(), (m[3], m[4], f))
    return out


def prototipo(f, r, ps):
    return re.sub(
        r"\s+", " ", "%s %s(%s)" % (r, f, ", ".join(("%s %s" % x).replace(" * ", " *") for x in ps))
    )


def leggi_dominio(dove):
    """{funzione C: (prototipo, {nome: (testo, riga)})} dal file scritto o corretto a mano."""
    out, f = {}, None
    for n, l in enumerate(open(dove, encoding="utf-8-sig").read().split("\n"), 1):
        l = re.sub(r"(^|\s)#(\s.*|$)", "", l).strip()
        m = re.fullmatch(r"\[\s*(\w+)\s*\]", l)
        if not l:
            continue
        if m:
            if m[1] in out:
                die("%s:%d: '%s' is there twice" % (dove, n, m[1]))
            f = out[m[1]] = ["", {}]
            continue
        k, u, v = (x.strip() for x in l.partition("="))
        if not u or not k or not v or f is None:
            die("%s:%d: expected [function] or name = value: %s" % (dove, n, l))
        if k == "prototype":
            f[0] = v
        elif k in f[1]:
            die("%s:%d: '%s' is there twice" % (dove, n, k))
        else:
            f[1][k] = (v, n)
    return out


def limiti_di(j, voci, dove):
    """Per ogni ingresso None (non noto) o dict(val, lun, car): elenchi di intervalli [min, max], compresi."""
    dom = [None] * len(j["sh"])
    for nome, (v, riga) in voci.items():
        male = lambda t: die("%s:%d: %s = %s: %s" % (dove, riga, nome, v, t))
        base, _, tipo = nome.rpartition(".")
        k = j["names"].index(nome) if nome in j["names"] else None
        if k is None and tipo in ("length", "chars") and base in j["names"]:
            k = j["names"].index(base)
        elif k is None and tipo != "tolerance":
            male("unknown input; there are: " + ", ".join(j["names"]))
        elif k is None and tipo == "tolerance":
            u = [n for _, n, *_ in j["spec"]] or ["result"]
            tutti = j["spec"].ritorno if base == "result" and base not in u else ()
            if base not in u and not tutti:
                male("unknown output; there are: " + ", ".join(u))
            try:
                e = float(v)
            except ValueError:
                e = -1.0
            if not 0 <= e < math.inf:
                male("the tolerance is a number, for example 1e-9")
            if tutti:  # vale dove il campo non ha la sua, in qualunque ordine siano scritte
                j["spec"].scarti = {**dict.fromkeys(tutti, e), **j["spec"].scarti}
            else:
                j["spec"].scarti = {**j["spec"].scarti, u.index(base): e}
            continue
        else:
            tipo = "val"
        s = j["sh"][k]
        if v == "?":
            continue
        if (
            tipo != "val"
            and s[0] not in ("bytes", "str", "text")
            or tipo == "val"
            and s[0] in ("bytes", "str", "text")
        ):
            male("use .length or .chars for texts and bytes, the name alone for numbers")
        if tipo == "chars":
            c = lambda t: (
                int(t[2:], 16)
                if re.fullmatch(r"\\x[0-9a-fA-F]{2}", t)
                else ord(t) if len(t) == 1 else male("cannot read '%s'" % t)
            )
            q = []
            for t in v.split():
                m = re.fullmatch(r"(\\x[0-9a-fA-F]{2}|.)-(\\x[0-9a-fA-F]{2}|.)", t)
                q.append([c(m[1]), c(m[2])] if m else [c(t)] * 2)
        elif len(s) > 3:
            q = []
            for t in v.split(","):
                t = t.strip()
                q.append(
                    [s[3].index(t)] * 2
                    if t in s[3]
                    else male("unknown value '%s'; there are: %s" % (t, ", ".join(s[3])))
                )
        else:
            num = (lambda t: int(t, 0)) if tipo == "length" or s[0] == "int" else float
            inf = (
                [0, 1 << 20]
                if tipo == "length"
                else [s[1], s[2]] if s[0] == "int" else [-math.inf, math.inf]
            )
            q = []
            for t in v.split(","):
                a, u, b = (x.strip() for x in t.partition(".."))
                try:
                    q.append([num(a) if a else inf[0], (num(b) if b else inf[1]) if u else num(a)])
                except ValueError:
                    male("cannot read '%s'" % t.strip())
        if any(a > b for a, b in q):
            male("the minimum is above the maximum")
        dom[k] = {**(dom[k] or {}), {"length": "lun", "chars": "car"}.get(tipo, "val"): q}
    return dom


def tra(v, q):
    return any(a <= v <= b for a, b in q)


def valido(c, dom):
    return all(
        not d
        or ("val" not in d or tra(v, d["val"]))
        and ("lun" not in d or tra(len(v), d["lun"]))
        and ("car" not in d or all(tra(x, d["car"]) for x in v))
        for v, d in zip(c, dom)
    )


def porta(r, c, dom, sh):
    """Riporta un caso nel dominio, cambiando solo cio' che ne e' fuori."""
    out = []
    for v, d, s in zip(c, dom, sh):
        if d and "val" in d and not tra(v, d["val"]):
            v = nel_dominio(r, d, s)
        elif d and s[0] not in ("int", "float"):
            if "car" in d:
                v = bytes(x if tra(x, d["car"]) else r.randint(*r.choice(d["car"])) for x in v)
            if "lun" in d and not tra(len(v), d["lun"]):
                a, b = r.choice(d["lun"])
                n = r.randint(a, min(b, a + 64))
                v = (
                    v
                    + (
                        bytes(r.randint(*r.choice(d["car"])) for _ in range(n))
                        if "car" in d
                        else (v or b"a") * (n + 1)
                    )
                )[:n]
        out.append(v)
    return tuple(out)


def nel_dominio(r, d, s):
    """Un valore valido: gli estremi spesso, poi tutto l'intervallo; se un lato e' aperto, per ordini di grandezza."""
    a, b = r.choice(d["val"])
    x = r.random()
    if s[0] == "int":
        if x < 0.2:
            return r.choice([a, b, min(a + 1, b), max(b - 1, a)])
        return (
            r.randint(a, b)
            if b - a < 1 << 16 or x < 0.5
            else max(
                a,
                min(
                    b,
                    (a if abs(a) < 1 << 20 else 0)
                    + r.getrandbits(r.randint(1, max(1, (b - a).bit_length()))),
                ),
            )
        )
    if math.isinf(a) and math.isinf(b):
        return r.uniform(-1, 1) * 10 ** r.randint(-3, 6)
    if math.isinf(b):
        return a if x < 0.1 else a + abs(r.uniform(0, 1)) * 10 ** r.randint(-3, 6)
    if math.isinf(a):
        return b if x < 0.1 else b - abs(r.uniform(0, 1)) * 10 ** r.randint(-3, 6)
    if x < 0.15:
        return r.choice([a, b, (a + b) / 2])
    v = r.uniform(a, b)
    return max(a, min(b, round(v, r.randint(0, 3)))) if x < 0.35 else v


def casi_validi(sh, dom, base, n):
    """Casi dentro il dominio: un caso qualunque riportato dentro, e i numeri pescati in tutto il loro intervallo."""
    r = random.Random(SEED + 5)
    out = []
    for i in range(n):
        c = porta(r, r.choice(base), dom, sh)
        out.append(
            tuple(nel_dominio(r, d, s) if d and "val" in d else v for v, d, s in zip(c, dom, sh))
        )
    for k, d in enumerate(dom):  # ogni estremo, con il resto valido
        for a, b in (d or {}).get("val", []):
            for v in (a, b):
                if not (isinstance(v, float) and math.isinf(v)):
                    out += [c[:k] + (v,) + c[k + 1 :] for c in out[:3]]
        for a, b in (d or {}).get("lun", []):
            for m in (a, b):
                if m < 1 << 16:
                    out += [
                        c[:k]
                        + (((c[k] or bytes([d["car"][0][0] if "car" in d else 97])) * (m + 1))[:m],)
                        + c[k + 1 :]
                        for c in out[:3]
                    ]
    return [c for c in dict.fromkeys(out) if valido(c, dom)]


def casi_invalidi(sh, dom, D):
    """Un caso valido con UN ingresso portato fuori: appena oltre, lontano, e dove un intero tagliato a 8, 16 o 32 bit rientra."""
    r = random.Random(SEED + 6)
    out = []
    mette = lambda k, vs: out.extend(
        c[:k] + (v,) + c[k + 1 :] for v in vs for c in [r.choice(D) for _ in range(3)]
    )
    for k, (d, s) in enumerate(zip(dom, sh)):
        if not d or not D:
            continue
        if "val" in d:
            lo, hi = min(a for a, _ in d["val"]), max(b for _, b in d["val"])
            if len(s) > 3:
                mette(k, range(s[1], s[2] + 1))
            elif s[0] == "int":
                mette(
                    k,
                    [
                        v
                        for v in dict.fromkeys(
                            [
                                lo - 1,
                                hi + 1,
                                lo - 100,
                                hi + 100,
                                s[1],
                                s[2],
                                *[
                                    nel_dominio(r, d, s) + q * (1 << w)
                                    for w in (8, 16, 32)
                                    for q in (1, -1)
                                    for _ in range(3)
                                ],
                            ]
                        )
                        if s[1] <= v <= s[2]
                    ],
                )
            else:
                t = max(1.0, hi - lo) if math.isfinite(hi - lo) else 1.0
                mette(
                    k,
                    [
                        v
                        for a, q in ((lo, -1), (hi, 1))
                        if math.isfinite(a)
                        for v in (a + q * 1e-9 * t, a + q * 0.01 * t, a + q * t, a + q * 1000 * t)
                    ],
                )
        if "lun" in d:
            for n in {min(a for a, _ in d["lun"]) - 1, max(b for _, b in d["lun"]) + 1, 0}:
                if 0 <= n <= 4096:
                    out += [
                        c[:k] + (((c[k] or b"a") * (n + 1))[:n],) + c[k + 1 :]
                        for c in [r.choice(D) for _ in range(4)]
                    ]
        if "car" in d:
            no = [
                x
                for x in range(0 if s[0] == "bytes" else 1, 256 if s[0] == "bytes" else 128)
                if not tra(x, d["car"])
            ]
            for x in r.sample(no, min(24, len(no))):
                c = r.choice(D)
                q = r.randint(0, len(c[k]))
                out.append(c[:k] + (c[k][:q] + bytes([x]) + c[k][q + 1 :],) + c[k + 1 :])
    return [c for c in dict.fromkeys(out) if not valido(c, dom)]


def scrivi_bozza(dove, visti, cf, lim, tag):
    """Il dominio in un testo che una persona corregge. -> (limiti ricavati, da completare)"""
    si = no = 0
    t = [
        "# Domain: the inputs each function is meant for. DRAFT written by git shared twin, to be checked.",
        "# name = min..max (one side can be missing), or a list; .length and .chars for texts and bytes.",
        "# ? means that neither file rejects anything: the limit, if any, is known to whoever wrote the function.",
        "# output.tolerance = 1e-9 accepts an absolute error on that output ('result' for the return value).",
        "# 'rejected' means that at least one of the two files gives an error; it does not say which one is right.",
        "",
    ]
    for j, *_ in visti:
        r, ps = cf[j["c"]]
        d = dict(lim.get(j["c"], {}))
        t += ["[%s]" % j["c"], "prototype = " + prototipo(j["c"], r, ps)]
        for s, n in zip(j["sh"], j["names"]):
            k = [x for x in (n, n + ".length", n + ".chars") if x in d]
            g = tag.get(n.lower()) or tag.get("p" + n.lower())
            if not k and g and s[0] in ("int", "float") and len(s) < 4:
                d[n] = (
                    "%s..%s" % g[:2],
                    "a guess: %s clamps its output of this name to these values" % g[2],
                )
                k = [n]
            for x in k:
                t.append("%-28s # %s" % ("%s = %s" % (x, d[x][0]), d[x][1]))
                si += d[x][0] != "?"
                no += d[x][0] == "?"
            if not k:
                t.append("%s = ?" % n)
                no += 1
        t.append("")
    with open(dove, "x", encoding="utf8", newline="\n") as f:
        f.write("\n".join(t))
    return si, no


def ranges(ns, al):
    """12-15, 20: righe vicine, saltando quelle che non sono codice."""
    out, al = [], sorted(al)
    pos = {n: i for i, n in enumerate(al)}
    for n in sorted(ns):
        if out and pos[n] == pos[out[-1][1]] + 1:
            out[-1][1] = n
        else:
            out.append([n, n])
    return ", ".join(str(a) if a == b else "%d-%d" % (a, b) for a, b in out)


def leggi(x):
    """Un'uscita per una persona: testi e decimali in chiaro."""

    def v(t):
        return (
            repr(bytes.fromhex(t[1:]).decode("latin1"))[:70]
            if re.fullmatch(r"s([0-9a-f]{2})*", t)
            else (
                repr(float.fromhex(t[1:]))
                if re.match(r"f-?(0x|inf|nan)", t)
                else (
                    repr(
                        "".join(
                            chr(x) if x < 0x110000 else "<0x%x>" % x
                            for x in (int(t[i : i + 8], 16) for i in range(1, len(t), 8))
                        )
                    )[:70]
                    if re.fullmatch(r"u([0-9a-f]{8})*", t)
                    else t[1:] if re.fullmatch(r"E\w+", t) else t
                )
            )
        )

    return " ".join(map(v, x.split(" ")))[:200]


def chiamata(j, sh, c, modo):
    """Il caso come si scriverebbe in Python: parse_frame(bytes.fromhex('aa55'))."""

    def valore(i):
        if isinstance(i, dict) and "tupla" in i:
            return "(%s,)" % ", ".join(valore(x) for x in i["tupla"])
        if isinstance(i, dict):
            return "%s(%s)" % (i["cls"], ", ".join("%s=%s" % (p, valore(x)) for p, x in i["args"]))
        v, s = c[i], sh[i]
        if len(s) > 3:
            return "%s.%s" % (s[4], s[3][v])
        if s[0] in ("int", "float"):
            return repr(v) if v == v and abs(v) != math.inf else "float(%r)" % str(v)
        if s[0] == "punti" or s[0] != "bytes" and modo[1] == "str":
            return ascii(v.decode("latin1"))
        v = "bytes.fromhex(%r)" % v.hex()
        return "list(%s)" % v if s[0] == "bytes" and modo[0] == "list" else v

    a = []
    for i, p in zip(j["plan"], j["pnames"]):
        if i is not None:
            a.append(valore(j["entry"][i]))
        elif p in j["fissi"]:
            a.append(repr(j["fissi"][p]))
    return "%s(%s)" % (j["py"], ", ".join(a))


def media(v):
    """Percentuale media di [(casi, diversi)], per difetto e in aritmetica intera: 100 solo con zero differenze."""
    den = math.lcm(*[n for n, _ in v])
    return sum((n - d) * (den // n) for n, d in v) * 100 // (den * len(v))


def quanti(n, uno, tanti=None):
    return "%d %s" % (n, uno if n == 1 else tanti or uno + "s")


def riga_porcelain(eol, *campi):
    """Una riga per fatto: la prima parola e' il tipo, solo l'ultimo campo puo' avere spazi. Il formato e' in help/twin.txt."""
    t = " ".join(str(x) for x in campi)
    print("".join(x if x.isprintable() else "?" for x in t), end=eol)


def stampa_noti(visti, porc):
    """Com'e' andata alle differenze dell'altra volta: si stampa subito, prima del confronto intero."""
    if porc:
        for k, stato in visti:
            riga_porcelain(porc, "before", k["c"], stato, k["testo"])
    elif visti:
        n = sum(stato == "solved" for _, stato in visti)
        print("since the last time: %d of %s solved" % (n, quanti(len(visti), "cause")))
        for k, stato in visti:
            dire = {
                "present": "still there",
                "partly": "partly solved",
                "solved": "solved",
                "unknown": "cannot be tried again",
            }
            print("  %-21s %s: %s" % (dire[stato], k["py"], k["testo"]))
        print()
    sys.stdout.flush()


def primi(v, n):
    """I primi n nomi di un elenco, e quanti altri; tutti se n e' None."""
    if n is None or len(v) <= n:
        return ", ".join(v)
    return ", ".join(v[:n]) + " and %d more" % (len(v) - n)


class Esito:
    """Il risultato del confronto, per una persona (persone) o per un programma (porcelain).

    Non dipende da come lo si stampa, perche' puo' tornare dalla cache con altre opzioni: una nota che senza -v si
    accorcia e' una coppia [intera, breve]."""

    def __init__(self, rows, skipped, notes, fondo, domf, scarto, covC, covP):
        self.rows, self.skipped, self.notes = rows, skipped, notes
        self.fondo, self.domf, self.scarto = fondo, domf, scarto
        self.covC = [set(x) for x in covC]
        self.covP = [{tuple(y) for y in x} for x in covP]  # (modulo, riga)
        self.tot = len(rows) + len(skipped)
        self.noti = [r for r in rows if r["dominio"] is not None]
        self.esterni = [(r["casi_fuori"], r["diversi_fuori"]) for r in self.noti if r["casi_fuori"]]
        self.spiegate = {}  # dichiarate, non contate come uguali: si dice quanto pesano
        for r in rows:
            for e in r["cause"]:
                if e["spiegata"] and not e["fuori"]:
                    self.spiegate.setdefault(re.sub(r" \[.*", "", e["forma"]), []).append(r["py"])

    def pct(self):
        return media([(r["casi"], r["diversi"]) for r in self.rows])

    def pct_spiegate(self):
        return media(
            [
                (
                    r["casi"],
                    r["diversi"]
                    - sum(e["casi"] for e in r["cause"] if e["spiegata"] and not e["fuori"]),
                )
                for r in self.rows
            ]
        )

    @staticmethod
    def condizione(e):
        """Con quali ingressi succede: '' se non si e' trovato."""
        q, m = e["quando"], e["casi"]
        if not q:
            return ""
        if q[0][1] == m:
            return "always with " + q[0][0]
        resto = m - sum(n for _, n in q)
        return (
            "with "
            + "; ".join("%s (%d)" % tuple(x) for x in q)
            + ("; %d others" % resto if resto > 0 else "")
        )

    def persone(self, verb):
        rientro = " " * 16
        dire = lambda t: print(rientro + t)
        if not self.rows:
            print("nothing to compare: 0 of %s" % quanti(self.tot, "function"))
        else:
            print(
                "%3d%% similar    %d of %s compared%s%s"
                % (
                    self.pct(),
                    len(self.rows),
                    quanti(self.tot, "function"),
                    ", on the valid inputs" if self.noti else "",
                    ", deep test" if self.fondo else "",
                )
            )
            if self.spiegate:
                print(
                    "%3d%% similar    except for: %s"
                    % (
                        self.pct_spiegate(),
                        "; ".join(
                            "%s (%s)" % (f, quanti(len(v), "function"))
                            for f, v in self.spiegate.items()
                        ),
                    )
                )
            if self.esterni:
                print("%3d%% similar    outside the domain, counted apart" % media(self.esterni))
            if self.domf:
                dire(
                    "domain: complete in %d, partial in %d, not known in %d"
                    % (
                        sum(r["dominio"] is True for r in self.rows),
                        sum(r["dominio"] is False for r in self.rows),
                        len(self.rows) - len(self.noti),
                    )
                )
            else:
                dire("domain not known: every input counts")
            nc = sum(max(1, len(e["quando"])) for r in self.rows for e in r["cause"])
            if nc:
                dire(
                    "%s in %s"
                    % (
                        quanti(nc, "likely cause"),
                        quanti(sum(bool(r["cause"]) for r in self.rows), "function"),
                    )
                )
            if verb:
                if self.scarto:
                    dire(
                        "decimals: equal within %.0e (relative), largest error accepted %.0e"
                        % (REL, self.scarto)
                    )
                dire(
                    "lines of those functions that were run: C %s, Python %s"
                    % tuple(
                        "%d%%" % (len(h) * 100 // len(al)) if al else "?"
                        for al, h in (self.covC, self.covP)
                    )
                )
            self._funzioni(verb)
        self._esclusi(verb)
        note = [t if isinstance(t, str) else t[0 if verb else 1] for t in self.notes]
        note = [t.lstrip("!") for t in note if verb or t[:1] == "!"]
        if note:
            print()
        for t in note:
            print("note: " + t)

    def _funzioni(self, verb):
        print()
        uguali = [r["py"] for r in self.rows if not r["cause"]]
        if uguali and not verb:
            print("  100%  " + ", ".join(uguali))
        for r in sorted(self.rows, key=lambda r: r["diversi"] / r["casi"]):
            if not r["cause"] and not verb:
                continue
            p = (r["casi"] - r["diversi"]) * 100 // r["casi"]
            print("  %3d%%  %s" % (p, r["py"]))
            if verb:
                print(
                    "          %d different of %d%s; %d accepted, %d paths, %d of %d Python lines"
                    % (
                        r["diversi"],
                        r["casi"],
                        (
                            " in the domain, %d of %d outside"
                            % (r["diversi_fuori"], r["casi_fuori"])
                            if r["dominio"] is not None
                            else ""
                        ),
                        r["accettati"],
                        r["percorsi"],
                        *r["righe"],
                    )
                )
            for e in r["cause"]:
                t = self.condizione(e)
                print(
                    "        - %s%s%s"
                    % (
                        "outside the domain: " if e["fuori"] else "",
                        e["forma"],
                        ", " + t if t else "",
                    )
                )
                if verb:
                    print(
                        "            %s, %d run again alone: still different"
                        % (quanti(e["casi"], "case"), e["riprovati"])
                    )
                    print("            e.g.    %s" % e["mostra"])
                    print("            C       %s" % e["c"])
                    print("            Python  %s" % e["py"])
        if verb:
            mai = [("C", *self.covC)]
            for m in sorted({m for m, _ in self.covP[0]}):
                al, h = ({n for q, n in x if q == m} for x in self.covP)
                mai.append(("Python" + (m and ", module " + m), al, h))
            for who, al, h in mai:
                if al - h:
                    print("\n  lines never run in %s: %s" % (who, ranges(al - h, al)))

    def _esclusi(self, verb):
        if not self.skipped:
            return
        print("\nnot compared: %s" % quanti(len(self.skipped), "function"))
        per = {}  # senza -v: un motivo per riga, con i nomi
        for f, why in self.skipped:
            per.setdefault(why, []).append(f)
        if verb:
            for f, why in self.skipped:
                print("  %s: %s" % (f, why))
            return
        fissi = ("only in C", "only in Python", "internal function: only with --deep")
        for why in fissi:
            if why in per:
                print("  %s: %d" % (why, len(per[why])))
        altri = [(f, why) for f, why in self.skipped if why not in fissi]
        for f, why in altri[:5]:
            print("  %s: %s" % (f, why))
        if len(altri) > 5:
            print("  and %d more (see them with -v)" % (len(altri) - 5))

    def porcelain(self, eol):
        riga = lambda *campi: riga_porcelain(eol, *campi)
        riga(
            "result",
            self.pct() if self.rows else "-",
            len(self.rows),
            self.tot,
            "deep" if self.fondo else "quick",
            SEED,
        )
        if self.spiegate:
            riga("result-except", self.pct_spiegate(), "; ".join(self.spiegate))
        if self.esterni:
            riga("result-outside", media(self.esterni))
        for r in self.rows:
            riga(
                "function",
                r["c"],
                (r["casi"] - r["diversi"]) * 100 // r["casi"],
                r["diversi"],
                r["casi"],
                r["accettati"],
                {None: "unknown", True: "complete", False: "partial"}[r["dominio"]],
                r["py"],
            )
            if r["dominio"] is not None:
                riga("outside", r["c"], r["diversi_fuori"], r["casi_fuori"])
            for n, e in enumerate(r["cause"], 1):
                riga(
                    "cause", r["c"], n, e["casi"], "outside" if e["fuori"] else "valid", e["forma"]
                )
                if self.condizione(e):
                    riga("when", r["c"], n, self.condizione(e))
                riga("call", r["c"], n, e["chiamata"])
                riga("c-output", r["c"], n, e["c"])
                riga("python-output", r["c"], n, e["py"])
        for f, why in self.skipped:
            riga("skipped", f, why)
        for t in (t if isinstance(t, str) else t[0] for t in self.notes):
            riga("note", "check" if t[:1] == "!" else "info", t.lstrip("!"))


def stampa_esito(esito, verb, porc):
    """Stampa un risultato, appena calcolato o dalla cache, e ritorna il codice di uscita."""
    q = Esito(**esito)
    if porc:
        q.porcelain(porc)
    else:
        q.persone(verb)
    sys.stdout.flush()
    return 2 if not q.rows else 1 if any(r["diversi"] or r["diversi_fuori"] for r in q.rows) else 0


def main(av):
    verb, cfg, defs, files = False, VELOCE, [], []
    crono, mano, bozza, domf, fissa = False, {}, None, None, {}
    porc = None  # il fine riga di --porcelain
    dove = None  # la cartella della cache
    while av:
        a = av.pop(0)
        if a == "-v":
            verb = True
        elif a == "--deep":
            cfg = A_FONDO
        elif a == "--porcelain":
            porc = porc or "\n"
        elif a == "-z":
            porc = "\0"
        elif a == "--cache-dir":  # la passa il guscio, se siamo in una repo
            dove = os.path.abspath(av.pop(0))
        elif a == "--timing":  # per chi lavora su questo file
            crono = True
        elif a == "--seed":
            globals()["SEED"] = int(av.pop(0))
        elif a == "-D":
            defs.append(av.pop(0))
        elif a == "-I":
            EXTRA["I"].append(os.path.abspath(av.pop(0)))
        elif a == "--pair":
            x, _, y = av.pop(0).partition("=")
            mano[x] = y
        elif a == "--arg":
            x, u, y = av.pop(0).partition("=")
            q, _, x = x.rpartition(".")
            if not u or not q:
                die("--arg: expected <function>.<parameter>=<value>")
            fissa.setdefault(q, {})[x] = y
        elif a == "--domain":
            domf = os.path.abspath(av.pop(0))
        elif a == "--draft-domain":
            bozza = os.path.abspath(av.pop(0))
        elif a == "--with":
            EXTRA["con"].append(os.path.abspath(av.pop(0)))
        else:
            files.append(os.path.abspath(a).replace("\\", "/"))
    cs = [f for f in files if f.endswith(".c")]
    ps = [f for f in files if f.endswith(".py")]
    if len(files) != 2 or len(cs) != 1 or len(ps) != 1:
        die("expected one .c file and one .py file")
    if bozza and os.path.exists(bozza):
        die("--draft-domain: the file already exists, not overwritten: " + bozza)
    for f in files + ([domf] if domf else []):
        if not os.path.exists(f):
            die("not found: " + f)
    try:
        ast.parse(open(ps[0], encoding="utf8").read(), os.path.basename(ps[0]))
    except (SyntaxError, ValueError) as e:
        die("cannot read the Python file: %s" % e)
    C, P = cs[0], ps[0]
    if porc:
        riga_porcelain(porc, "#", "porcelain", 1)
        for f in files:
            riga_porcelain(porc, "file", "c" if f.endswith(".c") else "python", f)
    cache = chiave = None
    if dove:
        opzioni = [mano, fissa, defs, EXTRA["I"], EXTRA["con"], domf]
        cache = Cache(dove, C, P, opzioni)
        chiave = cache.chiave(defs, domf, cfg is A_FONDO)
        pronta = None if bozza or crono else cache.risposta(chiave)
        if (
            pronta
        ):  # una differenza trovata con altre opzioni, che questa risposta non dice: meglio rifare
            con = {r["c"] for r in pronta["rows"] if r["cause"]}
            if any(k["c"] not in con for k in cache.d["noti"]):
                pronta = None
        if pronta:
            if verb and not porc:
                print(
                    "nothing has changed since the last time: same answer, without running the files\n"
                )
            sys.exit(stampa_esito(pronta, verb, porc))
    moduli = set()
    ancora, noti = [], []  # le differenze dell'altra volta che ci sono ancora; quelle da ricordare
    norm = lambda s: re.sub(r"(?<=[A-Za-z])2(?=[A-Za-z])", "to", s).replace("_", "").lower()
    alfa, nums = alphabet(C, P), numbers(C, P)
    rows, notes, skipped, jobs, inner = [], [], [], [], 0
    with tempfile.TemporaryDirectory(prefix="git-shared-twin-", ignore_cleanup_errors=True) as tmp:
        if SORGENTE:
            MOTORE[0] = os.path.join(tmp, "engine.py")
            with open(MOTORE[0], "w", encoding="utf8", newline="\n") as f:
                f.write(SORGENTE)
        cf = c_functions(attivo(C, defs))
        cf.pop("main", None)
        pf = py_defs(P)
        pf.pop("main", None)
        src = preproc(C, defs)
        tempo("lettura e preprocessore")
        enums = pair_enums(c_enums(src), py_enums(P))
        S = c_structs(src)
        init = [
            f
            for f, (r, p) in cf.items()
            if not p
            and re.sub(QUAL, "", r).strip() == "void"
            and re.search(r"(?<!de)(?<!un)(?<!f)init", f.lower())
        ]
        testo = open(C, encoding="utf8", errors="replace").read()
        vuoti = {
            m
            for m, v in re.findall(
                r"(?m)^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]*((?:static|inline|extern|[ \t])*)(?:/[/*].*)?$",
                testo,
            )
        }
        puli = lambda t: " ".join(w for w in re.split(r"\s+", t) if w not in vuoti)
        cf = {
            f: (puli(r), [(puli(t), n) for t, n in p]) for f, (r, p) in cf.items()
        }  # macro che non sono tipi
        pub = [f for f, (r, _) in cf.items() if "static" not in r]
        pre = os.path.commonprefix(pub) if len(pub) > 1 else ""
        pre = pre[: pre.rfind("_") + 1]
        conta = Counter(f[: f.find("_") + 1] for f in cf if "_" in f.strip("_"))
        top = conta.most_common(1)[0] if conta else ("", 0)
        pre = pre or (top[0] if top[1] > 2 else "")  # il prefisso piu' usato
        stem = norm(os.path.splitext(os.path.basename(C))[0])
        pn = {}
        for q in pf:  # prima le funzioni pubbliche, poi i metodi, poi cio' che comincia con _
            c, _, m = q.rpartition(".")
            rank = 2 * (m[0] == "_" or c[:1] == "_") + bool(c)
            for x in {norm(m), norm(c + m)}:
                pn.setdefault(x, []).append((rank, q))
        presi = set()
        ignoti = [x for x in mano if x not in cf] + [y for y in mano.values() if y not in pf]
        if ignoti:
            die("--pair: not found: " + ", ".join(ignoti))

        def keys(f):  # il nome, poi senza il prefisso comune, poi senza il nome del file
            k = norm(f)
            return (
                [k]
                + ([norm(f[len(pre) :])] if pre and f.startswith(pre) else [])
                + ([k[len(stem) :]] if k.startswith(stem) and k != stem else [])
            )

        def cerca(f):
            if f in mano:
                return mano[f]
            for k in keys(f):
                c = sorted(
                    x for x in pn.get(k, ()) if x[1] not in presi and x[1] not in mano.values()
                )
                if c and (len(c) == 1 or c[0][0] < c[1][0]):
                    return c[0][1]
                if c:
                    notes.append(
                        "!%s: more than one candidate, choose with --pair: %s"
                        % (f, ", ".join(q for _, q in c))
                    )

        if init:
            notes.append("called before the tests: %s" % ", ".join(init))
        pairs, interne = [], []
        for f, (ret, par) in sorted(
            cf.items(),
            key=lambda kv: (
                "static" in kv[1][0],
                (
                    0
                    if re.search(
                        "encod|build|pack(?!et)|write|creat|format|compos|make", kv[0], re.I
                    )
                    and not re.search("unpack", kv[0], re.I)
                    else 2 if re.search("decod|pars|unpack|read|check|verif", kv[0], re.I) else 1
                ),
                sum("char" in t and "const" in t for t, _ in kv[1][1]),
            ),
        ):  # prima le pubbliche, e chi produce testi
            if f in init:
                continue
            q = cerca(f)
            interna = "static" in ret and bool(pub)
            if q:
                presi.add(q)
                (interne if interna and f not in mano else pairs).append((f, q, ret, par))
            elif interna:
                inner += 1
            else:
                skipped.append((f, "only in C"))
        if cfg["tutto"] or all(x[0] in mano for x in pairs):
            pairs += interne
            interne = []  # nella prova veloce le interne solo se non c'e' altro
        soli_c, soli_py = [
            f for f in cf if f not in init and f not in {x[0] for x in pairs + interne}
        ], [q for q in pf if q not in presi]
        for f in soli_c:  # nomi solo simili: si propone, sceglie una persona
            v = max(
                (
                    (difflib.SequenceMatcher(None, x, norm(q.rpartition(".")[2])).ratio(), q)
                    for q in soli_py
                    for x in keys(f)
                ),
                default=(0, ""),
            )
            if v[0] >= 0.8:
                notes.append(
                    "!similar names; if they are the same function add --pair %s=%s" % (f, v[1])
                )
        nasc = sum("." in g or g[0] == "_" for _, g, _, _ in interne)
        if nasc:
            notes.append(
                "%d internal C functions with an internal counterpart or a method: compared only with --deep"
                % nasc
            )
        metodi = sum("." in q for q in soli_py)
        if metodi:
            notes.append("%d Python methods without a counterpart, not counted" % metodi)
        macro = dict(
            re.findall(
                r"(?m)^[ \t]*#[ \t]*define[ \t]+(\w+)[ \t]+([a-z_][\w ]*?)[ \t]*(?:/[*/].*)?$",
                open(C, encoding="utf8", errors="replace").read(),
            )
        )
        macro.update(d.split("=", 1) for d in defs if "=" in d)
        obj = Objects(P, cf, S, enums, pf)
        funs = {f: (ret, par) for f, _, ret, par in pairs}
        T = types_table(src, {**funs, **{f: cf[f] for f in obj.fac}}, S, macro, enums)
        for e in sorted(
            {
                re.sub(QUAL, "", t).strip("* ")
                for ret, par in funs.values()
                for t in [ret] + [x for x, _ in par]
            }
            & {e for e in enums if enums[e]}
        ):
            cls, _, guess, soli = enums[e]
            if guess:
                notes.append(
                    "!%s ~ %s: values paired by number, to be confirmed: %s"
                    % (e, cls, ", ".join(guess))
                )
            if soli:
                notes.append("%s ~ %s: values only in C, not tried: %s" % (e, cls, ", ".join(soli)))
        if T is None:
            T = c_types(C, {**funs, **{f: cf[f] for f in obj.fac}}, S, tmp, defs)
            tempo("tipi chiesti al compilatore")
        for f, g, ret, par in pairs:
            try:
                fx = {**fissa.get(f, {}), **fissa.get(g, {})}
                fc = {n: v for n, v in fx.items() if n in [n for _, n in par]}
                fp = {n: v for n, v in fx.items() if n in pf[g][0] and n not in fc}
                if len(fc) + len(fp) < len(fx):
                    die(
                        "--arg: '%s' has no parameter %s"
                        % (f, ", ".join(n for n in fx if n not in fc and n not in fp))
                    )
                for n, v in fp.items():
                    try:
                        fp[n] = ast.literal_eval(v)
                    except (ValueError, SyntaxError):
                        pass
                presunti = False
                try:
                    sh, names, ops, spec, how, entry, persi = shape(
                        ret, par, T, S, enums, obj, g, fc
                    )
                except (
                    Skip
                ) as e1:  # forse manca solo const: si prova come ingresso, e il C controlla di non modificarlo
                    b1 = lambda t: re.sub(r"\s+", " ", re.sub(QUAL, "", t)).strip()
                    mancano = [
                        n
                        for t, n in par
                        if n not in fc
                        and "const" not in t
                        and b1(t).endswith("*")
                        and T.get(b1(t)[:-1].strip(), ("", 0))[:2] == ("int", 1)
                    ]
                    if not mancano or not re.search(
                        "no input|also writes its parameters|how many bytes it writes", str(e1)
                    ):
                        raise
                    try:
                        sh, names, ops, spec, how, entry, persi = shape(
                            ret,
                            [("const " + t if n in mancano else t, n) for t, n in par],
                            T,
                            S,
                            enums,
                            obj,
                            g,
                            fc,
                        )
                    except Skip:
                        raise e1
                    presunti = True
                    notes.append(
                        "!%s: %s without const in C, taken as an input: C never changes it in the tests"
                        % (f, ", ".join(mancano))
                    )
                for n, x in zip(names, sh):
                    if x == ("int", 0, 1024):
                        notes.append("!%s: %s tried only from 0 to 1024" % (f, n))
                    if x[0] == "punti":
                        notes.append("!%s: only characters up to 255 tried in %s" % (f, n))
                pnames, need = pf[g][:2]
                en = [n for n, _, _ in entry]
                if persi:
                    notes.append("%s: fields only in C, not compared: %s" % (g, ", ".join(persi)))
                me = (
                    pnames[0]
                    if "." in g
                    and pnames
                    and isinstance(pf[g][2].get(pnames[0]), ast.Name)
                    and pf[g][2][pnames[0]].id == g.split(".")[0]
                    else None
                )
                if me and not any(
                    p == me for _, _, p in entry
                ):  # un metodo: se il C non ha l'oggetto, se ne fa uno con i valori predefiniti
                    c = obj.C.get(g.split(".")[0], ([], {}))[0]
                    if any(r for _, _, r in c):
                        raise Skip("method: C has no data to build a '%s'" % g.split(".")[0])
                    entry.append((me, {"cls": g.split(".")[0], "args": []}, me))
                    en.append(me)
                    notes.append("%s: called on an object with the default values" % g)
                if (
                    need == 1
                    and len(entry) > 1
                    and not any(p for _, _, p in entry)
                    and all(s[0] in ("int", "float") and len(s) < 4 for s in sh)
                ):
                    notes.append(
                        "!%s: %d C values passed as a tuple, to be confirmed: %s ~ %s"
                        % (g, len(entry), ", ".join(en), pnames[0])
                    )
                    entry = [(pnames[0], {"tupla": [e for _, e, _ in entry]}, pnames[0])]
                    en = [pnames[0]]
                if any(
                    p for _, _, p in entry
                ):  # con degli oggetti: prima chi ha lo stesso nome, poi i rimasti
                    ix = [
                        (
                            pnames.index(p)
                            if p
                            else next((i for i, q in enumerate(pnames) if norm(q) == norm(n)), None)
                        )
                        for n, _, p in entry
                    ]
                    free = [i for i in range(len(pnames)) if i not in ix]
                    w = [k for k, x in enumerate(ix) if x is None]
                    m = match([en[k] for k in w], [pnames[i] for i in free]) if w and free else None
                    if w and not m and len(w) == len(free):
                        m = list(range(len(w)))
                        notes.append(
                            "!%s: parameters paired by position, to be confirmed: %s ~ %s"
                            % (g, ", ".join(en[k] for k in w), ", ".join(pnames[i] for i in free))
                        )
                    for a, k in enumerate(w if m else ()):
                        ix[k] = free[m[a]]
                    if (
                        None in ix
                        or len(set(ix)) < len(ix)
                        or any(j not in ix for j in range(need))
                    ):
                        raise Skip(
                            "different parameters: %s in C, %s in Python"
                            % (", ".join(en), ", ".join(pnames))
                        )
                else:
                    ix = match(en, pnames)
                if ix is None or any(j not in ix and pnames[j] not in fp for j in range(need)):
                    if len(pnames) < len(sh):
                        raise Skip(
                            "different parameters: %s in C, %s in Python"
                            % (", ".join(names), ", ".join(pnames))
                        )
                    if "static" in ret and len(sh) > 1:
                        raise Skip(
                            "internal function, parameters not recognized: %s ~ %s"
                            % (", ".join(names), ", ".join(pnames))
                        )
                    ix = list(range(len(sh)))
                    if len(sh) > 1:
                        notes.append(
                            "!%s: parameters paired by position, to be confirmed: %s ~ %s"
                            % (g, ", ".join(names), ", ".join(pnames[: len(sh)]))
                        )
                top = max(max(ix) + 1, need)
                plan = [ix.index(j) if j in ix else None for j in range(top)]
                jobs.append(
                    dict(
                        i=len(jobs) + 1,
                        c=f,
                        py=g,
                        ret=ret,
                        sh=sh,
                        names=names,
                        spec=spec,
                        how=how,
                        plan=plan,
                        pnames=pnames[:top],
                        entry=[e for _, e, _ in entry],
                        fissi=fp,
                        body=c_body(f, ret, ops, how, T, S, enums, presunti),
                    )
                )
            except Skip as e:
                skipped.append((f, str(e)))
        skipped += [
            (f, "internal function: only with --deep")
            for f, g, _, _ in interne
            if "." not in g and g[0] != "_"
        ] + [(g, "only in Python") for g in soli_py if "." not in g and g[0] != "_"]
        covC, covP = (set(), set()), [set(), set()]
        scarto = 0.0
        if domf:
            D = leggi_dominio(domf)
            qui = {j["c"]: j for j in jobs}
            for f, (proto, voci) in D.items():
                if f not in cf:
                    die("%s: function '%s' is not in the C file" % (domf, f))
                if f not in qui:
                    notes.append("domain: %s is not compared, its section is not used" % f)
                    continue
                if proto and proto != prototipo(f, *cf[f]):
                    notes.append(
                        "!domain: the prototype of %s has changed, its section is not used until you review it. Now it is: %s"
                        % (f, prototipo(f, *cf[f]))
                    )
                    continue
                d = limiti_di(qui[f], voci, domf)
                if any(d):
                    qui[f]["dom"] = d
        if jobs:
            exe = os.path.join(tmp, "twin_c.exe")
            comp = gcc_start(c_code(C, jobs, init), exe, C, defs, True)
            job = dict(
                parole=words(C, P),
                pezzi=[[x.hex() for x in v] for v in pezzi(C, P)],
                posti=posti(C, P),
                quante=len(jobs),
                path=P,
                cfg=cfg,
                alfa=alfa.hex(),
                nums=nums,
                enum=[(e[0], m, v) for e in enums.values() if e for _, v, m in e[1]],
            )
            q = [{k: v for k, v in j.items() if k not in ("body", "dentro")} for j in jobs]
            due = {}
            parti = [
                [j for j in q if "static" not in j["ret"]],
                [j for j in q if "static" in j["ret"]],
            ]
            th = [
                threading.Thread(
                    target=lambda n, x: due.__setitem__(
                        n, py_run({**job, "jobs": x}, tmp, cfg["fermo"], "py%d" % n)
                    ),
                    args=(n, x),
                )
                for n, x in enumerate(parti)
                if x
            ]
            for x in th:
                x.start()
            e = None
            if cache and cache.d["noti"]:  # intanto, i casi noti: la risposta arriva prima
                e = gcc_end(comp)
                if not e:
                    visti = riprova_noti(cache.d["noti"], jobs, job, exe, tmp, cfg)
                    stampa_noti(visti, porc)
                    ancora = [k for k, stato in visti if stato in ("present", "partly")]
            for x in th:
                x.join()
            R, bad = {i: r for x in due.values() for i, r in x[0].items()}, {
                i: r for x in due.values() for i, r in x[1].items()
            }
            errore = next((x[2] for x in due.values() if x[2]), None)
            tempo("Python: ricerca, prove, righe")
            if not (cache and cache.d["noti"]):
                e = gcc_end(comp)
            tempo("attesa del compilatore")
            if errore:
                die(errore)
            if e:
                die(
                    "the C file does not compile on its own (other files: --with, folders: -I, macros: -D):\n"
                    + e
                )
            A = {}

            def scarta(j, why):
                skipped.append((j["c"], why))
                R.pop(j["i"], None)

            for j in jobs:
                if j["i"] in bad:
                    scarta(j, bad[j["i"]])
                elif j["i"] in R and not R[j["i"]]["casi"]:
                    scarta(j, "every case takes too long")
            while True:  # andata e ritorno in un lancio solo; chi cade si scarta e si riparte
                live = [j for j in jobs if j["i"] in R]
                if not live:
                    break
                L = [(j["i"], k) for j in live for k in range(len(R[j["i"]]["casi"]))]
                L += [(j["i"], k) for j in live for k in reversed(range(len(R[j["i"]]["casi"])))]
                o = c_run(exe, ["%d %s" % (i, R[i]["casi"][k]) for i, k in L], tmp, cfg["fermo"])
                if len(o) == len(L):
                    break
                i, k = L[len(o)]
                j = jobs[i - 1]
                scarta(
                    j,
                    "C crashes or hangs, the first time with (%s)"
                    % show(j["sh"], dec(j["sh"], R[i]["casi"][k])),
                )
            tempo("C: prove")
            if live:
                for (i, k), x in zip(L, o):
                    A.setdefault(i, {}).setdefault(k, []).append(x)
                covC = c_cover(C, {j["c"] for j in live}, tmp)
                tempo("righe del C")
            visti = []
            dedotti = {}
            CV = costanti_vicine(C, P)
            for j in live:
                j["spec"].muta = re.sub(QUAL, "", j["ret"]).strip() == "void"
                j["spec"].singoli = {q - bool(j["spec"]) for q in SINGOLI.get(j["i"], ())}
                r = R[j["i"]]
                sh, b, f, g, spec = j["sh"], r["out"], j["c"], j["py"], j["spec"]
                a = [A[j["i"]][k][0] for k in range(len(b))]
                try:
                    if any(x[0] != x[1] for x in A[j["i"]].values()):
                        raise Skip(
                            "not repeatable in C: the output depends on the order of the calls"
                        )
                    if any("MODIFICATO" in x for x in a):
                        raise Skip(
                            "C changes a buffer without const: it is an output, and it is not known how to read it"
                        )
                    if not r["stabile"]:
                        raise Skip(
                            "not repeatable in Python: the output depends on the order of the calls"
                        )
                    q = next((x for x in b if x[:1] == "!" or "?" in x), None)
                    if q:
                        raise Skip(
                            "uses the parameter '%s', which C does not have (--arg %s.%s=<value>)"
                            % (q[1:], g, q[1:])
                            if q[0] == "!"
                            else "returns '%s' in Python" % q[q.index("?") + 1 :].split(" ")[0]
                        )
                    if all(x[:1] == "E" for x in b):
                        raise Skip("Python always gives %s: inputs of the wrong type" % b[0][1:])
                except Skip as e:
                    skipped.append((f, str(e)))
                    continue
                diff, esito = compare(a, b, spec)
                covP[0] |= {tuple(x) for x in r["righe"]}
                covP[1] |= {tuple(x) for x in r["fatte"]}
                ok = dict(ESITI).get(esito)
                if len(diff) == len(b) and all(
                    forma(a[i], b[i], spec, ok)[1]
                    in ("different number of outputs", "different types")
                    for i in diff
                ):
                    skipped.append(
                        (
                            f,
                            "%s has outputs of another shape: maybe it is not the same function"
                            % g,
                        )
                    )
                    continue
                dentro = (
                    {i for i, c in enumerate(r["casi"]) if valido(dec(sh, c), j["dom"])}
                    if "dom" in j
                    else set(range(len(b)))
                )
                if not dentro:
                    notes.append("!domain: no valid case for %s, all of them count" % f)
                    dentro = set(range(len(b)))
                    del j["dom"]
                j["dentro"] = dentro
                G = [
                    {**x, "fuori": z}
                    for z in (False, True)
                    for x in gruppi([i for i in diff if (i not in dentro) == z], a, b, spec, ok)
                ]
                visti.append((j, a, b, diff, ok, G))
                if "dom" in j:
                    no = [
                        i
                        for i in dentro
                        if rifiuta(b[i])
                        or a[i] in ("NULL", "ASSERT")
                        or spec
                        and not ok(int(a[i].split(" ")[0]))
                    ]
                    if no:
                        i = min(no, key=lambda i: (len(r["casi"][i]), i))
                        notes.append(
                            "%sdomain%s: %s, %d of the %d inputs declared valid are rejected by at least one of the two, e.g. (%s)"
                            % (
                                "!" if 2 * len(no) > len(dentro) else "",
                                " to be reviewed" if 2 * len(no) > len(dentro) else "",
                                f,
                                len(no),
                                len(dentro),
                                show(sh, dec(sh, r["casi"][i])),
                            )
                        )
                if (
                    spec
                    and (j["how"][0] in ("stato", "enum") or j["how"][2])
                    and re.sub(QUAL, "", j["ret"]).strip() != "void"
                ):
                    dedotti.setdefault(esito, []).append(f)
                if None in j["plan"]:
                    notes.append(
                        "%s: extra parameter in Python, never used in the tests: %s"
                        % (
                            g,
                            ", ".join(
                                p
                                for p, i in zip(j["pnames"], j["plan"])
                                if i is None and p not in j["fissi"]
                            )
                            or "none",
                        )
                    )
                for w, n, q in r["catena"]:
                    notes.append(
                        "%s: also tried with what %s writes: %d cases, %d accepted" % (g, w, n, q)
                    )
                if r["lunghi"]:
                    notes.append(
                        "%s: %d cases dropped because they take too long" % (g, r["lunghi"])
                    )
                w = max(a.count(x) for x in set(a)) * 100 // len(a)
                if w >= 90:
                    notes.append(
                        "!%s: %d%% of the cases give the same output in C, the test is weak"
                        % (g, w)
                    )
            fuori_l = [(v[0]["py"], R[v[0]["i"]]["limiti"]) for v in visti]
            fuori_l = ["%s %d of %d" % (g, f, t) for g, (f, t) in fuori_l if f < t]
            if fuori_l:
                testa = "!not all the boundary cases were tried, for lack of time: "
                notes.append([testa + primi(fuori_l, n) for n in (None, 4)])
            if dedotti:  # un esito rovesciato nel C darebbe 100%: chi legge deve poterlo vedere
                testa = "!status of C inferred, to be checked: success if the return value is "
                per_numero = sorted(dedotti.items(), key=lambda x: -len(x[1]))
                notes.append(
                    [
                        testa
                        + "; ".join(
                            "%s (%s)" % ("any" if e == "always" else e, primi(v, n))
                            for e, v in per_numero
                        )
                        for n in (None, 5)
                    ]
                )
            for (
                j,
                a,
                b,
                diff,
                _,
                _,
            ) in visti:  # lo scarto piu' grande accettato: si dice, non si nasconde
                sd = set(diff)
                for i in range(len(b)):
                    if i not in sd and a[i] != b[i] and not rifiuta(a[i]) and not rifiuta(b[i]):
                        for k, (u, v) in enumerate(
                            zip(a[i].split(" ")[1 if j["spec"] else 0 :], b[i].split(" "))
                        ):
                            if (
                                u != v
                                and u[:1] == v[:1] == "f"
                                and k not in j["spec"].scarti
                                and k not in j["spec"].singoli
                            ):
                                u, v = float.fromhex(u[1:]), float.fromhex(v[1:])
                                scarto = (
                                    max(scarto, abs(u - v) / max(abs(u), abs(v)))
                                    if math.isfinite(u - v) and u != v
                                    else scarto
                                )
            corti = lambda j, casi: sorted(casi, key=lambda i: (len(R[j["i"]]["casi"][i]), i))
            modi = {j["i"]: R[j["i"]]["modo"] for j in live}
            if (
                CV
            ):  # le differenze piccole spariscono con le costanti del C? allora la causa e' quella
                chi = [
                    (j, a, G, g)
                    for j, a, _, _, _, G in visti
                    for g in G
                    if g["tipo"] in ("close numbers", "almost zero")
                ]
                per = {}
                for j, _, _, g in chi:
                    per.setdefault(j["i"], []).extend(R[j["i"]]["casi"][i] for i in g["casi"])
                K = (
                    py_run(
                        {
                            **job,
                            "soli": True,
                            "sonda": True,
                            "costanti": [(y, x) for (_, x), (_, y) in CV],
                            "jobs": [
                                {
                                    **{k: v for k, v in j.items() if k not in ("body", "dentro")},
                                    "modo": modi[j["i"]],
                                    "soli": per[j["i"]],
                                }
                                for j in jobs
                                if j["i"] in per
                            ],
                        },
                        tmp,
                        max(5, cfg["fermo"]),
                        "costanti",
                    )[0]
                    if per
                    else {}
                )
                P2 = {(i, c): y for i, r in K.items() for c, y in zip(per[i], r["soli"])}
                oks0 = {v[0]["i"]: v[4] for v in visti}
                for j, a, G, g in chi:
                    via = [
                        i
                        for i in g["casi"]
                        if uguali(
                            a[i],
                            P2.get((j["i"], R[j["i"]]["casi"][i]), "CADUTO"),
                            j["spec"],
                            oks0[j["i"]],
                        )
                    ]
                    if via:
                        g["casi"] = [i for i in g["casi"] if i not in set(via)]
                        G.append(
                            {
                                **g,
                                "forma": "constants written with different digits",
                                "tipo": "costanti",
                                "casi": via,
                            }
                        )
                for _, _, _, _, _, G in visti:
                    for z in (False, True):  # una causa sola, anche se veniva da due gruppi
                        q = [g for g in G if g["tipo"] == "costanti" and g["fuori"] == z]
                        for g in q[1:]:
                            q[0]["casi"] += g["casi"]
                            G.remove(g)
                    G[:] = [g for g in G if g["casi"]]
                mostra = [
                    "%s%s in C, %s%s in Python" % (n and n + " ", repr(x), m and m + " ", repr(y))
                    for (n, x), (m, y) in CV
                ]
                notes.append(
                    "!constants with different digits in the two files: "
                    + "; ".join(mostra[:3])
                    + ("; and %d more" % (len(mostra) - 3) if len(mostra) > 3 else "")
                )
                tempo("costanti")

            def tipo(x):
                """La risposta senza il valore: un -1, un errore o uno 0 restano, 1234 e' 'un numero'."""
                return " ".join(
                    t if t[:1] in "-EN" or len(t) < 2 else t[0].isdigit() and "9" or t[0]
                    for t in x.split(" ")
                )

            def da_riprovare(j, a, b, g):
                """I casi piu' corti, piu' uno per ogni altra coppia di risposte: nella stessa causa ci possono stare due errori."""
                c = corti(j, g["casi"])
                primi = c[: cfg["riprova"]]
                risposte = {(tipo(a[i]), tipo(b[i])) for i in primi}
                for i in c:
                    q = (tipo(a[i]), tipo(b[i]))
                    if q not in risposte and len(risposte) < 6:
                        risposte.add(q)
                        primi.append(i)
                return primi

            scelti = [(j, g, da_riprovare(j, a, b, g)) for j, a, b, _, _, G in visti for g in G]
            testo = lambda j, i: (j["i"], R[j["i"]]["casi"][i])
            S1 = (
                da_soli(
                    [testo(j, i) for j, _, c in scelti for i in c], jobs, modi, job, exe, tmp, cfg
                )
                if scelti
                else {}
            )
            oks = {v[0]["i"]: v[4] for v in visti}
            vero = lambda j, i: not uguali(*S1[testo(j, i)], j["spec"], oks[j["i"]])
            dubbi = [
                (j, g) for j, g, c in scelti if not all(vero(j, i) for i in c)
            ]  # basta un caso che da solo torna uguale: si riprovano tutti
            if dubbi:
                S1.update(
                    da_soli(
                        [testo(j, i) for j, g in dubbi for i in corti(j, g["casi"])[:200]],
                        jobs,
                        modi,
                        job,
                        exe,
                        tmp,
                        cfg,
                    )
                )
            tempo("riconferma")
            if bozza and visti:
                si, no = scrivi_bozza(
                    bozza,
                    visti,
                    cf,
                    sonda(visti, R, jobs, job, exe, tmp, cfg),
                    tagli(open(C, encoding="utf8", errors="replace").read()),
                )
                tempo("bozza del dominio")
                notes.append(
                    "!draft of the domain: %d limits found, %d to complete, in %s" % (si, no, bozza)
                )
            for j, a, b, diff, ok, G in visti:
                r, sh = R[j["i"]], j["sh"]
                casi = r["casi"]
                falsi = {i for i in diff if testo(j, i) in S1 and not vero(j, i)}
                diff = [i for i in diff if i not in falsi]
                fuori = []
                if falsi:
                    i = corti(j, falsi)[0]
                    notes.append(
                        "!%s: %d differences went away when the case was run alone, not counted: they depend on the earlier calls. E.g. (%s)"
                        % (j["py"], len(falsi), show(sh, dec(sh, casi[i])))
                    )
                sd = set(diff) | falsi
                UU = []
                for z in (False, True):
                    u = [i for i in range(len(b)) if i not in sd and (i not in j["dentro"]) == z]
                    pieni = [i for i in u if not rifiuta(b[i])]
                    UU.append([dec(sh, casi[i]) for i in (pieni if len(pieni) >= 20 else u)])
                esito = next(n for n, f in ESITI if f is ok) if ok else ""
                for g in G:
                    U = UU[g["fuori"]]
                    c = corti(j, [i for i in g["casi"] if i not in falsi])
                    if c:
                        i = next((i for i in c if testo(j, i) in S1), c[0])
                        x, y = S1.get(testo(j, i), (a[i], b[i]))
                        fuori.append(
                            dict(
                                casi=len(c),
                                forma=g["forma"],
                                quando=quando(sh, j["names"], [dec(sh, casi[i]) for i in c], U),
                                riprovati=sum(testo(j, i) in S1 for i in c),
                                mostra=show(sh, dec(sh, casi[i])),
                                chiamata=chiamata(j, sh, dec(sh, casi[i]), r["modo"]),
                                c=leggi(x),
                                py=leggi(y),
                                fuori=g["fuori"],
                                spiegata=g["tipo"] == "costanti" or " rounds to " in str(g["tipo"]),
                            )
                        )
                        noti.append(
                            dict(
                                c=j["c"],
                                py=j["py"],
                                sh=repr(sh),
                                modo=r["modo"],
                                esito=esito,
                                testo=g["forma"]
                                + (", " if Esito.condizione(fuori[-1]) else "")
                                + Esito.condizione(fuori[-1]),
                                casi=[casi[q] for q in c if testo(j, q) in S1][:13] or [casi[i]],
                            )
                        )
                nd = len(j["dentro"])
                dd = sum(i in j["dentro"] for i in diff)
                rows.append(
                    dict(
                        c=j["c"],
                        py=j["py"],
                        casi=nd,
                        diversi=dd,
                        casi_fuori=len(b) - nd,
                        diversi_fuori=len(diff) - dd,
                        accettati=len(b) - sum(map(rifiuta, b)),
                        percorsi=r["percorsi"],
                        righe=(len(r["fatte"]), len(r["righe"])),
                        dominio=None if "dom" not in j else all(j["dom"]),
                        cause=fuori,
                    )
                )
        if cache:
            for x in os.listdir(tmp):
                if x.endswith(".moduli"):
                    with open(os.path.join(tmp, x), encoding="utf8") as f:
                        moduli |= set(json.load(f))
    if inner:
        notes.append("%d internal (static) C functions without a counterpart, not counted" % inner)
    if mai_chiamate := [g for g, why in skipped if why == "only in Python"]:
        skipped = [x for x in skipped if x[1] != "only in Python"] + [
            (g, "only in Python") for g in mai_chiamate
        ]
    # una differenza di prima che c'e' ancora, e che questa ricerca non ha ritrovato: tacerla farebbe sembrare
    # uguali due file che non lo sono. Nella percentuale non entra: dipende dalla storia.
    trovate = {(k["c"], c) for k in noti for c in k["casi"]}
    viste = {k["c"] for k in noti}
    perse = [k for k in ancora if k["c"] not in viste]
    esito = dict(
        rows=rows,
        skipped=skipped,
        notes=notes,
        fondo=cfg is A_FONDO,
        domf=bool(domf),
        scarto=scarto,
        covC=[sorted(x) for x in covC],
        covP=[sorted(x) for x in covP],
    )
    esito = json.loads(
        json.dumps(esito)
    )  # come quando torna dalla cache: una strada sola da provare
    if cache and not bozza:
        altri = [k for k in ancora if not any((k["c"], c) in trovate for c in k["casi"])]
        cache.scrivi(None if perse else chiave, moduli, esito, (noti + altri)[:200])
    rc = stampa_esito(esito, verb, porc)
    if perse:
        t = "%s: a difference seen before is still there, and this search did not find it: %s"
        for k in perse:
            if porc:
                riga_porcelain(porc, "note", "check", t % (k["py"], k["testo"]))
            else:
                print("note: " + t % (k["py"], k["testo"]))
        rc = 1
    if crono:
        print("\n" + "\n".join("  %5.2f s  %s" % (t, n) for n, t in TEMPI))
    sys.stdout.flush()
    sys.exit(rc)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf8", newline="\n")
    sys.stderr.reconfigure(encoding="utf8", errors="replace", newline="\n")
    if sys.argv[1:2] == ["--worker"]:
        worker(*sys.argv[2:])
    else:
        try:
            main(sys.argv[1:])
        except KeyboardInterrupt:
            sys.exit(130)
        except Exception as e:
            if (
                isinstance(e, OSError)
                and e.filename is None
                and e.errno in (errno.EPIPE, errno.EINVAL)
            ):
                os._exit(141)  # chi legge l'uscita ha chiuso (head), come un SIGPIPE
            if os.environ.get("GS_TWIN_DEBUG"):
                raise
            die(
                "internal error, %s: %s (set GS_TWIN_DEBUG=1 to see where)"
                % (type(e).__name__, str(e)[:200])
            )
