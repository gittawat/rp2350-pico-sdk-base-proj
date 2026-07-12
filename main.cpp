/*
 * Dual-core Remora-emulation UDP server for W6300-EVB-Pico2
 *
 * Core 0 (Comms):  W6300 init, GP15 interrupt → recvfrom/sendto + buffer swap
 * Core 1 (ISR):   10 KHz repeating timer → reads rx, writes tx feedback
 *
 * Synchronization: Remora-style volatile bool semaphore (both sides spin).
 */

#include <cstring>

#include "pico/stdlib.h"
#include "pico/multicore.h"
#include "hardware/timer.h"
#include "SEGGER_RTT.h"

extern "C" {
#include "wizchip_conf.h"
#include "wizchip_spi.h"
#include "socket.h"
#include "wizchip_gpio_irq.h"
}

/* ========================================================================
   Remora protocol constants
   ======================================================================== */
constexpr int JOINTS           = 6;
constexpr int VARIABLES        = 4;
constexpr int BUFFER_SIZE      = 64;

constexpr int32_t PRU_DATA         = 0x64617461;   /* "data" */
constexpr int32_t PRU_READ         = 0x72656164;   /* "read" */
constexpr int32_t PRU_WRITE        = 0x77726974;   /* "writ" */
constexpr int32_t PRU_ACKNOWLEDGE  = 0x61636b6e;   /* "ackn" */

/* ========================================================================
   Packed packet structures  (remora-eth-3.0.h wire format)
   ======================================================================== */
#pragma pack(push, 1)
typedef struct {
    int32_t  header;
    int32_t  jointFreqCmd[JOINTS];
    float    setPoint[VARIABLES];
    uint8_t  jointEnable;
    uint32_t outputs;
    uint8_t  spare0;
    uint8_t  _pad[14];
} rx_packet_t;

typedef struct {
    int32_t  header;
    int32_t  jointFeedback[JOINTS];
    float    processVariable[VARIABLES];
    uint32_t inputs;
    uint16_t NVMPGinputs;
    uint8_t  _pad[14];
} tx_packet_t;
#pragma pack(pop)

static_assert(sizeof(rx_packet_t) == BUFFER_SIZE);
static_assert(sizeof(tx_packet_t) == BUFFER_SIZE);

/* ========================================================================
   Ping-pong buffer management
   ======================================================================== */
typedef struct {
    rx_packet_t buf[2];
    int         current;
} rx_pp_t;

typedef struct {
    tx_packet_t buf[2];
    int         current;
} tx_pp_t;

static inline rx_packet_t* getCurrentRx(rx_pp_t* pp) { return &pp->buf[pp->current]; }
static inline rx_packet_t* getAltRx(rx_pp_t* pp)     { return &pp->buf[1 - pp->current]; }
static inline void         swapRx(rx_pp_t* pp)       { pp->current = 1 - pp->current; }

static inline tx_packet_t* getCurrentTx(tx_pp_t* pp) { return &pp->buf[pp->current]; }
static inline void         swapTx(tx_pp_t* pp)       { pp->current = 1 - pp->current; }

/* ========================================================================
   Shared state  (both cores access, protected by g_semaphore)
   ======================================================================== */
static rx_pp_t g_rx_pp;
static tx_pp_t g_tx_pp;

/* Remora-style mutual exclusion: boolean semaphore, both sides spin.   */
/* Set by whichever core is inside the buffer-swap / buffer-access       */
/* critical section.  Hold time is ~microseconds.                         */
static volatile bool g_semaphore = false;

/* Incremented by Core-1 ISR every 100 µs (10 KHz).                      */
/* Used as the feedback counter.  Readable by Core 0 for RTT prints.     */
static volatile uint32_t g_isr_count = 0;

/* ========================================================================
   Core 0 state  (not shared with Core 1)
   ======================================================================== */
constexpr uint LED_PIN       = 25;
constexpr uint8_t SOCK_REMORA = 0;
constexpr uint16_t REMORA_PORT = 27181;

static uint32_t g_pkt_count = 0;
static volatile bool g_irq_fired = false;

static wiz_NetInfo g_net_info = {
    .mac = {0x00, 0x08, 0xDC, 0x12, 0x34, 0x56},
    .ip  = {10, 10, 10, 10},
    .sn  = {255, 255, 255, 0},
    .gw  = {10, 10, 10, 1},
    .dns = {10, 10, 10, 1},
    .ipmode = NETINFO_STATIC_ALL,
};

/* -------------------------------------------------------------------- */
static void remora_irq_callback(void) {
    g_irq_fired = true;
}

/* ========================================================================
   Core 1: 10 KHz repeating-timer ISR
   ======================================================================== */
static bool isr_timer_callback(repeating_timer_t* /*rt*/) {

    /* ---- Remora-style semaphore spin ---- */
    while (g_semaphore);
    g_semaphore = true;

    rx_packet_t* rx = getCurrentRx(&g_rx_pp);
    tx_packet_t* tx = getCurrentTx(&g_tx_pp);

    uint32_t count = g_isr_count + 1;
    g_isr_count = count;

    /* Emulate real-time thread:  read rx commands, write tx feedback */
    for (int i = 0; i < JOINTS; i++)
        tx->jointFeedback[i] = rx->jointFreqCmd[i] + (int32_t)count;
    for (int i = 0; i < VARIABLES; i++)
        tx->processVariable[i] = rx->setPoint[i];
    tx->inputs       = count;
    tx->NVMPGinputs  = (uint16_t)(count & 0xFFFF);

    g_semaphore = false;
    return true;  /* keep timer running */
}

/* -------------------------------------------------------------------- */
static void core1_entry() {
    SEGGER_RTT_WriteString(0, "Core1: 10 KHz ISR started\r\n");

    repeating_timer_t timer;
    /* -100 µs = 100 µs period = 10 KHz */
    add_repeating_timer_us(-100, isr_timer_callback, nullptr, &timer);

    while (true)
        tight_loop_contents();
}

/* ========================================================================
   Core 0: main
   ======================================================================== */
int main() {
    SEGGER_RTT_Init();
    SEGGER_RTT_WriteString(0, "=== W6300 Remora Dual-Core ===\r\n");

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    /* ---- Hardware / network init ---- */
    wizchip_spi_initialize();
    wizchip_cris_initialize();
    wizchip_reset();
    wizchip_initialize();
    wizchip_check();
    network_initialize(g_net_info);

    /* Wait for PHY link */
    {
        uint8_t phy = PHY_LINK_OFF;
        for (int i = 0; i < 50; i++) {
            if (ctlwizchip(CW_GET_PHYLINK, &phy) != -1 && phy == PHY_LINK_ON)
                break;
            sleep_ms(100);
        }
        SEGGER_RTT_printf(0, "PHY link %s\r\n",
                          (phy == PHY_LINK_ON) ? "up" : "DOWN (no cable?)");
    }

    print_network_information(g_net_info);

    /* ---- Ping-pong buffers (zero before Core 1 starts touching them) ---- */
    {
        std::memset(&g_rx_pp.buf[0], 0, sizeof(g_rx_pp.buf));
        std::memset(&g_tx_pp.buf[0], 0, sizeof(g_tx_pp.buf));
        g_rx_pp.current = 0;
        g_tx_pp.current = 0;
    }

    /* ---- GP15 interrupt ---- */
    wizchip_gpio_interrupt_initialize(SOCK_REMORA, remora_irq_callback);
    SEGGER_RTT_WriteString(0, "Core0: GP15 interrupt enabled\r\n");

    /* ---- Launch Core 1 (10 KHz ISR) ---- */
    multicore_launch_core1(core1_entry);
    sleep_ms(1);  /* let Core 1 set up its timer */

    /* ---- Socket ---- */
    uint8_t  dest_ip[16];
    uint16_t dest_port = 0;
    uint8_t  addr_len  = 4;
    bool     socket_up = false;

    SEGGER_RTT_printf(0, "Core0: listening UDP:%u\r\n", REMORA_PORT);

    /* ======================================================================
       Core 0 main loop
       ====================================================================== */
    while (true) {
        /* ---- Socket state machine ---- */
        uint8_t status;
        getsockopt(SOCK_REMORA, SO_STATUS, &status);

        switch (status) {
        case SOCK_UDP:
            if (!socket_up) {
                SEGGER_RTT_WriteString(0, "Core0: UDP socket up\r\n");
                socket_up = true;
            }
            break;

        case SOCK_CLOSED:
        case SOCK_INIT:
            if (socket_up) {
                SEGGER_RTT_WriteString(0, "Core0: socket closed, re-opening\r\n");
                socket_up = false;
            }
            socket(SOCK_REMORA, Sn_MR_UDP4, REMORA_PORT, SOCK_IO_NONBLOCK);
            continue;

        default:
            continue;
        }

        /* ---- Wait for data (interrupt or poll fallback) ---- */
        uint16_t rxsize;
        getsockopt(SOCK_REMORA, SO_RECVBUF, &rxsize);
        if (rxsize < BUFFER_SIZE && !g_irq_fired)
            continue;
        g_irq_fired = false;

        /* ---- Drain pending datagrams ---- */
        while (true) {
            getsockopt(SOCK_REMORA, SO_RECVBUF, &rxsize);
            if (rxsize < BUFFER_SIZE) break;
            if (rxsize > BUFFER_SIZE) rxsize = BUFFER_SIZE;

            rx_packet_t* altRx = getAltRx(&g_rx_pp);
            addr_len = 4;
            int32_t n = recvfrom(SOCK_REMORA,
                                 reinterpret_cast<uint8_t*>(altRx),
                                 rxsize, dest_ip, &dest_port, &addr_len);
            if (n <= 0) {
                SEGGER_RTT_printf(0, "recvfrom err %ld\r\n", n);
                break;
            }

            g_pkt_count++;

            /* Snapshot current TX before swap.
               After swap this pointer references the OLD buffer which
               contains feedback accumulated by the Core-1 ISR. */
            tx_packet_t* txForSend = getCurrentTx(&g_tx_pp);

            /* ---- Protocol: swap buffers under semaphore ---- */
            while (g_semaphore);
            g_semaphore = true;

            switch (altRx->header) {
            case PRU_READ:
                swapTx(&g_tx_pp);
                txForSend->header = PRU_DATA;
                break;
            case PRU_WRITE:
                swapRx(&g_rx_pp);
                swapTx(&g_tx_pp);
                txForSend->header = PRU_ACKNOWLEDGE;
                break;
            default:
                txForSend->header = PRU_DATA;
                break;
            }

            g_semaphore = false;

            /* ---- Send the OLD feedback ---- */
            int32_t sent = sendto(SOCK_REMORA,
                                  reinterpret_cast<uint8_t*>(txForSend),
                                  BUFFER_SIZE, dest_ip, dest_port, addr_len);

            if (g_pkt_count % 500 == 0) {
                SEGGER_RTT_printf(0, "[%6lu] isr=%lu fb[0]=%ld in=%lu sent=%ld\r\n",
                                  g_pkt_count, g_isr_count,
                                  txForSend->jointFeedback[0],
                                  txForSend->inputs, sent);
                gpio_put(LED_PIN, (g_pkt_count / 500) & 1);
            }
        }
    }
}
