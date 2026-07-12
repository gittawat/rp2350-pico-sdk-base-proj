#include <cstring>

#include "pico/stdlib.h"
#include "SEGGER_RTT.h"

#include "wizchip_conf.h"
#include "wizchip_spi.h"
#include "socket.h"
extern "C" {
#include "wizchip_gpio_irq.h"
}

/* --------------------------------------------------------------------------
   Remora protocol constants  (from remora-eth-3.0.h / configuration.h)
   -------------------------------------------------------------------------- */
constexpr int JOINTS           = 6;
constexpr int VARIABLES        = 4;
constexpr int BUFFER_SIZE      = 64;

constexpr int32_t PRU_DATA         = 0x64617461;   /* "data" */
constexpr int32_t PRU_READ         = 0x72656164;   /* "read" */
constexpr int32_t PRU_WRITE        = 0x77726974;   /* "writ" */
constexpr int32_t PRU_ACKNOWLEDGE  = 0x61636b6e;   /* "ackn" */

/* --------------------------------------------------------------------------
   Packed packet structures  (matching remora-eth-3.0.h wire format)
   -------------------------------------------------------------------------- */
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

static_assert(sizeof(rx_packet_t) == BUFFER_SIZE, "rx_packet_t must be 64 bytes");
static_assert(sizeof(tx_packet_t) == BUFFER_SIZE, "tx_packet_t must be 64 bytes");

/* --------------------------------------------------------------------------
   Ping-pong buffer management
   -------------------------------------------------------------------------- */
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

static void initRxPingPong(rx_pp_t* pp) {
    std::memset(&pp->buf[0], 0, sizeof(pp->buf));
    pp->current = 0;
}

static void initTxPingPong(tx_pp_t* pp) {
    std::memset(&pp->buf[0], 0, sizeof(pp->buf));
    pp->current = 0;
}

/* --------------------------------------------------------------------------
   Feedback emulation  (stand-in for real-time servo/base threads)
   -------------------------------------------------------------------------- */
static void emulateFeedback(tx_packet_t* tx, const rx_packet_t* rx, uint32_t counter) {
    for (int i = 0; i < JOINTS; i++) {
        tx->jointFeedback[i] = rx->jointFreqCmd[i] + (int32_t)counter;
    }
    for (int i = 0; i < VARIABLES; i++) {
        tx->processVariable[i] = rx->setPoint[i];
    }
    tx->inputs       = counter;
    tx->NVMPGinputs  = (uint16_t)(counter & 0xFFFF);
}

/* --------------------------------------------------------------------------
   Globals
   -------------------------------------------------------------------------- */
constexpr uint LED_PIN       = 25;
constexpr uint8_t SOCK_REMORA = 0;
constexpr uint16_t REMORA_PORT = 27181;

static wiz_NetInfo g_net_info = {
    .mac = {0x00, 0x08, 0xDC, 0x12, 0x34, 0x56},
    .ip  = {10, 10, 10, 10},
    .sn  = {255, 255, 255, 0},
    .gw  = {10, 10, 10, 1},
    .dns = {10, 10, 10, 1},
    .ipmode = NETINFO_STATIC_ALL,
};

static rx_pp_t g_rx_pp;
static tx_pp_t g_tx_pp;
static uint32_t g_pkt_count = 0;

/* GPIO interrupt flag -- set from ISR, cleared by main loop */
static volatile bool g_irq_fired = false;

/* --------------------------------------------------------------------------
   Interrupt callback  (GP15 falling edge from W6300 INT pin)
   -------------------------------------------------------------------------- */
static void remora_irq_callback(void) {
    g_irq_fired = true;
}

/* --------------------------------------------------------------------------
   Main
   -------------------------------------------------------------------------- */
int main() {
    SEGGER_RTT_Init();
    SEGGER_RTT_WriteString(0, "=== W6300 Remora UDP Server ===\r\n");

    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    /* -- Hardware / network init -- */
    wizchip_spi_initialize();
    wizchip_cris_initialize();
    wizchip_reset();
    wizchip_initialize();
    wizchip_check();
    network_initialize(g_net_info);

    /* Wait for PHY link  (auto-negotiation takes 2-3s after reset) */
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

    /* -- Ping-pong buffers -- */
    initRxPingPong(&g_rx_pp);
    initTxPingPong(&g_tx_pp);

    /* -- GP15 interrupt  (W6300 INT pin, falling edge = data arrived) -- */
    wizchip_gpio_interrupt_initialize(SOCK_REMORA, remora_irq_callback);
    SEGGER_RTT_WriteString(0, "GP15 interrupt enabled\r\n");

    /* State for recvfrom / sendto */
    uint8_t  dest_ip[16];
    uint16_t dest_port = 0;
    uint8_t  addr_len  = 4;       /* IPv4 */

    bool socket_up = false;

    SEGGER_RTT_printf(0, "Waiting for UDP on port %u ...\r\n", REMORA_PORT);

    /* ======================================================================
       Main loop  –  interrupt-woken, polling drain
       ====================================================================== */
    while (true) {
        /* ---- Socket state machine ---- */
        uint8_t status;
        getsockopt(SOCK_REMORA, SO_STATUS, &status);

        switch (status) {
        case SOCK_UDP:
            if (!socket_up) {
                SEGGER_RTT_WriteString(0, "UDP socket up\r\n");
                socket_up = true;
            }
            break;

        case SOCK_CLOSED:
        case SOCK_INIT:
            if (socket_up) {
                SEGGER_RTT_WriteString(0, "socket closed, re-opening\r\n");
                socket_up = false;
            }
            socket(SOCK_REMORA, Sn_MR_UDP4, REMORA_PORT, SOCK_IO_NONBLOCK);
            continue;   /* skip data processing this iteration */

        default:
            continue;
        }

        /* ---- Wait for data  (interrupt or poll fallback) ---- */
        uint16_t rxsize;
        getsockopt(SOCK_REMORA, SO_RECVBUF, &rxsize);

        if (rxsize < BUFFER_SIZE && !g_irq_fired) {
            continue;
        }
        g_irq_fired = false;

        /* ---- Drain all pending datagrams ---- */
        while (true) {
            getsockopt(SOCK_REMORA, SO_RECVBUF, &rxsize);
            if (rxsize < BUFFER_SIZE) {
                break;
            }
            if (rxsize > BUFFER_SIZE) {
                rxsize = BUFFER_SIZE;
            }

            /* Receive into the alternate (inactive) RX buffer */
            rx_packet_t* altRx = getAltRx(&g_rx_pp);
            addr_len = 4;
            int32_t n = recvfrom(SOCK_REMORA, reinterpret_cast<uint8_t*>(altRx),
                                 rxsize, dest_ip, &dest_port, &addr_len);
            if (n <= 0) {
                SEGGER_RTT_printf(0, "recvfrom err %ld\r\n", n);
                break;
            }

            g_pkt_count++;

            /* Snapshot current TX before swap — after swap this pointer
               references the "old" buffer (previous-cycle feedback).
               Same pattern as Remora-RP2040-W5500 udp_data_callback(). */
            tx_packet_t* txForSend = getCurrentTx(&g_tx_pp);

            /* ---- Protocol header dispatch ---- */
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

            /* Emulate feedback for the NEXT cycle  (fills the new "current" TX) */
            tx_packet_t* nextTx = getCurrentTx(&g_tx_pp);
            emulateFeedback(nextTx, getCurrentRx(&g_rx_pp), g_pkt_count);

            /* Send the PREVIOUS-cycle feedback */
            int32_t sent = sendto(SOCK_REMORA,
                                  reinterpret_cast<uint8_t*>(txForSend),
                                  BUFFER_SIZE, dest_ip, dest_port, addr_len);

            if (g_pkt_count % 100 == 0) {
                SEGGER_RTT_printf(0, "[%6lu] rx hdr=0x%08lx tx hdr=0x%08lx sent=%ld\r\n",
                                  g_pkt_count, altRx->header, txForSend->header, sent);
                gpio_put(LED_PIN, (g_pkt_count / 100) & 1);
            }
        }
    }
}
