#include "molt/logring.h"

#include <string.h>

#define LOCK(r) do { if ((r)->lock != NULL) { (r)->lock((r)->lock_ctx); } } while (0)
#define UNLOCK(r) do { if ((r)->unlock != NULL) { (r)->unlock((r)->lock_ctx); } } while (0)

static void put_byte(molt_logring *r, uint8_t c);

int molt_logring_init(molt_logring *r, uint8_t *buf, uint32_t cap, uint32_t epoch)
{
    if (r == NULL || buf == NULL || cap < 4u * (MOLT_LOG_MAX_LINE + 1u)) {
        return -1;
    }
    memset(r, 0, sizeof(*r));
    r->buf = buf;
    r->cap = cap;
    r->first_seq = 1u;
    r->next_seq = 1u;
    r->epoch = epoch != 0u ? epoch : 1u;
    return 0;
}

/* FNV-1a over the header's words (not its bytes: no padding to worry about). */
static uint32_t persist_check(const molt_logring_persist *p)
{
    const uint32_t w[6] = {p->magic, p->cap, p->head, p->used, p->next_seq, p->boots};
    uint32_t h = 2166136261u;
    unsigned i, k;

    for (i = 0; i < 6u; ++i) {
        for (k = 0; k < 4u; ++k) {
            h = (h ^ ((w[i] >> (8u * k)) & 0xffu)) * 16777619u;
        }
    }
    return h;
}

static void persist_sync(molt_logring *r)
{
    molt_logring_persist *p = r->persist;

    if (p == NULL) {
        return;
    }
    p->magic = MOLT_LOG_PERSIST_MAGIC;
    p->cap = r->cap;
    p->head = r->head;
    p->used = r->used;
    p->next_seq = r->next_seq;
    p->check = persist_check(p);        /* last: a refresh cut short fails the check instead of passing half-new */
}

/* The stored bytes must be text this ring could have written: printable ASCII, tab, and '\n' ending each line. */
static int adopt(molt_logring *r, const molt_logring_persist *p)
{
    uint32_t i, lines = 0u, partial = 0u;

    if (p->magic != MOLT_LOG_PERSIST_MAGIC || p->check != persist_check(p) || p->cap != r->cap || p->head >= r->cap ||
        p->used > r->cap || p->next_seq == 0u) {
        return 0;
    }
    for (i = 0; i < p->used; ++i) {
        uint8_t c = r->buf[(p->head + i) % r->cap];

        if (c == '\n') {
            ++lines;
            partial = 0u;
        } else if ((c < 0x20u && c != '\t') || c >= 0x7fu || ++partial > MOLT_LOG_MAX_LINE) {
            return 0;
        }
    }
    if (lines > p->next_seq - 1u) {
        return 0;
    }
    r->head = p->head;
    r->used = p->used;
    r->partial = partial;
    r->lines = lines;
    r->next_seq = p->next_seq;
    r->first_seq = p->next_seq - lines;
    return 1;
}

int molt_logring_open_persistent(molt_logring *r, uint8_t *buf, uint32_t cap, uint32_t epoch,
                                 molt_logring_persist *persist, molt_logring_boot *boot)
{
    uint32_t prev_boots = persist != NULL ? persist->boots : 0u;
    int restored;

    if (persist == NULL || molt_logring_init(r, buf, cap, epoch) != 0) {
        return -1;
    }
    restored = adopt(r, persist);
    if (restored && r->partial != 0u) {
        put_byte(r, '\n');              /* the previous run's last, unfinished line is a line now */
    }
    r->persist = persist;
    persist->boots = restored ? (prev_boots < 0xffffffffu ? prev_boots + 1u : prev_boots) : 1u;
    persist_sync(r);
    if (boot != NULL) {
        boot->restored = restored;
        boot->boots = persist->boots;
        boot->lines = restored ? r->lines : 0u;
    }
    return 0;
}

void molt_logring_set_lock(molt_logring *r, void (*lock)(void *), void (*unlock)(void *), void *ctx)
{
    r->lock = lock;
    r->unlock = unlock;
    r->lock_ctx = ctx;
}

static uint8_t at(const molt_logring *r, uint32_t i)
{
    return r->buf[(r->head + i) % r->cap];
}

/* Drops the oldest complete line, in the persistent header as well: the space is about to be written over, and after a
 * reset in the middle of this write the header must not call it part of a line. With none (cannot happen: an unfinished line is always shorter than cap) clears everything. */
static void drop_oldest(molt_logring *r)
{
    uint32_t i = 0;

    if (r->lines == 0u) {
        r->head = 0u;
        r->used = 0u;
        r->partial = 0u;
        r->skipping = 1u;
        persist_sync(r);
        return;
    }
    while (i < r->used && at(r, i) != '\n') {
        ++i;
    }
    ++i;                                      /* the newline goes with it */
    r->head = (r->head + i) % r->cap;
    r->used -= i;
    --r->lines;
    ++r->first_seq;
    if (r->lines == 0u) {
        r->first_seq = r->next_seq;
    }
    persist_sync(r);
}

static void push(molt_logring *r, uint8_t c)
{
    while (r->used >= r->cap) {
        drop_oldest(r);
    }
    r->buf[(r->head + r->used) % r->cap] = c;
    ++r->used;
}

static void put_byte(molt_logring *r, uint8_t c)
{
    if (c == '\n') {
        r->esc = 0u;                          /* no sequence goes on over the end of a line: this one was cut off */
    }
    if (r->esc == 1u) {
        r->esc = (c == '[') ? 2u : 0u;        /* an ESC not followed by [ is a lone control code: swallow that one byte */
        return;
    }
    if (r->esc == 2u) {
        if (c >= 0x40u && c <= 0x7eu) {
            r->esc = 0u;                      /* final byte of the CSI sequence */
        }
        return;
    }
    if (c == 0x1bu) {
        r->esc = 1u;
        return;
    }
    if (c == '\n') {
        if (r->skipping) {
            r->skipping = 0u;
            if (r->partial == 0u) {
                return;
            }
        }
        if (r->partial == 0u) {
            return;                           /* empty lines are not stored */
        }
        push(r, '\n');
        if (r->lines == 0u) {
            r->first_seq = r->next_seq;
        }
        ++r->lines;
        ++r->next_seq;
        r->partial = 0u;
        return;
    }
    if (c == '\r' || (c < 0x20u && c != '\t')) {
        return;
    }
    if (c >= 0x7fu) {
        c = '?';
    }
    if (r->skipping) {
        return;
    }
    if (r->partial >= MOLT_LOG_MAX_LINE) {
        r->skipping = 1u;
        return;
    }
    push(r, c);
    ++r->partial;
}

void molt_logring_write(molt_logring *r, const char *data, size_t n)
{
    size_t i;

    if (r == NULL || data == NULL || n == 0u) {
        return;
    }
    LOCK(r);
    for (i = 0; i < n; ++i) {
        put_byte(r, (uint8_t)data[i]);
    }
    persist_sync(r);
    UNLOCK(r);
}

void molt_logring_read(molt_logring *r, int has_after, uint32_t after, uint32_t epoch, uint32_t max_lines,
                       char *text, size_t text_cap, molt_logline *out, uint32_t out_cap, molt_logread *res)
{
    uint32_t latest, start, seq, pos, skip, i;
    size_t used_text = 0u;

    memset(res, 0, sizeof(*res));
    LOCK(r);
    res->epoch = r->epoch;
    latest = r->next_seq - 1u;
    if (has_after) {
        start = after + 1u;
        if (after > latest || (epoch != 0u && epoch != r->epoch)) {
            res->reset = 1;
            start = r->first_seq;
        } else if (start < r->first_seq) {
            res->dropped = r->first_seq - start;
            start = r->first_seq;
        }
    } else if (max_lines != 0u && latest - r->first_seq + 1u > max_lines && r->lines != 0u) {
        start = latest - max_lines + 1u;
    } else {
        start = r->first_seq;
    }
    res->next = (has_after && after <= latest) ? after : latest;
    if (r->lines == 0u || start > latest) {
        UNLOCK(r);
        return;
    }
    /* walk to the start line */
    skip = start - r->first_seq;
    pos = 0u;
    for (i = 0; i < skip; ++i) {
        while (at(r, pos) != '\n') {
            ++pos;
        }
        ++pos;
    }
    for (seq = start; seq <= latest; ++seq) {
        uint32_t len = 0u, k;

        while (at(r, pos + len) != '\n') {
            ++len;
        }
        if (res->count >= out_cap || res->count >= max_lines || used_text + len + 1u > text_cap) {
            res->more = 1;
            break;
        }
        for (k = 0; k < len; ++k) {
            text[used_text + k] = (char)at(r, pos + k);
        }
        text[used_text + len] = '\0';
        out[res->count].seq = seq;
        out[res->count].off = (uint16_t)used_text;
        out[res->count].len = (uint16_t)len;
        ++res->count;
        used_text += len + 1u;
        pos += len + 1u;
        res->next = seq;
    }
    UNLOCK(r);
}
