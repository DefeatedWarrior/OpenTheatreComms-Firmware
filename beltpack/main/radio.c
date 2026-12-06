#include "radio.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "device.h"
#include "driver/gpio.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "otc/board_beltpack.h"
#include "otc/cell.h"
#include "otc/esp_frame_timer.h"
#include "otc/esp_radio_hal.h"
#include "otc/hop.h"
#include "otc/pair.h"
#include "otc/radio.h"
#include "otc/vbase.h"

#define TAG "radio"

#define RADIO_PRIORITY 23 /* above audio (20) and everything else */
#define RADIO_CORE 0
#define RADIO_STACK_BYTES 6144

/* --- Timing of the LR2021, measured on a beltpack (DECISIONS.md, 2026-12-05). --- */
/* Start the slow half of an operation (frequency, packet, FIFO over SPI) this long ahead. From
 * scratch it is six SPI commands, up to 380 us at 12 MHz; usually it is only the ones that
 * change (lr_clean below), up to 240 us for a send and 35 us for a listen. */
#define PREP_LEAD_US 650
/* From the moment to send to the first bit on air: the SetTx command, the chip's start from
 * standby and its power ramp. Measured with two packs (DECISIONS.md, 2026-12-05): at 220 their
 * packets reached the test base 80 us early, twice a 40 us error (once in the beacon they align
 * to, once in their own packet). Only this can be that far out: the interrupt below cannot come
 * before the packet's sync word and header are in. The chip says it has finished about 255 us
 * after the moment to send plus the airtime. */
#define TX_START_US 180
/* From the moment to listen to the receiver listening: the SetRx command (35 us), then about
 * 120 us to start. Early only costs a little listening; late misses the 16-bit preamble. */
#define RX_START_US 160
/* From the end of the sync word on air to our timestamp of the chip's interrupt, which comes
 * once the 16-bit header is in as well (8 us), plus the chip's latency and ours. Not measured
 * on its own: two packs show only its sum with TX_START_US. */
#define SYNC_IRQ_US 10
/* Later than this for a transmission and it would run into the next pack's slot: skip it.
 * Below the base's 40 us receive guard. */
#define TX_LATE_MAX_US 30
/* Allowance past a packet's expected end for the chip to say it has finished. */
#define DONE_MARGIN_US 300
/* SPI clock for the radio. The bring-up app's radio test found 16 MHz clean on both packs
 * tested (no wrong reads in 100 at 8, 12 and 16 MHz); 12 MHz keeps a step in hand. */
#define RADIO_SPI_HZ 12000000
/* After this many failed commands in a row, start the radio again from reset. */
#define RESTART_AFTER_ERRORS 20


static StackType_t task_stack[RADIO_STACK_BYTES / sizeof(StackType_t)];
static StaticTask_t task_tcb;
static TaskHandle_t task_handle;

typedef enum {
    CMD_BACKEND,
    CMD_TALK,
    CMD_KEYS,
    CMD_BATTERY,
    CMD_LEVELS,
    CMD_SAY,
    CMD_PAIR,      /* a: 1 start with the public key in data, 0 stop */
    CMD_PAIR_OPEN, /* virtual or test base: pairing mode for a frames (0 closes), its name in data */
} radio_cmd_kind_t;
typedef struct {
    radio_cmd_kind_t kind;
    int32_t a, b, c;
    uint8_t type, len; /* CMD_SAY: a control message for the virtual or test base to send */
    uint8_t data[OTC_PAIR_PUB_BYTES];
} radio_cmd_t;
_Static_assert(OTC_NAME_MAX_BYTES <= OTC_PAIR_PUB_BYTES, "a name fits a command");
static StaticQueue_t cmd_storage;
#define CMD_QUEUE 8
static uint8_t cmd_buffer[CMD_QUEUE * sizeof(radio_cmd_t)];
static QueueHandle_t cmd_queue;

static otc_pack_link_t plink;
static radio_status_t status; /* the task's own copy; published under the lock */
static radio_status_t published;
static portMUX_TYPE status_lock = portMUX_INITIALIZER_UNLOCKED;
static const otc_band_t band = {
    .first_hz = OTC_BAND_DEFAULT_FIRST_HZ, .step_hz = OTC_BAND_DEFAULT_STEP_HZ, .count = OTC_BAND_DEFAULT_COUNT};

/* ================= The LR2021 ================= */

static otc_lr20xx_hal_t hal;
static otc_radio_t lr;
static bool hal_ok, lr_ok;
static uint32_t errors_in_a_row;
/* True while the chip is known to be in standby with both FIFOs empty, no interrupt flag
 * pending, and the frequency and packet length it was last given. The next operation then
 * sends only what changes: at most the frequency (once a frame), the packet length and the
 * packet itself, instead of six transactions. An operation that ends any other way, or a
 * command that fails, clears it, and the next operation starts from scratch. */
static bool lr_clean;
static uint32_t op_errors; /* status.radio_errors when the operation began */
static uint32_t send_at;   /* when SetTx (or SetRx) went out */
static uint8_t rx_buf[OTC_PKT_MAX_BYTES + 8];

/* DIO6: the chip's interrupt line, high while any enabled flag is pending. The first rising
 * edge after the task arms it is timestamped here, in internal RAM. */
static volatile bool irq_flag;
static volatile uint32_t irq_at_us;

static IRAM_ATTR void dio6_isr(void *arg)
{
    (void)arg;
    if (!irq_flag) {
        irq_at_us = otc_esp_ftimer_now();
        irq_flag = true;
    }
    otc_esp_ftimer_wake_from_isr();
}

static void lr_error(int err)
{
    if (err != OTC_RADIO_OK) {
        status.radio_errors++;
        errors_in_a_row++;
        lr_clean = false;
    } else {
        errors_in_a_row = 0;
    }
}

static bool lr_start(void)
{
    if (!hal_ok) {
        const otc_lr20xx_hal_config_t pins = {
            .host = SPI2_HOST,
            .gpio_sck = BP_GPIO_LR_SCK,
            .gpio_mosi = BP_GPIO_LR_MOSI,
            .gpio_miso = BP_GPIO_LR_MISO,
            .gpio_nss = BP_GPIO_LR_NSS,
            .gpio_busy = BP_GPIO_LR_BUSY,
            .gpio_nreset = BP_GPIO_LR_NRESET,
            .spi_hz = RADIO_SPI_HZ,
            .init_bus = true,
        };
        if (otc_lr20xx_hal_init(&hal, &pins) != ESP_OK) {
            return false;
        }
        const gpio_config_t irq = {
            .pin_bit_mask = BIT64(BP_GPIO_LR_DIO6), .mode = GPIO_MODE_INPUT, .intr_type = GPIO_INTR_POSEDGE};
        gpio_config(&irq);
        esp_err_t e = gpio_install_isr_service(ESP_INTR_FLAG_IRAM | ESP_INTR_FLAG_LEVEL3);
        if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) { /* INVALID_STATE: already installed */
            return false;
        }
        gpio_isr_handler_add(BP_GPIO_LR_DIO6, dio6_isr, NULL);
        hal_ok = true;
    }
    otc_radio_config_t cfg = otc_radio_default_config(); /* +10 dBm until Will says otherwise */
    cfg.max_payload = OTC_PKT_MAX_BYTES;
    lr_ok = otc_radio_start(&lr, &hal, &cfg, NULL) == OTC_RADIO_OK;
    lr_clean = false;
    errors_in_a_row = 0;
    return lr_ok;
}

static void lr_prepare(const otc_radio_op_t *op)
{
    op_errors = status.radio_errors;
    gpio_set_level(BP_GPIO_ANT_SWITCH, op->antenna == 0); /* high = antenna A */
    uint32_t freq = otc_band_freq_hz(&band, op->channel);
    bool fresh = !lr_clean;
    int err = fresh ? otc_radio_reset_fifos(&lr) : OTC_RADIO_OK; /* also resends the length */
    if (err == OTC_RADIO_OK && (fresh || freq != lr.cfg.freq_hz)) {
        err = otc_radio_set_frequency(&lr, freq);
    }
    if (err == OTC_RADIO_OK) {
        err = op->kind == OTC_OP_TX ? otc_radio_stage_send(&lr, op->data, op->len) : otc_radio_stage_listen(&lr);
    }
    if (err == OTC_RADIO_OK && fresh) {
        uint32_t flags;
        err = otc_radio_irq(&lr, &flags); /* nothing stale left to raise the line */
    }
    irq_flag = false;
    lr_error(err);
    lr_clean = false; /* until the operation ends normally */
}

/* The operation ended normally: the chip is back in standby with nothing left behind. */
static void lr_ended_cleanly(void)
{
    lr_clean = status.radio_errors == op_errors;
}

/* After a standby, wait for the chip to finish it (BUSY low), at most 200 us. */
static void lr_wait_idle(void)
{
    uint32_t start = otc_esp_ftimer_now();
    while (otc_lr20xx_hal_busy(&hal) && otc_esp_ftimer_now() - start < 200u) {
    }
}

static void lr_go(const otc_radio_op_t *op)
{
    send_at = otc_esp_ftimer_now();
    lr_error(op->kind == OTC_OP_TX ? otc_radio_start_send(&lr) : otc_radio_start_listen(&lr, 0));
}

/* Wait for the chip to finish what it started, reading its flags each time the line rises. */
static uint32_t lr_wait_flags(uint32_t until_us, uint32_t want)
{
    uint32_t seen = 0;
    for (int round = 0; round < 4; round++) {
        if (!otc_esp_ftimer_wait_flag(until_us, &irq_flag)) {
            break;
        }
        irq_flag = false; /* before reading, so a flag raised after the read raises it again */
        uint32_t flags = 0;
        lr_error(otc_radio_irq(&lr, &flags));
        seen |= flags;
        if (seen & want) {
            break;
        }
    }
    return seen;
}

static void lr_finish(const otc_radio_op_t *op, uint32_t started_us, otc_radio_result_t *res)
{
    if (op->kind == OTC_OP_TX) {
        uint32_t flags =
            lr_wait_flags(started_us + TX_START_US + otc_radio_airtime_us(op->len) + DONE_MARGIN_US, OTC_RADIO_IRQ_TX_DONE);
        if (!(flags & OTC_RADIO_IRQ_TX_DONE)) {
            status.irq_timeouts++;
            lr_error(otc_radio_standby(&lr));
            return; /* the next operation starts from scratch */
        }
        lr_ended_cleanly(); /* the chip fell back to standby; the flags were read */
        /* How much longer than its airtime the send took: the chip's start-up and ramps. */
        int32_t over = (int32_t)(irq_at_us - send_at) - (int32_t)otc_radio_airtime_us(op->len);
        int16_t o = (int16_t)(over < INT16_MIN ? INT16_MIN : over > INT16_MAX ? INT16_MAX : over);
        if (status.tx_overhead_n == 0 || o < status.tx_overhead_us[0]) {
            status.tx_overhead_us[0] = o;
        }
        if (status.tx_overhead_n == 0 || o > status.tx_overhead_us[1]) {
            status.tx_overhead_us[1] = o;
        }
        status.tx_overhead_n++;
        return; /* DONE either way: the link only needs to know whether it was attempted */
    }
    /* Listen until the window closes, or until the chip hears a sync word. */
    if (!otc_esp_ftimer_wait_flag(op->until_us + SYNC_IRQ_US, &irq_flag)) {
        lr_error(otc_radio_standby(&lr));
        lr_wait_idle();
        if (irq_flag || gpio_get_level(BP_GPIO_LR_DIO6)) {
            uint32_t flags;
            lr_error(otc_radio_irq(&lr, &flags)); /* anything that came in just as it stopped is dropped */
            irq_flag = false;
            return; /* part of a packet may be in the FIFO: the next operation starts from scratch */
        }
        lr_ended_cleanly(); /* nothing heard, nothing pending: the usual empty window */
        return;
    }
    uint32_t sync_us = irq_at_us - SYNC_IRQ_US;
    const uint32_t end_mask =
        OTC_RADIO_IRQ_RX_DONE | OTC_RADIO_IRQ_CRC_ERROR | OTC_RADIO_IRQ_LEN_ERROR | OTC_RADIO_IRQ_TIMEOUT;
    /* The flag is set: lr_wait_flags reads the chip at once, then waits for the end. */
    uint32_t flags = lr_wait_flags(sync_us + otc_radio_airtime_us(OTC_PKT_MAX_BYTES) + DONE_MARGIN_US, end_mask);
    res->sync_us = sync_us;
    if ((flags & OTC_RADIO_IRQ_RX_DONE) && !(flags & (OTC_RADIO_IRQ_CRC_ERROR | OTC_RADIO_IRQ_LEN_ERROR))) {
        uint16_t len = 0;
        otc_radio_rx_info_t info = {0};
        int err = otc_radio_read(&lr, rx_buf, sizeof rx_buf, &len, &info);
        lr_error(err);
        res->rssi_dbm = info.rssi_dbm;
        if (err == OTC_RADIO_OK && len <= OTC_PKT_MAX_BYTES) {
            res->kind = OTC_RES_RX_OK;
            res->data = rx_buf;
            res->len = (uint8_t)len;
            lr_ended_cleanly(); /* the packet was read out, and the chip fell back to standby */
        } else {
            res->kind = OTC_RES_RX_BAD;
        }
        return;
    }
    res->kind = OTC_RES_RX_BAD;
    if (!(flags & end_mask)) {
        status.irq_timeouts++;
        lr_error(otc_radio_standby(&lr));
    }
}

/* ================= The virtual base station ================= */

static otc_vbase_t vb;
static struct {
    otc_cell_t cell;
    /* each slot's audio this frame, for the test mix */
    uint16_t echo_seq[OTC_MAX_SLOTS];
    uint8_t pack_id[OTC_MAX_SLOTS], keys[OTC_MAX_SLOTS], calls[OTC_MAX_SLOTS];
    /* who talks on each key's channel, and what the packs were last told */
    uint8_t talkers[4], talkers_sent[4];
    /* a control message from the console, waiting to be sent */
    bool say_pending;
    uint8_t say_type, say_len, say[OTC_NAME_MAX_BYTES];
    uint8_t echo_len[OTC_MAX_SLOTS];
    uint8_t echo[OTC_MAX_SLOTS][OTC_AUDIO_MAX_BYTES];
} v;

static void v_on_uplink(void *ctx, uint32_t frame, uint8_t slot, const otc_uplink_t *u, int16_t rssi)
{
    (void)ctx;
    (void)slot;
    (void)rssi;
    status.v_uplinks++;
    if (slot >= OTC_MAX_SLOTS) {
        return;
    }
    v.echo_seq[slot] = (uint16_t)frame;
    v.pack_id[slot] = u->pack_id;
    v.keys[slot] = u->key_mask;
    v.calls[slot] = u->call_mask;
    for (int k = 0; k < 4; k++) {
        bool on = u->key_mask & (1u << k);
        if (on && v.talkers[k] == 0) {
            v.talkers[k] = u->pack_id; /* the first to start talking */
        } else if (!on && v.talkers[k] == u->pack_id) {
            v.talkers[k] = 0;
        }
    }
    v.echo_len[slot] = u->audio != NULL ? u->audio_len : 0;
    if (v.echo_len[slot] > 0) {
        memcpy(v.echo[slot], u->audio, v.echo_len[slot]);
    }
}

static void v_on_uplink_lost(void *ctx, uint32_t frame, uint8_t slot, uint8_t pack_id)
{
    (void)ctx;
    (void)frame;
    (void)slot;
    (void)pack_id;
    status.v_uplinks_lost++;
}

/* The test mix, not the real mixer: each pack hears the first other pack talking this frame;
 * a pack talking with nobody else talking hears itself, so one pack alone can check the path.
 * Calls and talk lights work the same way: a pack calling on key n is a call to every pack
 * (itself included) flashing key n, and a key talking lights key n's activity everywhere. */
static void v_fill_downlink(void *ctx, uint32_t frame, uint8_t slot, otc_downlink_t *d)
{
    (void)ctx;
    int pick = -1;
    for (int i = 0; i < OTC_MAX_SLOTS; i++) {
        if (v.echo_seq[i] == (uint16_t)frame && v.echo_len[i] > 0 && (pick < 0 || pick == slot)) {
            pick = i;
        }
    }
    if (pick >= 0) {
        d->audio = v.echo[pick];
        d->audio_len = v.echo_len[pick];
    }
    for (int i = 0; i < OTC_MAX_SLOTS; i++) {
        if (v.echo_seq[i] != (uint16_t)frame) {
            continue; /* not heard this frame */
        }
        d->activity |= v.keys[i];
        if (v.calls[i] && !d->call) {
            d->call = true;
            d->caller_id = v.pack_id[i];
            d->call_keys = v.calls[i];
        }
    }
}

static void v_on_join(void *ctx, uint8_t slot, uint8_t pack_id, const uint8_t uid[OTC_UID_BYTES])
{
    (void)ctx;
    (void)slot;
    (void)pack_id;
    (void)uid;
    status.v_joins++;
}

static radio_backend_t backend; /* defined with the task below */

/* Pairing for the virtual and test base (a test aid). The radio task hands the pack's public
 * key over (v_on_pair_request), a worker on core 0 below everything else does the X25519,
 * prints the code and leaves the answer for the radio task to give the cell (base_extras).
 * One pack at a time. The worker and its stack are made on first use: never in a show. */
typedef enum { PJ_IDLE, PJ_KEYS, PJ_ASKED, PJ_READY } pair_job_state_t;
static struct {
    volatile pair_job_state_t state;
    TaskHandle_t task;
    uint32_t frames; /* PJ_KEYS: how long to open for, once the key pair is made */
    uint8_t slot, uid[OTC_UID_BYTES], pack_pub[OTC_PAIR_PUB_BYTES];
    uint8_t priv[OTC_X25519_BYTES], pub[OTC_X25519_BYTES]; /* this window's key pair */
    uint8_t answer[OTC_PAIR_ANSWER_LEN];
} pj;


static void pair_worker(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        if (pj.state == PJ_KEYS) {
            esp_fill_random(pj.priv, sizeof pj.priv);
            int64_t t0 = esp_timer_get_time();
            otc_x25519_public(pj.pub, pj.priv);
            printf("pairing: key pair made in %lld ms\n", (long long)(esp_timer_get_time() - t0) / 1000);
            pj.state = PJ_IDLE;
            radio_cmd_t cmd = {.kind = CMD_PAIR_OPEN, .a = (int32_t)pj.frames};
            const char *name = backend == RADIO_BACKEND_VIRTUAL ? "Virtual" : device_name();
            cmd.len = (uint8_t)strnlen(name[0] ? name : "Test base", OTC_NAME_MAX_BYTES);
            memcpy(cmd.data, name[0] ? name : "Test base", cmd.len);
            if (xQueueSend(cmd_queue, &cmd, pdMS_TO_TICKS(500)) != pdTRUE) {
                printf("pairing: radio busy, try again\n");
            }
            continue;
        }
        if (pj.state != PJ_ASKED) {
            continue;
        }
        uint8_t shared[OTC_X25519_BYTES], pair_key[OTC_KEY_BYTES], net_key[OTC_KEY_BYTES];
        uint16_t code, net_id;
        int64_t t0 = esp_timer_get_time();
        otc_x25519(shared, pj.priv, pj.pack_pub);
        bool ok = otc_pair_derive(shared, pj.pub, pj.pack_pub, pair_key, &code);
        int64_t ms = (esp_timer_get_time() - t0) / 1000;
        device_net(&net_id, net_key); /* the network this base serves */
        if (ok) {
            otc_pair_answer_make(pj.answer, pj.pub, pair_key, net_key, net_id, pj.uid);
        }
        memset(shared, 0, sizeof shared);
        memset(pair_key, 0, sizeof pair_key);
        memset(net_key, 0, sizeof net_key);
        if (!ok) {
            printf("pairing: pack %02x%02x%02x sent a bad key; ignored\n", pj.uid[3], pj.uid[4], pj.uid[5]);
            pj.state = PJ_IDLE;
            continue;
        }
        printf("\npairing: pack %02x:%02x:%02x:%02x:%02x:%02x shows code %04u? (worked out in %lld ms)\n", pj.uid[0],
               pj.uid[1], pj.uid[2], pj.uid[3], pj.uid[4], pj.uid[5], code, (long long)ms);
        pj.state = PJ_READY;
    }
}

/* Radio task: a pack in a pairing slot sent its key. */
static void v_on_pair_request(void *ctx, uint8_t slot, uint8_t pack_id, const uint8_t uid[OTC_UID_BYTES],
                              const uint8_t pub[OTC_PAIR_PUB_BYTES])
{
    (void)ctx;
    (void)pack_id;
    if (pj.state != PJ_IDLE || pj.task == NULL) {
        return; /* busy with another: this one's slot runs out and it tries again */
    }
    pj.slot = slot;
    memcpy(pj.uid, uid, OTC_UID_BYTES);
    memcpy(pj.pack_pub, pub, OTC_PAIR_PUB_BYTES);
    pj.state = PJ_ASKED;
    xTaskNotifyGive(pj.task);
}

/* Where a pack's packet arrived against where the base expected it (its window opens rx_guard
 * early). Positive is late. Twice the error in the packs' send timing (TX_START_US) shows here:
 * once in the beacon they align to, once in their own packet. */
static void base_arrival(const otc_radio_op_t *op, const otc_radio_result_t *res)
{
    int32_t d = (int32_t)(res->sync_us - (op->at_us + v.cell.cfg.rx_guard_us + v.cell.cfg.sync_offset_us));
    int16_t a = (int16_t)(d < INT16_MIN ? INT16_MIN : d > INT16_MAX ? INT16_MAX : d);
    if (status.v_arrivals == 0 || a < status.v_arrival_us[0]) {
        status.v_arrival_us[0] = a;
    }
    if (status.v_arrivals == 0 || a > status.v_arrival_us[1]) {
        status.v_arrival_us[1] = a;
    }
    status.v_arrival_us[2] = a;
    status.v_arrivals++;
}

/* Between radio operations: the virtual or test base's own control messages to the pack
 * (the first pack, for the test base). Retried until the link takes them. */
static void base_extras(void)
{
    if (pj.state == PJ_READY) {
        otc_cell_pair_answer(&v.cell, pj.slot, pj.answer); /* false if the pack gave up: fine */
        pj.state = PJ_IDLE;
    }
    uint8_t pid = backend == RADIO_BACKEND_VIRTUAL ? plink.pack_id : v.pack_id[0];
    if (pid == OTC_PACK_ID_NONE) {
        return;
    }
    if (v.say_pending) {
        if (otc_cell_send_ctrl(&v.cell, pid, v.say_type, v.say, v.say_len)) {
            v.say_pending = false;
        }
    } else if (memcmp(v.talkers, v.talkers_sent, sizeof v.talkers) != 0 &&
               otc_cell_send_ctrl(&v.cell, pid, OTC_CTRL_TALKERS, v.talkers, sizeof v.talkers)) {
        memcpy(v.talkers_sent, v.talkers, sizeof v.talkers);
    }
}

static void cell_start(uint32_t start_us)
{
    otc_cell_config_t cfg = otc_cell_default_config();
    device_net(&cfg.net_id, cfg.key); /* the test base serves the pack's own network */
    cfg.cell_id = 1;
    const otc_cell_hooks_t hooks = {.on_uplink = v_on_uplink,
                                    .on_uplink_lost = v_on_uplink_lost,
                                    .fill_downlink = v_fill_downlink,
                                    .on_join = v_on_join,
                                    .on_pair_request = v_on_pair_request};
    otc_cell_init(&v.cell, &cfg, &hooks, start_us, esp_random() & 0xffffff);
}

static void v_start(int32_t ppm, uint32_t loss_pct)
{
    memset(&v, 0, sizeof v);
    /* Its clock has nothing to do with ours. */
    otc_vbase_init(&vb, &v.cell, otc_esp_ftimer_now(), esp_random(), ppm, loss_pct, esp_random());
    cell_start(otc_vbase_base_time(&vb, otc_esp_ftimer_now()) + 20000);
}

static void v_go(const otc_radio_op_t *op)
{
    uint32_t now = otc_esp_ftimer_now();
    if (op->kind == OTC_OP_TX) {
        otc_vbase_sent(&vb, op, now + TX_START_US);
    } else {
        otc_vbase_opened(&vb, now + RX_START_US);
    }
}

static void v_finish(const otc_radio_op_t *op, uint32_t started_us, otc_radio_result_t *res)
{
    if (op->kind == OTC_OP_TX) {
        otc_esp_ftimer_wait_until(started_us + TX_START_US + otc_vbase_airtime_us(op->len));
        return;
    }
    if (otc_vbase_hear(&vb, op, res)) {
        /* as long as the packet takes on air */
        otc_esp_ftimer_wait_until(res->sync_us - OTC_VBASE_SYNC_US + otc_vbase_airtime_us(res->len));
    } else {
        otc_esp_ftimer_wait_until(op->until_us);
    }
}

/* ================= The task ================= */

static radio_backend_t backend = RADIO_BACKEND_LR2021;

static void hook_fill_uplink(void *ctx, uint32_t frame, otc_uplink_t *u)
{
    (void)ctx;
    (void)frame;
    static uint8_t audio[OTC_AUDIO_MAX_BYTES];
    uint8_t len = 0;
    bool have = audio_take_uplink(audio, &len); /* taken even when not talking: stays fresh */
    u->key_mask = status.talk_mask;
    u->call_mask = status.call_mask;
    u->reply = status.reply;
    u->battery_pct = status.battery_pct;
    u->charging = status.charging;
    if (have && (status.talk_mask != 0 || status.reply)) {
        u->audio = audio;
        u->audio_len = len;
    }
}

static void hook_on_downlink(void *ctx, uint32_t frame, const otc_downlink_t *d)
{
    (void)ctx;
    (void)frame;
    if (!audio_put_downlink(d->seq, d->audio, d->audio != NULL ? d->audio_len : 0)) {
        status.down_queue_full++;
    }
    status.called = d->call;
    status.caller_id = d->caller_id;
    status.call_keys = d->call_keys;
    status.activity = d->activity;
    status.downlinks_heard++;
}

static void hook_on_downlink_lost(void *ctx, uint32_t frame)
{
    (void)ctx;
    (void)frame; /* the playout buffer notices the gap and recovers or conceals it */
}

static void hook_on_ctrl(void *ctx, const otc_ctrl_block_t *b)
{
    (void)ctx;
    status.ctrl_received++;
    status.ctrl_last_type = b->type;
    if (b->type == OTC_CTRL_NAME && b->len <= OTC_NAME_MAX_BYTES) {
        for (int i = 0; i < b->len; i++) {
            uint8_t c = b->data[i];
            status.name[i] = (char)(c >= 0x20 && c < 0x7f ? c : '?');
        }
        status.name[b->len] = '\0';
    } else if (b->type == OTC_CTRL_TALK_OFF && b->len >= 1) {
        status.talk_off_keys = b->data[0] & 0x0f;
        status.talk_off_count++;
    } else if (b->type == OTC_CTRL_TALKERS && b->len == 4) {
        memcpy(status.talkers, b->data, 4);
    } else if (b->type == OTC_CTRL_KEY_PROFILE) {
        otc_key_profile_t keys[OTC_NUM_KEYS];
        if (otc_key_profile_decode(keys, b->data, b->len)) {
            memcpy(status.key_profile, b->data, OTC_KEY_PROFILE_BYTES);
            status.key_profile_count++;
        }
    }
    if (b->type == OTC_CTRL_LEVELS && b->len == 4) {
        for (int i = 0; i < 4; i++) {
            status.base_levels[i] = b->data[i] > 15 ? 15 : b->data[i];
        }
        status.base_levels_count++;
    }
}

static void hook_on_pair_answer(void *ctx, uint16_t net_id, const uint8_t answer[OTC_PAIR_ANSWER_LEN])
{
    (void)ctx;
    status.pair_net_id = net_id;
    memcpy(status.pair_answer, answer, OTC_PAIR_ANSWER_LEN);
    status.pair_answers++;
}

static uint32_t hook_random(void *ctx)
{
    (void)ctx;
    return esp_random();
}

static void link_start(void)
{
    otc_pack_link_config_t cfg = otc_pack_link_default_config();
    device_net(&cfg.net_id, cfg.key);
    esp_efuse_mac_get_default(cfg.uid);
    const otc_pack_link_hooks_t hooks = {.fill_uplink = hook_fill_uplink,
                                         .on_downlink = hook_on_downlink,
                                         .on_downlink_lost = hook_on_downlink_lost,
                                         .on_ctrl = hook_on_ctrl,
                                         .random = hook_random,
                                         .on_pair_answer = hook_on_pair_answer};
    otc_pack_link_init(&plink, &cfg, &hooks);
}

/* One operation, on time. */
static void run_op(const otc_radio_op_t *op, otc_radio_result_t *res)
{
    memset(res, 0, sizeof *res);
    res->kind = OTC_RES_DONE;
    bool real = backend != RADIO_BACKEND_VIRTUAL;
    /* The slow half ahead of time. If the moment is already close, start it at once. */
    if ((int32_t)(op->at_us - otc_esp_ftimer_now()) > PREP_LEAD_US) {
        otc_esp_ftimer_wait_until(op->at_us - PREP_LEAD_US);
    }
    if (real) {
        uint32_t t0 = otc_esp_ftimer_now();
        lr_prepare(op);
        uint32_t took = otc_esp_ftimer_now() - t0;
        uint16_t *longest = &status.prep_max_us[op->kind == OTC_OP_TX ? 0 : 1];
        if (took > *longest) {
            *longest = (uint16_t)(took > UINT16_MAX ? UINT16_MAX : took);
        }
    }
    uint32_t lead = op->kind == OTC_OP_TX ? TX_START_US : RX_START_US;
    int32_t late = otc_esp_ftimer_wait_until(op->at_us - lead);
    uint32_t started = op->at_us - lead + (uint32_t)late;
    bool scan = op->kind == OTC_OP_RX && (int32_t)(op->until_us - op->at_us) > 20000;
    if (!scan && late > status.late_max_us) {
        status.late_max_us = late;
    }
    if ((op->kind == OTC_OP_TX && late > TX_LATE_MAX_US) ||
        (op->kind == OTC_OP_RX && (int32_t)(started + lead - op->until_us) >= 0)) {
        status.late_over++;
        status.late_over_tx += op->kind == OTC_OP_TX;
        res->kind = OTC_RES_SKIPPED;
        if (real) {
            lr_error(otc_radio_standby(&lr));
        }
        return;
    }
    if (real) {
        lr_go(op);
        lr_finish(op, started, res);
    } else {
        v_go(op);
        v_finish(op, started, res);
    }
}

static void publish(void)
{
    status.backend = backend;
    status.radio_ok = backend == RADIO_BACKEND_VIRTUAL || (backend != RADIO_BACKEND_OFF && lr_ok);
    status.state = plink.state;
    status.pack_id = plink.pack_id;
    status.slot = plink.slot;
    status.cell_id = plink.cell_id;
    status.antenna = otc_pack_link_antenna(&plink);
    status.rssi_dbm[0] = (int16_t)(plink.ant_rssi_q4[0] / 16);
    status.rssi_dbm[1] = (int16_t)(plink.ant_rssi_q4[1] / 16);
    status.loss = otc_pack_link_loss(&plink);
    status.link = plink.stats;
    status.pairing = plink.pairing;
    memcpy(status.pair_name, plink.pair_name, sizeof status.pair_name);
    status.v_pair_open = (backend == RADIO_BACKEND_VIRTUAL || backend == RADIO_BACKEND_BASE) &&
                         otc_cell_pair_is_open(&v.cell);
    taskENTER_CRITICAL(&status_lock);
    published = status;
    taskEXIT_CRITICAL(&status_lock);
}

/* Start the link (or, as a test base, the cell) afresh. */
static void role_start(void)
{
    if (backend == RADIO_BACKEND_BASE) {
        memset(&v, 0, sizeof v);
        cell_start(otc_esp_ftimer_now() + 20000);
    } else {
        link_start();
    }
}

/* The listen levels go to the base as a control message, again after every (re)join. */
static bool levels_pending;

static void send_levels(void)
{
    static otc_link_state_t was = OTC_LINK_SCAN;
    if (plink.state == OTC_LINK_CONNECTED && was != OTC_LINK_CONNECTED) {
        levels_pending = true;
    }
    was = plink.state;
    if (levels_pending && plink.state == OTC_LINK_CONNECTED &&
        otc_pack_link_send_ctrl(&plink, OTC_CTRL_LEVELS, status.levels, sizeof status.levels)) {
        levels_pending = false;
    }
}

static void handle(const radio_cmd_t *cmd)
{
    switch (cmd->kind) {
    case CMD_TALK:
        status.talk_mask = (uint8_t)(cmd->a & 0x0f);
        break;
    case CMD_KEYS:
        status.talk_mask = (uint8_t)(cmd->a & 0x0f);
        status.call_mask = (uint8_t)(cmd->b & 0x0f);
        status.reply = cmd->c != 0;
        break;
    case CMD_BATTERY:
        status.battery_pct = (uint8_t)cmd->a;
        status.charging = cmd->b != 0;
        break;
    case CMD_SAY:
        v.say_type = cmd->type;
        v.say_len = cmd->len;
        memcpy(v.say, cmd->data, sizeof v.say);
        v.say_pending = true;
        break;
    case CMD_PAIR:
        if (cmd->a) {
            otc_pack_link_pair_start(&plink, cmd->data);
        } else {
            link_start(); /* afresh, on the network device_net() now gives */
        }
        break;
    case CMD_PAIR_OPEN:
        if (cmd->a > 0) {
            char name[OTC_NAME_MAX_BYTES + 1];
            memcpy(name, cmd->data, cmd->len);
            name[cmd->len] = '\0';
            otc_cell_pair_open(&v.cell, (uint32_t)cmd->a, name);
        } else {
            otc_cell_pair_close(&v.cell);
        }
        break;
    case CMD_LEVELS:
        for (int i = 0; i < 4; i++) {
            status.levels[i] = (uint8_t)((cmd->a >> (4 * i)) & 0x0f);
        }
        levels_pending = true;
        break;
    case CMD_BACKEND: {
        radio_status_t keep = status;
        memset(&status, 0, sizeof status);
        status.talk_mask = keep.talk_mask;
        status.call_mask = keep.call_mask;
        status.reply = keep.reply;
        status.battery_pct = keep.battery_pct;
        status.charging = keep.charging;
        memcpy(status.levels, keep.levels, sizeof status.levels);
        /* Counters the UI task compares: a reset would look like a new message. */
        status.base_levels_count = keep.base_levels_count;
        memcpy(status.base_levels, keep.base_levels, sizeof status.base_levels);
        status.talk_off_count = keep.talk_off_count;
        status.talk_off_keys = keep.talk_off_keys;
        status.key_profile_count = keep.key_profile_count;
        memcpy(status.key_profile, keep.key_profile, sizeof status.key_profile);
        levels_pending = true;
        status.pair_answers = keep.pair_answers; /* compared by the UI task too */
        pj.state = PJ_IDLE;
        backend = (radio_backend_t)cmd->a;
        if (lr_ok) {
            otc_radio_standby(&lr);
        }
        lr_clean = false;
        role_start();
        if (backend == RADIO_BACKEND_VIRTUAL) {
            v_start(cmd->b, (uint32_t)cmd->c);
        }
        break;
    }
    }
}

/* Counts the radio task's loops, for the watchdog (device_watch_poll). */
static volatile uint32_t heartbeat;

static void radio_task(void *arg)
{
    (void)arg;
    ESP_ERROR_CHECK(otc_esp_ftimer_start());
    role_start();
    bool told = false;
    bool answered_seen = false;
    uint32_t ops = 0;
    for (;;) {
        heartbeat++;
        radio_cmd_t cmd;
        bool handled = false;
        while (xQueueReceive(cmd_queue, &cmd, 0) == pdTRUE) {
            handle(&cmd);
            handled = true;
        }
        if (handled) {
            publish(); /* so a status read straight after a command sees it */
        }
        if (backend == RADIO_BACKEND_OFF) {
            publish();
            /* Not forever: the loop's heartbeat tells the watchdog the task is alive. */
            if (xQueueReceive(cmd_queue, &cmd, pdMS_TO_TICKS(500)) == pdTRUE) {
                handle(&cmd);
            }
            continue;
        }
        bool uses_lr = backend == RADIO_BACKEND_LR2021 || backend == RADIO_BACKEND_BASE;
        if (uses_lr && (!lr_ok || errors_in_a_row >= RESTART_AFTER_ERRORS)) {
            if (lr_ok) {
                status.radio_restarts++;
            }
            if (!lr_start()) {
                if (!told) {
                    ESP_LOGW(TAG, "LR2021 not answering; trying again every 2 s (or 'radio sim' for a virtual base)");
                    told = true;
                }
                publish();
                if (xQueueReceive(cmd_queue, &cmd, pdMS_TO_TICKS(2000)) == pdTRUE) {
                    handle(&cmd);
                }
                continue;
            }
            ESP_LOGI(TAG, "LR2021 started");
            told = false;
            role_start();
        }
        otc_radio_op_t op;
        otc_radio_result_t res;
        if (backend == RADIO_BACKEND_BASE) {
            otc_cell_next(&v.cell, &op);
            run_op(&op, &res);
            if (op.kind == OTC_OP_RX && res.kind == OTC_RES_RX_OK) {
                base_arrival(&op, &res);
            }
            otc_cell_done(&v.cell, &res);
            base_extras();
            if (++ops % 16u == 0) {
                publish();
            }
            continue;
        }
        send_levels();
        otc_pack_link_next(&plink, otc_esp_ftimer_now(), &op);
        run_op(&op, &res);
        otc_pack_link_done(&plink, &res);
        if (backend == RADIO_BACKEND_VIRTUAL) {
            base_extras();
        }
        if (++ops % 16u == 0 || plink.state != status.state || plink.pair_answered != answered_seen) {
            answered_seen = plink.pair_answered;
            publish();
        }
    }
}

/* ================= Interface ================= */

uint32_t radio_heartbeat(void)
{
    return heartbeat;
}

void radio_start(void)
{
    cmd_queue = xQueueCreateStatic(CMD_QUEUE, sizeof(radio_cmd_t), cmd_buffer, &cmd_storage);
    task_handle = xTaskCreateStaticPinnedToCore(radio_task, "radio", RADIO_STACK_BYTES / sizeof(StackType_t),
                                                NULL, RADIO_PRIORITY, task_stack, &task_tcb, RADIO_CORE);
}

void radio_get_status(radio_status_t *out)
{
    taskENTER_CRITICAL(&status_lock);
    *out = published;
    taskEXIT_CRITICAL(&status_lock);
}

/* The backend last chosen from the console, to go back to after a pause. */
static radio_cmd_t chosen = {.kind = CMD_BACKEND, .a = RADIO_BACKEND_LR2021};

static bool send_cmd(radio_cmd_kind_t kind, int32_t a, int32_t b, int32_t c)
{
    const radio_cmd_t cmd = {.kind = kind, .a = a, .b = b, .c = c};
    if (kind == CMD_BACKEND && a != RADIO_BACKEND_OFF) {
        chosen = cmd;
    }
    /* The UI's updates never wait: it tries again next tick. */
    TickType_t wait = kind == CMD_BACKEND || kind == CMD_TALK ? pdMS_TO_TICKS(500) : 0;
    return cmd_queue != NULL && xQueueSend(cmd_queue, &cmd, wait) == pdTRUE;
}

bool radio_pair_start(const uint8_t pub[OTC_PAIR_PUB_BYTES])
{
    radio_cmd_t cmd = {.kind = CMD_PAIR, .a = 1};
    memcpy(cmd.data, pub, OTC_PAIR_PUB_BYTES);
    return cmd_queue != NULL && xQueueSend(cmd_queue, &cmd, 0) == pdTRUE;
}

bool radio_pair_stop(void)
{
    return send_cmd(CMD_PAIR, 0, 0, 0);
}

bool radio_pause(bool pause)
{
    if (!pause) {
        return cmd_queue != NULL && xQueueSend(cmd_queue, &chosen, pdMS_TO_TICKS(500)) == pdTRUE;
    }
    const radio_cmd_t off = {.kind = CMD_BACKEND, .a = RADIO_BACKEND_OFF};
    if (cmd_queue == NULL || xQueueSend(cmd_queue, &off, pdMS_TO_TICKS(500)) != pdTRUE) {
        return cmd_queue == NULL; /* no radio task: nothing to pause */
    }
    for (int i = 0; i < 100; i++) { /* a scan in progress ends within 300 ms */
        radio_status_t s;
        radio_get_status(&s);
        if (s.backend == RADIO_BACKEND_OFF) {
            return true;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return false;
}

void radio_set_talk(uint8_t mask)
{
    send_cmd(CMD_TALK, mask, 0, 0);
}

bool radio_set_keys(uint8_t talk, uint8_t call, bool reply)
{
    return send_cmd(CMD_KEYS, talk, call, reply);
}

bool radio_set_battery(uint8_t pct, bool charging)
{
    return send_cmd(CMD_BATTERY, pct > 100 ? 100 : pct, charging, 0);
}

bool radio_set_levels(const uint8_t levels[4])
{
    int32_t packed = 0;
    for (int i = 0; i < 4; i++) {
        packed |= (int32_t)(levels[i] & 0x0f) << (4 * i);
    }
    return send_cmd(CMD_LEVELS, packed, 0, 0);
}

static const char *state_name(otc_link_state_t s)
{
    return s == OTC_LINK_SCAN ? "scanning" : s == OTC_LINK_JOIN ? "joining" : "connected";
}

/* "1, 5 listen, 3 talk, -": what each key does, as the server's page and otc-sim show it. */
static void format_keys(char *out, size_t cap, const uint8_t bytes[OTC_KEY_PROFILE_BYTES])
{
    otc_key_profile_t keys[OTC_NUM_KEYS];
    out[0] = '\0';
    if (!otc_key_profile_decode(keys, bytes, OTC_KEY_PROFILE_BYTES)) {
        snprintf(out, cap, "?");
        return;
    }
    size_t n = 0;
    for (unsigned k = 0; k < OTC_NUM_KEYS && n < cap; k++) {
        const char *sep = k ? ", " : "";
        if (!keys[k].talk && !keys[k].listen) {
            n += (size_t)snprintf(out + n, cap - n, "%s-", sep);
        } else {
            n += (size_t)snprintf(out + n, cap - n, "%s%u%s", sep, keys[k].channel + 1u,
                                  keys[k].talk && keys[k].listen ? "" : keys[k].talk ? " talk" : " listen");
        }
    }
}

static void print_status(void)
{
    radio_status_t s;
    radio_get_status(&s);
    /* Measured here, not by the radio task: it scans the stack byte by byte, about 100 us. */
    s.stack_free = task_handle ? (uint32_t)uxTaskGetStackHighWaterMark(task_handle) * sizeof(StackType_t) : 0;
    const otc_pack_link_stats_t *l = &s.link;
    if (s.backend == RADIO_BACKEND_OFF) {
        printf("radio paused\n");
        return;
    }
    if (s.backend == RADIO_BACKEND_BASE) {
        printf("test base on the LR2021, %s%s | packs joined %lu | uplinks heard %lu, missed %lu | latest wake %ld us, "
               "skipped %lu (%lu sends) | longest preparation: send %u us, listen %u us | radio errors %lu, "
               "restarts %lu, unfinished packets %lu\n",
               s.radio_ok ? "running" : "LR2021 not answering", s.v_pair_open ? ", pairing mode" : "",
               (unsigned long)s.v_joins,
               (unsigned long)s.v_uplinks, (unsigned long)s.v_uplinks_lost, (long)s.late_max_us,
               (unsigned long)s.late_over, (unsigned long)s.late_over_tx, s.prep_max_us[0], s.prep_max_us[1],
               (unsigned long)s.radio_errors, (unsigned long)s.radio_restarts, (unsigned long)s.irq_timeouts);
        if (s.tx_overhead_n > 0) {
            printf("  a send takes its airtime plus %d..%d us\n", s.tx_overhead_us[0], s.tx_overhead_us[1]);
        }
        if (s.v_arrivals > 0) {
            printf("  packs' packets arrive %+d us from where expected (%+d..%+d over %lu; beyond +-40 us they are "
                   "missed)\n",
                   s.v_arrival_us[2], s.v_arrival_us[0], s.v_arrival_us[1], (unsigned long)s.v_arrivals);
        }
        return;
    }
    printf("%s, %s%s", s.backend == RADIO_BACKEND_VIRTUAL ? "virtual base" : "LR2021",
           s.pairing ? "pairing: " : "", !s.radio_ok ? "not answering" : state_name(s.state));
    if (s.pairing && s.pair_name[0]) {
        printf(" (base \"%s\", network %u)", s.pair_name, s.pair_net_id);
    }
    if (s.state == OTC_LINK_CONNECTED) {
        printf(" to cell %u as pack %u in slot %u", s.cell_id, s.pack_id, s.slot);
    }
    printf(" | talk keys %X, calling %X%s | called %s", s.talk_mask, s.call_mask, s.reply ? ", reply" : "",
           s.called ? "yes" : "no");
    if (s.called) {
        printf(" by pack %u on keys %X", s.caller_id, s.call_keys);
    }
    printf(" | activity %X | levels %u %u %u %u\n", s.activity, s.levels[0], s.levels[1], s.levels[2], s.levels[3]);
    char keys[48];
    uint8_t kept[OTC_KEY_PROFILE_BYTES];
    device_key_profile(kept);
    format_keys(keys, sizeof keys, kept);
    printf("  keys %s | key profiles from the base %lu\n", keys, (unsigned long)s.key_profile_count);
    printf("  antenna %c in use | beacon strength A %d dBm, B %d dBm | downlinks lost in last 16: %u\n",
           s.antenna ? 'B' : 'A', s.rssi_dbm[0], s.rssi_dbm[1], s.loss);
    printf("  beacons %lu (missed %lu) | uplinks %lu (skipped %lu) | downlinks %lu (lost %lu)\n",
           (unsigned long)l->beacons, (unsigned long)l->beacons_missed, (unsigned long)l->uplinks,
           (unsigned long)l->uplinks_skipped, (unsigned long)l->downlinks, (unsigned long)l->downlinks_lost);
    printf("  failed tags %lu (not our network, forged or damaged) | stale beacons %lu (replayed, or a base restart)\n",
           (unsigned long)l->bad_tags, (unsigned long)l->stale_beacons);
    printf("  joins sent %lu, accepted %lu | scans %lu | slot lost %lu | control messages %lu (last type 0x%02X)\n",
           (unsigned long)l->joins_sent, (unsigned long)l->joins_accepted, (unsigned long)l->scans,
           (unsigned long)l->slot_losses, (unsigned long)s.ctrl_received, s.ctrl_last_type);
    printf("  latest wake %ld us | skipped for lateness %lu (%lu sends) | longest preparation: send %u us, "
           "listen %u us",
           (long)s.late_max_us, (unsigned long)s.late_over, (unsigned long)s.late_over_tx, s.prep_max_us[0],
           s.prep_max_us[1]);
    if (s.tx_overhead_n > 0) {
        printf(" | a send takes its airtime plus %d..%d us", s.tx_overhead_us[0], s.tx_overhead_us[1]);
    }
    printf("\n");
    printf("  radio errors %lu, restarts %lu, unfinished packets %lu "
           "| earpiece queue full %lu | stack free %lu bytes\n",
           (unsigned long)s.radio_errors,
           (unsigned long)s.radio_restarts, (unsigned long)s.irq_timeouts, (unsigned long)s.down_queue_full,
           (unsigned long)s.stack_free);
    if (s.backend == RADIO_BACKEND_VIRTUAL) {
        printf("  virtual base: heard %lu uplinks, missed %lu, joins %lu%s\n", (unsigned long)s.v_uplinks,
               (unsigned long)s.v_uplinks_lost, (unsigned long)s.v_joins, s.v_pair_open ? " | pairing mode" : "");
    }
}

/* One key for `radio say keys`: "5" talks and listens on channel 5, "5l" only listens, "5t"
 * only talks, "-" has no channel. */
static bool parse_key(const char *s, otc_key_profile_t *k)
{
    if (strcmp(s, "-") == 0) {
        *k = (otc_key_profile_t){0};
        return true;
    }
    char *end;
    long ch = strtol(s, &end, 10);
    if (end == s || ch < 1 || ch > (long)OTC_CHANNELS) {
        return false;
    }
    bool talk = true, listen = true;
    if (*end == 'l' || *end == 'L') {
        talk = false;
        end++;
    } else if (*end == 't' || *end == 'T') {
        listen = false;
        end++;
    }
    if (*end != '\0') {
        return false;
    }
    *k = (otc_key_profile_t){.channel = (uint8_t)(ch - 1), .talk = talk, .listen = listen};
    return true;
}

static int cmd_radio(int argc, char **argv)
{
    if (argc == 1) {
        print_status();
        return 0;
    }
    if (strcmp(argv[1], "sim") == 0) {
        int ppm = argc > 2 ? atoi(argv[2]) : 25;
        int loss = argc > 3 ? atoi(argv[3]) : 0;
        if (ppm < -100 || ppm > 100 || loss < 0 || loss > 90) {
            printf("radio sim [ppm -100..100] [loss %% 0..90]\n");
            return 1;
        }
        printf("virtual base: its clock %+d ppm from ours, %d %% of packets lost each way\n", ppm, loss);
        return send_cmd(CMD_BACKEND, RADIO_BACKEND_VIRTUAL, ppm, loss) ? 0 : 1;
    }
    if (strcmp(argv[1], "real") == 0) {
        return send_cmd(CMD_BACKEND, RADIO_BACKEND_LR2021, 0, 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "base") == 0) {
        uint16_t id;
        uint8_t key[OTC_KEY_BYTES];
        device_net(&id, key);
        printf("this pack is now a test base on the LR2021 (network %u, cell 1): 'radio real' to go back\n", id);
        return send_cmd(CMD_BACKEND, RADIO_BACKEND_BASE, 0, 0) ? 0 : 1;
    }
    if (strcmp(argv[1], "pair") == 0) {
        if (backend != RADIO_BACKEND_VIRTUAL && backend != RADIO_BACKEND_BASE) {
            printf("only the virtual base (radio sim) or the test base (radio base) has a pairing mode; to pair\n"
                   "this pack, use \"Pair to base\" in its menu\n");
            return 1;
        }
        if (argc > 2 && strcmp(argv[2], "stop") == 0) {
            return send_cmd(CMD_PAIR_OPEN, 0, 0, 0) ? 0 : 1;
        }
        int seconds = argc > 2 ? atoi(argv[2]) : 120;
        if (seconds < 1 || seconds > 600) {
            printf("radio pair [seconds 1..600] | radio pair stop\n");
            return 1;
        }
        if (pj.task == NULL &&
            xTaskCreatePinnedToCore(pair_worker, "pair", 4096, NULL, 1, &pj.task, RADIO_CORE) != pdPASS) {
            printf("no memory for the pairing worker\n");
            return 1;
        }
        if (pj.state != PJ_IDLE) {
            printf("busy with a pairing; try again in a moment\n");
            return 1;
        }
        uint16_t id;
        uint8_t key[OTC_KEY_BYTES];
        device_net(&id, key);
        printf("pairing mode for %d s: packs choosing \"Pair to base\" get network %u\n", seconds, id);
        pj.frames = (uint32_t)seconds * (1000000u / OTC_FRAME_US);
        pj.state = PJ_KEYS;
        xTaskNotifyGive(pj.task);
        return 0;
    }
    if (strcmp(argv[1], "talk") == 0 && argc == 3) {
        long mask = strtol(argv[2], NULL, 16);
        if (mask < 0 || mask > 15) {
            printf("radio talk <0..F>: bit n = talk key n+1\n");
            return 1;
        }
        radio_set_talk((uint8_t)mask);
        return 0;
    }
    if (strcmp(argv[1], "say") == 0 && argc >= 3) {
        radio_cmd_t cmd = {.kind = CMD_SAY};
        if (strcmp(argv[2], "name") == 0) {
            const char *name = argc > 3 ? argv[3] : "";
            cmd.type = OTC_CTRL_NAME;
            cmd.len = (uint8_t)(strlen(name) > OTC_NAME_MAX_BYTES ? OTC_NAME_MAX_BYTES : strlen(name));
            memcpy(cmd.data, name, cmd.len);
        } else if (strcmp(argv[2], "off") == 0) {
            cmd.type = OTC_CTRL_TALK_OFF;
            cmd.len = 1;
            cmd.data[0] = (uint8_t)(argc > 3 ? strtol(argv[3], NULL, 16) : 0x0f);
        } else if (strcmp(argv[2], "levels") == 0 && argc == 7) {
            cmd.type = OTC_CTRL_LEVELS;
            cmd.len = 4;
            for (int i = 0; i < 4; i++) {
                cmd.data[i] = (uint8_t)atoi(argv[3 + i]);
            }
        } else if (strcmp(argv[2], "keys") == 0 && argc == 7) {
            otc_key_profile_t keys[OTC_NUM_KEYS];
            bool ok = true;
            for (int k = 0; k < (int)OTC_NUM_KEYS && ok; k++) {
                ok = parse_key(argv[3 + k], &keys[k]);
            }
            cmd.type = OTC_CTRL_KEY_PROFILE;
            cmd.len = ok ? (uint8_t)otc_key_profile_encode(cmd.data, sizeof cmd.data, keys) : 0;
            if (cmd.len == 0) {
                printf("radio say keys <k1> <k2> <k3> <k4>: each 1..16 (talk and listen), 5l (listen only),\n"
                       "5t (talk only) or - (no channel)\n");
                return 1;
            }
        } else {
            printf("radio say name <text> | off [keys 0..F] | levels <l1> <l2> <l3> <l4> | keys <k1> <k2> <k3> <k4>\n");
            return 1;
        }
        if (backend != RADIO_BACKEND_VIRTUAL && backend != RADIO_BACKEND_BASE) {
            printf("only the virtual base (radio sim) or the test base (radio base) can send that\n");
            return 1;
        }
        return cmd_queue != NULL && xQueueSend(cmd_queue, &cmd, pdMS_TO_TICKS(500)) == pdTRUE ? 0 : 1;
    }
    if (strcmp(argv[1], "watch") == 0) {
        int seconds = argc > 2 ? atoi(argv[2]) : 10;
        for (int i = 0; i < seconds && i < 3600; i++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            print_status();
        }
        return 0;
    }
    printf("radio                   plink state and counters\n"
           "radio watch [seconds]   the same every second\n"
           "radio sim [ppm] [loss]  use a virtual base on this chip instead of the LR2021 (test aid)\n"
           "radio real              back to the LR2021\n"
           "radio base              act as a base for other packs, on the LR2021 (test aid until the base exists)\n"
           "radio pair [s] | stop   put the virtual or test base into pairing mode (default 120 s)\n"
           "radio talk <0..F>       hold talk keys open (bit n = key n+1), as the keys would\n"
           "radio say ...           make the virtual or test base send a name, talk off, levels or keys (test aid)\n");
    return 1;
}

void radio_register(void)
{
    const esp_console_cmd_t cmd = {
        .command = "radio",
        .help = "Radio plink: radio [watch|sim [ppm] [loss]|real|talk <keys>]",
        .func = cmd_radio,
    };
    ESP_ERROR_CHECK(esp_console_cmd_register(&cmd));
}
