#include "otc/bringup_radio.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "otc/bringup.h"
#include "otc/radio.h"

#define TEST_SPI_HZ 4000000u
#define PING_BYTES 16
#define PING_TYPE 1
#define PONG_TYPE 2

static bu_radio_board_t board;
static otc_radio_t radio;
static bool started;

/* The radio's interrupt line wakes the test task and records when it rose. */
static TaskHandle_t waiting_task;
static volatile int64_t irq_time_us;

static void IRAM_ATTR irq_isr(void *arg)
{
    (void)arg;
    irq_time_us = esp_timer_get_time();
    BaseType_t woken = pdFALSE;
    if (waiting_task != NULL) {
        vTaskNotifyGiveFromISR(waiting_task, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

void bu_radio_setup(const bu_radio_board_t *b)
{
    board = *b;
    const gpio_config_t irq = {
        .pin_bit_mask = BIT64(board.gpio_irq),
        .mode = GPIO_MODE_INPUT,
        .pull_down_en = GPIO_PULLDOWN_ENABLE, /* reads "no interrupt" if the line is open */
        .intr_type = GPIO_INTR_POSEDGE,
    };
    gpio_config(&irq);
    gpio_install_isr_service(0);
    gpio_isr_handler_add(board.gpio_irq, irq_isr, NULL);
}

/* Wait for the interrupt line to rise. Returns false on timeout. */
static bool wait_irq(uint32_t timeout_ms)
{
    waiting_task = xTaskGetCurrentTaskHandle();
    if (gpio_get_level(board.gpio_irq) != 0) {
        ulTaskNotifyTake(pdTRUE, 0); /* already high: use up any notification and go */
        return true;
    }
    return ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(timeout_ms) + 1) > 0 ||
           gpio_get_level(board.gpio_irq) != 0;
}

/* Wait until one of `wanted` is flagged; other flags seen on the way are added to *seen. */
static bool wait_flags(uint32_t wanted, uint32_t timeout_ms, uint32_t *seen)
{
    uint32_t deadline = bu_ms() + timeout_ms;
    *seen = 0;
    for (;;) {
        int32_t left = (int32_t)(deadline - bu_ms());
        if (left <= 0 || !wait_irq((uint32_t)left)) {
            return false;
        }
        uint32_t flags = 0;
        if (otc_radio_irq(&radio, &flags) != OTC_RADIO_OK) {
            return false;
        }
        *seen |= flags;
        if (flags & wanted) {
            return true;
        }
    }
}

static const char *error_names(uint16_t errors)
{
    static char text[160];
    static const char *const names[16] = {
        "crystal did not start", "32 kHz crystal", "PLL lock", "LF RC calibration",
        "HF RC calibration", "PLL calibration", "AAF calibration", "image calibration",
        "chip busy", "no front-end calibration for this frequency", "ADC calibration",
        "PA offset calibration", "PPF calibration", "SRC calibration", "SRC saturation",
        "SRC tolerance"};
    text[0] = '\0';
    for (int bit = 0; bit < 16; bit++) {
        if (errors & (1u << bit)) {
            strlcat(text, text[0] ? ", " : "", sizeof text);
            strlcat(text, names[bit], sizeof text);
        }
    }
    return text[0] ? text : "none";
}

/* Start the radio and report what it found. */
static bool start_radio(void)
{
    if (!bu_check(board.hal != NULL, "radio SPI", "bus and pins set up")) {
        return false;
    }
    bu_info("BUSY pin reads %d before reset", otc_lr20xx_hal_busy(board.hal));
    otc_radio_config_t cfg = otc_radio_default_config();
    otc_radio_info_t info = {.step = "checking the settings"};
    uint32_t timeouts_before = board.hal->busy_timeouts;
    int err = otc_radio_start(&radio, board.hal, &cfg, &info);
    bool busy_stuck = board.hal->busy_timeouts != timeouts_before;
    if (!bu_check(err == OTC_RADIO_OK, "LR2021 start-up", "%s%s%s",
                  err == OTC_RADIO_OK ? "completed" : "stopped at: ", err == OTC_RADIO_OK ? "" : info.step,
                  busy_stuck ? " (BUSY stayed high for 1 s: check BUSY, NRESET and the 3.3 V at the module)"
                             : err == OTC_RADIO_OK ? "" : " (the radio refused or did not answer)")) {
        bu_info("version read so far: %02X.%02X (00.00 or FF.FF: MISO, MOSI, SCK or NSS not connected)",
                info.version_major, info.version_minor);
        return false;
    }
    bu_check(info.version_major == 0x01 && info.version_minor == 0x18, "chip version",
             "%02X.%02X, expected 01.18 for an LR2021", info.version_major, info.version_minor);
    bu_check(info.patch_loaded, "chip patch", "%s, version %u",
             info.patch_loaded ? "loaded" : "not loaded (the chip did not keep it)", info.patch_version);
    bu_check(info.errors == 0, "chip error flags", "0x%04X (%s), expected none", info.errors,
             error_names(info.errors));
    started = true;
    return true;
}

static bool ensure_started(void)
{
    return started || start_radio();
}

void bu_test_radio(void)
{
    started = false;
    if (!start_radio()) {
        return;
    }
    uint16_t mv = 0;
    if (bu_check(otc_radio_supply_mv(&radio, &mv) == OTC_RADIO_OK, "radio supply", "measured by the chip")) {
        bu_check(mv > 3000 && mv < 3600, "radio supply", "%u mV, expected about 3300 mV", mv);
    }

    /* The interrupt line: low when idle, high when a short receive times out. */
    int idle = gpio_get_level(board.gpio_irq);
    bu_check(idle == 0, "interrupt line idle", "%s reads %d, expected 0", board.irq_name, idle);
    if (bu_check(otc_radio_listen(&radio, 20) == OTC_RADIO_OK, "receive", "started with a 20 ms limit")) {
        bool rose = wait_irq(200);
        uint32_t flags = 0;
        otc_radio_irq(&radio, &flags);
        bu_check(flags & OTC_RADIO_IRQ_TIMEOUT, "receive time limit", "flags 0x%08lX, expected the "
                 "timeout flag (bit 21)", (unsigned long)flags);
        bu_check(rose, "interrupt line", "%s on %s (DIO6)", rose ? "rose as expected"
                 : "never rose although the chip raised the flag: DIO6 is not reaching the processor",
                 board.irq_name);
    }
    otc_radio_standby(&radio);

    /* How fast can SPI go? 100 version reads at each speed. */
    static const uint32_t speeds[] = {1000000, 2000000, 4000000, 8000000, 12000000, 16000000};
    uint32_t best = 0;
    for (size_t i = 0; i < sizeof speeds / sizeof speeds[0]; i++) {
        int bad = 0;
        if (otc_lr20xx_hal_set_speed(board.hal, speeds[i]) != ESP_OK) {
            bu_check(false, "SPI speed", "could not set %lu Hz", (unsigned long)speeds[i]);
            continue;
        }
        for (int n = 0; n < 100; n++) {
            uint8_t major = 0, minor = 0;
            bad += otc_radio_version(&radio, &major, &minor) != OTC_RADIO_OK || major != 0x01 || minor != 0x18;
        }
        if (speeds[i] <= TEST_SPI_HZ) {
            bu_check(bad == 0, "SPI", "%2lu MHz: %d of 100 reads wrong, expected 0",
                     (unsigned long)(speeds[i] / 1000000), bad);
        } else {
            bu_info("SPI %2lu MHz: %d of 100 reads wrong%s", (unsigned long)(speeds[i] / 1000000), bad,
                    bad ? " (too fast for this board)" : "");
        }
        if (bad == 0) {
            best = speeds[i];
        }
    }
    otc_lr20xx_hal_set_speed(board.hal, TEST_SPI_HZ);
    bu_info("fastest clean SPI speed: %lu MHz (the tests use %lu MHz; send me this number)",
            (unsigned long)(best / 1000000), (unsigned long)(TEST_SPI_HZ / 1000000));
    bu_info("time on air: %lu us for 16 bytes, %lu us for 68 bytes, %lu us for 96 bytes",
            (unsigned long)otc_radio_airtime_us(16), (unsigned long)otc_radio_airtime_us(68),
            (unsigned long)otc_radio_airtime_us(96));
}

void bu_test_carrier(void)
{
    if (!ensure_started()) {
        return;
    }
    int seconds = bu_arg(1, 15);
    int dbm = bu_arg(2, 10);
    int khz = bu_arg(3, 921500);
    if (!bu_check(seconds >= 1 && seconds <= 600 && dbm >= OTC_RADIO_POWER_MIN_DBM &&
                      dbm <= OTC_RADIO_POWER_MAX_DBM && khz >= 915000 && khz <= 928000,
                  "arguments", "carrier [seconds 1..600] [dBm %d..%d] [kHz 915000..928000]",
                  OTC_RADIO_POWER_MIN_DBM, OTC_RADIO_POWER_MAX_DBM)) {
        return;
    }
    bu_info("An antenna (or a 50 ohm load) must be connected before transmitting.");
    bool ok = otc_radio_set_frequency(&radio, (uint32_t)khz * 1000u) == OTC_RADIO_OK &&
              otc_radio_set_power(&radio, dbm) == OTC_RADIO_OK && otc_radio_carrier(&radio) == OTC_RADIO_OK;
    if (bu_check(ok, "carrier", "on at %d.%03d MHz, %+d dBm, for %d s", khz / 1000, khz % 1000, dbm,
                 seconds)) {
        bu_delay_ms((uint32_t)seconds * 1000u);
    }
    bu_check(otc_radio_standby(&radio) == OTC_RADIO_OK, "carrier", "off");
    otc_radio_config_t cfg = otc_radio_default_config();
    otc_radio_set_frequency(&radio, cfg.freq_hz);
    otc_radio_set_power(&radio, cfg.power_dbm);
}

/* Test packet: 'O' 'T', type, 0, sequence (2), the ping's RSSI as the far end heard it (1),
 * 0, the ping's frequency offset as the far end measured it (4), padding. */
static void make_packet(uint8_t *p, uint8_t type, uint16_t seq, int rssi, int32_t offset)
{
    memset(p, 0, PING_BYTES);
    p[0] = 'O';
    p[1] = 'T';
    p[2] = type;
    p[4] = (uint8_t)(seq & 0xFF);
    p[5] = (uint8_t)(seq >> 8);
    p[6] = (uint8_t)(int8_t)(rssi < -128 ? -128 : rssi);
    p[8] = (uint8_t)offset;
    p[9] = (uint8_t)(offset >> 8);
    p[10] = (uint8_t)(offset >> 16);
    p[11] = (uint8_t)(offset >> 24);
}

static bool is_packet(const uint8_t *p, uint16_t len, uint8_t type)
{
    return len == PING_BYTES && p[0] == 'O' && p[1] == 'T' && p[2] == type;
}

void bu_test_pong(void)
{
    if (!ensure_started()) {
        return;
    }
    int seconds = bu_arg(1, 180);
    if (board.set_antenna != NULL) {
        board.set_antenna(0);
    }
    bu_info("Answering pings on 921.5 MHz for %d s. Run 'ping' on the other board now.", seconds);
    uint32_t end = bu_ms() + (uint32_t)seconds * 1000u;
    int answered = 0, crc_errors = 0, others = 0;
    while ((int32_t)(end - bu_ms()) > 0) {
        if (otc_radio_listen(&radio, 1000) != OTC_RADIO_OK) {
            bu_check(false, "receive", "the radio refused to start receiving");
            break;
        }
        uint32_t flags;
        if (!wait_flags(OTC_RADIO_IRQ_RX_DONE | OTC_RADIO_IRQ_TIMEOUT | OTC_RADIO_IRQ_CRC_ERROR, 1500, &flags)) {
            continue;
        }
        if (flags & OTC_RADIO_IRQ_CRC_ERROR) {
            crc_errors++;
            continue;
        }
        if (!(flags & OTC_RADIO_IRQ_RX_DONE)) {
            continue;
        }
        uint8_t in[PING_BYTES], out[PING_BYTES];
        uint16_t len = 0;
        otc_radio_rx_info_t rx;
        if (otc_radio_read(&radio, in, sizeof in, &len, &rx) != OTC_RADIO_OK || !is_packet(in, len, PING_TYPE)) {
            others++;
            continue;
        }
        make_packet(out, PONG_TYPE, (uint16_t)(in[4] | (in[5] << 8)), rx.rssi_dbm, rx.freq_offset_hz);
        /* Give the other board time to switch from sending to receiving. Milestone 2 measures
         * how short this can be; here it only has to be safe. */
        bu_delay_ms(2);
        if (otc_radio_send(&radio, out, sizeof out) == OTC_RADIO_OK &&
            wait_flags(OTC_RADIO_IRQ_TX_DONE, 50, &flags)) {
            answered++;
            if (answered % 50 == 0) {
                bu_info("%d pings answered, last heard at %d dBm", answered, rx.rssi_dbm);
            }
        }
    }
    otc_radio_standby(&radio);
    bu_check(answered > 0, "pings answered", "%d (0: nothing heard; is the other board on the same "
             "firmware, with an antenna?)", answered);
    bu_info("%d packets with bad checksums, %d other packets on the channel", crc_errors, others);
}

typedef struct {
    int sent, replies;
    long rssi_here, rssi_there, offset, round_trip_us;
    int rssi_here_min, rssi_there_min;
} ping_stats_t;

/* Send `count` pings and collect the answers. */
static bool run_pings(int count, ping_stats_t *st)
{
    memset(st, 0, sizeof *st);
    st->rssi_here_min = 0;
    st->rssi_there_min = 0;
    for (int i = 0; i < count; i++) {
        uint8_t out[PING_BYTES], in[PING_BYTES];
        uint32_t flags;
        make_packet(out, PING_TYPE, (uint16_t)i, 0, 0);
        if (otc_radio_send(&radio, out, sizeof out) != OTC_RADIO_OK ||
            !wait_flags(OTC_RADIO_IRQ_TX_DONE, 50, &flags)) {
            bu_check(false, "transmit", "ping %d did not finish sending (flags 0x%08lX): PA or "
                     "interrupt fault", i, (unsigned long)flags);
            return false;
        }
        int64_t sent_at = irq_time_us;
        st->sent++;
        if (otc_radio_listen(&radio, 30) == OTC_RADIO_OK &&
            wait_flags(OTC_RADIO_IRQ_RX_DONE | OTC_RADIO_IRQ_TIMEOUT | OTC_RADIO_IRQ_CRC_ERROR, 100, &flags) &&
            (flags & OTC_RADIO_IRQ_RX_DONE)) {
            int64_t heard_at = irq_time_us;
            uint16_t len = 0;
            otc_radio_rx_info_t rx;
            if (otc_radio_read(&radio, in, sizeof in, &len, &rx) == OTC_RADIO_OK &&
                is_packet(in, len, PONG_TYPE) && (in[4] | (in[5] << 8)) == i) {
                int there = (int8_t)in[6];
                st->replies++;
                st->rssi_here += rx.rssi_dbm;
                st->rssi_there += there;
                st->offset += rx.freq_offset_hz;
                st->round_trip_us += (long)(heard_at - sent_at);
                if (rx.rssi_dbm < st->rssi_here_min) {
                    st->rssi_here_min = rx.rssi_dbm;
                }
                if (there < st->rssi_there_min) {
                    st->rssi_there_min = there;
                }
            }
        }
        bu_delay_ms(10);
    }
    otc_radio_standby(&radio);
    return true;
}

/* The channel's signal level with nobody transmitting: what a packet has to beat. */
static int noise_floor(void)
{
    long total = 0;
    int n = 0;
    if (otc_radio_listen(&radio, 300) != OTC_RADIO_OK) {
        return 0;
    }
    bu_delay_ms(5);
    for (int i = 0; i < 20; i++) {
        int rssi;
        if (otc_radio_rssi(&radio, &rssi) == OTC_RADIO_OK) {
            total += rssi;
            n++;
        }
        bu_delay_ms(5);
    }
    otc_radio_standby(&radio);
    uint32_t flags;
    otc_radio_irq(&radio, &flags);
    return n ? (int)(total / n) : 0;
}

static void report_pings(const char *label, const ping_stats_t *st, int noise)
{
    int loss_tenths = st->sent ? (st->sent - st->replies) * 1000 / st->sent : 1000;
    bu_check(st->replies * 2 >= st->sent && st->sent > 0, label, "%d of %d answered, %d.%d %% lost "
             "(expected nearly all with the boards a metre apart)", st->replies, st->sent,
             loss_tenths / 10, loss_tenths % 10);
    if (st->replies == 0) {
        return;
    }
    int here = (int)(st->rssi_here / st->replies), there = (int)(st->rssi_there / st->replies);
    bu_info("%s: heard here at %d dBm (weakest %d), heard there at %d dBm (weakest %d)", label, here,
            st->rssi_here_min, there, st->rssi_there_min);
    bu_info("%s: %d dB above this board's noise floor of %d dBm", label, here - noise, noise);
    bu_info("%s: frequency offset %ld Hz, ping sent to answer received %ld us (includes the other "
            "board's deliberate 2 to 3 ms wait; answer on air %lu us)",
            label, st->offset / st->replies, st->round_trip_us / st->replies,
            (unsigned long)otc_radio_airtime_us(PING_BYTES));
}

void bu_test_ping(void)
{
    if (!ensure_started()) {
        return;
    }
    int dbm = bu_arg(1, 0);
    int count = bu_arg(2, 200);
    if (!bu_check(dbm >= OTC_RADIO_POWER_MIN_DBM && dbm <= OTC_RADIO_POWER_MAX_DBM && count >= 1 &&
                      count <= 5000, "arguments", "ping [dBm %d..%d] [count 1..5000]",
                  OTC_RADIO_POWER_MIN_DBM, OTC_RADIO_POWER_MAX_DBM)) {
        return;
    }
    if (board.set_antenna != NULL) {
        board.set_antenna(0);
    }
    int noise = noise_floor();
    bu_info("%d pings at %+d dBm on 921.5 MHz. The other board must be running 'pong'.", count, dbm);
    ping_stats_t st;
    if (otc_radio_set_power(&radio, dbm) == OTC_RADIO_OK && run_pings(count, &st)) {
        report_pings("ping", &st, noise);
    }
    otc_radio_set_power(&radio, otc_radio_default_config().power_dbm);
}

void bu_test_antenna(void)
{
    if (!ensure_started()) {
        return;
    }
    if (board.set_antenna == NULL) {
        bu_skip("this board has no antenna switch");
        return;
    }
    int dbm = bu_arg(1, 0);
    if (!bu_check(dbm >= OTC_RADIO_POWER_MIN_DBM && dbm <= OTC_RADIO_POWER_MAX_DBM, "arguments",
                  "ant [dBm %d..%d]", OTC_RADIO_POWER_MIN_DBM, OTC_RADIO_POWER_MAX_DBM)) {
        return;
    }
    bu_info("60 pings on antenna A, then 60 on antenna B. The other board must be running 'pong'.");
    otc_radio_set_power(&radio, dbm);
    int heard[2] = {0, 0};
    for (int ant = 0; ant < 2; ant++) {
        board.set_antenna(ant);
        bu_delay_ms(5);
        int noise = noise_floor();
        ping_stats_t st;
        if (!run_pings(60, &st)) {
            break;
        }
        report_pings(ant == 0 ? "antenna A" : "antenna B", &st, noise);
        heard[ant] = st.replies ? (int)(st.rssi_here / st.replies) : -200;
    }
    board.set_antenna(0);
    otc_radio_set_power(&radio, otc_radio_default_config().power_dbm);
    if (heard[0] > -200 && heard[1] > -200) {
        bu_info("A is %+d dB against B. Now unplug one antenna and run again: that side should "
                "drop by 20 dB or more, which proves the switch really selects.", heard[0] - heard[1]);
    }
}
