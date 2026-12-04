/*
 * cfgtext.c - lettura in C di un testo nel formato di git config.
 */
#include "cfgtext.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

int cfg_text_is_false(const char *v)
{
    static const char *const no[] = { "false", "no", "off" };
    char *end;
    long num;
    size_t i;
    size_t j;
    int is_false = 0;

    if (v == NULL) {
        return 0; /* chiave senza "=" */
    }
    if (v[0] == '\0') {
        return 1; /* "chiave =" */
    }
    for (i = 0U; (i < (sizeof no / sizeof no[0])) && (is_false == 0); i++) {
        j = 0U;
        while ((no[i][j] != '\0') && (tolower((unsigned char)v[j]) == no[i][j])) {
            j++;
        }
        is_false = (no[i][j] == '\0') && (v[j] == '\0');
    }
    if (is_false == 0) {
        /* un intero, anche ottale, esadecimale o con k, m, g in fondo */
        num = strtol(v, &end, 0);
        if ((end != v) && (*end != '\0') && (strchr("kKmMgG", *end) != NULL)) {
            end++;
        }
        is_false = (end != v) && (*end == '\0') && (num == 0L);
    }
    return is_false;
}

int cfg_text_parse(const Str_t *text, cfg_fn_t fn, void *ctx)
{
    static const char bom[] = "\xEF\xBB\xBF";
    const char *p = str_cstr(text);
    const char *end = p + text->len;
    Str_t sect = STR_INIT;
    Str_t sub = STR_INIT;
    Str_t key = STR_INIT;
    Str_t val = STR_INIT;
    size_t keep;
    int has_sub = 0;
    int quote;
    int ok = 1;
    char c;

    /* Il BOM UTF-8 in testa si salta, come fa git. */
    if ((text->len >= (sizeof bom - 1U)) && (memcmp(p, bom, sizeof bom - 1U) == 0)) {
        p += sizeof bom - 1U;
    }
    while (ok && (p < end)) {
        c = *p;
        if ((c == ' ') || (c == '\t') || (c == '\r') || (c == '\n')) {
            p++;
        } else if ((c == '#') || (c == ';')) {
            while ((p < end) && (*p != '\n')) {
                p++;
            }
        } else if (c == '[') {
            p++;
            str_reset(&sect);
            str_reset(&sub);
            has_sub = 0;
            while ((p < end) && (isalnum((unsigned char)*p) || (*p == '-') || (*p == '.'))) {
                str_addch(&sect, (char)tolower((unsigned char)*p));
                p++;
            }
            while ((p < end) && ((*p == ' ') || (*p == '\t'))) {
                p++;
            }
            if ((p < end) && (*p == '"')) {
                has_sub = 1;
                for (p++; (p < end) && (*p != '"') && (*p != '\n') && ok; p++) {
                    if (*p == '\\') {
                        p++;
                        ok = (p < end) && (*p != '\n');
                    }
                    if (ok) {
                        str_addch(&sub, *p);
                    }
                }
                ok = ok && (p < end) && (*p == '"');
                p++;
            } else if (strchr(str_cstr(&sect), '.') != NULL) {
                /* forma vecchia [sezione.sotto]: la sotto in minuscolo */
                has_sub = 1;
                str_add(&sub, strchr(str_cstr(&sect), '.') + 1);
                str_setlen(&sect, (size_t)(strchr(str_cstr(&sect), '.') - str_cstr(&sect)));
            } else {
                /* nessuna sottosezione */
            }
            ok = ok && (p < end) && (*p == ']') && (sect.len > 0U);
            p++;
        } else if (isalpha((unsigned char)c) && (sect.len > 0U)) {
            str_reset(&key);
            while ((p < end) && (isalnum((unsigned char)*p) || (*p == '-'))) {
                str_addch(&key, (char)tolower((unsigned char)*p));
                p++;
            }
            while ((p < end) && ((*p == ' ') || (*p == '\t'))) {
                p++;
            }
            if ((p >= end) || (*p == '\n') || (*p == '\r') || (*p == '#') || (*p == ';')) {
                fn(ctx, str_cstr(&sect), has_sub ? str_cstr(&sub) : NULL,
                   str_cstr(&key), NULL);
            } else if (*p != '=') {
                ok = 0;
            } else {
                p++;
                while ((p < end) && ((*p == ' ') || (*p == '\t'))) {
                    p++;
                }
                str_reset(&val);
                quote = 0;
                keep = 0U; /* lunghezza senza gli spazi finali fuori virgolette */
                while (ok && (p < end) && (*p != '\n')) {
                    c = *p++;
                    if (c == '\\') {
                        c = (p < end) ? *p++ : '\0';
                        if (c == '\r') {
                            c = (p < end) ? *p++ : '\0';
                        }
                        if (c == '\n') {
                            continue; /* continuazione */
                        }
                        c = (c == 'n') ? '\n' : (c == 't') ? '\t' : (c == 'b') ? '\b' : c;
                        ok = (c == '\n') || (c == '\t') || (c == '\b') || (c == '"') ||
                             (c == '\\');
                        str_addch(&val, c);
                        keep = val.len;
                    } else if (c == '"') {
                        quote = !quote;
                        keep = val.len;
                    } else if (((c == '#') || (c == ';')) && !quote) {
                        while ((p < end) && (*p != '\n')) {
                            p++;
                        }
                    } else if (c == '\r') {
                        /* CRLF: fine riga */
                    } else {
                        str_addch(&val, c);
                        if (quote || ((c != ' ') && (c != '\t'))) {
                            keep = val.len;
                        }
                    }
                }
                ok = ok && !quote;
                if (ok) {
                    str_setlen(&val, keep);
                    fn(ctx, str_cstr(&sect), has_sub ? str_cstr(&sub) : NULL,
                       str_cstr(&key), str_cstr(&val));
                }
            }
        } else {
            ok = 0;
        }
    }
    str_free(&val);
    str_free(&key);
    str_free(&sub);
    str_free(&sect);
    return ok;
}
