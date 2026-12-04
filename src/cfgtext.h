/*
 * cfgtext.h - lettura in C di un testo nel formato di git config (D-116,
 * D-138): il .gitshared dei peer (update --peers) e quello del working
 * tree all'apertura della repo, senza processi.
 */
#ifndef GS_CFGTEXT_H
#define GS_CFGTEXT_H

#include "str.h"

/* Una chiave letta: sezione e chiave in minuscolo, sottosezione com'e'
 * (NULL se non c'e'), val NULL per una chiave senza "=". */
typedef void (*cfg_fn_t)(void *ctx, const char *sect, const char *sub,
                         const char *key, const char *val);

/*
 * Sintassi di git config: sezioni, sottosezioni tra virgolette (o la forma
 * vecchia "sezione.sotto"), chiavi, valori con virgolette, escape,
 * continuazione, commenti, CRLF, BOM UTF-8 in testa. 0 se il testo non
 * torna o ha una forma che qui non si tratta: chi chiama ripiega su git
 * config, che da' anche l'errore giusto per un file non valido.
 */
int cfg_text_parse(const Str_t *text, cfg_fn_t fn, void *ctx);

/*
 * 1 se v e' un valore booleano falso con le regole di git: false, no, off
 * (maiuscole comprese), il valore vuoto ("chiave ="), un intero che vale 0
 * (0, 00, 0x0, 0k). Una chiave senza "=" (NULL) e' vera; un valore che git
 * rifiuta ("forse") qui non e' falso.
 */
int cfg_text_is_false(const char *v);

#endif /* GS_CFGTEXT_H */
