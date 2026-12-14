/*
 * sys_win.c - servizi del sistema operativo su Windows.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bcrypt.h>
#include <shellapi.h>
#include <fcntl.h>
#include <io.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#include "mem.h"
#include "sys.h"
#include "sys_win.h"

wchar_t *win_utf8_to_wide(const char *s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    wchar_t *w = xmalloc((size_t)((n > 0) ? n : 1) * sizeof *w);

    if (n <= 0) {
        w[0] = L'\0';
    } else {
        (void)MultiByteToWideChar(CP_UTF8, 0, s, -1, w, n);
    }
    return w;
}

char *win_wide_to_utf8(const wchar_t *w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    char *s = xmalloc((size_t)((n > 0) ? n : 1));

    if (n <= 0) {
        s[0] = '\0';
    } else {
        (void)WideCharToMultiByte(CP_UTF8, 0, w, -1, s, n, NULL, NULL);
    }
    return s;
}

void sys_init(int *argc, char ***argv)
{
    int n = 0;
    int i;
    wchar_t **wargv = CommandLineToArgvW(GetCommandLineW(), &n);
    char **args;

    /* Tutto l'output in LF, come git (D-140): senza, il modo testo del CRT
     * scrive CR LF per ogni a capo. Prima di qualsiasi scrittura. */
    (void)_setmode(_fileno(stdout), _O_BINARY);
    (void)_setmode(_fileno(stderr), _O_BINARY);
    if (wargv == NULL) {
        goto exit; /* si tengono gli argomenti originali */
    }
    args = xmalloc(((size_t)n + 1U) * sizeof *args);
    for (i = 0; i < n; i++) {
        args[i] = win_wide_to_utf8(wargv[i]);
    }
    args[n] = NULL;
    (void)LocalFree(wargv);
    *argc = n;
    *argv = args;

exit:
    return;
}

eGsErr_t sys_random(uint8_t *buf, size_t n)
{
    eGsErr_t err = GS_ERR_SYS;

    if ((n <= (size_t)ULONG_MAX) &&
        BCRYPT_SUCCESS(BCryptGenRandom(NULL, buf, (ULONG)n,
                                       BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
        err = GS_OK;
    }
    return err;
}

char *sys_getenv(const char *name)
{
    wchar_t *wname = win_utf8_to_wide(name);
    const wchar_t *wvalue = _wgetenv(wname);
    char *value = (wvalue != NULL) ? win_wide_to_utf8(wvalue) : NULL;

    free(wname);
    return value;
}

int sys_setenv(const char *name, const char *value)
{
    wchar_t *wname = win_utf8_to_wide(name);
    wchar_t *wvalue = win_utf8_to_wide(value);
    int rc = (SetEnvironmentVariableW(wname, wvalue) != 0) ? 0 : -1;

    free(wname);
    free(wvalue);
    return rc;
}

void sys_unsetenv(const char *name)
{
    wchar_t *wname = win_utf8_to_wide(name);

    (void)SetEnvironmentVariableW(wname, NULL);
    free(wname);
}

void sys_sleep_ms(unsigned ms)
{
    Sleep((DWORD)ms);
}

/* FILETIME: intervalli di 100 ns dal 1601. */
unsigned long long sys_now_ms(void)
{
    const unsigned long long epoch = 116444736000000000ULL; /* 1970 */
    FILETIME ft;
    unsigned long long t;

    GetSystemTimeAsFileTime(&ft);
    t = ((unsigned long long)ft.dwHighDateTime << 32) | ft.dwLowDateTime;
    return (t > epoch) ? ((t - epoch) / 10000ULL) : 0ULL;
}

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

/* 1 se lo handle e' la console di Windows o il terminale di Git Bash. */
static int handle_is_tty(DWORD which)
{
    HANDLE h = GetStdHandle(which);
    DWORD mode;
    struct {
        FILE_NAME_INFO info;
        WCHAR more[MAX_PATH];
    } name;
    const WCHAR *n;

    if ((h == NULL) || (h == INVALID_HANDLE_VALUE)) {
        return 0;
    }
    if (GetConsoleMode(h, &mode) != 0) {
        return 1; /* console di Windows */
    }
    if (GetFileType(h) != FILE_TYPE_PIPE) {
        return 0;
    }
    memset(&name, 0, sizeof name);
    if (GetFileInformationByHandleEx(h, FileNameInfo, &name,
                                     (DWORD)(sizeof name - sizeof(WCHAR))) == 0) {
        return 0;
    }
    n = name.info.FileName;
    return ((wcsstr(n, L"msys-") != NULL) || (wcsstr(n, L"cygwin-") != NULL)) &&
           (wcsstr(n, L"-pty") != NULL);
}

int sys_stdin_is_tty(void)
{
    return handle_is_tty(STD_INPUT_HANDLE);
}

int sys_stdout_is_tty(void)
{
    return handle_is_tty(STD_OUTPUT_HANDLE);
}

/* Modo della console prima del VT, rimesso all'uscita. */
static HANDLE vt_handle = NULL;
static DWORD vt_mode = 0U;

static void vt_restore(void)
{
    (void)fflush(stdout);
    (void)SetConsoleMode(vt_handle, vt_mode);
}

int sys_stdout_ansi(void)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;

    if ((h == NULL) || (h == INVALID_HANDLE_VALUE)) {
        return 0;
    }
    if (GetConsoleMode(h, &mode) == 0) {
        return 1; /* terminale di Git Bash, pager, file */
    }
    if ((mode & ENABLE_VIRTUAL_TERMINAL_PROCESSING) != 0U) {
        return 1;
    }
    if (SetConsoleMode(h, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING) == 0) {
        return 0; /* console vecchia */
    }
    if (vt_handle == NULL) {
        vt_handle = h;
        vt_mode = mode;
        (void)atexit(vt_restore);
    }
    return 1;
}

int sys_stdout_utf8(void)
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    const char *names[] = { "LC_ALL", "LC_CTYPE", "LANG" };
    const char *v;
    DWORD mode;
    size_t i;

    if ((h != NULL) && (h != INVALID_HANDLE_VALUE) && (GetConsoleMode(h, &mode) != 0)) {
        return GetConsoleOutputCP() == CP_UTF8;
    }
    for (i = 0U; i < (sizeof names / sizeof names[0]); i++) {
        v = getenv(names[i]);
        if ((v != NULL) && (v[0] != '\0')) {
            return str_names_utf8(v);
        }
    }
    return 1; /* il runtime di msys e' in C.UTF-8 */
}

int sys_in_path(const char *prog)
{
    wchar_t *w = win_utf8_to_wide(prog);
    DWORD n = SearchPathW(NULL, w, L".exe", 0U, NULL, NULL);

    free(w);
    return n > 0U;
}

static FILE *pager_pipe = NULL;
static int pager_saved = -1;

int sys_pager_start(const char *cmd)
{
    wchar_t *w = win_utf8_to_wide(cmd);

    (void)fflush(stdout);
    pager_pipe = _wpopen(w, L"wb");
    free(w);
    if (pager_pipe == NULL) {
        return -1;
    }
    pager_saved = _dup(_fileno(stdout));
    if ((pager_saved < 0) || (_dup2(_fileno(pager_pipe), _fileno(stdout)) != 0)) {
        if (pager_saved >= 0) {
            (void)_close(pager_saved);
            pager_saved = -1;
        }
        (void)_pclose(pager_pipe);
        pager_pipe = NULL;
        return -1;
    }
    return 0;
}

void sys_pager_end(void)
{
    if (pager_pipe != NULL) {
        (void)fflush(stdout);
        (void)_dup2(pager_saved, _fileno(stdout));
        (void)_close(pager_saved);
        (void)_pclose(pager_pipe);
        pager_pipe = NULL;
        pager_saved = -1;
    }
}

FILE *sys_fopen(const char *path, const char *mode)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    wchar_t *wmode = win_utf8_to_wide(mode);
    FILE *f = _wfopen(wpath, wmode);

    free(wpath);
    free(wmode);
    return f;
}

FILE *sys_fopen_excl(const char *path)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    HANDLE h = CreateFileW(wpath, GENERIC_WRITE, 0U, NULL, CREATE_NEW,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    FILE *f = NULL;
    int fd;

    free(wpath);
    if (h != INVALID_HANDLE_VALUE) {
        fd = _open_osfhandle((intptr_t)h, _O_WRONLY | _O_BINARY);
        if (fd < 0) {
            (void)CloseHandle(h);
        } else {
            f = _fdopen(fd, "wb");
            if (f == NULL) {
                (void)_close(fd);
            }
        }
    }
    return f;
}

int sys_remove(const char *path)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    int rc = _wremove(wpath);

    free(wpath);
    return rc;
}

int sys_file_age(const char *path, unsigned long *secs)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    FILETIME now;
    ULARGE_INTEGER t_file;
    ULARGE_INTEGER t_now;
    int rc = -1;

    if (GetFileAttributesExW(wpath, GetFileExInfoStandard, &fa)) {
        GetSystemTimeAsFileTime(&now);
        t_file.LowPart = fa.ftLastWriteTime.dwLowDateTime;
        t_file.HighPart = fa.ftLastWriteTime.dwHighDateTime;
        t_now.LowPart = now.dwLowDateTime;
        t_now.HighPart = now.dwHighDateTime;
        /* unita' di 100 ns */
        *secs = (t_now.QuadPart > t_file.QuadPart)
                    ? (unsigned long)((t_now.QuadPart - t_file.QuadPart) / 10000000ULL)
                    : 0UL;
        rc = 0;
    }
    free(wpath);
    return rc;
}

int sys_file_stamp(const char *path, SysStamp_t *st)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    WIN32_FILE_ATTRIBUTE_DATA fa;
    int rc = -1;

    st->size = 0ULL;
    st->mtime = 0ULL;
    if (GetFileAttributesExW(wpath, GetFileExInfoStandard, &fa)) {
        st->size = ((unsigned long long)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
        st->mtime = ((unsigned long long)fa.ftLastWriteTime.dwHighDateTime << 32) |
                    fa.ftLastWriteTime.dwLowDateTime;
        rc = 0;
    }
    free(wpath);
    return rc;
}

int sys_make_executable(const char *path)
{
    (void)path; /* Git for Windows lancia gli hook con la propria sh */
    return 0;
}

int sys_copy_mode(const char *from, const char *to)
{
    (void)from; /* nessun bit di esecuzione da conservare */
    (void)to;
    return 0;
}

/* Divide path in cartella e ultimo nome ("." e ".." restano cartella). */
static void split_last(const char *path, Str_t *dir, Str_t *name)
{
    const char *last = NULL;
    const char *c;

    for (c = path; *c != '\0'; c++) {
        if ((*c == '/') || (*c == '\\')) {
            last = c;
        }
    }
    c = (last != NULL) ? (last + 1) : path;
    if ((*c == '\0') || (strcmp(c, ".") == 0) || (strcmp(c, "..") == 0)) {
        str_add(dir, path); /* nessun nome finale da staccare */
    } else if (last == NULL) {
        str_add(dir, ".");
        str_add(name, c);
    } else if ((last == path) || ((last == (path + 2)) && (path[1] == ':'))) {
        str_addn(dir, path, (size_t)(last - path) + 1U); /* "/" o "C:/" */
        str_add(name, c);
    } else {
        str_addn(dir, path, (size_t)(last - path));
        str_add(name, c);
    }
}

eGsErr_t sys_abs_path(const char *path, Str_t *out)
{
    Str_t dir = STR_INIT;
    Str_t name = STR_INIT;
    wchar_t *wdir;
    wchar_t *full = NULL;
    wchar_t *longp = NULL;
    char *u8;
    DWORD n;
    size_t i;
    eGsErr_t err = GS_ERR_SYS;

    split_last(path, &dir, &name);
    wdir = win_utf8_to_wide(str_cstr(&dir));
    n = GetFullPathNameW(wdir, 0U, NULL, NULL);
    if (n == 0U) {
        goto exit;
    }
    full = xmalloc((size_t)n * sizeof *full);
    if (GetFullPathNameW(wdir, n, full, NULL) == 0U) {
        goto exit;
    }
    /* Nomi 8.3 -> nomi lunghi, come li scrive git; solo se la cartella
     * esiste, altrimenti resta il nome completo. */
    n = GetLongPathNameW(full, NULL, 0U);
    if (n > 0U) {
        longp = xmalloc((size_t)n * sizeof *longp);
        if (GetLongPathNameW(full, longp, n) == 0U) {
            free(longp);
            longp = NULL;
        }
    }
    u8 = win_wide_to_utf8((longp != NULL) ? longp : full);
    str_reset(out);
    str_add(out, u8);
    free(u8);
    for (i = 0U; i < out->len; i++) {
        if (out->buf[i] == '\\') {
            out->buf[i] = '/';
        }
    }
    if ((out->len > 1U) && (out->buf[out->len - 1U] == '/') &&
        !((out->len == 3U) && (out->buf[1] == ':'))) {
        str_setlen(out, out->len - 1U);
    }
    if (out->len > 1U && (out->buf[1] == ':') && (out->buf[0] >= 'a') &&
        (out->buf[0] <= 'z')) {
        out->buf[0] = (char)(out->buf[0] - 'a' + 'A'); /* come git: "C:" */
    }
    if (name.len > 0U) {
        if (out->buf[out->len - 1U] != '/') {
            str_addch(out, '/');
        }
        str_add(out, str_cstr(&name));
    }
    err = GS_OK;

exit:
    free(longp);
    free(full);
    free(wdir);
    str_free(&name);
    str_free(&dir);
    return err;
}

int sys_is_dir(const char *path)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    DWORD attr = GetFileAttributesW(wpath);

    free(wpath);
    return (attr != INVALID_FILE_ATTRIBUTES) &&
           ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0U);
}

int sys_chdir(const char *path)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    BOOL done = SetCurrentDirectoryW(wpath);

    free(wpath);
    return done ? 0 : -1;
}

eGsErr_t sys_self_exe(Str_t *out)
{
    wchar_t *buf = NULL;
    char *u8;
    DWORD cap = 260U;
    DWORD n = 0U;
    eGsErr_t err = GS_ERR_SYS;

    /* GetModuleFileNameW tronca senza errore: si ritenta piu' grande. */
    while (cap <= 32768U) {
        free(buf);
        buf = xmalloc((size_t)cap * sizeof *buf);
        n = GetModuleFileNameW(NULL, buf, cap);
        if ((n == 0U) || (n < cap)) {
            break;
        }
        cap *= 2U;
    }
    if ((n > 0U) && (n < cap)) {
        u8 = win_wide_to_utf8(buf);
        str_reset(out);
        str_add(out, u8);
        free(u8);
        err = GS_OK;
    }
    free(buf);
    return err;
}

int sys_mkdir(const char *path)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    BOOL made = CreateDirectoryW(wpath, NULL);

    free(wpath);
    return (made || sys_is_dir(path)) ? 0 : -1;
}

int sys_rmdir(const char *path)
{
    wchar_t *wpath = win_utf8_to_wide(path);
    BOOL done = RemoveDirectoryW(wpath);

    free(wpath);
    return done ? 0 : -1;
}

int sys_rename(const char *from, const char *to)
{
    wchar_t *wfrom = win_utf8_to_wide(from);
    wchar_t *wto = win_utf8_to_wide(to);
    BOOL done = MoveFileExW(wfrom, wto, MOVEFILE_REPLACE_EXISTING);

    free(wto);
    free(wfrom);
    return done ? 0 : -1;
}

eGsErr_t sys_list_dir(const char *path, Str_t *names)
{
    Str_t pattern = STR_INIT;
    WIN32_FIND_DATAW fd;
    HANDLE h;
    wchar_t *wpat;
    char *u8;
    eGsErr_t err = GS_ERR_SYS;

    str_addf(&pattern, "%s/*", path);
    wpat = win_utf8_to_wide(str_cstr(&pattern));
    h = FindFirstFileW(wpat, &fd);
    free(wpat);
    if (h == INVALID_HANDLE_VALUE) {
        goto exit;
    }
    do {
        if ((wcscmp(fd.cFileName, L".") != 0) && (wcscmp(fd.cFileName, L"..") != 0)) {
            u8 = win_wide_to_utf8(fd.cFileName);
            str_addz(names, u8);
            free(u8);
        }
    } while (FindNextFileW(h, &fd));
    (void)FindClose(h);
    err = GS_OK;

exit:
    str_free(&pattern);
    return err;
}
