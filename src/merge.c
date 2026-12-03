/*
 * merge.c - unione a 3 vie di un file shared.
 */
#include "merge.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sys.h"

void merge_ref(Str_t *ref, const char *id)
{
    str_reset(ref);
    str_addf(ref, "refs/shared-merge/%s", id);
}

int merge_is_live(GitBatch_t *b, const char *path, const Oid_t *h,
                  int *unmerged)
{
    Str_t name = STR_INIT;
    Oid_t oid;
    int live;

    /* ":2:<path>" e ":3:<path>": stage di conflitto (nostra, loro). */
    str_addf(&name, ":2:%s", path);
    *unmerged = git_batch_blob(b, str_cstr(&name), &oid);
    if (*unmerged == 0) {
        str_reset(&name);
        str_addf(&name, ":3:%s", path);
        *unmerged = git_batch_blob(b, str_cstr(&name), &oid);
    }
    live = *unmerged;
    if (live == 0) {
        /* Risoluzione in staging: index diverso da HEAD. Index uguale a
         * HEAD: il merge e' stato abbandonato (git restore). */
        str_reset(&name);
        str_addf(&name, ":0:%s", path);
        live = git_batch_blob(b, str_cstr(&name), &oid) && !oid_eq(&oid, h);
    }
    str_free(&name);
    return live;
}

eGsErr_t merge_empty_blob(Oid_t *out)
{
    static const char *const args[] = { "hash-object", "-w", "-t", "blob",
                                        "--stdin", NULL };
    Str_t hex = STR_INIT;
    Proc_t p;
    int code = 0;
    eGsErr_t err = git_start(&p, args, PROC_STDIN_PIPE);

    if (err == GS_OK) {
        proc_close_in(&p); /* stdin vuoto = blob vuoto */
        err = proc_collect(&p, &hex, &code);
        str_trim_eol(&hex);
        if ((err == GS_OK) &&
            ((code != 0) || !oid_from_hex(out, hex.buf, hex.len))) {
            err = GS_ERR_GIT;
        }
    }
    str_free(&hex);
    return err;
}

eGsErr_t merge_index_blob(const char *top, const char *path, Oid_t *out)
{
    const char *args[] = { "-C", top, "rev-parse", "-q", "--verify", NULL,
                           NULL };
    Str_t name = STR_INIT;
    Str_t hex = STR_INIT;
    eGsErr_t err;

    str_addf(&name, ":0:%s", path);
    args[5] = str_cstr(&name);
    err = git_run(args, PROC_STDERR_NULL, &hex);
    if ((err == GS_OK) && !oid_from_hex(out, hex.buf, hex.len)) {
        err = GS_ERR_FORMAT;
    }
    str_free(&hex);
    str_free(&name);
    return err;
}

/* Stage 1/2/3 del path nell'index, al posto della voce attuale. Record
 * terminati da '\0' (-z): il path arriva cosi' com'e'. */
static eGsErr_t set_stages(const char *top, const char *path,
                           const Oid_t *base, const Oid_t *ours,
                           const Oid_t *theirs)
{
    const char *args[] = { "-C", top, "update-index", "-z", "--index-info",
                           NULL };
    const Oid_t *const stage[] = { base, ours, theirs };
    char hex[OID_HEX_SIZE];
    Str_t out = STR_INIT;
    Proc_t p;
    size_t i;
    int code = 0;
    int put_rc;
    eGsErr_t err = git_start(&p, args, PROC_STDIN_PIPE);

    if (err != GS_OK) {
        goto exit;
    }
    /* Modo 0 con oid nullo: toglie la voce di stage 0. */
    memset(hex, '0', 2U * (size_t)ours->len);
    hex[2U * (size_t)ours->len] = '\0';
    put_rc = fprintf(p.in, "0 %s\t%s%c", hex, path, '\0');
    for (i = 0U; (i < 3U) && (put_rc >= 0); i++) {
        /* Modo sempre 100644 nella v0 (bit di esecuzione: A-15). */
        oid_to_hex(stage[i], hex);
        put_rc = fprintf(p.in, "100644 %s %u\t%s%c", hex, (unsigned)i + 1U,
                         path, '\0');
    }
    proc_close_in(&p);
    err = proc_collect(&p, &out, &code);
    if ((err == GS_OK) && ((put_rc < 0) || (code != 0))) {
        err = GS_ERR_GIT;
    }

exit:
    str_free(&out);
    return err;
}

/*
 * 1 se a o b e' binario per git: "git diff --numstat" tra due blob scrive
 * "-<TAB>-" al posto dei conteggi delle righe. Senza path non valgono gli
 * attributi; diff.external e textconv sono esclusi. Due blob uguali non
 * danno righe: il chiamante sceglie coppie diverse.
 */
static int pair_is_binary(const char *top, const Oid_t *a, const Oid_t *b)
{
    const char *args[] = { "-C", top, "diff", "--no-ext-diff", "--no-textconv",
                           "--no-color", "--numstat", NULL, NULL, NULL };
    char hex_a[OID_HEX_SIZE];
    char hex_b[OID_HEX_SIZE];
    Str_t out = STR_INIT;
    int code = 0;
    int binary = 0;

    oid_to_hex(a, hex_a);
    oid_to_hex(b, hex_b);
    args[7] = hex_a;
    args[8] = hex_b;
    if ((git_capture(args, PROC_STDERR_NULL, &out, &code) == GS_OK) &&
        (code == 0) && (out.len >= 3U)) {
        binary = (strncmp(out.buf, "-\t-", 3U) == 0);
    }
    str_free(&out);
    return binary;
}

/* Binario per git (D-108): le due coppie coprono le tre versioni anche se
 * due coincidono. */
static int any_binary(const char *top, const Oid_t *base, const Oid_t *ours,
                      const Oid_t *theirs)
{
    return pair_is_binary(top, base, ours) || pair_is_binary(top, ours, theirs);
}

/* Il file in conflitto, dagli stage gia' nell'index. Binario: nessun
 * marker (D-108), nel file la versione nostra intatta. Testo: il file
 * riscritto con le etichette "ours" e "theirs" e lo stile di
 * merge.conflictStyle. Un errore qui non cambia l'esito: il conflitto e'
 * comunque nell'index. */
static void conflict_file(const char *top, const char *path, int binary)
{
    const char *a_marks[] = { "-C", top, "--literal-pathspecs", "checkout",
                              "-m", "--", path, NULL };
    /* checkout-index prende i path alla lettera, senza pathspec */
    const char *a_ours[] = { "-C", top, "checkout-index", "-f", "--stage=2",
                             "--", path, NULL };
    Str_t out = STR_INIT;
    int code = 0;

    (void)git_capture((binary != 0) ? a_ours : a_marks, PROC_STDERR_NULL,
                      &out, &code);
    str_free(&out);
}

/* Il risultato come stage 0 e nel file, con le conversioni di checkout
 * (fine riga, filtri) come ogni file scritto da git (cmd_write_file). */
static eGsErr_t write_result(const char *top, const char *path,
                             const Oid_t *blob)
{
    const char *a_index[] = { "-C", top, "update-index", "--add",
                              "--cacheinfo", NULL, NULL };
    const char *a_out[] = { "-C", top, "checkout-index", "-f", "--", path,
                            NULL };
    char hex[OID_HEX_SIZE];
    Str_t info = STR_INIT;
    eGsErr_t err;

    /* Modo sempre 100644 nella v0 (bit di esecuzione: A-15). */
    oid_to_hex(blob, hex);
    str_addf(&info, "100644,%s,%s", hex, path);
    a_index[5] = str_cstr(&info);
    err = git_run(a_index, 0U, NULL);
    if (err == GS_OK) {
        err = git_run(a_out, 0U, NULL);
    }
    str_free(&info);
    return err;
}

/*
 * Strada di git < 2.43: gli stage nell'index e "git merge-index
 * git-merge-one-file", uno script di shell che estrae le tre versioni in
 * file temporanei, lancia git merge-file e scrive il file e lo stage 0.
 * Su Windows costa circa 20 processi (prestazioni.md, P09).
 */
static eGsErr_t merge_one_file(const char *top, const char *path,
                               const Oid_t *base, const Oid_t *ours,
                               const Oid_t *theirs, int *conflict,
                               Oid_t *result)
{
    const char *a_merge[] = { "-C", top, "merge-index", "git-merge-one-file",
                              "--", path, NULL };
    Str_t out = STR_INIT;
    int code = 0;
    int binary;
    eGsErr_t err = set_stages(top, path, base, ours, theirs);

    if (err == GS_OK) {
        /* 0 = unione pulita: stage 0 e file scritti. Altro: gli stage
         * restano (conflitto, file binario, programma assente). */
        err = git_capture(a_merge, PROC_STDERR_NULL, &out, &code);
    }
    if ((err == GS_OK) && (code == 0)) {
        /* Lo script scrive il file senza conversioni: si riscrive dallo
         * stage 0 come la strada di --object-id, perche' il file sia lo
         * stesso con ogni versione di git (core.autocrlf, filtri). */
        err = merge_index_blob(top, path, result);
        if (err == GS_OK) {
            err = write_result(top, path, result);
        }
    } else if (err == GS_OK) {
        /* Binario solo qui: un'unione pulita non e' mai di un binario. */
        binary = any_binary(top, base, ours, theirs);
        *conflict = (binary != 0) ? MERGE_BINARY : MERGE_CONFLICT;
        conflict_file(top, path, binary);
    } else {
        /* errore di avvio gia' in err */
    }
    str_free(&out);
    return err;
}

/* Esito di git merge-file --object-id. */
typedef enum {
    OID_CLEAN,    /* unione pulita, risultato in *result */
    OID_CONFLICT, /* 1...127 conflitti */
    OID_FAILED,   /* rifiutata: un binario, o un errore vero */
    OID_UNKNOWN   /* opzione sconosciuta (codice 129): git < 2.43 */
} eOidMerge_t;

/* --object-id si prova (git >= 2.43) finche' git non risponde che non lo
 * conosce: provare non costa processi in piu' con una git recente, mentre
 * chiedere la versione ne costerebbe uno a ogni unione. Con
 * GIT_SHARED_TEST_MERGE_ONE_FILE non vuota si usa sempre la strada di
 * git-merge-one-file: la suite, che gira con l'ultima git, prova cosi'
 * anche quella. -1 = non ancora deciso. */
static int g_object_id = -1;

static int object_id_usable(void)
{
    char *v;

    if (g_object_id < 0) {
        v = sys_getenv("GIT_SHARED_TEST_MERGE_ONE_FILE");
        g_object_id = ((v != NULL) && (v[0] != '\0')) ? 0 : 1;
        free(v);
    }
    return g_object_id;
}

/* "git merge-file --object-id <nostra> <base> <loro>": le tre versioni
 * unite in un processo, il risultato scritto come blob (anche con i
 * marker, in conflitto). Il contenuto non passa dall'estensione (D-042). */
static eGsErr_t merge_by_oid(const char *top, const Oid_t *base,
                             const Oid_t *ours, const Oid_t *theirs,
                             eOidMerge_t *kind, Oid_t *result)
{
    const char *args[] = { "-C", top, "merge-file", "--object-id", NULL, NULL,
                           NULL, NULL };
    char hex_o[OID_HEX_SIZE];
    char hex_b[OID_HEX_SIZE];
    char hex_t[OID_HEX_SIZE];
    Str_t out = STR_INIT;
    int code = 0;
    eGsErr_t err;

    oid_to_hex(ours, hex_o);
    oid_to_hex(base, hex_b);
    oid_to_hex(theirs, hex_t);
    args[4] = hex_o;
    args[5] = hex_b;
    args[6] = hex_t;
    err = git_capture(args, PROC_STDERR_NULL, &out, &code);
    str_trim_eol(&out);
    if (err != GS_OK) {
        /* non partito */
    } else if (code == 0) {
        *kind = OID_CLEAN;
        if (!oid_from_hex(result, out.buf, out.len)) {
            err = GS_ERR_FORMAT;
        }
    } else if (code == 129) {
        *kind = OID_UNKNOWN; /* usage: l'opzione non c'e' */
    } else if ((code > 0) && (code < 128)) {
        *kind = OID_CONFLICT; /* il numero di conflitti */
    } else {
        *kind = OID_FAILED;   /* 255: "Cannot merge binary files", o altro */
    }
    str_free(&out);
    return err;
}

eGsErr_t merge_three(const char *top, const char *path, const Oid_t *base,
                     const Oid_t *ours, const Oid_t *theirs, int *conflict,
                     Oid_t *result)
{
    eOidMerge_t kind = OID_UNKNOWN;
    int binary;
    eGsErr_t err = GS_OK;

    *conflict = MERGE_CLEAN;
    if (object_id_usable() != 0) {
        err = merge_by_oid(top, base, ours, theirs, &kind, result);
        if ((err == GS_OK) && (kind == OID_UNKNOWN)) {
            g_object_id = 0; /* git < 2.43: d'ora in poi l'altra strada */
        }
    }
    if (err != GS_OK) {
        return err;
    }
    switch (kind) {
    case OID_CLEAN:
        /* Pulita: 3 processi in tutto, nessun file temporaneo. */
        err = write_result(top, path, result);
        break;
    case OID_CONFLICT:
    case OID_FAILED:
        /* Un rifiuto e' un conflitto solo se c'e' un binario: merge-file
         * usa la stessa regola di git (byte nullo nei primi 8000 byte). */
        binary = (kind == OID_FAILED) ? any_binary(top, base, ours, theirs) : 0;
        if ((kind == OID_FAILED) && (binary == 0)) {
            err = GS_ERR_GIT;
        } else {
            err = set_stages(top, path, base, ours, theirs);
        }
        if (err == GS_OK) {
            *conflict = (binary != 0) ? MERGE_BINARY : MERGE_CONFLICT;
            conflict_file(top, path, binary);
        }
        break;
    case OID_UNKNOWN:
    default:
        err = merge_one_file(top, path, base, ours, theirs, conflict, result);
        break;
    }
    return err;
}

int merge_is_ancestor(const Oid_t *a, const Oid_t *b)
{
    const char *args[] = { "merge-base", "--is-ancestor", NULL, NULL, NULL };
    char hex_a[OID_HEX_SIZE];
    char hex_b[OID_HEX_SIZE];
    Str_t out = STR_INIT;
    int code = 1;

    oid_to_hex(a, hex_a);
    oid_to_hex(b, hex_b);
    args[2] = hex_a;
    args[3] = hex_b;
    if (git_capture(args, PROC_STDERR_NULL, &out, &code) != GS_OK) {
        code = 1;
    }
    str_free(&out);
    return code == 0;
}

eGsErr_t merge_drop(const char *id)
{
    Str_t ref = STR_INIT;
    Str_t del = STR_INIT;
    eGsErr_t err;

    merge_ref(&ref, id);
    str_addz(&del, str_cstr(&ref));
    err = git_delete_refs(&del);
    str_free(&del);
    str_free(&ref);
    return err;
}

eGsErr_t merge_base(const Oid_t *a, const Oid_t *b, Oid_t *out)
{
    const char *args[] = { "merge-base", NULL, NULL, NULL };
    char hex_a[OID_HEX_SIZE];
    char hex_b[OID_HEX_SIZE];
    Str_t hex = STR_INIT;
    int code = 0;
    eGsErr_t err;

    oid_to_hex(a, hex_a);
    oid_to_hex(b, hex_b);
    args[1] = hex_a;
    args[2] = hex_b;
    out->len = 0U;
    err = git_capture(args, PROC_STDERR_NULL, &hex, &code);
    str_trim_eol(&hex);
    if ((err == GS_OK) && (code == 0)) {
        if (!oid_from_hex(out, hex.buf, hex.len)) {
            err = GS_ERR_FORMAT;
        }
    } else if ((err == GS_OK) && (code != 1)) { /* 1 = nessun antenato */
        err = GS_ERR_GIT;
    } else {
        /* errore di avvio gia' in err, oppure nessun antenato comune */
    }
    str_free(&hex);
    return err;
}
