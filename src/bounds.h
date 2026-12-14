/*
 * bounds.h - limiti del sistema (D-034, REQ-NF-011).
 *
 * Unico posto in cui sono definiti. Il superamento di un limite produce
 * un errore esplicito, mai un troncamento silenzioso.
 */
#ifndef GS_BOUNDS_H
#define GS_BOUNDS_H

#define GS_PATH_MAX   4096U /* caratteri di un path o di un URL */
#define GS_PEER_MAX   32U   /* peer per file shared */
#define GS_SOVEREIGN_MAX 16U /* sovrani nella voce "sovereigns" (D-111) */
/* Assi nel vettore di una versione (D-142): un tetto di lettura, il vettore
 * lo scrivono altri (D-107). */
#define GS_AXIS_MAX   4096U
/* Repo in coda per il mutex di un file (D-147): un tetto di lettura, il
 * file lo scrivono altri processi (D-107). */
#define GS_MUTEX_QUEUE_MAX 64U
/* Registro degli eventi di una repo (D-149, REQ-F-044): al piu'
 * GS_EVENTS_MAX eventi, GS_EVENTS_FILE_MAX in .git/shared/events e gli
 * altri in events.1. Una riga ha al piu' GS_EVENT_LINE_MAX byte (con "pass"
 * c'e' il path di una repo); piu' lunga non si scrive. */
#define GS_EVENTS_FILE_MAX 128U
#define GS_EVENTS_MAX      (2U * GS_EVENTS_FILE_MAX)
#define GS_EVENT_LINE_MAX  (GS_PATH_MAX + 512U)
#define GS_ID_HEX_LEN 32U   /* cifre esadecimali dell'ID (128 bit, D-006) */
#define GS_ID_RAW_LEN 16U   /* byte dell'ID */
/* Versioni lette al piu' quando si risale una catena ricevuta senza una
 * versione comune con T (B-SA5): la storia la sceglie chi l'ha scritta. */
#define GS_SCAN_MAX   10000U

/* Oid: 20 byte con SHA-1, 32 con SHA-256 (D-033). Tenuti in binario. */
#define GS_OID_RAW_SHA1 20U
#define GS_OID_RAW_MAX  32U
#define GS_OID_HEX_MAX  (2U * GS_OID_RAW_MAX)

#endif /* GS_BOUNDS_H */
