/*
 * help_text.h - pagina di aiuto di git-shared-group, incorporata (D-158).
 *
 * Stessa forma di src/help_text.h del core: tools/embed.c trasforma
 * help/group.txt e help/it/group.txt in build/group/help_text.c, che
 * include questo file. group non include nulla di src/.
 */
#ifndef GS_GROUP_HELP_TEXT_H
#define GS_GROUP_HELP_TEXT_H

#include <stddef.h>

typedef struct {
    const char *lang;         /* "en" (help/) o "it" (help/it/) */
    const char *name;         /* "group" */
    const char *const *parts; /* parti del testo, terminate da NULL */
} HelpPage_t;

extern const HelpPage_t help_pages[];
extern const size_t help_page_count;

#endif /* GS_GROUP_HELP_TEXT_H */
