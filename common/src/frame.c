#include "otc/frame.h"

static bool field_ok(uint16_t us)
{
    return us != 0u && us <= OTC_LAYOUT_FIELD_MAX_US && (us % OTC_LAYOUT_UNIT_US) == 0u;
}

static uint32_t fixed_us(const otc_layout_t *l)
{
    return (uint32_t)l->beacon_us + l->join_us + l->gap_us;
}

static uint32_t pair_us(const otc_layout_t *l)
{
    return (uint32_t)l->up_us + l->down_us;
}

uint32_t otc_layout_total_us(const otc_layout_t *l)
{
    return fixed_us(l) + (uint32_t)l->n_slots * pair_us(l);
}

bool otc_layout_valid(const otc_layout_t *l)
{
    if (l == NULL || l->n_slots < 1u || l->n_slots > OTC_MAX_SLOTS) {
        return false;
    }
    if (!field_ok(l->beacon_us) || !field_ok(l->join_us) || !field_ok(l->up_us) ||
        !field_ok(l->gap_us) || !field_ok(l->down_us)) {
        return false;
    }
    return otc_layout_total_us(l) <= OTC_FRAME_US;
}

uint32_t otc_layout_join_start_us(const otc_layout_t *l)
{
    return l->beacon_us;
}

uint32_t otc_layout_up_start_us(const otc_layout_t *l, uint8_t slot)
{
    return (uint32_t)l->beacon_us + l->join_us + (uint32_t)slot * l->up_us;
}

uint32_t otc_layout_gap_start_us(const otc_layout_t *l)
{
    return otc_layout_up_start_us(l, l->n_slots);
}

uint32_t otc_layout_down_start_us(const otc_layout_t *l, uint8_t slot)
{
    return otc_layout_gap_start_us(l) + l->gap_us + (uint32_t)slot * l->down_us;
}

uint8_t otc_layout_max_slots(const otc_layout_t *l)
{
    if (l == NULL || pair_us(l) == 0u || fixed_us(l) >= OTC_FRAME_US) {
        return 0;
    }
    uint32_t n = (OTC_FRAME_US - fixed_us(l)) / pair_us(l);
    return (uint8_t)(n > OTC_MAX_SLOTS ? OTC_MAX_SLOTS : n);
}
