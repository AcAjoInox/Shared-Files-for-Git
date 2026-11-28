/*
 * help_text.h - pagina di aiuto di git-shared-maps, incorporata (D-123).
 *
 * Stessa forma di src/help_text.h del core: tools/embed.c trasforma
 * help/maps.txt e help/it/maps.txt in build/maps/help_text.c, che include
 * questo file. maps non include nulla di src/.
 */
#ifndef GS_MAPS_HELP_TEXT_H
#define GS_MAPS_HELP_TEXT_H

#include <stddef.h>

typedef struct {
    const char *lang;         /* "en" (help/) o "it" (help/it/) */
    const char *name;         /* "maps" */
    const char *const *parts; /* parti del testo, terminate da NULL */
} HelpPage_t;

extern const HelpPage_t help_pages[];
extern const size_t help_page_count;

#endif /* GS_MAPS_HELP_TEXT_H */
