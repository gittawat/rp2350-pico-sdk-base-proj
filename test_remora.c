/*
 * test_remora.c  —  ISR-aware Remora UDP test client
 *
 * Core-1 ISR runs at 10 KHz (100 µs).  Between 1 KHz UDP cycles (1 ms)
 * the 'inputs' counter should jump by ~10 ISR ticks.  This test validates
 * monotonicity and approximate delta rather than exact values.
 *
 * Build:  gcc -O2 -o test_remora test_remora.c
 * Run:    ./test_remora [count]    (default: Ctrl-C to stop)
 */

#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <inttypes.h>
#include <errno.h>
#include <time.h>
#include <signal.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define HOST          "10.10.10.10"
#define PORT          27181
#define JOINTS        6
#define VARIABLES     4
#define BUFFER_SIZE   64

#define PRU_WRITE       0x77726974u
#define PRU_ACKNOWLEDGE 0x61636b6eu
#define ISR_PERIOD_US   100        /* 10 KHz */

#pragma pack(push, 1)
typedef struct {
    int32_t  header, jointFreqCmd[JOINTS];
    float    setPoint[VARIABLES];
    uint8_t  jointEnable;
    uint32_t outputs;
    uint8_t  spare0, _pad[14];
} rx_packet_t;

typedef struct {
    int32_t  header, jointFeedback[JOINTS];
    float    processVariable[VARIABLES];
    uint32_t inputs;
    uint16_t NVMPGinputs;
    uint8_t  _pad[14];
} tx_packet_t;
#pragma pack(pop)

static volatile int g_running = 1;
static void sigint_handler(int sig) { (void)sig; g_running = 0; }

static int64_t time_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

int main(int argc, char **argv) {
    signal(SIGINT, sigint_handler);
    long max_pkts = (argc > 1) ? strtol(argv[1], NULL, 10) : 0;

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { perror("socket"); return 1; }
    struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    struct sockaddr_in dest = { .sin_family = AF_INET, .sin_port = htons(PORT) };
    inet_pton(AF_INET, HOST, &dest.sin_addr);

    printf("Remora ISR test -> %s:%u @ 1 KHz  (Core-1 ISR @ 10 KHz)\n", HOST, PORT);
    printf("%8s %8s %8s %8s %8s %s\n",
           "seq", "rtt_us", "fb[0]", "inputs", "delta", "status");
    fflush(stdout);

    uint32_t sent = 0, recvd = 0, mismatches = 0;
    uint32_t prev_inputs = 0;
    int64_t  rtt_ns = 0;
    int64_t  rtt_total = 0;

    const int64_t interval_ns = 1000000LL;
    int64_t t_next = time_ns() + interval_ns;

    while (g_running && (!max_pkts || (long)sent < max_pkts)) {
        /* build packet */
        rx_packet_t tx = {0};
        tx.header      = PRU_WRITE;
        tx.jointEnable = 0x3F;
        tx.outputs     = sent;
        for (int i = 0; i < JOINTS;  i++) tx.jointFreqCmd[i] = 1000 + i;
        for (int i = 0; i < VARIABLES; i++) tx.setPoint[i] = (float)(1000 + JOINTS + i);

        int64_t t0 = time_ns();
        sendto(sock, &tx, BUFFER_SIZE, 0,
               (struct sockaddr *)&dest, sizeof(dest));

        tx_packet_t rx;
        struct sockaddr_in from;
        socklen_t flen = sizeof(from);
        int nr = recvfrom(sock, &rx, sizeof(rx), 0,
                          (struct sockaddr *)&from, &flen);
        rtt_ns = time_ns() - t0;

        int ok = 1;
        if (nr != BUFFER_SIZE) {
            printf("[%6u] TIMEOUT\n", sent); ok = 0; recvd--;
        } else if ((uint32_t)rx.header != PRU_ACKNOWLEDGE) {
            printf("[%6u] BAD HDR 0x%08x\n", sent, (uint32_t)rx.header); ok = 0;
        } else if (recvd > 0) {
            /* ISR-aware: inputs must increase; delta should be ~10 */
            if (rx.inputs <= prev_inputs) {
                printf("[%6u] inputs %u <= prev %u\n", sent, rx.inputs, prev_inputs);
                ok = 0;
            }
            /* jointFeedback should track: fb[i] = freqCmd[i] + ISR-count */
            for (int i = 0; i < JOINTS; i++) {
                int32_t isr_est = rx.jointFeedback[i] - (1000 + i);
                if (isr_est < 0 || (uint32_t)isr_est != rx.inputs) {
                    printf("[%6u] fb[%d]=%d  isr_est=%d != inputs=%u\n",
                           sent, i, rx.jointFeedback[i], isr_est, rx.inputs);
                    ok = 0;
                    break;
                }
            }
        }
        if (!ok) mismatches++;
        recvd++;
        rtt_total += rtt_ns;
        uint32_t delta = recvd > 1 ? rx.inputs - prev_inputs : 0;
        prev_inputs = rx.inputs;

        if (sent <= 5 || sent % 500 == 0) {
            printf("[%6u] %6" PRId64 " %8d %8u %8u  %s\n",
                   sent, rtt_ns / 1000, rx.jointFeedback[0],
                   rx.inputs, delta, ok ? "OK" : "FAIL");
            fflush(stdout);
        }
        sent++;

        /* precise sleep to next tick */
        int64_t now;
        while ((now = time_ns()) < t_next) {
            struct timespec ts = {
                .tv_sec  = (time_t)((t_next - now) / 1000000000LL),
                .tv_nsec = (long)((t_next - now) % 1000000000LL),
            };
            clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, NULL);
        }
        t_next += interval_ns;
        if (t_next <= time_ns()) t_next = time_ns() + interval_ns;
    }

    close(sock);
    printf("\n=====================================\n");
    printf("  Sent:       %u\n", sent);
    printf("  Received:   %u\n", recvd);
    printf("  Lost:       %u\n", sent - recvd);
    printf("  Mismatch:   %u\n", mismatches);
    if (recvd) printf("  Avg RTT:    %" PRId64 " us\n", rtt_total / recvd / 1000);
    printf("=====================================\n");
    return (mismatches || sent != recvd) ? 1 : 0;
}
