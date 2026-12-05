#include "otc/radio.h"

#include <stddef.h>

#include "lr20xx_pram.h"
#include "lr20xx_radio_common.h"
#include "lr20xx_radio_fifo.h"
#include "lr20xx_radio_flrc.h"
#include "lr20xx_system.h"
#include "lr20xx_workarounds.h"

/* --- The air settings. Milestone 2 measures these and may change them. --- */

/* 2.6 Mb/s on air with 3/4 coding: 1.95 Mb/s of data in a 2.67 MHz channel. 1.3 Mb/s reaches
 * further but its airtime fits only 11 packs a frame with loss recovery on (DECISIONS.md).
 * protocol.h's otc_airtime_us follows these settings. */
static const lr20xx_radio_flrc_mod_params_t MOD = {
    .br_bw = LR20XX_RADIO_FLRC_BR_2_600_BW_2_666,
    .cr = LR20XX_RADIO_FLRC_CR_3_4,
    .shape = LR20XX_RADIO_FLRC_PULSE_SHAPE_BT_05,
};

static lr20xx_radio_flrc_pkt_params_t pkt_params(uint16_t payload_len)
{
    const lr20xx_radio_flrc_pkt_params_t p = {
        .preamble_len = LR20XX_RADIO_FLRC_PREAMBLE_LEN_16_BITS,
        .sync_word_len = LR20XX_RADIO_FLRC_SYNCWORD_LENGTH_4_BYTES,
        .tx_syncword = LR20XX_RADIO_FLRC_TX_SYNCWORD_1,
        .match_sync_word = LR20XX_RADIO_FLRC_RX_MATCH_SYNCWORD_1,
        .header_type = LR20XX_RADIO_FLRC_PKT_VAR_LEN,
        .pld_len_in_bytes = payload_len,
        .crc_type = LR20XX_RADIO_FLRC_CRC_2_BYTES,
    };
    return p;
}

#define PA_RAMP LR20XX_RADIO_COMMON_RAMP_48_US

/* Semtech's PA settings for 600 to 960 MHz on their reference board, one row per dBm from
 * -9 to +22 (examples/radio_hal/pa_tables_lr20xx_common.c in Lora-net/usp). Our module's
 * matching differs, so the true output is to be measured, but these are the combinations
 * the chip maker characterised. */
static const struct {
    int8_t power_half_dbm; /* the chip's power setting, in half dB */
    uint8_t duty_cycle;
    uint8_t slices;
} PA_TABLE[OTC_RADIO_POWER_MAX_DBM - OTC_RADIO_POWER_MIN_DBM + 1] = {
    {-6, 3, 0}, {0, 1, 0},  {2, 1, 0},  {2, 2, 0},  {4, 2, 0},  {8, 0, 1},  {6, 1, 2},  {6, 5, 0},
    {12, 1, 1}, {16, 1, 0}, {18, 1, 0}, {18, 2, 0}, {20, 2, 0}, {22, 2, 0}, {16, 5, 1}, {28, 0, 1},
    {28, 0, 2}, {28, 4, 0}, {30, 1, 2}, {32, 1, 2}, {28, 4, 2}, {30, 4, 2}, {32, 4, 2}, {34, 4, 2},
    {36, 4, 2}, {34, 7, 3}, {38, 4, 4}, {38, 5, 7}, {40, 5, 7}, {42, 5, 6}, {44, 5, 6}, {44, 7, 7},
};

#define IRQ_MASK                                                                                  \
    (OTC_RADIO_IRQ_SYNC | OTC_RADIO_IRQ_ERROR | OTC_RADIO_IRQ_CMD_ERROR | OTC_RADIO_IRQ_RX_DONE | \
     OTC_RADIO_IRQ_TX_DONE | OTC_RADIO_IRQ_TIMEOUT | OTC_RADIO_IRQ_CRC_ERROR | OTC_RADIO_IRQ_LEN_ERROR)

static int result(lr20xx_status_t status)
{
    return status == LR20XX_STATUS_OK ? OTC_RADIO_OK : OTC_RADIO_ERR;
}

otc_radio_config_t otc_radio_default_config(void)
{
    const otc_radio_config_t cfg = {
        .freq_hz = 921500000u,
        .power_dbm = 10,
        .sync_word = {0xDD, 0xA0, 0x96, 0x69},
        .max_payload = 127,
        .dcdc = true,
    };
    return cfg;
}

int otc_radio_set_frequency(otc_radio_t *radio, uint32_t freq_hz)
{
    int err = result(lr20xx_radio_common_set_rf_freq(radio->context, freq_hz));
    if (err == OTC_RADIO_OK) {
        radio->cfg.freq_hz = freq_hz;
    }
    return err;
}

int otc_radio_set_power(otc_radio_t *radio, int power_dbm)
{
    if (power_dbm < OTC_RADIO_POWER_MIN_DBM || power_dbm > OTC_RADIO_POWER_MAX_DBM) {
        return OTC_RADIO_ERR_ARG;
    }
    const int row = power_dbm - OTC_RADIO_POWER_MIN_DBM;
    const lr20xx_radio_common_pa_cfg_t pa = {
        .pa_sel = LR20XX_RADIO_COMMON_PA_SEL_LF,
        .pa_lf_mode = LR20XX_RADIO_COMMON_PA_LF_MODE_FSM,
        .pa_lf_duty_cycle = PA_TABLE[row].duty_cycle,
        .pa_lf_slices = PA_TABLE[row].slices,
        .pa_hf_duty_cycle = 16, /* unused; the driver's documented filler value */
    };
    int err = result(lr20xx_radio_common_set_pa_cfg(radio->context, &pa));
    if (err == OTC_RADIO_OK) {
        err = result(lr20xx_radio_common_set_tx_params(radio->context, PA_TABLE[row].power_half_dbm,
                                                       PA_RAMP));
    }
    if (err == OTC_RADIO_OK) {
        radio->cfg.power_dbm = (int8_t)power_dbm;
    }
    return err;
}

/* Run one start-up step: record its name, stop the sequence if it fails. */
#define STEP(name, call)                    \
    do {                                    \
        if (info != NULL) {                 \
            info->step = (name);            \
        }                                   \
        if (result(call) != OTC_RADIO_OK) { \
            return OTC_RADIO_ERR;           \
        }                                   \
    } while (0)

int otc_radio_start(otc_radio_t *radio, void *context, const otc_radio_config_t *cfg,
                    otc_radio_info_t *info)
{
    if (cfg->max_payload < OTC_RADIO_PAYLOAD_MIN || cfg->power_dbm < OTC_RADIO_POWER_MIN_DBM ||
        cfg->power_dbm > OTC_RADIO_POWER_MAX_DBM) {
        return OTC_RADIO_ERR_ARG;
    }
    radio->context = context;
    radio->cfg = *cfg;
    radio->pkt_len = 0;
    if (info != NULL) {
        *info = (otc_radio_info_t){.step = "reset"};
    }
    void *c = context;

    STEP("reset", lr20xx_system_reset(c));
    lr20xx_system_version_t version = {0};
    STEP("read version (first SPI command)", lr20xx_system_get_version(c, &version));
    if (info != NULL) {
        info->version_major = version.major;
        info->version_minor = version.minor;
    }
    /* The order below follows Semtech's own start-up (ral_lr20xx_init in Lora-net/usp). */
    STEP("load chip patch", lr20xx_pram_load_pram_lr2021(c));
    lr20xx_patch_version_t patch = {0};
    STEP("read patch version", lr20xx_pram_get_version(c, &patch));
    if (info != NULL) {
        info->patch_loaded = patch.is_pram_loaded;
        info->patch_version = patch.pram_version;
    }
    STEP("regulator mode", lr20xx_system_set_reg_mode(c, cfg->dcdc ? LR20XX_SYSTEM_REG_MODE_DCDC
                                                                   : LR20XX_SYSTEM_REG_MODE_LDO));
    /* No TCXO step: the Elecrow module has a plain 32 MHz crystal (see docs/DECISIONS.md). */
    STEP("low-frequency clock", lr20xx_system_cfg_lfclk(c, LR20XX_SYSTEM_LFCLK_RC));
    STEP("clear errors", lr20xx_system_clear_errors(c));
    /* DIO6 is the only line wired to the processor: every interrupt goes there. DIO5 is
     * left alone (it reaches an IO expander pin that stays an input). */
    STEP("DIO6 as interrupt",
         lr20xx_system_set_dio_function(c, LR20XX_SYSTEM_DIO_6, LR20XX_SYSTEM_DIO_FUNC_IRQ,
                                        LR20XX_SYSTEM_DIO_DRIVE_NONE));
    STEP("interrupt mask", lr20xx_system_set_dio_irq_cfg(c, LR20XX_SYSTEM_DIO_6, IRQ_MASK));
    /* One front-end calibration at 920 MHz covers 900 to 940 MHz. */
    const lr20xx_radio_common_front_end_calibration_value_t cal = {
        .rx_path = LR20XX_RADIO_COMMON_RX_PATH_LF,
        .frequency_in_hertz = 920000000u,
    };
    STEP("front-end calibration", lr20xx_radio_common_calibrate_front_end_helper(c, &cal, 1));
    STEP("receive path", lr20xx_radio_common_set_rx_path(c, LR20XX_RADIO_COMMON_RX_PATH_LF,
                                                         LR20XX_RADIO_COMMON_RX_PATH_BOOST_MODE_NONE));
    STEP("packet type FLRC", lr20xx_radio_common_set_pkt_type(c, LR20XX_RADIO_COMMON_PKT_TYPE_FLRC));
    STEP("frequency", lr20xx_radio_common_set_rf_freq(c, cfg->freq_hz));
    STEP("FLRC modulation", lr20xx_radio_flrc_set_modulation_params(c, &MOD));
    /* Semtech's double-rate sampling is for FLRC at 2.05 Mb/s and below (lr20xx_workarounds.h).
     * Turned on at 2.6 Mb/s it slowed every packet to 1.625 Mb/s (DECISIONS.md, 2026-12-05). It
     * must follow the modulation setting, which resets it. */
    STEP("FLRC sampling", lr20xx_workarounds_flrc_configure_double_rate_sampling(
                              c, MOD.br_bw >= LR20XX_RADIO_FLRC_BR_1_300_BW_1_333));
    const lr20xx_radio_flrc_pkt_params_t pkt = pkt_params(cfg->max_payload);
    STEP("FLRC packet format", lr20xx_radio_flrc_set_pkt_params(c, &pkt));
    radio->pkt_len = cfg->max_payload;
    STEP("sync word", lr20xx_radio_flrc_set_syncword(c, 1, cfg->sync_word));
    if (info != NULL) {
        info->step = "transmit power";
    }
    if (otc_radio_set_power(radio, cfg->power_dbm) != OTC_RADIO_OK) {
        return OTC_RADIO_ERR;
    }
    /* After a packet, stay in standby with the crystal running: the next packet starts
     * sooner than from the default (crystal off). */
    STEP("fallback mode", lr20xx_radio_common_set_rx_tx_fallback_mode(c, LR20XX_RADIO_FALLBACK_STDBY_XOSC));
    STEP("standby", lr20xx_system_set_standby_mode(c, LR20XX_SYSTEM_STANDBY_MODE_XOSC));
    lr20xx_system_errors_t errors = 0;
    STEP("read errors", lr20xx_system_get_errors(c, &errors));
    lr20xx_system_irq_mask_t pending;
    STEP("clear interrupts", lr20xx_system_get_and_clear_irq_status(c, &pending));
    if (info != NULL) {
        info->errors = errors;
        info->step = "done";
    }
    return OTC_RADIO_OK;
}

/* Give the chip a packet length, and remember it (0 if the command failed: not known). */
static int set_length(otc_radio_t *radio, uint16_t len)
{
    const lr20xx_radio_flrc_pkt_params_t pkt = pkt_params(len);
    int err = result(lr20xx_radio_flrc_set_pkt_params(radio->context, &pkt));
    radio->pkt_len = err == OTC_RADIO_OK ? len : 0;
    return err;
}

int otc_radio_prepare_send(otc_radio_t *radio, const uint8_t *data, uint16_t len)
{
    if (data == NULL || len < OTC_RADIO_PAYLOAD_MIN || len > OTC_RADIO_PAYLOAD_MAX) {
        return OTC_RADIO_ERR_ARG;
    }
    void *c = radio->context;
    int err = set_length(radio, len);
    if (err == OTC_RADIO_OK) {
        err = result(lr20xx_radio_fifo_clear_tx(c));
    }
    if (err == OTC_RADIO_OK) {
        err = result(lr20xx_radio_fifo_write_tx(c, data, len));
    }
    return err;
}

int otc_radio_start_send(otc_radio_t *radio)
{
    return result(lr20xx_radio_common_set_tx(radio->context, 0)); /* no transmit timeout */
}

int otc_radio_send(otc_radio_t *radio, const uint8_t *data, uint16_t len)
{
    int err = otc_radio_prepare_send(radio, data, len);
    return err == OTC_RADIO_OK ? otc_radio_start_send(radio) : err;
}

int otc_radio_prepare_listen(otc_radio_t *radio)
{
    int err = set_length(radio, radio->cfg.max_payload);
    if (err == OTC_RADIO_OK) {
        err = result(lr20xx_radio_fifo_clear_rx(radio->context));
    }
    return err;
}

int otc_radio_stage_send(otc_radio_t *radio, const uint8_t *data, uint16_t len)
{
    if (data == NULL || len < OTC_RADIO_PAYLOAD_MIN || len > OTC_RADIO_PAYLOAD_MAX) {
        return OTC_RADIO_ERR_ARG;
    }
    int err = radio->pkt_len == len ? OTC_RADIO_OK : set_length(radio, len);
    if (err == OTC_RADIO_OK) {
        err = result(lr20xx_radio_fifo_write_tx(radio->context, data, len));
    }
    return err;
}

int otc_radio_stage_listen(otc_radio_t *radio)
{
    return radio->pkt_len == radio->cfg.max_payload ? OTC_RADIO_OK : set_length(radio, radio->cfg.max_payload);
}

int otc_radio_reset_fifos(otc_radio_t *radio)
{
    radio->pkt_len = 0;
    int err = result(lr20xx_radio_fifo_clear_rx(radio->context));
    if (err == OTC_RADIO_OK) {
        err = result(lr20xx_radio_fifo_clear_tx(radio->context));
    }
    return err;
}

int otc_radio_start_listen(otc_radio_t *radio, uint32_t timeout_ms)
{
    return result(lr20xx_radio_common_set_rx(radio->context, timeout_ms));
}

int otc_radio_listen(otc_radio_t *radio, uint32_t timeout_ms)
{
    int err = otc_radio_prepare_listen(radio);
    return err == OTC_RADIO_OK ? otc_radio_start_listen(radio, timeout_ms) : err;
}

int otc_radio_irq(otc_radio_t *radio, uint32_t *flags)
{
    lr20xx_system_irq_mask_t pending = 0;
    int err = result(lr20xx_system_get_and_clear_irq_status(radio->context, &pending));
    *flags = pending;
    return err;
}

int otc_radio_read(otc_radio_t *radio, uint8_t *data, uint16_t cap, uint16_t *len,
                   otc_radio_rx_info_t *info)
{
    void *c = radio->context;
    uint16_t n = 0;
    int err = result(lr20xx_radio_common_get_rx_packet_length(c, &n));
    if (err != OTC_RADIO_OK) {
        return err;
    }
    *len = n;
    if (n > cap) {
        return OTC_RADIO_ERR;
    }
    if (n > 0) {
        err = result(lr20xx_radio_fifo_read_rx(c, data, n));
    }
    if (err == OTC_RADIO_OK && info != NULL) {
        lr20xx_radio_flrc_pkt_status_t status = {0};
        err = result(lr20xx_radio_flrc_get_pkt_status(c, &status));
        info->rssi_dbm = status.rssi_avg_in_dbm;
        info->freq_offset_hz = status.freq_offset_hz;
    }
    return err;
}

int otc_radio_rssi(otc_radio_t *radio, int *rssi_dbm)
{
    int16_t rssi = 0;
    int err = result(lr20xx_radio_common_get_rssi_inst(radio->context, &rssi, NULL));
    *rssi_dbm = rssi;
    return err;
}

int otc_radio_carrier(otc_radio_t *radio)
{
    return result(lr20xx_radio_common_set_tx_test_mode(radio->context,
                                                       LR20XX_RADIO_COMMON_TX_TEST_MODE_CONTINUOUS_WAVE));
}

int otc_radio_standby(otc_radio_t *radio)
{
    return result(lr20xx_system_set_standby_mode(radio->context, LR20XX_SYSTEM_STANDBY_MODE_XOSC));
}

int otc_radio_supply_mv(otc_radio_t *radio, uint16_t *mv)
{
    return result(lr20xx_system_get_vbat(radio->context, LR20XX_SYSTEM_VALUE_FORMAT_UNIT,
                                         LR20XX_SYSTEM_MEAS_RES_13_BITS, mv));
}

int otc_radio_version(otc_radio_t *radio, uint8_t *major, uint8_t *minor)
{
    lr20xx_system_version_t version = {0};
    int err = result(lr20xx_system_get_version(radio->context, &version));
    *major = version.major;
    *minor = version.minor;
    return err;
}

uint32_t otc_radio_airtime_us(uint16_t len)
{
    const lr20xx_radio_flrc_pkt_params_t pkt = pkt_params(len);
    return lr20xx_get_flrc_time_on_air_in_us(&pkt, &MOD);
}
