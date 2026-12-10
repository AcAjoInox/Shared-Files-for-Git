/*
 * term.h - il terminale di git-shared-maps (D-141): pager, colori, glifi.
 *
 * Verso un terminale la mappa passa dal pager di git (git var GIT_PAGER,
 * con LESS=FRX come fa git: una pagina sola esce subito), con i colori
 * (color.shared, color.ui, NO_COLOR) e, se il terminale mostra UTF-8, con
 * le linee Unicode per tabelle e alberi. Verso una pipe o un file: niente
 * pager, niente colori, solo ASCII, cosi' l'uscita resta la stessa per
 * script e test.
 */
#ifndef GS_MAPS_TERM_H
#define GS_MAPS_TERM_H

#include <stddef.h>

/* Colori e stili; TC_RESET chiude. Senza colori: tutti "". */
typedef enum {
    TC_RESET = 0,
    TC_BOLD,
    TC_DIM,
    TC_RED,
    TC_GREEN,
    TC_YELLOW,
    TC_CYAN,
    TC_COUNT
} eTermColor_t;

/* Glifi, Unicode o ASCII. Le larghezze si misurano sul testo (out_width). */
typedef enum {
    TG_RULE = 0, /* un carattere di riga orizzontale: "-" */
    TG_TEE,      /* ramo con fratelli dopo: "|-- " */
    TG_ELBOW,    /* ultimo ramo: "`-- " */
    TG_PIPE,     /* prosecuzione sotto un ramo con fratelli: "|   " */
    TG_ARROW,    /* "->" davanti a un comando da lanciare */
    TG_RANGE,    /* tra due date: "..." */
    TG_COUNT
} eTermGlyph_t;

/* Scelta dell'utente: -1 automatico, 0 no, 1 si'. */
typedef struct {
    int pager;
    int color;
} TermOpts_t;

/*
 * Decide e, se serve, avvia il pager: da chiamare prima di stampare la
 * mappa (dopo aver lanciato gli status, cosi' il pager non resta in
 * attesa dietro di loro).
 */
void term_start(const TermOpts_t *o);

/* Chiude il pager e lo attende. 1 se c'era un pager. */
int term_end(void);

/* La sequenza di un colore, "" senza colori. */
const char *tc(eTermColor_t c);

/* Un glifo nella forma del terminale. */
const char *tg(eTermGlyph_t g);

/* Il colore di una parola chiave di stato (aligned, same, to-apply, ...). */
eTermColor_t term_state_color(const char *state);

/* s colorato (con il ritorno al normale), senza a capo. */
void term_put(eTermColor_t c, const char *s);

/* n volte il glifo. */
void term_rep(eTermGlyph_t g, size_t n);

#endif /* GS_MAPS_TERM_H */
