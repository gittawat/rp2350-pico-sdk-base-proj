#include "pico/stdlib.h"
#include "SEGGER_RTT.h"

#include "wizchip_conf.h"
#include "wizchip_spi.h"
#include "socket.h"

constexpr uint LED_PIN = 25;
constexpr uint8_t SOCK_ECHO = 0;
constexpr uint16_t ECHO_PORT = 27181;

static wiz_NetInfo g_net_info = {
    .mac = {0x00, 0x08, 0xDC, 0x12, 0x34, 0x56},
    .ip  = {10, 10, 10, 10},
    .sn  = {255, 255, 255, 0},
    .gw  = {10, 10, 10, 1},
    .dns = {10, 10, 10, 1},
    .ipmode = NETINFO_STATIC_ALL,
};

int main() {
    SEGGER_RTT_Init();
    SEGGER_RTT_WriteString(0, "=== W6300 UDP Echo ===\r\n");
    gpio_init(LED_PIN);
    gpio_set_dir(LED_PIN, GPIO_OUT);

    wizchip_spi_initialize();
    wizchip_cris_initialize();
    wizchip_reset();
    wizchip_initialize();
    wizchip_check();
    network_initialize(g_net_info);
    SEGGER_RTT_WriteString(0, "W6300 init OK\r\n");

    uint8_t  buf[64];
    uint8_t  destip[16];
    uint16_t destport;
    uint8_t  addrlen;
    uint16_t rxsize;
    uint32_t pkt = 0;
    bool     socket_open = false;

    while (true) {
        uint8_t status;
        getsockopt(SOCK_ECHO, SO_STATUS, &status);

        switch (status) {
        case SOCK_CLOSED:
            if (socket_open) {
                SEGGER_RTT_WriteString(0, "socket closed\r\n");
                socket_open = false;
            }
            // Fall through to re-open
        case SOCK_INIT:
            socket_open = true;
            socket(SOCK_ECHO, Sn_MR_UDP4, ECHO_PORT, SOCK_IO_NONBLOCK);
            break;

        case SOCK_ESTABLISHED:
            break;

        case SOCK_UDP:
            getsockopt(SOCK_ECHO, SO_RECVBUF, &rxsize);
            if (rxsize > 0) {
                if (rxsize > sizeof(buf)) rxsize = sizeof(buf);
                addrlen = sizeof(destip);
                int32_t n = recvfrom(SOCK_ECHO, buf, rxsize, destip, &destport, &addrlen);
                if (n > 0) {
                    pkt++;
                    SEGGER_RTT_printf(0, "[%u] rx %d echo\r\n", pkt, n);
                    int32_t sent = sendto(SOCK_ECHO, buf, n, destip, destport, (uint8_t)4);
                    if (sent < 0) SEGGER_RTT_printf(0, "  send err %d\r\n", sent);
                }
            }
            break;

        default:
            break;
        }
    }
}
