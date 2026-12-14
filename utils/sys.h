/*
 * sys.h - servizi del sistema operativo che non riguardano i processi.
 *
 * Con proc, unico modulo con codice diverso per piattaforma (§6.2):
 * sys_win.c e sys_posix.c. Tutti i path sono in UTF-8.
 */
#ifndef GS_SYS_H
#define GS_SYS_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include "err.h"
#include "str.h"

/*
 * Da chiamare per prima in main. Windows: argomenti convertiti in UTF-8;
 * stdout e stderr in modo binario, tutto l'output in LF come git (D-140).
 * POSIX: SIGPIPE ignorato, cosi' scrivere a un figlio gia' terminato da'
 * un errore invece di terminare il programma.
 */
void sys_init(int *argc, char ***argv);

/* n byte dal generatore casuale del sistema operativo. */
eGsErr_t sys_random(uint8_t *buf, size_t n);

/*
 * Valore di una variabile d'ambiente in UTF-8, da liberare con free; NULL
 * se non c'e'. Windows: letta in UTF-16, non nella code page ANSI, che
 * non rappresenta tutti i path (reportIdea C-05).
 */
char *sys_getenv(const char *name);

/*
 * Scrive una variabile d'ambiente del processo, che i figli ereditano.
 * Windows: nell'ambiente del sistema operativo (SetEnvironmentVariableW),
 * da cui CreateProcess copia quello dei figli. 0 = riuscito.
 */
int sys_setenv(const char *name, const char *value);

/* Toglie la variabile dall'ambiente del processo (e dei figli). */
void sys_unsetenv(const char *name);

/* Attende ms millisecondi. */
void sys_sleep_ms(unsigned ms);

/* Ora di sistema in millisecondi dal 1970 (UTC); 0 se non si legge. */
unsigned long long sys_now_ms(void);

/*
 * 1 se lo standard input e' un terminale, a cui si puo' fare una domanda
 * (crown, D-111). Windows: la console, oppure il terminale di Git Bash
 * (mintty), che per un programma nativo e' una pipe di nome
 * "msys-...-pty..." o "cygwin-...-pty...", come lo riconosce git.
 */
int sys_stdin_is_tty(void);

/* 1 se lo standard output e' un terminale, riconosciuto come lo stdin
 * (git shared maps: pager, colori, D-141). */
int sys_stdout_is_tty(void);

/*
 * Prepara lo stdout alle sequenze di escape ANSI dei colori. 1 se il
 * terminale le interpreta. Windows: nella console attiva il modo VT (e lo
 * rimette com'era all'uscita); il terminale di Git Bash e un pager le
 * interpretano gia'. POSIX: sempre 1.
 */
int sys_stdout_ansi(void);

/*
 * 1 se il terminale dello stdout mostra UTF-8. Windows: nella console, se
 * la code page di uscita e' UTF-8; nel terminale di Git Bash, come POSIX
 * (LC_ALL, LC_CTYPE, LANG), con UTF-8 se non ne dicono nessuna, come il
 * runtime di msys. POSIX: se la locale e' UTF-8.
 */
int sys_stdout_utf8(void);

/* 1 se il programma si trova: un path che esiste, o un nome nel PATH. */
int sys_in_path(const char *prog);

/*
 * Pager (D-141): da qui lo stdout va a cmd, lanciato dalla shell del
 * sistema (sh su POSIX, cmd.exe su Windows), che scrive sul terminale.
 * 0 se riuscito; altrimenti lo stdout resta com'era. sys_pager_end
 * rimette lo stdout e attende la fine del pager.
 */
int sys_pager_start(const char *cmd);
void sys_pager_end(void);

FILE *sys_fopen(const char *path, const char *mode);

/* Crea il file per scriverlo, solo se non esiste (lock, oggetti: D-116).
 * NULL se esiste gia' o non si crea. Modo binario. */
FILE *sys_fopen_excl(const char *path);
int sys_remove(const char *path);

/* Da quanti secondi il file e' stato scritto l'ultima volta, in *secs
 * (0 se la data e' nel futuro). 0 = riuscito; -1 se il file non c'e'. */
int sys_file_age(const char *path, unsigned long *secs);

/* Impronta di un file per accorgersi che e' cambiato senza leggerlo:
 * dimensione e data di scrittura (la piu' fine che il sistema da').
 * 0 = riuscito; -1 se il file non c'e' (*size e *mtime a 0). */
typedef struct {
    unsigned long long size;
    unsigned long long mtime;
} SysStamp_t;

int sys_file_stamp(const char *path, SysStamp_t *st);

/* 1 se il path esiste ed e' una cartella. */
int sys_is_dir(const char *path);

/* Cambia la cartella corrente (update <repo>, D-115). 0 = riuscito. */
int sys_chdir(const char *path);

/*
 * Path assoluto dell'eseguibile in esecuzione (update --peers, D-115).
 * GS_ERR_SYS se la piattaforma non lo dice: il chiamante ripiega sul
 * nome cercato nel PATH.
 */
eGsErr_t sys_self_exe(Str_t *out);

/* Crea una cartella (un solo livello). 0 se creata o se c'era gia'. */
int sys_mkdir(const char *path);

/* Toglie una cartella vuota. 0 = riuscito. */
int sys_rmdir(const char *path);

/*
 * Rinomina atomica nella stessa cartella; se `to` esiste lo sostituisce.
 * 0 = riuscito.
 */
int sys_rename(const char *from, const char *to);

/*
 * Nomi contenuti in una cartella, "." e ".." esclusi, in un elenco
 * compatto (str_addz), in ordine qualsiasi. GS_ERR_SYS se la cartella non
 * si apre (anche se non esiste).
 */
eGsErr_t sys_list_dir(const char *path, Str_t *names);

/*
 * Path assoluto con separatore '/', anche se l'ultimo elemento non esiste
 * piu' (es. una repo spostata): si risolve la cartella che lo contiene
 * (nomi lunghi su Windows, link simbolici su POSIX) e si aggiunge il nome.
 */
eGsErr_t sys_abs_path(const char *path, Str_t *out);

/* Bit di esecuzione per tutti (POSIX); su Windows non serve: 0 = riuscito. */
int sys_make_executable(const char *path);

/* Copia i permessi di `from` su `to` (POSIX); su Windows niente: 0 = riuscito. */
int sys_copy_mode(const char *from, const char *to);

#endif /* GS_SYS_H */
