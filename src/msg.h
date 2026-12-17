/*
 * msg.h - messaggi per l'utente (§8.5, REQ-NF-008).
 *
 * Ogni testo visibile all'utente ha un ID; i testi stanno in tabelle
 * statiche, una per lingua. Nella v0 c'e' solo l'inglese. Il commento
 * accanto all'ID elenca gli argomenti printf del testo.
 */
#ifndef GS_MSG_H
#define GS_MSG_H

#include "str.h"

typedef enum {
    MSG_USAGE_MAIN,
    MSG_USAGE_HELP,
    MSG_USAGE_SET,
    MSG_USAGE_LINK,
    MSG_USAGE_UNLINK,
    MSG_USAGE_MV,
    MSG_USAGE_PRUNE,
    MSG_USAGE_BRANCH,
    MSG_USAGE_RELOCATE,
    MSG_USAGE_LANG,
    MSG_USAGE_PUBLISH,
    MSG_USAGE_UPDATE,
    MSG_USAGE_STATUS,
    MSG_USAGE_PUSH,
    MSG_USAGE_PULL,
    MSG_USAGE_CROWN,
    MSG_USAGE_HOOK,

    MSG_ERR_UNKNOWN_CMD,     /* sottocomando (dopo "shared: ") */
    MSG_SIMILAR_CMD,         /* un suggerimento */
    MSG_SIMILAR_CMDS,        /* piu' suggerimenti a pari distanza */
    MSG_ERR_UNKNOWN_TOPIC,   /* argomento di help */
    MSG_ERR_UNKNOWN_OPT,     /* opzione */
    MSG_ERR_OPT_VALUE,       /* opzione */
    MSG_ERR_OPT_BAD_VALUE,   /* opzione, valore */
    MSG_ERR_TOO_MANY_ARGS,
    MSG_ERR_MISSING_PATH,
    MSG_ERR_MISSING_DEST,
    MSG_ERR_NOT_REPO,
    MSG_ERR_PROC,            /* programma */
    MSG_ERR_READ_GITSHARED,
    MSG_ERR_WRITE_GITSHARED,
    MSG_ERR_GITSHARED_LOCKED,
    MSG_ERR_GITSHARED_CONFLICT,
    MSG_ERR_BASE_MISSING,     /* path */
    MSG_ERR_BASE_NOT_VERSION, /* path */
    MSG_ERR_BASE_BACK,        /* path, base prima, base dopo */
    MSG_ERR_BASE_NEVER,       /* path */
    MSG_ERR_STAGE_GITSHARED,
    MSG_ERR_PATH_NEWLINE,
    MSG_ERR_IS_DIR,          /* path */
    MSG_ERR_NOT_TRACKED,     /* path */
    MSG_ERR_CONFLICT,        /* path */
    MSG_ERR_NOT_REGULAR,     /* path */
    MSG_ERR_ALREADY_SHARED,  /* path, nome */
    MSG_ERR_NAME_USED,       /* nome */
    MSG_ERR_RANDOM,
    MSG_ERR_PENDING,
    MSG_ERR_COMMIT,
    MSG_ERR_UPD_COMMIT,      /* file applicati, file applicati (B-62) */
    MSG_ERR_CHAIN,           /* nome */
    MSG_ERR_SRC_NOT_REPO,    /* path */
    MSG_ERR_SRC_NOT_SHARED,  /* path */
    MSG_ERR_SRC_NO_VERSIONS, /* path, repo sorgente */
    MSG_ERR_SRC_PENDING,     /* path, repo sorgente */
    MSG_ERR_SAME_REPO,
    MSG_ERR_SAME_REPO_UNLINKED, /* path */
    MSG_ERR_HASH_MISMATCH,   /* algoritmo sorgente, algoritmo destinazione */
    MSG_ERR_DEST_PATH,       /* path */
    MSG_ERR_DEST_EXISTS,     /* path */
    MSG_ERR_ALREADY_LINKED,  /* nome, id */
    MSG_ERR_RELINK_PATH,     /* nome, path */
    MSG_ERR_RELINK_OPTS,     /* path */
    MSG_ERR_DEST_SHARED,     /* path, nome */
    MSG_ERR_ADOPT_NOT_SHARED, /* path */
    MSG_ERR_FORCE_MERGE,
    MSG_ERR_NO_RECEIVE_REMOTE,
    MSG_ERR_LINK_NO_BASE,    /* path */
    MSG_ERR_MV_CASE_COMMIT,  /* path vecchio, path nuovo */
    MSG_ERR_MV_SAME,         /* path */
    MSG_ERR_MV_NO_DIR,       /* cartella */
    MSG_ERR_MV_MERGING,      /* path, path */
    MSG_ERR_MV_MISSING,      /* path, destinazione */
    MSG_ERR_PENDING_OP,      /* path */
    MSG_ERR_UNLINK_UNCOMMITTED, /* path */
    MSG_ERR_UNLINK_ELSEWHERE, /* id, branch */
    MSG_ERR_PRUNE,           /* file, peer */
    MSG_ERR_NOT_LINKED,      /* path */
    MSG_ERR_INCONSISTENT,    /* path */
    MSG_ERR_BRANCH_RESET_ALONE,
    MSG_ERR_BRANCH_DEFAULT_OP,
    MSG_ERR_BRANCH_COMMIT,
    MSG_ERR_BRANCH_PATTERN,  /* branch */
    MSG_ERR_BRANCH_NAME,     /* branch */
    MSG_ERR_BRANCH_NOT_IN,   /* file, branch */
    MSG_ERR_BRANCH_WRITE,    /* file */
    MSG_ERR_BRANCH_DETACHED, /* file */
    MSG_ERR_BRANCH_LAST,     /* file */
    MSG_ERR_RELOCATE_NOTHING,
    MSG_ERR_LANG,            /* lingua */
    MSG_ERR_LANG_WRITE,
    MSG_ERR_RELOCATE_WHERE,
    MSG_ERR_RELOCATE_SAME,   /* path */
    MSG_ERR_RELOCATE_EXISTS, /* vecchio path, vecchio path */
    MSG_ERR_RELOCATE_GONE,   /* vecchio path, vecchio path */
    MSG_ERR_RELOCATE_NOT_MOVED, /* path */
    MSG_ERR_RELOCATE_NO_PEER, /* path */
    MSG_ERR_RELOCATE_NOT_DIR, /* path */
    MSG_ERR_RELOCATE_NOT_REPO, /* path */
    MSG_ERR_WRITE_FILE,      /* path */
    MSG_ERR_NOT_SHARED_PATH, /* path */
    MSG_ERR_LOCAL_CHANGES,   /* path */
    MSG_ERR_PEER_REJECTED,   /* file, peer */
    MSG_ERR_TOO_MANY_PEERS,  /* file, massimo (unsigned) */
    MSG_ERR_PUBLISH,         /* file */
    MSG_ERR_MERGE,           /* file */
    MSG_ERR_CONFLICT_OPEN,   /* file, path */
    MSG_ERR_CONFLICT_BINARY, /* file, path, path */
    MSG_ERR_CHOOSE_STAGED,   /* file, path */
    MSG_ERR_NO_MERGE,        /* file */
    MSG_ERR_NO_MERGE_ANY,
    MSG_ERR_CHOOSE_NO_MERGE, /* file */
    MSG_ERR_CHOOSE_NO_MERGE_ANY,
    MSG_ERR_ABORT_OPTS,
    MSG_ERR_CHOOSE_OPTS,
    MSG_ERR_PEERS_OPTS,
    MSG_ERR_TO_OPTS,
    MSG_ERR_LINK_TO_KEPT,     /* path (D-161) */
    MSG_ERR_TO_LINE,          /* riga di stdin */
    MSG_ERR_TO_TWICE,         /* file */
    MSG_ERR_TO_UNPUBLISHED,   /* file */
    MSG_ERR_TO_NONE,
    MSG_ERR_CHDIR,           /* cartella */
    MSG_ERR_NO_REMOTE,       /* remote */
    MSG_ERR_REMOTE_FETCH,    /* id, url */
    MSG_ERR_NO_CREATOR,      /* id, url */
    MSG_ERR_BAD_ID,          /* id */
    MSG_ERR_CREATOR_PUSH,    /* file, url */
    MSG_ERR_CREATOR_NEWER,   /* file, ruolo, url */
    MSG_ERR_CREATOR_READONLY, /* file, ruolo, url (D-128) */
    MSG_ERR_CREATOR_MISSING, /* file, ruolo, url */
    MSG_ERR_CREATOR_UNREACHABLE, /* file, ruolo, url */
    MSG_ERR_AUTH_DECIDE_FIRST, /* file, url, [url] path (D-111) */
    MSG_ERR_PUSH_NO_CREATOR, /* file, path */
    MSG_ERR_PUSH_NOTHING,
    MSG_ERR_PULL_NO_CREATOR, /* file, path */

    MSG_WARN_BAD_ENTRY,      /* nome della sezione */
    MSG_WARN_NOT_IN_HEAD,    /* path */
    MSG_WARN_NO_BRANCH,      /* nome, id */
    MSG_WARN_DISCARDED,      /* path (o id) */
    MSG_WARN_PENDING_NO_BRANCH, /* path (o id), branch, id */
    MSG_WARN_PEER_UNREACHABLE, /* file, peer */
    MSG_WARN_PEER_GONE,      /* file, peer */
    MSG_WARN_SUSPENDED,      /* file */
    MSG_WARN_PEERS_UNPUBLISHED, /* file */
    MSG_WARN_HOOK,           /* path dell'hook */
    MSG_WARN_HOOK_NOT_SHELL, /* path dell'hook */
    MSG_WARN_HOOK_REPAIRED,  /* path dell'hook */
    MSG_WARN_HOOK_PENDING_NOT_SHELL, /* path dell'hook */
    MSG_WARN_MERGE_DROPPED,  /* file */
    MSG_WARN_PRUNE_KEPT,     /* file, peer */
    MSG_WARN_BRANCH_MISSING, /* branch */
    MSG_WARN_MOVED,          /* path ricordato */
    MSG_WARN_BRANCHES_GONE,  /* file, branch attivi, path */
    MSG_WARN_RELOCATE_NOT_MEMBER, /* file, path */
    MSG_WARN_AUTH_PENDING,   /* file, url, [url] path (D-111) */
    MSG_WARN_COPY_FAILED,    /* file, url */
    MSG_WARN_URL_CREDENTIALS, /* remote (S-01) */
    MSG_WARN_URL_ARG_CREDENTIALS, /* (S-01) */
    MSG_WARN_CHAIN_RESTORED, /* file, da dove (D-112, B-51) */
    MSG_WARN_NEW_HEIR,       /* file, erede (D-134) */
    MSG_WARN_BIRTH_STAGED,   /* file (D-130) */
    MSG_WARN_BIRTH_NOT_WRITTEN, /* file (D-130) */
    MSG_PUSH_BIRTH_COMMITTED, /* file (D-130) */
    MSG_PUSH_BIRTH_COMMIT_MSG, /* file (D-130) */
    MSG_STATUS_BIRTH_UNCOMMITTED, /* niente (D-130) */
    MSG_STATUS_ALIEN,        /* versione, da dove (D-130) */
    MSG_STATUS_BAD_VECTOR,   /* versione, da dove (D-142) */
    MSG_ERR_BAD_VECTOR,      /* url o repo, uuid (D-142) */
    MSG_STATUS_DUP_COORD,    /* versione, da dove, contatore, chi scrive (D-142) */
    MSG_ERR_DUP_COORD,       /* url, uuid, contatore, chi scrive (D-142) */
    MSG_STATUS_BIRTH_CHANGED, /* nascita della catena, di .gitshared (D-130) */
    MSG_ERR_LINK_NEED_BIRTH, /* argomento (D-130) */
    MSG_ERR_LINK_BAD_BIRTH,  /* argomento (D-130) */
    MSG_ERR_LINK_BIRTH_DIFFERS, /* path, nascita in .gitshared (D-130) */
    MSG_ERR_NOT_FAMILY,      /* url, uuid (D-130) */
    MSG_VERIFY_NOT_FAMILY,   /* file, url (D-130) */
    MSG_VERIFY_MODIFIES,     /* file, autorita' (D-130) */
    MSG_VERIFY_MODIFIES_NOT_AUTH, /* file, autorita' (D-130) */
    MSG_VERIFY_ID_CHANGED,   /* file, id del base, id (D-130) */
    MSG_VERIFY_BIRTH_CHANGED, /* file, nascita del base, nascita (D-130) */
    MSG_VERIFY_BAD_BASE,     /* revisione (D-130) */
    MSG_WARN_BIRTH_CHANGED,  /* file, nascita della catena, di .gitshared (D-130) */
    MSG_ERR_LINK_COPY_NO_AUTH, /* copia, autorita' (S-04) */
    MSG_WARN_LINK_COPY_EXTRA, /* quante, copia (S-04) */
    MSG_HOOK_NOT_ALIGNED,    /* file, stato, comando */
    MSG_HOOK_ANNOUNCED,      /* file */
    MSG_HOOKS_INSTALLED,

    MSG_SET_STAGED,          /* path, nome */
    MSG_SET_DONE,            /* path, nome */
    MSG_SET_COMMIT_MSG,      /* path */
    MSG_LINK_STAGED,         /* path, nome, repo sorgente */
    MSG_LINK_DONE,           /* path, nome, repo sorgente */
    MSG_LINK_COMMIT_MSG,     /* path */
    MSG_LINK_KEPT,           /* path */
    MSG_LINK_NO_BASE_NEXT,   /* path */
    MSG_LINK_ADOPTED,        /* path, vecchio id */
    MSG_MV_STAGED,           /* path, destinazione */
    MSG_MV_DONE,             /* path, destinazione */
    MSG_MV_COMMIT_MSG,       /* path, destinazione */
    MSG_UNLINK_STAGED,       /* path */
    MSG_UNLINK_DONE,         /* path */
    MSG_UNLINK_COMMIT_MSG,   /* path */
    MSG_UNLINK_ORPHAN,       /* id */
    MSG_PRUNE_GONE,          /* file, peer */
    MSG_PRUNE_LEFT,          /* file, peer */
    MSG_PRUNE_REF,           /* ref */
    MSG_PRUNE_WOULD_GONE,    /* file, peer */
    MSG_PRUNE_WOULD_LEFT,    /* file, peer */
    MSG_PRUNE_WOULD_REF,     /* ref */
    MSG_PRUNE_ONE_WAY,       /* file, peer (D-118) */
    MSG_PRUNE_WOULD_ONE_WAY, /* file, peer */
    MSG_PRUNE_NOTICES,       /* file, repo non peer */
    MSG_PRUNE_WOULD_NOTICES, /* file, repo non peer */
    MSG_PRUNE_NOTHING,
    MSG_BRANCH_FIELD_ACTIVE,
    MSG_BRANCH_FIELD_DEFAULT,
    MSG_BRANCH_CURRENT,
    MSG_BRANCH_MISSING,
    MSG_BRANCH_NONE,
    MSG_BRANCH_NOT_LINKED,
    MSG_BRANCH_ADDED,        /* file, branch */
    MSG_BRANCH_REMOVED,      /* file, branch */
    MSG_BRANCH_DEFAULT_ADDED, /* file, branch */
    MSG_BRANCH_DEFAULT_REMOVED, /* file, branch */
    MSG_BRANCH_DEFAULT_STAGED,
    MSG_BRANCH_RESET,        /* file */
    MSG_BRANCH_COMMIT_MSG,   /* path */
    MSG_RELOCATE_DONE,       /* file, peer raggiunti, peer */
    MSG_RELOCATE_COPY,       /* file, peer raggiunti, peer */
    MSG_RELOCATE_PEER,       /* file, vecchio path, nuovo path */
    MSG_RELOCATE_SELF,       /* path */
    MSG_LANG_CURRENT,        /* lingua */
    MSG_LANG_SET,            /* lingua */
    MSG_PUB_CREATED,         /* file */
    MSG_PUB_NOTIFIED,        /* file, peer raggiunti (unsigned), peer (unsigned) */
    MSG_PUB_NOTIFIED_SOME,   /* file, raggiunti, da avvisare, gia' aggiornati (unsigned) */
    MSG_PUB_UP_TO_DATE,      /* file */
    MSG_PUB_NO_PEERS,        /* file */
    MSG_PUB_TO_APPLY,        /* file */
    MSG_PUB_DIVERGED,        /* file */
    MSG_PUB_MERGING,         /* file */
    MSG_PUB_TO_MERGE,        /* file */
    MSG_PUB_NOT_ON_CREATOR,  /* file, ruolo */
    MSG_PUB_COPIED,          /* file, url */
    MSG_PUSH_CREATOR_NEW,    /* file, url */
    MSG_PUSH_HEIR_NEW,       /* file, url, posizione, autorita' (D-114) */
    MSG_PUSH_HEIR_NOTE,      /* file, ruolo, url, posizione, path */
    MSG_PULL_HEIR_FOUND,     /* file, autorita' di prima, posizione, url (D-134) */
    MSG_PUSH_TO_CREATOR,     /* file, ruolo, url */
    MSG_PUSH_NOTHING_NEW,    /* file, ruolo, URL, quando */
    MSG_PUSH_SKIPPED,        /* path, separati da ", " */
    MSG_SKIP_STATE,          /* file, stato */
    MSG_SKIP_UNLINKED,       /* file, stato */
    MSG_SKIP_INCONSISTENT,   /* file, stato */
    MSG_UPD_DISCARDED,       /* file */
    MSG_UPD_RECEIVED,        /* file */
    MSG_UPD_APPLIED,         /* file */
    MSG_UPD_COMMITTED,       /* file */
    MSG_UPD_UP_TO_DATE,      /* file */
    MSG_UPD_STRANGER,        /* file, repo non peer */
    MSG_UPD_TO_PUBLISH,      /* file */
    MSG_UPD_MERGED,          /* file, comandi (MSG_WORD_RUN_*) */
    MSG_UPD_MERGED_COMMITTED, /* file, comandi (MSG_WORD_RUN_*) */
    MSG_UPD_MERGED_PUBLISH,  /* file, comandi (MSG_WORD_RUN_*) */
    MSG_UPD_TO_COMMIT,       /* file */
    MSG_UPD_COMMIT_MSG,      /* path o "shared files" */
    MSG_UPD_ABORTED,         /* file */
    MSG_UPD_PEER_OFF,        /* update --peers, nel peer (D-115) */
    MSG_UPD_PEER_BUSY,
    MSG_UPD_PEER_DETACHED,
    MSG_UPD_PEER_NOTHING,
    MSG_UPD_PEER_LOCAL,      /* file */
    MSG_UPD_PEER_DIVERGED,   /* file */
    MSG_UPD_PEER_TO_MERGE,   /* file */
    MSG_UPD_PEER_MERGING,    /* file */
    MSG_UPD_PEER_SUSPENDED,  /* file */
    MSG_UPD_PEER_PINNED,     /* file (D-160) */
    MSG_UPD_PEER_FAILED,     /* update --peers, nel padre */
    MSG_UPD_PEER_WRITE_FAILED,  /* file (D-116) */
    MSG_UPD_PEER_COMMIT_FAILED, /* file (D-116) */
    MSG_UPD_PEERS_NONE,
    MSG_TO_APPLIED,          /* file, versione (D-159) */
    MSG_TO_COMMITTED,        /* file, versione */
    MSG_TO_ALREADY,          /* file, versione */
    MSG_TO_LATEST,           /* file, ultima versione */
    MSG_TO_COMMIT_MSG,       /* file, versione */

    MSG_STATUS_NONE,
    MSG_STATUS_FIELD_PATH,
    MSG_STATUS_FIELD_ID,
    MSG_STATUS_FIELD_STATE,
    MSG_STATUS_UNDECLARED,
    MSG_STATUS_SUSPENDED,    /* stato ricavato */
    MSG_STATUS_PENDING_ON,   /* stato, branch */
    MSG_STATUS_FIELD_NOTE,
    MSG_STATUS_FIELD_PEERS,
    MSG_STATUS_FIELD_CREATOR,
    MSG_STATUS_FIELD_AUTHORITY,
    MSG_STATUS_FIELD_HEIRS,  /* D-114 */
    MSG_ROLE_CREATOR,        /* ruolo dell'autorita' nei messaggi (D-111) */
    MSG_ROLE_SOVEREIGN,
    MSG_PEER_SAME,
    MSG_PEER_BEHIND,
    MSG_PEER_NEWER,
    MSG_PEER_NO_VERSION,
    MSG_PEER_ANNOUNCED,
    MSG_PEER_LEFT,
    MSG_PEER_GONE,
    MSG_PEER_UNREACHABLE,
    MSG_STATUS_BRANCHES_GONE, /* branch attivi, path */
    MSG_STATUS_ELSEWHERE,    /* branch */
    MSG_STATUS_ANNOUNCED,    /* repo che ha annunciato */
    MSG_STATUS_STRANGER,     /* repo non peer */
    MSG_STATUS_TO_MERGE,     /* repo che ha annunciato */
    MSG_STATUS_RENAMED,      /* path di prima */
    MSG_STATUS_RENAMED_GONE, /* path di prima, path */
    MSG_STATUS_UNLINKING,
    MSG_STATUS_LINK_LOCAL,   /* comando link */
    MSG_STATUS_LINK_URL,     /* id, nascita */
    MSG_STATUS_LINK_PEER,
    MSG_STATUS_BASE_UNCOMMITTED, /* versione, path (B-59) */
    MSG_STATUS_BASE_RESTORED, /* versione, path (B-59) */
    MSG_STATUS_PINNED,       /* versione (D-160) */
    MSG_STATUS_CREATOR_UNREACHABLE, /* ruolo, url */
    MSG_STATUS_HEIR_FOUND,   /* url, posizione, autorita', path (D-114) */
    MSG_STATUS_HEIR_OTHER,   /* url, autorita', autorita', path */
    MSG_STATUS_CREATOR_BACK, /* url del creatore, path */
    MSG_STATUS_HEIRS_EMPTY,  /* path, path (AB-07) */
    MSG_STATUS_HEIRS_SILENT, /* quanti, path, path */
    MSG_STATUS_HEIRS_STILL,  /* risposte, quanti, path, path */
    MSG_STATUS_AUTH_NO_FILE, /* ruolo */
    MSG_LINK_COPY,           /* url, autorita' (D-111) */
    MSG_STATUS_CHAIN_MISSING, /* path (D-112, B-51) */
    MSG_STATUS_MOVED,        /* path nuovo, path, path nuovo */
    MSG_STATUS_GONE,         /* path, path */
    MSG_STATUS_ENTRY_REMOVED,
    MSG_STATUS_ENTRY_ORPHAN, /* id */
    MSG_CREATOR_SEEN,        /* data (D-112, B-53) */
    MSG_AUTH_CHANGE,         /* url, provenienza, versione (D-111) */
    MSG_AUTH_BY_PEER,        /* peer */
    MSG_AUTH_BY_AUTHORITY,
    MSG_AUTH_BY_UNKNOWN,
    MSG_AUTH_NEW_CREATOR,    /* url */
    MSG_AUTH_HOW,            /* [url] path */
    MSG_CREATOR_SAME,
    MSG_CREATOR_AHEAD,
    MSG_CREATOR_BEHIND,      /* ruolo */
    MSG_CREATOR_DIVERGED,
    MSG_CREATOR_DIST_AHEAD,  /* quante, "version(s)": davanti a MSG_CREATOR_AHEAD (D-142) */
    MSG_CREATOR_DIST_BEHIND, /* quante, "version(s)": davanti a MSG_CREATOR_BEHIND */
    MSG_CREATOR_DIST_DIVERGED, /* avanti, "version(s)", indietro: davanti a
                                * MSG_CREATOR_DIVERGED */
    MSG_CREATOR_UNSEEN,
    MSG_CREATOR_MISSING,

    /* crown (D-111) */
    MSG_ERR_CROWN_ARGS,
    MSG_ERR_HEIRS_EMPTY,     /* file, path, path (D-114, AB-07) */
    MSG_ERR_HEIRS_SILENT,    /* file, quanti, path, path */
    MSG_ERR_HEIRS_STILL,     /* file, risposte, quanti, path, path */
    MSG_ERR_AUTH_NO_FILE,    /* file, ruolo */
    MSG_ERR_HEIR_OTHER,      /* file, url, autorita', autorita', path */
    MSG_ERR_HEIR_FOUND,      /* file, url, posizione, erede, erede, path (D-134) */
    MSG_STATUS_HEIR_GONE,    /* versione, erede (D-134) */
    MSG_ERR_CREATOR_BACK,    /* file, url del creatore, path */
    MSG_ERR_CROWN_NO_CREATOR,     /* file */
    MSG_ERR_CROWN_MERGING,        /* file */
    MSG_ERR_CROWN_BAD_URL,        /* argomento */
    MSG_ERR_CROWN_BAD_CHAIN,      /* file, url */
    MSG_ERR_CROWN_OTHER_CREATOR,  /* file, url, creatore */
    MSG_ERR_CROWN_PUSH,           /* file, url */
    MSG_ERR_CROWN_RESTORE,        /* file, url del creatore */
    MSG_ERR_CROWN_NO_TTY,         /* file */
    MSG_ERR_NO_AUTH_CHANGE,       /* file */
    MSG_ERR_AUTH_CHANGE_UNKNOWN,  /* file, url */
    MSG_ERR_AUTH_CHANGES_URL,     /* file, quanti, opzione, [url] path */
    MSG_WARN_CROWN_OLD_NOT_TOLD,  /* file, url */
    MSG_CROWN_ALREADY,            /* file, url */
    MSG_CROWN_RESTORE_ALREADY,    /* file, url */
    MSG_CROWN_LAST_SEEN,          /* data */
    MSG_CROWN_NEVER_SEEN,
    MSG_CROWN_NOTICE_FROM,        /* file, da, quando, a */
    MSG_CROWN_NOTICE_LINE,        /* url */
    MSG_CROWN_NOTICE_FOLLOW,      /* url */
    MSG_CROWN_NOTICE_INSTALL,     /* url */
    MSG_CROWN_NOTICE_LOST,        /* url, quante */
    MSG_CROWN_NOTICE_PEERS,       /* quanti */
    MSG_CROWN_ACCEPT_NOTICE,      /* file, da, a, provenienza, versione */
    MSG_CROWN_CONTINUE,
    MSG_CROWN_CANCELLED,          /* file */
    MSG_CROWN_FOLLOWED,           /* file, url */
    MSG_CROWN_FOLLOW_AHEAD,       /* file, url */
    MSG_CROWN_TO_MERGE,           /* file */
    MSG_CROWN_INSTALLED,          /* file, url */
    MSG_CROWN_OLD_TOLD,           /* file, url */
    MSG_CROWN_ACCEPTED,           /* file, url */
    MSG_CROWN_REJECTED,           /* file, url */

    MSG_STATE_ALIGNED,
    MSG_STATE_TO_APPLY,
    MSG_STATE_TO_PUBLISH,
    MSG_STATE_DIVERGED,
    MSG_STATE_TO_COMMIT,
    MSG_STATE_MERGING,
    MSG_STATE_PENDING,
    MSG_STATE_UNLINKED,
    MSG_STATE_INCONSISTENT,
    MSG_STATE_ABSENT,

    /* git shared log (D-120) */
    MSG_USAGE_LOG,
    MSG_ERR_LOG_NONE,
    MSG_ERR_LOG_WHICH,       /* comando */
    MSG_ERR_LOG_NO_CHAIN,    /* path o id */
    MSG_LOG_LATEST,
    MSG_LOG_AUTHORITY,
    MSG_LOG_HERE,
    MSG_LOG_HERE_CHANGED,
    MSG_LOG_FIRST,
    MSG_LOG_MERGE,
    MSG_LOG_SAME,
    MSG_LOG_CREATOR,         /* url */
    MSG_LOG_AUTH,            /* url */
    MSG_LOG_HEIRS,

    MSG_WARN_CREATOR_NEWER,  /* file, ruolo, url (AB-09) */
    MSG_ERR_LINK_NAME_UNSAFE, /* nome, url, id (S-08) */
    MSG_ERR_PATH_RESERVED,   /* path (B-36) */
    MSG_ERR_DEST_PARENT_FILE, /* path, antenato (C-21) */
    MSG_WARN_PEER_NO_CHAIN,  /* file, peer (C-14) */
    MSG_WARN_PEER_NOT_UPDATED, /* file, peer */
    MSG_ERR_PATH_OUTSIDE,    /* path */
    MSG_WARN_PEERS_LEFT_OUT, /* file, quanti, massimo (B-38) */
    MSG_WARN_LINK_SOURCE_DIFFERS, /* sorgente (B-44) */
    MSG_WORD_PUBLISH,        /* parole dentro altri testi (C-15) */
    MSG_WORD_UPDATE,
    MSG_WORD_RUN_PUBLISH,    /* comandi da lanciare dopo un'unione */
    MSG_WORD_RUN_PUBLISH_PUSH,
    MSG_WORD_SHARED_FILES,
    MSG_PUSH_UNPUBLISHED,    /* file (U-19) */
    MSG_PUSH_UNPUBLISHED_DIVERGED, /* file (U-19) */

    /* git shared verify (A-03, D-129) */
    MSG_USAGE_VERIFY,
    MSG_VERIFY_NONE,
    MSG_VERIFY_NOT_SHARED,   /* path */
    MSG_VERIFY_ALIGNED,      /* file */
    MSG_VERIFY_TO_PUBLISH,   /* file */
    MSG_VERIFY_AHEAD,        /* file, url */
    MSG_VERIFY_PINNED,       /* path, base prima, base dopo (D-160) */
    MSG_VERIFY_TO_APPLY,     /* file, url */
    MSG_VERIFY_DIVERGED,     /* file, url */
    MSG_VERIFY_MISSING,      /* file */
    MSG_VERIFY_SHALLOW,      /* file */
    MSG_VERIFY_LOCAL_ONLY,   /* file */
    MSG_VERIFY_NO_COPY,      /* file, url di origin */
    MSG_VERIFY_UNREACHABLE,  /* file, url */
    MSG_VERIFY_NOT_REMOTE_AT, /* file, url */
    MSG_VERIFY_AUTH_CHANGED, /* file, url nuova, url di prima */

    /* link per nome e git shared ls (D-131) */
    MSG_USAGE_LS,
    MSG_ERR_LS_FETCH,        /* url */
    MSG_LS_NONE,             /* url */
    MSG_LS_CREATOR,          /* creatore, che e' l'autorita' */
    MSG_LS_SOVEREIGN,        /* creatore, autorita' */
    MSG_LS_COPY,             /* creatore */
    MSG_LS_COPY_SOVEREIGN,   /* creatore, autorita' */
    MSG_LS_SKIPPED,          /* quante */
    MSG_ERR_LINK_NONE_AT,    /* url */
    MSG_ERR_LINK_MANY_AT,    /* url, url */
    MSG_ERR_LINK_NO_NAME,    /* nome, url, url */
    MSG_ERR_LINK_NOT_AUTH,   /* url, nome, autorita', autorita', nome */
    MSG_ERR_LINK_AMBIGUOUS,  /* url, quanti, nome */
    MSG_ERR_LINK_NAME_FROM_COPY,
    MSG_LINK_NAMED_AUTH,     /* nome, creatore, autorita' */

    /* firme (D-133) */
    MSG_USAGE_SIGNERS,
    MSG_WARN_SIGN_NO_KEY,    /* nome del file */
    MSG_ERR_SIGN_FAILED,     /* nome del file */
    MSG_ERR_SIGN_NO_KEY,     /* file */
    MSG_ERR_SIGN_NOT_FIRST,  /* file */
    MSG_PUSH_SIGNED,         /* file, chiave breve */
    MSG_WARN_UNSIGNED,       /* file, versione, url */
    MSG_STATUS_UNSIGNED,     /* versione, da dove */
    MSG_AUTH_UNSIGNED,
    MSG_RATIFY_ASK,          /* file, url, chiave breve */
    MSG_WARN_HEIR_PENDING,   /* file, quante, file */
    MSG_SIGNERS_CHANGED,     /* file */
    MSG_ERR_KEY_PENDING,     /* file */
    MSG_ERR_PUSH_UNSIGNED,   /* file */
    MSG_ERR_LINK_UNSIGNED,   /* url, id */
    MSG_ERR_NOT_SIGNED,      /* file */
    MSG_ERR_NOT_SIGNER,      /* file */
    MSG_ERR_SIGNERS_NOT_AUTHORITY, /* file */
    MSG_ERR_SIGNERS_BAD_KEY, /* argomento */
    MSG_ERR_SIGNERS_BAD_OWNER, /* argomento */
    MSG_ERR_SIGNERS_EXISTS,  /* file */
    MSG_ERR_SIGNERS_UNKNOWN, /* file, argomento */
    MSG_ERR_SIGNERS_LAST,    /* file */
    MSG_SIGNERS_RATIFIED_ALREADY, /* file */
    MSG_SIGNERS_NONE,        /* file */
    MSG_CROWN_NOTICE_UNSIGNED,
    MSG_LOG_SIGNERS,

    /* compare (REQ-F-039, D-143) */
    MSG_USAGE_COMPARE,
    MSG_ERR_COMPARE_NO_AUTHORITY, /* file */
    MSG_ERR_COMPARE_NO_BASE,      /* file */
    MSG_ERR_COMPARE_NOT_VERSION,  /* argomento, file */
    MSG_COMPARE_HEAD,        /* file, prima versione, seconda versione */
    MSG_COMPARE_SAME,
    MSG_COMPARE_FORKED,
    MSG_COMPARE_DIVERGED,
    MSG_COMPARE_CONTAINS,    /* la versione che contiene, quella contenuta */
    MSG_COMPARE_COMMON,      /* quante, "version(s)", data */
    MSG_COMPARE_ONLY,        /* versione, quante, "version(s)" */
    MSG_COMPARE_KINSHIP,     /* percentuale */
    MSG_COMPARE_UNVERIFIED,  /* versione */
    MSG_COMPARE_VERSION,
    MSG_COMPARE_VERSIONS,

    /* git shared wait (D-146) */
    MSG_USAGE_WAIT,
    MSG_ERR_WAIT_SECONDS,    /* valore di --timeout */
    MSG_ERR_WAIT_NO_INBOX,
    MSG_ERR_WAIT_NONE,
    MSG_WAIT_NEW_FROM,       /* file, repo che annuncia */
    MSG_WAIT_NEW,            /* file */
    MSG_WAIT_TIMEOUT,
    MSG_WAIT_MUTEX,          /* file, scadenza */

    /* git shared lock, git shared unlock (D-147) */
    MSG_USAGE_LOCK,
    MSG_USAGE_UNLOCK,
    MSG_ERR_MUTEX_NO_VIEW,
    MSG_ERR_MUTEX_DIR,
    MSG_ERR_MUTEX_WRITE,     /* cartella dei mutex */
    MSG_ERR_LOCK_TIMEOUT_ALONE,
    MSG_ERR_LOCK_MISMATCH,   /* file, repo che lo tiene, scadenza, cartella */
    MSG_ERR_LOCK_FULL,       /* file */
    MSG_LOCK_TAKEN,          /* file, scadenza */
    MSG_LOCK_RENEWED,        /* file, scadenza */
    MSG_LOCK_QUEUED_NEXT,    /* file, repo che lo tiene, scadenza */
    MSG_LOCK_QUEUED,         /* file, repo che lo tiene, scadenza, repo davanti */
    MSG_LOCK_WAITING,        /* file */
    MSG_LOCK_TAKEN_WAITED,   /* file, secondi di attesa, scadenza */
    MSG_LOCK_HINT_WAIT,
    MSG_ERR_UNLOCK_NEXT_REPO, /* argomento di --next */
    MSG_ERR_UNLOCK_NEXT_PEER, /* repo, file */
    MSG_ERR_UNLOCK_EXPIRED,  /* file, scadenza */
    MSG_ERR_UNLOCK_NOT_HELD, /* file */
    MSG_ERR_UNLOCK_NOT_HELD_BY, /* file, repo che lo tiene */
    MSG_UNLOCK_RELEASED,     /* file */
    MSG_UNLOCK_PASSED,       /* file, repo che lo riceve */
    MSG_UNLOCK_WITHDRAWN,    /* file */
    MSG_STATUS_FIELD_MUTEX,
    MSG_STATUS_MUTEX_MINE,   /* scadenza */
    MSG_STATUS_MUTEX_PASSED, /* scadenza, file */
    MSG_STATUS_MUTEX_HELD,   /* repo che lo tiene, scadenza */
    MSG_STATUS_MUTEX_QUEUE,  /* elenco delle repo in coda */
    MSG_STATUS_MUTEX_HERE,

    MSG_COUNT
} eMsgId_t;

/* Testo del messaggio nella lingua corrente. */
const char *msg(eMsgId_t id);

/* Messaggi su stderr con il prefisso di git ("fatal: ", "error: ", ...).
 * Non terminano il programma: l'uscita resta al chiamante (§8.4). */
void msg_fatal(eMsgId_t id, ...);
void msg_error(eMsgId_t id, ...);
void msg_warning(eMsgId_t id, ...);

#endif /* GS_MSG_H */
