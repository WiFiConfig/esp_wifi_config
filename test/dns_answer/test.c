/*
 * Host test for wcfg_dns_answer() -- the in-place captive DNS answer behind
 * dns_server_task() in src/esp_wifi_config_dns.c.
 *
 *   ./test/dns_answer/run.sh
 */
#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "esp_wifi_config_dns_answer.h"

#define CAP   512   /* larger than WCFG_DNS_BUF_SIZE: the builder works for any cap */
#define GUARD 64    /* bytes past CAP that must never be written */

static const uint8_t AP_IP[4] = { 192, 168, 4, 1 };
static int failures = 0;

#define CHECK(cond, ...) do { \
    if (!(cond)) { failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                   printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t ap_ip(void)
{
    uint32_t ip;
    memcpy(&ip, AP_IP, 4);  /* network byte order, as esp_ip4_addr_t.addr */
    return ip;
}

/* Header: id 0x1234, RD=1, QDCOUNT=1, ARCOUNT as given. */
static size_t put_header(uint8_t *p, uint8_t flags_hi, uint8_t qd_hi, uint8_t qd_lo, uint8_t ar)
{
    const uint8_t h[12] = { 0x12, 0x34, flags_hi, 0x00, qd_hi, qd_lo, 0, 0, 0, 0, 0, ar };
    memcpy(p, h, sizeof(h));
    return sizeof(h);
}

/* "a.b.c" -> 1 'a' 1 'b' 1 'c' 0 */
static size_t put_name(uint8_t *p, const char *dotted)
{
    size_t n = 0;
    while (*dotted) {
        const char *dot = strchr(dotted, '.');
        size_t l = dot ? (size_t)(dot - dotted) : strlen(dotted);
        p[n++] = (uint8_t)l;
        memcpy(&p[n], dotted, l);
        n += l;
        dotted += l + (dot ? 1 : 0);
    }
    p[n++] = 0;
    return n;
}

static size_t put_qtype_class(uint8_t *p, uint16_t qtype)
{
    p[0] = (uint8_t)(qtype >> 8); p[1] = (uint8_t)qtype; p[2] = 0; p[3] = 1;
    return 4;
}

/* Runs the builder on a CAP-sized buffer followed by a guard band.
 * Returns the reply length; checks that nothing past cap was written and that
 * a dropped query is left exactly as it was. */
static size_t run(uint8_t *buf, size_t len, size_t cap)
{
    uint8_t before[CAP + GUARD];
    memset(&buf[len], 0xA5, CAP + GUARD - len);
    memcpy(before, buf, sizeof(before));
    size_t got = wcfg_dns_answer(buf, len, cap, ap_ip());
    CHECK(memcmp(&buf[cap], &before[cap], CAP + GUARD - cap) == 0,
          "wrote past cap (len=%zu cap=%zu)", len, cap);
    CHECK(got <= cap, "reply %zu longer than cap %zu", got, cap);
    if (got == 0) {
        CHECK(memcmp(buf, before, sizeof(before)) == 0, "dropped query was modified (len=%zu)", len);
    }
    return got;
}

/* A well-formed reply to a query whose question ends at qend. */
static void expect_answer(const uint8_t *buf, size_t got, const uint8_t *query, size_t qend,
                          const char *what)
{
    static const uint8_t rr[12] = { 0xC0, 0x0C, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4 };
    CHECK(got == qend + 16, "%s: length %zu, want %zu", what, got, qend + 16);
    if (got != qend + 16) return;
    CHECK(buf[0] == query[0] && buf[1] == query[1], "%s: id not kept", what);
    CHECK(buf[2] == 0x81 && buf[3] == 0x80, "%s: flags %02x%02x", what, buf[2], buf[3]);
    CHECK(buf[4] == 0 && buf[5] == 1, "%s: QDCOUNT", what);
    CHECK(buf[6] == 0 && buf[7] == 1, "%s: ANCOUNT", what);
    CHECK(!buf[8] && !buf[9] && !buf[10] && !buf[11], "%s: NSCOUNT/ARCOUNT not zero", what);
    CHECK(memcmp(&buf[12], &query[12], qend - 12) == 0, "%s: question changed", what);
    CHECK(memcmp(&buf[qend], rr, sizeof(rr)) == 0, "%s: answer RR header", what);
    CHECK(memcmp(&buf[qend + 12], AP_IP, 4) == 0, "%s: answer address", what);
}

static void test_well_formed(void)
{
    uint8_t buf[CAP + GUARD], q[CAP + GUARD];
    size_t n;

    /* Plain A query */
    n = put_header(q, 0x01, 0, 1, 0);
    n += put_name(&q[n], "connectivitycheck.gstatic.com");
    n += put_qtype_class(&q[n], 1);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, CAP), q, n, "A query");

    /* Our own reply, fed back in (a spoofed query from our port 53 to itself
     * would make it arrive that way): dropped, so it cannot loop */
    CHECK(run(buf, n + 16, CAP) == 0, "own reply was answered");

    /* AAAA query: still answered with the A record, as before */
    n = put_header(q, 0x01, 0, 1, 0);
    n += put_name(&q[n], "captive.apple.com");
    n += put_qtype_class(&q[n], 28);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, CAP), q, n, "AAAA query");

    /* RD=0 is answered too */
    n = put_header(q, 0x00, 0, 1, 0);
    n += put_name(&q[n], "example.com");
    n += put_qtype_class(&q[n], 1);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, CAP), q, n, "RD=0 query");

    /* EDNS0: the OPT record after the question is dropped, ARCOUNT -> 0 */
    static const uint8_t opt[11] = { 0, 0x00, 0x29, 0x04, 0xD0, 0, 0, 0, 0, 0, 0 };
    n = put_header(q, 0x01, 0, 1, 1);
    n += put_name(&q[n], "msftconnecttest.com");
    size_t qend = n + put_qtype_class(&q[n], 1);
    memcpy(&q[qend], opt, sizeof(opt));
    memcpy(buf, q, qend + sizeof(opt));
    expect_answer(buf, run(buf, qend + sizeof(opt), CAP), q, qend, "EDNS0 query");

    /* Root name */
    n = put_header(q, 0x01, 0, 1, 0);
    n += put_name(&q[n], "");
    n += put_qtype_class(&q[n], 2);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, CAP), q, n, "root query");

    /* Longest legal name (255 octets on the wire) */
    char name[260];
    memset(name, 'x', sizeof(name));
    for (int i = 63; i < 253; i += 64) name[i] = '.';
    name[253] = '\0';
    n = put_header(q, 0x01, 0, 1, 0);
    size_t nl = put_name(&q[n], name);
    CHECK(nl == 255, "test setup: name is %zu octets", nl);
    n += nl;
    n += put_qtype_class(&q[n], 1);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, CAP), q, n, "255-octet name");
    /* ...and it is what WCFG_DNS_BUF_SIZE is sized for, exactly */
    CHECK(n + 16 == WCFG_DNS_BUF_SIZE, "WCFG_DNS_BUF_SIZE is %d, longest reply %zu",
          WCFG_DNS_BUF_SIZE, n + 16);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, WCFG_DNS_BUF_SIZE), q, n, "255-octet name, WCFG_DNS_BUF_SIZE");

    /* The answer fits exactly: question ends at cap - 16 */
    n = put_header(q, 0x01, 0, 1, 0);
    n += put_name(&q[n], "abc");
    n += put_qtype_class(&q[n], 1);
    memcpy(buf, q, n);
    expect_answer(buf, run(buf, n, n + 16), q, n, "exact fit");
}

static void test_rejected(void)
{
    uint8_t buf[CAP + GUARD];
    size_t n, qend;

    /* Shorter than a header */
    for (size_t len = 0; len < 12; len++) {
        put_header(buf, 0x01, 0, 1, 0);
        CHECK(run(buf, len, CAP) == 0, "runt of %zu bytes answered", len);
    }

    /* Header only: no question */
    n = put_header(buf, 0x01, 0, 1, 0);
    CHECK(run(buf, n, CAP) == 0, "header-only query answered");

    /* A response (QR=1), and every non-zero opcode */
    for (unsigned hi = 0x08; hi < 0x100; hi += 0x08) {
        n = put_header(buf, (uint8_t)hi, 0, 1, 0);
        n += put_name(&buf[n], "example.com");
        n += put_qtype_class(&buf[n], 1);
        CHECK(run(buf, n, CAP) == 0, "flags 0x%02x00 answered", hi);
    }

    /* QDCOUNT other than 1 */
    static const uint8_t qd[][2] = { {0, 0}, {0, 2}, {1, 1}, {0xFF, 0xFF} };
    for (size_t i = 0; i < sizeof(qd) / sizeof(qd[0]); i++) {
        n = put_header(buf, 0x01, qd[i][0], qd[i][1], 0);
        n += put_name(&buf[n], "example.com");
        n += put_qtype_class(&buf[n], 1);
        CHECK(run(buf, n, CAP) == 0, "QDCOUNT %02x%02x answered", qd[i][0], qd[i][1]);
    }

    /* Compression pointer and the reserved label types (0x40, 0x80) */
    static const uint8_t bad_label[] = { 0xC0, 0x40, 0x80, 0xFF };
    for (size_t i = 0; i < sizeof(bad_label); i++) {
        n = put_header(buf, 0x01, 0, 1, 0);
        buf[n++] = 3; memcpy(&buf[n], "www", 3); n += 3;
        buf[n++] = bad_label[i]; buf[n++] = 0x0C;
        n += put_qtype_class(&buf[n], 1);
        CHECK(run(buf, n, CAP) == 0, "label byte 0x%02x answered", bad_label[i]);
    }

    /* Question cut short: inside a label, before the root label, inside
     * QTYPE/QCLASS */
    for (size_t len = 13; ; len++) {
        n = put_header(buf, 0x01, 0, 1, 0);
        n += put_name(&buf[n], "example.com");
        qend = n + put_qtype_class(&buf[n], 1);
        if (len >= qend) break;
        CHECK(run(buf, len, CAP) == 0, "question truncated at %zu of %zu answered", len, qend);
    }

    /* A label that claims to run past the end of the packet */
    n = put_header(buf, 0x01, 0, 1, 0);
    buf[n++] = 63; memcpy(&buf[n], "abc", 3); n += 3;
    CHECK(run(buf, n, CAP) == 0, "overlong label answered");

    /* len > cap is a caller bug, never answered */
    n = put_header(buf, 0x01, 0, 1, 0);
    n += put_name(&buf[n], "a");
    n += put_qtype_class(&buf[n], 1);
    CHECK(run(buf, n, n - 1) == 0, "len > cap answered");

    /* One byte short of room for the answer */
    CHECK(run(buf, n, n + 15) == 0, "answer without room answered");
}

/* The overflow this replaced: a full-size query whose question ends at, or
 * whose last label runs past, the end of the buffer. */
static void test_full_size(size_t cap)
{
    uint8_t buf[CAP + GUARD];

    /* Well-formed questions ending anywhere near the end: answered exactly
     * when the 16-byte answer still fits. */
    for (size_t qlen = cap - 40; qlen <= cap; qlen++) {
        size_t n = put_header(buf, 0x01, 0, 1, 0);
        size_t need = qlen - n - 5;     /* label bytes before the root label */
        if (need == 1) continue;        /* a lone length byte would be the root */
        while (need > 0) {
            size_t l = need - 1 > 63 ? 63 : need - 1;
            if (need - (l + 1) == 1) l--;   /* never leave a 1-byte remainder */
            buf[n] = (uint8_t)l;
            memset(&buf[n + 1], 'a', l);
            n += l + 1;
            need -= l + 1;
        }
        buf[n++] = 0;
        n += put_qtype_class(&buf[n], 1);
        CHECK(n == qlen, "test setup: question is %zu bytes, want %zu", n, qlen);
        size_t got = run(buf, qlen, cap);
        if (qlen + 16 <= cap) {
            CHECK(got == qlen + 16, "%zu-byte question: reply %zu", qlen, got);
        } else {
            CHECK(got == 0, "%zu-byte question answered past the buffer (%zu)", qlen, got);
        }
    }

    /* Labels that run to or past the end of a full-size packet, ending the
     * walk at every offset near it */
    for (size_t tail = 0; tail < 80; tail++) {
        size_t n = put_header(buf, 0x01, 0, 1, 0);
        while (n + 64 <= cap - tail) {
            buf[n] = 63;
            memset(&buf[n + 1], 'a', 63);
            n += 64;
        }
        buf[n] = 63;
        memset(&buf[n + 1], 'b', cap - n - 1);
        size_t got = run(buf, cap, cap);
        CHECK(got == 0, "%zu-byte query (tail %zu) answered with %zu bytes", cap, tail, got);
    }
}

/* Random packets: whatever comes in, nothing is written past cap, a dropped
 * query is left alone, and every reply is a well-formed answer. */
static void test_random(void)
{
    uint8_t buf[CAP + GUARD], q[CAP + GUARD];
    uint32_t s = 12345;
    unsigned answered = 0;
    for (int iter = 0; iter < 200000; iter++) {
        s = s * 1103515245u + 12345u;
        size_t len = (s >> 8) % (CAP + 1);
        size_t cap = len + ((s >> 20) % 32);
        if (cap > CAP) cap = CAP;
        for (size_t i = 0; i < len; i++) {
            s = s * 1103515245u + 12345u;
            /* Mostly small label lengths so that some walks finish */
            q[i] = (uint8_t)((s >> 24) & ((s & 0x100) ? 0x0F : 0xFF));
        }
        if (len >= 12 && (iter & 1)) {  /* half of them look like queries */
            q[2] &= 0x07; q[4] = 0; q[5] = 1;
        }
        memcpy(buf, q, len);
        size_t got = run(buf, len, cap);
        if (got) {
            answered++;
            expect_answer(buf, got, q, got - 16, "random");
        }
    }
    CHECK(answered > 0, "random: nothing was ever answered");
}

int main(void)
{
    test_well_formed();
    test_rejected();
    test_full_size(CAP);
    test_full_size(WCFG_DNS_BUF_SIZE);
    test_random();
    printf("%s: dns_answer\n", failures ? "FAIL" : "PASS");
    return failures ? 1 : 0;
}
