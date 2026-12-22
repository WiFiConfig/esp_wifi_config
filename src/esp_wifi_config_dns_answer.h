/**
 * @file esp_wifi_config_dns_answer.h
 * @brief Turns a captive-portal DNS query into its answer, in place.
 *
 * Header-only and free of any ESP-IDF dependency so that a host build can
 * include it directly (see test/dns_answer). Kept out of the SRCS list for
 * the same reason as esp_wifi_config_uri.h: CMakeLists.txt explains why adding
 * a translation unit there shifts link order and with it the image.
 */
#ifndef ESP_WIFI_CONFIG_DNS_ANSWER_H
#define ESP_WIFI_CONFIG_DNS_ANSWER_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WCFG_DNS_HEADER_LEN 12  ///< Fixed DNS header (RFC 1035 4.1.1)
#define WCFG_DNS_ANSWER_LEN 16  ///< The A record appended after the question

/**
 * Buffer that holds any answerable query and its reply: the header, the
 * longest legal question (a 255-octet name, QTYPE, QCLASS) and the answer.
 * A longer datagram can only add records after the question -- an EDNS0 OPT
 * record, say -- and the reply drops those anyway, so a receive that truncates
 * to this size loses nothing the answer needs.
 */
#define WCFG_DNS_BUF_SIZE   (WCFG_DNS_HEADER_LEN + 255 + 4 + WCFG_DNS_ANSWER_LEN)

/**
 * Rewrite the query in @p buf into a reply that answers its one question with
 * an A record for @p ip.
 *
 * The reply is the header, the question exactly as received, and one 16-byte
 * answer whose name is a pointer back to the question. Anything the query
 * carried after its question (an EDNS0 OPT record, say) is dropped, and the
 * counts say so: ANCOUNT=1, NSCOUNT=ARCOUNT=0.
 *
 * Every byte of the query comes from whoever is associated to the SoftAP, so
 * nothing in it is trusted. The QNAME walk stays inside @p len, and the
 * answer is only written when it fits in @p cap. Only a standard query
 * (QR=0, OPCODE=0) with exactly one question whose name is plain labels gets
 * an answer: no compression pointer is followed, since a question has nothing
 * earlier to point at. Never answering a response matters on its own: a
 * reply sent to a spoofed source of our own port 53 would come back as a
 * query and loop forever.
 *
 * @param buf  The query as received; overwritten with the reply on success.
 *             Left untouched when the query is dropped.
 * @param len  Bytes received into @p buf.
 * @param cap  Size of @p buf.
 * @param ip   IPv4 address to answer with, in network byte order (as in
 *             esp_ip4_addr_t.addr).
 * @return Length of the reply, or 0 meaning "drop the query, send nothing".
 */
static inline size_t wcfg_dns_answer(uint8_t *buf, size_t len, size_t cap, uint32_t ip)
{
    static const uint8_t hdr[10] = {   // header from the flags on
        0x81, 0x80,     // QR=1 RD=1 RA=1, RCODE=0 (no error)
        0x00, 0x01,     // QDCOUNT = 1 (as checked)
        0x00, 0x01,     // ANCOUNT = 1
        0x00, 0x00,     // NSCOUNT = 0
        0x00, 0x00,     // ARCOUNT = 0: nothing after the question is kept
    };
    static const uint8_t rr[WCFG_DNS_ANSWER_LEN - 4] = {
        0xC0, 0x0C,     // Name: pointer to the question at offset 12
        0x00, 0x01,     // Type A
        0x00, 0x01,     // Class IN
        0, 0, 0, 60,    // TTL 60 s
        0x00, 0x04,     // RDLENGTH: one IPv4 address
    };
    size_t off = WCFG_DNS_HEADER_LEN;

    // Standard query (QR=0, OPCODE=0) with QDCOUNT == 1
    if (len < WCFG_DNS_HEADER_LEN || len > cap ||
        (buf[2] & 0xF8) != 0 || buf[4] != 0 || buf[5] != 1) {
        return 0;
    }

    // QNAME: labels of 0-63 bytes, ending in the root label, all inside len
    while (off < len && buf[off] != 0) {
        if (buf[off] & 0xC0) {
            return 0;   // compression pointer or reserved label type
        }
        off += buf[off] + 1;
    }
    off += 5;   // root label + QTYPE + QCLASS
    if (off > len || off + WCFG_DNS_ANSWER_LEN > cap) {
        return 0;
    }

    memcpy(&buf[2], hdr, sizeof(hdr));
    memcpy(&buf[off], rr, sizeof(rr));
    memcpy(&buf[off + sizeof(rr)], &ip, 4);
    return off + WCFG_DNS_ANSWER_LEN;
}

#ifdef __cplusplus
}
#endif

#endif // ESP_WIFI_CONFIG_DNS_ANSWER_H
