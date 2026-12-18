/*
 * term.c - il terminale di git-shared-maps (term.h, D-141).
 */
#include "term.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "proc.h"
#include "str.h"
#include "sys.h"

static int s_color = 0;
static int s_utf8 = 0;
static int s_paged = 0;

static const char *const color_seq[TC_COUNT] = {
    [TC_RESET] = "\033[m",
    [TC_BOLD] = "\033[1m",
    [TC_DIM] = "\033[2m",
    [TC_RED] = "\033[31m",
    [TC_GREEN] = "\033[32m",
    [TC_YELLOW] = "\033[33m",
    [TC_CYAN] = "\033[36m",
};

static const char *const glyph_utf8[TG_COUNT] = {
    [TG_RULE] = "\xE2\x94\x80",                                  /* ─ */
    [TG_TEE] = "\xE2\x94\x9C\xE2\x94\x80\xE2\x94\x80 ",          /* ├── */
    [TG_ELBOW] = "\xE2\x94\x94\xE2\x94\x80\xE2\x94\x80 ",        /* └── */
    [TG_PIPE] = "\xE2\x94\x82   ",                               /* │ */
    [TG_ARROW] = "\xE2\x86\x92",                                 /* → */
    [TG_RANGE] = "\xE2\x80\xA6",                                 /* … */
};

static const char *const glyph_ascii[TG_COUNT] = {
    [TG_RULE] = "-",
    [TG_TEE] = "|-- ",
    [TG_ELBOW] = "`-- ",
    [TG_PIPE] = "|   ",
    [TG_ARROW] = "->",
    [TG_RANGE] = "...",
};

/* Una variabile d'ambiente che dice "si'": non vuota, non 0 o false. */
static int env_true(const char *name)
{
    char *v = sys_getenv(name);
    int yes = (v != NULL) && (v[0] != '\0') && (strcmp(v, "0") != 0) &&
              (strcmp(v, "false") != 0);

    free(v);
    return yes;
}

/* Un comando git, la prima riga dell'uscita; 0 se fallisce. */
static int git_line(const char *const args[], Str_t *out)
{
    int code = 1;

    str_reset(out);
    if ((proc_capture(args, PROC_STDERR_NULL, out, &code) != GS_OK) || (code != 0)) {
        str_reset(out);
        return 0;
    }
    str_trim_eol(out);
    return 1;
}

/* Il pager di git; 1 se partito. */
static int pager_start(void)
{
    const char *args[] = { "git", "var", "GIT_PAGER", NULL };
    Str_t cmd = STR_INIT;
    Str_t prog = STR_INIT;
    const char *sp;
    char *v;
    int ok = 0;

    if (!git_line(args, &cmd)) {
        str_add(&cmd, "less");
    }
    if ((cmd.len == 0U) || str_eq(&cmd, "cat")) {
        goto exit;
    }
    /* Il programma deve esserci: un pager che non parte perderebbe la
     * mappa. Un comando tra virgolette lo si prova cosi' com'e'. */
    if ((cmd.buf[0] != '"') && (cmd.buf[0] != '\'')) {
        sp = strchr(str_cstr(&cmd), ' ');
        str_addn(&prog, cmd.buf, (sp != NULL) ? (size_t)(sp - cmd.buf) : cmd.len);
        if (!sys_in_path(str_cstr(&prog))) {
            goto exit;
        }
    }
    /* Come git: una pagina sola esce subito, i colori passano. */
    v = sys_getenv("LESS");
    if (v == NULL) {
        (void)sys_setenv("LESS", "FRX");
    }
    free(v);
    v = sys_getenv("LV");
    if (v == NULL) {
        (void)sys_setenv("LV", "-c");
    }
    free(v);
    ok = (sys_pager_start(str_cstr(&cmd)) == 0);

exit:
    str_free(&prog);
    str_free(&cmd);
    return ok;
}

/* I colori per color.shared (o color.ui), come git config --get-colorbool. */
static int color_auto(int terminal)
{
    const char *args[] = { "git", "config", "--get-colorbool", "color.shared",
                           terminal ? "true" : "false", NULL };
    Str_t out = STR_INIT;
    int yes;

    if (env_true("NO_COLOR")) {
        return 0;
    }
    yes = git_line(args, &out) ? str_eq(&out, "true") : terminal;
    str_free(&out);
    return yes;
}

void term_start(const TermOpts_t *o)
{
    int tty = sys_stdout_is_tty();
    int git_pages = env_true("GIT_PAGER_IN_USE");
    int terminal = tty || git_pages;

    /* prima i colori: git config non deve ereditare la pipe del pager */
    s_color = (o->color >= 0) ? o->color : color_auto(terminal);
    s_paged = tty && !git_pages && (o->pager != 0) && pager_start();
    if (s_color && !sys_stdout_ansi()) {
        s_color = 0;
    }
    s_utf8 = terminal && sys_stdout_utf8();
}

int term_end(void)
{
    int paged = s_paged;

    if (s_paged) {
        sys_pager_end();
        s_paged = 0;
    }
    return paged;
}

const char *tc(eTermColor_t c)
{
    return s_color ? color_seq[c] : "";
}

const char *tg(eTermGlyph_t g)
{
    return s_utf8 ? glyph_utf8[g] : glyph_ascii[g];
}

eTermColor_t term_state_color(const char *state)
{
    static const char *const green[] = { "aligned", "same", "declared", NULL };
    static const char *const yellow[] = { "to-apply", "to-publish", "to-commit",
                                          "merging", "pending", "suspended",
                                          "behind", "ahead", "other", NULL };
    static const char *const red[] = { "diverged", "inconsistent", "absent",
                                       "unlinked", "missing", "unseen", "?",
                                       NULL };
    size_t i;

    for (i = 0U; green[i] != NULL; i++) {
        if (strcmp(state, green[i]) == 0) {
            return TC_GREEN;
        }
    }
    for (i = 0U; yellow[i] != NULL; i++) {
        if (strcmp(state, yellow[i]) == 0) {
            return TC_YELLOW;
        }
    }
    for (i = 0U; red[i] != NULL; i++) {
        if (strcmp(state, red[i]) == 0) {
            return TC_RED;
        }
    }
    return (strcmp(state, "-") == 0) ? TC_DIM : TC_RESET;
}

void term_put(eTermColor_t c, const char *s)
{
    if ((c == TC_RESET) || !s_color) {
        (void)fputs(s, stdout);
    } else {
        (void)printf("%s%s%s", color_seq[c], s, color_seq[TC_RESET]);
    }
}

void term_rep(eTermGlyph_t g, size_t n)
{
    for (; n > 0U; n--) {
        (void)fputs(tg(g), stdout);
    }
}
