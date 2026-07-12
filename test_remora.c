/*
 * test_remora.c  —  Remora-protocol UDP client for W6300-EVB-Pico2
 *
 * Sends PRU_WRITE packets at 1 KHz (1 ms interval) using
 * clock_nanosleep() for precise timing, validates ping-pong
 * delayed responses (PRU_ACKNOWLEDGE with previous-cycle data).
 *
 * Build:  gcc -O2 -o test_remora test_remora.c
 * Run:    ./test_remora [count]    (default: run until Ctrl-C)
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

/* Packed structs matching remora-eth-3.0.h wire format */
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

static volatile int g_running = 1;

static void sigint_handler(int sig) { (void)sig; g_running = 0; }

/* ---------- helpers ---------- */
static int64_t timespec_to_ns(struct timespec ts) {
    return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static int64_t time_now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return timespec_to_ns(ts);
}

int main(int argc, char **argv) {
    signal(SIGINT, sigint_handler);

    /* ---- parse optional packet count ---- */
    long max_packets = 0;  /* 0 = unlimited */
    if (argc > 1) max_packets = strtol(argv[1], NULL, 10);

    /* ---- create UDP socket ---- */
    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) { perror("socket"); return 1; }

    struct timeval tv = { .tv_sec = 0, .tv_usec = 500000 };  /* 500 ms */
    if (setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv)) < 0)
        { perror("setsockopt"); return 1; }

    struct sockaddr_in dest = {
        .sin_family = AF_INET,
        .sin_port   = htons(PORT),
    };
    if (inet_pton(AF_INET, HOST, &dest.sin_addr) != 1)
        { fprintf(stderr, "inet_pton failed\n"); return 1; }

    printf("Remora C client -> %s:%u @ 1 KHz\n", HOST, PORT);
    printf("%8s  %s\n", "seq", "rtt_us  fb[0]  inputs  status");
    fflush(stdout);

    /* ---- stats ---- */
    uint32_t sent      = 0;
    uint32_t received  = 0;
    uint32_t mismatches = 0;
    int64_t  rtt_total_ns = 0;

    /* ---- timing ---- */
    const int64_t interval_ns = 1000000LL;  /* 1 ms */
    int64_t t_next = time_now_ns() + interval_ns;

    while (g_running && (!max_packets || (long)sent < max_packets)) {
        /* ---- build PRU_WRITE packet ---- */
        rx_packet_t tx = {0};
        tx.header      = (int32_t)PRU_WRITE;
        tx.jointEnable = 0x3F;
        tx.outputs     = sent;
        for (int i = 0; i < JOINTS;  i++) tx.jointFreqCmd[i] = 1000 + i;
        for (int i = 0; i < VARIABLES; i++) tx.setPoint[i] = (float)(1000 + JOINTS + i);

        int64_t t_before = time_now_ns();
        ssize_t n = sendto(sock, &tx, BUFFER_SIZE, 0,
                           (struct sockaddr *)&dest, sizeof(dest));
        if (n != BUFFER_SIZE) { perror("sendto"); break; }

        /* ---- receive response ---- */
        tx_packet_t rx;
        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        ssize_t nr = recvfrom(sock, &rx, sizeof(rx), 0,
                              (struct sockaddr *)&from, &fromlen);
        int64_t t_after = time_now_ns();
        int64_t rtt_ns  = t_after - t_before;

        int ok = 1;
        if (nr != BUFFER_SIZE) {
            printf("  [%6u] --- TIMEOUT ---\n", sent);
            sent++;
            received--;
            ok = 0;
        } else if ((uint32_t)rx.header != PRU_ACKNOWLEDGE) {
            printf("  [%6u] BAD HDR 0x%08x\n", sent, (uint32_t)rx.header);
            ok = 0;
        } else if (sent > 0) {
            /* validate feedback: packet 0 is all-zeros (expected) */
            for (int i = 0; i < JOINTS; i++) {
                int32_t exp = (1000 + i) + (int32_t)sent;
                if (rx.jointFeedback[i] != exp) { ok = 0; break; }
            }
            for (int i = 0; i < VARIABLES; i++) {
                float exp = (float)(1000 + JOINTS + i);
                if (rx.processVariable[i] != exp) { ok = 0; break; }
            }
            if (rx.inputs != sent) ok = 0;
        }

        if (!ok) mismatches++;
        received++;
        rtt_total_ns += rtt_ns;

        /* report every 500th or first few */
        if (sent <= 5 || sent % 500 == 0) {
            printf("[%6u] %6" PRId64 " %6d %8u  %s\n",
                   sent, rtt_ns / 1000, rx.jointFeedback[0],
                   rx.inputs, ok ? "OK" : "FAIL");
            fflush(stdout);
        }

        sent++;

        /* ---- precise sleep until next tick ---- */
        int64_t now;
        while ((now = time_now_ns()) < t_next) {
            struct timespec ts = {
                .tv_sec  = (time_t)((t_next - now) / 1000000000LL),
                .tv_nsec = (long)((t_next - now) % 1000000000LL),
            };
            clock_nanosleep(CLOCK_MONOTONIC, 0, &ts, NULL);
        }
        t_next += interval_ns;

        /* catch up if we fell behind */
        if (t_next <= time_now_ns())
            t_next = time_now_ns() + interval_ns;
    }

    close(sock);

    /* ---- summary ---- */
    double avg_rtt_us = received ? (double)rtt_total_ns / received / 1000.0 : 0;
    printf("\n==================================\n");
    printf("  Sent:      %u\n", sent);
    printf("  Received:  %u\n", received);
    printf("  Lost:      %u\n", sent - received);
    printf("  Mismatch:  %u\n", mismatches);
    printf("  Avg RTT:   %.1f us\n", avg_rtt_us);
    printf("==================================\n");

    return (mismatches || sent != received) ? 1 : 0;
}
