#ifndef MOLT_LOGRING_H
#define MOLT_LOGRING_H
/*
 * A RAM ring buffer of log lines: the data structure behind reading a device's
 * log remotely. Portable C with no heap and no platform headers, so the device
 * and the host tests compile this very file. molt/remote_log.hpp is the
 * ESP-IDF part that feeds it from ESP_LOG; this file knows nothing about that.
 *
 * Writing: molt_logring_write() takes any bytes (a fragment of ESP_LOG output
 *   is fine). It cuts them into lines at '\n'; each completed line gets a
 *   sequence number that starts at 1 and only ever grows. Text is cleaned
 *   before it is stored: ANSI colour sequences (ESC '[' ... final byte) are
 *   removed whole, CR and other control characters are dropped, non-ASCII
 *   bytes become '?' (so every line is plain ASCII text any encoding accepts), empty lines are
 *   not stored, and anything past MOLT_LOG_MAX_LINE in one line is cut.
 * Overflow: when space runs out the oldest *complete* line is dropped whole
 *   (its sequence number is never reused). A line that has not seen its '\n'
 *   yet cannot be read.
 * Reading: molt_logring_read() returns the lines after sequence `after`
 *   (has_after == 0: the last max_lines lines). `dropped` counts lines the
 *   caller wanted (from after+1) that were already pushed out. `reset` is set
 *   when `after` is beyond the newest sequence, or when the caller's non-zero
 *   `epoch` is not this buffer's: the device rebooted and numbering started
 *   over, so the read restarts from the oldest line.
 * Locking: lock/unlock may be NULL; supply them when several tasks write
 *   (ESP_LOG) and read at once.
 * Surviving a restart: molt_logring_open_persistent() keeps the ring's state in
 *   a small header (molt_logring_persist) next to the buffer, both in memory a
 *   soft reset or a deep sleep does not clear. The next boot adopts what is
 *   there if the header checks out (magic, size, checksum) and the stored bytes
 *   are plain log text, so the previous run's tail can still be read; anything
 *   else (first boot ever, power lost, a write cut short by the reset) starts an
 *   empty ring. The header is refreshed at the end of every write, so a reset
 *   in the middle of one costs at most that line, or the whole log when it
 *   lands inside the refresh itself. Sequence numbers continue across boots
 *   (a retained line keeps its number); the epoch is new on every boot, so a
 *   reader that remembers the old one gets `reset` and restarts from the oldest
 *   retained line.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MOLT_LOG_MAX_LINE 200u
#define MOLT_LOG_PERSIST_MAGIC 0x4d4c4f47u      /* "MLOG" */

/* The part of a ring that has to outlive a restart. Put it, and the buffer it describes, in memory that survives
 * (ESP-IDF: RTC_NOINIT_ATTR) and hand both to molt_logring_open_persistent(). */
typedef struct {
    uint32_t magic;
    uint32_t cap;           /* size of the buffer it describes: a different size means a different layout */
    uint32_t head;
    uint32_t used;
    uint32_t next_seq;
    uint32_t boots;         /* runs that have used this buffer since it was last found invalid (1 = this is the first) */
    uint32_t check;
} molt_logring_persist;

typedef struct {
    int restored;           /* 1: the previous run's lines were kept */
    uint32_t boots;         /* this run's number, as in molt_logring_persist */
    uint32_t lines;         /* complete lines carried over from the previous run (0 when not restored) */
} molt_logring_boot;

typedef struct {
    uint8_t *buf;
    uint32_t cap;
    uint32_t head;          /* position of the oldest byte */
    uint32_t used;          /* bytes stored, including the unfinished last line */
    uint32_t partial;       /* length of the unfinished last line */
    uint32_t lines;         /* complete lines stored */
    uint32_t first_seq;     /* sequence of the oldest complete line (== next_seq when none) */
    uint32_t next_seq;      /* sequence the next completed line gets (starts at 1) */
    uint32_t epoch;         /* identity of this buffer: differs on every boot, never 0 */
    uint8_t esc;            /* 0 plain, 1 just saw ESC, 2 inside a CSI sequence */
    uint8_t skipping;       /* this line is over the limit: discard up to '\n' */
    void (*lock)(void *ctx);
    void (*unlock)(void *ctx);
    void *lock_ctx;
    molt_logring_persist *persist;   /* NULL unless opened with molt_logring_open_persistent */
} molt_logring;

typedef struct {
    uint32_t seq;
    uint16_t off;           /* offset into the caller's text area */
    uint16_t len;           /* without the terminating NUL */
} molt_logline;

typedef struct {
    uint32_t count;         /* lines returned */
    uint32_t epoch;         /* this buffer's epoch; the caller passes it back next time */
    uint32_t next;          /* the caller's next `after`: sequence of the last line returned, or the newest
                               sequence (or the unchanged `after`) when nothing was returned */
    uint32_t dropped;
    int more;               /* newer lines remain that did not fit (text space or line limit) */
    int reset;              /* see above */
} molt_logread;

/* `cap` must hold several of the longest line. `epoch` must differ on every boot (0 becomes 1).
 * Returns 0, or -1 when the buffer is too small. */
int molt_logring_init(molt_logring *r, uint8_t *buf, uint32_t cap, uint32_t epoch);
/* Like molt_logring_init, but the state lives in `persist` as well (see "Surviving a restart" above). `buf` must not be
 * cleared by the platform between boots. If the previous run ended in the middle of a line, that line is closed so it
 * can be read. Returns 0, or -1 when the buffer is too small. */
int molt_logring_open_persistent(molt_logring *r, uint8_t *buf, uint32_t cap, uint32_t epoch,
                                 molt_logring_persist *persist, molt_logring_boot *boot);
void molt_logring_set_lock(molt_logring *r, void (*lock)(void *), void (*unlock)(void *), void *ctx);
void molt_logring_write(molt_logring *r, const char *data, size_t n);

/* Copies the chosen lines into `text` (each NUL-terminated) and `out[]`; stops when either is full (more = 1). */
void molt_logring_read(molt_logring *r, int has_after, uint32_t after, uint32_t epoch, uint32_t max_lines,
                       char *text, size_t text_cap, molt_logline *out, uint32_t out_cap, molt_logread *res);

#ifdef __cplusplus
}
#endif
#endif
