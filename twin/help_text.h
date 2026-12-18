/*
 * help_text.h - pagina di aiuto di git-shared-twin, incorporata.
 *
 * Stessa forma di src/help_text.h del core: tools/embed.c trasforma
 * help/twin.txt e help/it/twin.txt in build/twin/help_text.c, che include
 * questo file. twin non include nulla di src/.
 */
#ifndef GS_TWIN_HELP_TEXT_H
#define GS_TWIN_HELP_TEXT_H

#include <stddef.h>

typedef struct {
    const char *lang;         /* "en" (help/) o "it" (help/it/) */
    const char *name;         /* "twin" */
    const char *const *parts; /* parti del testo, terminate da NULL */
} HelpPage_t;

extern const HelpPage_t help_pages[];
extern const size_t help_page_count;

#endif /* GS_TWIN_HELP_TEXT_H */
