/*
 * help_text.h - pagina di aiuto di git-shared-live, incorporata (D-149).
 *
 * Stessa forma di src/help_text.h del core: tools/embed.c trasforma
 * help/live.txt e help/it/live.txt in build/live/help_text.c, che include
 * questo file. live non include nulla di src/.
 */
#ifndef GS_LIVE_HELP_TEXT_H
#define GS_LIVE_HELP_TEXT_H

#include <stddef.h>

typedef struct {
    const char *lang;         /* "en" (help/) o "it" (help/it/) */
    const char *name;         /* "live" */
    const char *const *parts; /* parti del testo, terminate da NULL */
} HelpPage_t;

extern const HelpPage_t help_pages[];
extern const size_t help_page_count;

#endif /* GS_LIVE_HELP_TEXT_H */
