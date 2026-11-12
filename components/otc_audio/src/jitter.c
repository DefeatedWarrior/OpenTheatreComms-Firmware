#include "otc/jitter.h"

#include <string.h>

void otc_jitter_init(otc_jitter_t *j, uint8_t depth)
{
    memset(j, 0, sizeof *j);
    j->depth = depth < 1 ? 1 : depth > OTC_JITTER_MAX_DEPTH ? OTC_JITTER_MAX_DEPTH : depth;
}

static void flush(otc_jitter_t *j)
{
    for (int i = 0; i < OTC_JITTER_SLOTS; i++) {
        j->slot[i].used = false;
    }
    j->playing = false;
    j->missing_run = 0;
}

/* Sequence numbers wrap at 65536: the difference as a signed number says which is newer. */
static int16_t ahead(uint16_t a, uint16_t b)
{
    return (int16_t)(uint16_t)(a - b);
}

void otc_jitter_put(otc_jitter_t *j, uint16_t seq, const uint8_t *data, uint8_t len)
{
    if (len > OTC_CODEC_MAX_BYTES || (len > 0 && data == NULL)) {
        return;
    }
    j->stats.received++;
    if (j->playing) {
        int16_t d = ahead(seq, j->next_seq);
        if (d < 0 && d > -OTC_JITTER_SLOTS * 4) {
            j->stats.late++; /* its turn has passed */
            return;
        }
        if (d < 0 || d >= OTC_JITTER_SLOTS) {
            /* Far from where we are playing: the sender restarted or there was a long gap.
             * Start again from this packet. */
            flush(j);
            j->stats.restarts++;
        }
    }
    int i = seq % OTC_JITTER_SLOTS;
    if (j->slot[i].used && j->slot[i].seq == seq) {
        j->stats.duplicates++;
        return;
    }
    j->slot[i].used = true;
    j->slot[i].seq = seq;
    j->slot[i].len = len;
    if (len > 0) {
        memcpy(j->slot[i].data, data, len);
    }
}

/* The slot holding `seq`, or -1. */
static int find(const otc_jitter_t *j, uint16_t seq)
{
    int i = seq % OTC_JITTER_SLOTS;
    return j->slot[i].used && j->slot[i].seq == seq ? i : -1;
}

otc_jitter_result_t otc_jitter_get(otc_jitter_t *j, const uint8_t **data, uint8_t *len)
{
    *data = NULL;
    *len = 0;
    if (!j->playing) {
        /* Wait until `depth` frames are in hand, then start from the oldest. */
        int count = 0;
        bool have = false;
        uint16_t oldest = 0;
        for (int i = 0; i < OTC_JITTER_SLOTS; i++) {
            if (j->slot[i].used) {
                count++;
                if (!have || ahead(j->slot[i].seq, oldest) < 0) {
                    oldest = j->slot[i].seq;
                    have = true;
                }
            }
        }
        if (count < j->depth) {
            return OTC_JITTER_EMPTY;
        }
        j->playing = true;
        j->next_seq = oldest;
        j->missing_run = 0;
    }

    int i = find(j, j->next_seq);
    if (i >= 0) {
        j->slot[i].used = false;
        j->next_seq++;
        j->missing_run = 0;
        j->stats.played++;
        *data = j->slot[i].len > 0 ? j->slot[i].data : NULL;
        *len = j->slot[i].len;
        return OTC_JITTER_FRAME;
    }

    /* Missing. Can the packet after it rebuild it? (A silent frame carries nothing.) */
    int next = find(j, (uint16_t)(j->next_seq + 1));
    j->next_seq++;
    if (next >= 0 && j->slot[next].len > 0) {
        j->missing_run = 0;
        j->stats.recovered++;
        *data = j->slot[next].data;
        *len = j->slot[next].len;
        return OTC_JITTER_RECOVER;
    }
    j->stats.lost++;
    if (++j->missing_run >= OTC_JITTER_GIVE_UP) {
        /* The stream has stopped. Go quiet and wait for it to start again. */
        flush(j);
        return OTC_JITTER_EMPTY;
    }
    return OTC_JITTER_LOST;
}
