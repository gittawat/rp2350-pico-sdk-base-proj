#include "hardware/gpio.h"
#include "hardware/sync.h"
#include "hardware/sync/spin_lock.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"
#include "pico/time.h"
#include "SEGGER_RTT.h"

// ─── Double Buffer ───────────────────────────────────────────────────────────
typedef struct {
    volatile uint32_t version;
    volatile uint32_t data;
} buf_slot_t;

static buf_slot_t             buffers[2];
static volatile buf_slot_t   *volatile front_buf;   // core 1 reads here
static volatile buf_slot_t   *volatile back_buf;    // core 0 writes here
static spin_lock_t            *buf_lock;

// ─── Statistics ──────────────────────────────────────────────────────────────
static volatile uint32_t  swap_count;
static volatile uint32_t  read_count;
static volatile uint32_t  error_count;
static volatile bool      test_running;

// ─── Timer handles ───────────────────────────────────────────────────────────
static repeating_timer_t  core0_timer;
static repeating_timer_t  core1_timer;

static const uint32_t MAGIC = 0xDEAD;
static const uint     LED   = 25;

// ─── Core 0 callback — 1 kHz (1000 us) ──────────────────────────────────────
static bool core0_callback(repeating_timer_t *rt) {
    if (!test_running)
        return false;

    back_buf->version = back_buf->version + 1;
    back_buf->data = back_buf->version * MAGIC;

    spin_lock_unsafe_blocking(buf_lock);
    volatile buf_slot_t *tmp = front_buf;
    front_buf = back_buf;
    back_buf = tmp;
    spin_unlock_unsafe(buf_lock);

    swap_count = swap_count + 1;
    return true;
}

// ─── Core 1 callback — 10 kHz (100 us) ──────────────────────────────────────
static bool core1_callback(repeating_timer_t *rt) {
    if (!test_running)
        return false;

    spin_lock_unsafe_blocking(buf_lock);
    uint32_t v = front_buf->version;
    uint32_t d = front_buf->data;
    spin_unlock_unsafe(buf_lock);

    if (v > 0 && d != v * MAGIC) {
        error_count = error_count + 1;
    }

    read_count = read_count + 1;
    return true;
}

// ─── Core 1 entry ────────────────────────────────────────────────────────────
static void core1_entry(void) {
    alarm_pool_t *pool = alarm_pool_create_with_unused_hardware_alarm(4);
    alarm_pool_add_repeating_timer_us(pool, 100, core1_callback, NULL, &core1_timer);

    while (test_running) {
        tight_loop_contents();
    }

    cancel_repeating_timer(&core1_timer);
}

// ─── Main ────────────────────────────────────────────────────────────────────
int main(void) {
    SEGGER_RTT_Init();

    gpio_init(LED);
    gpio_set_dir(LED, GPIO_OUT);

    SEGGER_RTT_WriteString(0, "\r\n=== Spin Lock Double Buffer Test ===\r\n");
    SEGGER_RTT_printf(0, "Core 0:  1 kHz (write back buf → swap under lock)\r\n");
    SEGGER_RTT_printf(0, "Core 1: 10 kHz (lock → read front buf → unlock)\r\n");
    SEGGER_RTT_WriteString(0, "Duration: 10 seconds\r\n");

    buffers[0].version = 0;
    buffers[0].data    = 0;
    buffers[1].version = 0;
    buffers[1].data    = 0;
    front_buf = &buffers[0];
    back_buf  = &buffers[1];

    int lock_num = spin_lock_claim_unused(true);
    buf_lock     = spin_lock_instance(lock_num);
    spin_unlock_unsafe(buf_lock);
    SEGGER_RTT_printf(0, "Spin lock: #%d\r\n\r\n", lock_num);

    test_running = true;
    multicore_launch_core1(core1_entry);
    add_repeating_timer_us(1000, core0_callback, NULL, &core0_timer);

    SEGGER_RTT_WriteString(0, "Running (LED blinks while test is active)...\r\n");

    absolute_time_t start = get_absolute_time();
    while (absolute_time_diff_us(start, get_absolute_time()) < 10000000) {
        gpio_put(LED, 1);
        sleep_ms(80);
        gpio_put(LED, 0);
        sleep_ms(80);
    }

    test_running = false;
    cancel_repeating_timer(&core0_timer);
    sleep_ms(200);

    SEGGER_RTT_WriteString(0, "\r\n=== Results ===\r\n");
    SEGGER_RTT_printf(0, "Swaps  (core 0): %u  (expected ~10000)\r\n", swap_count);
    SEGGER_RTT_printf(0, "Reads  (core 1): %u  (expected ~100000)\r\n", read_count);
    SEGGER_RTT_printf(0, "Errors:          %u\r\n", error_count);
    SEGGER_RTT_printf(0, "Final version:   %u\r\n", front_buf->version);

    if (error_count == 0 && swap_count > 0 && read_count > 0) {
        SEGGER_RTT_WriteString(0, "\r\nPASS — No data corruption detected.\r\n");
    } else {
        SEGGER_RTT_WriteString(0, "\r\nFAIL — Data corruption detected.\r\n");
    }

    while (true) {
        gpio_put(LED, 1);
        sleep_ms(200);
        gpio_put(LED, 0);
        sleep_ms(200);
    }

    return 0;
}
