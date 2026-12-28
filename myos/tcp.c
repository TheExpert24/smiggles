#include "kernel.h"

#define ETH_TYPE_IPV4_HI 0x08
#define ETH_TYPE_IPV4_LO 0x00
#define IP_PROTOCOL_TCP 6
#define TCP_FLAG_FIN 0x01
#define TCP_FLAG_SYN 0x02
#define TCP_FLAG_RST 0x04
#define TCP_FLAG_ACK 0x10
#define TCP_STATE_SYN_RCVD 1
#define TCP_STATE_ESTABLISHED 2
#define TCP_STATE_SYN_SENT 3
#define TCP_STATE_FAILED 4
#define TCP_STATE_FIN_WAIT_1 5
#define TCP_STATE_FIN_WAIT_2 6
#define TCP_STATE_CLOSED 7
#define TCP_STATE_CLOSE_WAIT 8
#define TCP_STATE_CLOSING 9
#define TCP_STATE_LAST_ACK 10
#define TCP_STATE_TIME_WAIT 11
#define TCP_MAX_CONNS 8

typedef struct {
    uint8_t used;
    uint8_t state;
    uint8_t src_ip[4];
    uint8_t dst_ip[4];
    uint16_t src_port;
    uint16_t dst_port;
    uint32_t snd_nxt;
    uint32_t snd_una;
    uint32_t rcv_nxt;
    uint32_t syn_deadline;
    uint8_t syn_retries;
    uint8_t is_client;
    uint8_t peer_mac[6];
    uint8_t rx_buffer[512];
    uint16_t rx_length;
    uint8_t ooo_buffer[512];
    uint16_t ooo_length;
    uint32_t ooo_seq;
    uint8_t ooo_valid;
    uint8_t tx_buffer[32];
    uint8_t tx_length;
    uint32_t tx_seq;
    uint32_t tx_deadline;
    uint8_t tx_retries;
    uint32_t fin_deadline;
    uint32_t fin_wait_2_deadline;
    uint8_t fin_retries;
    uint8_t fin_sent;
    uint8_t peer_fin;
    uint32_t time_wait_deadline;
    uint32_t failed_deadline;
    uint32_t fin_seq;
} TcpConn;
static uint16_t tcp_receive_window(const TcpConn* c) {
    if (!c || c->rx_length >= sizeof(c->rx_buffer))
        return 0;

    return (uint16_t)(sizeof(c->rx_buffer) - c->rx_length);
}
static TCPStats tcp_stats;
static TcpConn tcp_conns[TCP_MAX_CONNS];
static int tcp_listen_enabled = 0;
static uint16_t tcp_listen_port = 0;
static uint16_t tcp_next_ip_id = 1;
static uint32_t tcp_next_isn = 0x534D1000u;

static void copy_bytes(uint8_t* dst, const uint8_t* src, int len) {
    for (int i = 0; i < len; i++) dst[i] = src[i];
}

static int bytes_equal(const uint8_t* a, const uint8_t* b, int len) {
    for (int i = 0; i < len; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

static uint16_t read_be16(const uint8_t* p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t read_be32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void write_be16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)((v >> 8) & 0xFF);
    p[1] = (uint8_t)(v & 0xFF);
}

static void write_be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)((v >> 24) & 0xFF);
    p[1] = (uint8_t)((v >> 16) & 0xFF);
    p[2] = (uint8_t)((v >> 8) & 0xFF);
    p[3] = (uint8_t)(v & 0xFF);
}

static uint16_t internet_checksum(const uint8_t* data, int len) {
    uint32_t sum = 0;

    for (int i = 0; i + 1 < len; i += 2) {
        sum += (uint16_t)((data[i] << 8) | data[i + 1]);
        while (sum > 0xFFFFu) sum = (sum & 0xFFFFu) + (sum >> 16);
    }

    if (len & 1) {
        sum += (uint16_t)(data[len - 1] << 8);
        while (sum > 0xFFFFu) sum = (sum & 0xFFFFu) + (sum >> 16);
    }

    return (uint16_t)(~sum);
}

static uint16_t tcp_checksum(const uint8_t src_ip[4], const uint8_t dst_ip[4], const uint8_t* tcp_seg, int tcp_len) {
    uint32_t sum = 0;

    sum += ((uint16_t)src_ip[0] << 8) | src_ip[1];
    sum += ((uint16_t)src_ip[2] << 8) | src_ip[3];
    sum += ((uint16_t)dst_ip[0] << 8) | dst_ip[1];
    sum += ((uint16_t)dst_ip[2] << 8) | dst_ip[3];
    sum += (uint16_t)IP_PROTOCOL_TCP;
    sum += (uint16_t)tcp_len;
    while (sum > 0xFFFFu) sum = (sum & 0xFFFFu) + (sum >> 16);

    for (int i = 0; i + 1 < tcp_len; i += 2) {
        sum += (uint16_t)((tcp_seg[i] << 8) | tcp_seg[i + 1]);
        while (sum > 0xFFFFu) sum = (sum & 0xFFFFu) + (sum >> 16);
    }

    if (tcp_len & 1) {
        sum += (uint16_t)(tcp_seg[tcp_len - 1] << 8);
        while (sum > 0xFFFFu) sum = (sum & 0xFFFFu) + (sum >> 16);
    }

    return (uint16_t)(~sum);
}

static int tcp_find_conn(const uint8_t src_ip[4], const uint8_t dst_ip[4], uint16_t src_port, uint16_t dst_port) {
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* c = &tcp_conns[i];
        if (!c->used) continue;
        if (c->src_port != src_port || c->dst_port != dst_port) continue;
        if (!bytes_equal(c->src_ip, src_ip, 4)) continue;
        if (!bytes_equal(c->dst_ip, dst_ip, 4)) continue;
        return i;
    }
    return -1;
}
static int tcp_get_route_mac(const uint8_t target_ip[4], uint8_t mac_out[6]) {
    uint8_t local_ip[4];
    uint8_t route_ip[4];
    uint8_t candidate_ip[4];
    uint8_t candidate_mac[6];

    if (!arp_get_local_ip(local_ip)) return 0;

    if (target_ip[0] == local_ip[0] &&
        target_ip[1] == local_ip[1] &&
        target_ip[2] == local_ip[2]) {
        copy_bytes(route_ip, target_ip, 4);
    } else {
        route_ip[0] = 10;
        route_ip[1] = 0;
        route_ip[2] = 2;
        route_ip[3] = 2;
    }

    for (int i = 0; i < arp_get_cache_count(); i++) {
        if (arp_get_cache_entry(i, candidate_ip, candidate_mac) &&
            bytes_equal(candidate_ip, route_ip, 4)) {
            copy_bytes(mac_out, candidate_mac, 6);
            return 1;
        }
    }

    if (!arp_send_request(route_ip)) return 0;

    for (int attempt = 0; attempt < 50000; attempt++) {
        net_poll_once();

        for (int i = 0; i < arp_get_cache_count(); i++) {
            if (arp_get_cache_entry(i, candidate_ip, candidate_mac) &&
                bytes_equal(candidate_ip, route_ip, 4)) {
                copy_bytes(mac_out, candidate_mac, 6);
                return 1;
            }
        }

        for (volatile int delay = 0; delay < 100; delay++);
    }

    return 0;
}
static int tcp_alloc_conn(void) {
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        if (!tcp_conns[i].used) return i;
    }
    return -1;
}
int tcp_local_port_in_use(uint16_t local_port) {
    if (local_port == 0) return 1;

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* c = &tcp_conns[i];

        if (!c->used || !c->is_client) continue;
        if (c->dst_port == local_port) return 1;
    }

    return 0;
}
static int tcp_send_segment(
    const uint8_t dst_mac[6],
    const uint8_t src_ip[4],
    const uint8_t dst_ip[4],
    uint16_t src_port,
    uint16_t dst_port,
    uint32_t seq,
    uint32_t ack,
    uint8_t flags,
    uint16_t window,
    const uint8_t* payload,
    int payload_len
) {
    uint8_t frame[14 + 20 + 20 + 32];
    uint8_t* ip;
    uint8_t* tcp;
    int tcp_len;
    int ip_total_len;
    Rtl8139Status status;

    if (!dst_mac || !src_ip || !dst_ip) return 0;
    if (payload_len < 0 || payload_len > 32) return 0;
    if (!rtl8139_get_status(&status) || !status.initialized) return 0;

    copy_bytes(frame + 0, dst_mac, 6);
    copy_bytes(frame + 6, status.mac, 6);
    frame[12] = ETH_TYPE_IPV4_HI;
    frame[13] = ETH_TYPE_IPV4_LO;

    tcp_len = 20 + payload_len;
    ip_total_len = 20 + tcp_len;

    ip = frame + 14;
    ip[0] = 0x45;
    ip[1] = 0x00;
    write_be16(ip + 2, (uint16_t)ip_total_len);
    write_be16(ip + 4, tcp_next_ip_id++);
    write_be16(ip + 6, 0x0000);
    ip[8] = 64;
    ip[9] = IP_PROTOCOL_TCP;
    write_be16(ip + 10, 0x0000);
    copy_bytes(ip + 12, src_ip, 4);
    copy_bytes(ip + 16, dst_ip, 4);
    write_be16(ip + 10, internet_checksum(ip, 20));

    tcp = ip + 20;
    write_be16(tcp + 0, src_port);
    write_be16(tcp + 2, dst_port);
    write_be32(tcp + 4, seq);
    write_be32(tcp + 8, ack);
    tcp[12] = 0x50; // data offset 5, no options
    tcp[13] = flags;
    write_be16(tcp + 14, window);
    write_be16(tcp + 16, 0x0000);
    write_be16(tcp + 18, 0x0000);

    if (payload_len > 0 && payload) {
        copy_bytes(tcp + 20, payload, payload_len);
    }

    write_be16(tcp + 16, tcp_checksum(src_ip, dst_ip, tcp, tcp_len));

    return rtl8139_send_frame(frame, 14 + ip_total_len) > 0 ? 1 : 0;
}
static void tcp_process_timers(void) {
    uint8_t local_ip[4];
    int have_local_ip = arp_get_local_ip(local_ip);
    uint32_t now = (uint32_t)ticks;

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* c = &tcp_conns[i];

        if (!c->used || !c->is_client) continue;
        if (c->state == TCP_STATE_FAILED) {
            if (c->failed_deadline == 0)
                c->failed_deadline = now + 182u;
            if ((int32_t)(now - c->failed_deadline) >= 0)
            c->used = 0;
            continue;
        }
        if (c->state == TCP_STATE_TIME_WAIT) {
            if ((int32_t)(now - c->time_wait_deadline) >= 0)
                c->used = 0;
            continue;
        }

        if (c->state == TCP_STATE_CLOSED) {
            c->used = 0;
            continue;
        }

        if (c->state == TCP_STATE_FIN_WAIT_2) {
            if (c->fin_wait_2_deadline != 0 &&
                (int32_t)(now - c->fin_wait_2_deadline) >= 0) {
                c->state = TCP_STATE_CLOSED;
                c->used = 0;
            }
            continue;
        }

        if (!c->fin_sent || c->fin_deadline == 0)
            continue;

        if ((int32_t)(now - c->fin_deadline) < 0)
            continue;

        if (c->fin_retries >= 5 || !have_local_ip) {
            c->state = TCP_STATE_FAILED;
            c->fin_deadline = 0;
            continue;
        }

        if (!tcp_send_segment(
            c->peer_mac, local_ip, c->src_ip,
            c->dst_port, c->src_port,
            c->fin_seq, c->rcv_nxt,
            TCP_FLAG_FIN | TCP_FLAG_ACK,
            tcp_receive_window(c), 0, 0
        )) {
            c->state = TCP_STATE_FAILED;
            c->fin_deadline = 0;
            continue;
        }

        c->fin_retries++;
        c->fin_deadline = now + (18u << c->fin_retries);
    }
}
int tcp_poll_once(void) {
    int result = net_poll_once();
    tcp_process_timers();
    return result;
}
int tcp_process_frame(const uint8_t* frame, int length) {
    int ip_available;

    if (!frame || length <= 0) return -10;

    tcp_stats.frames_polled++;

    if (length < 14 + 20 + 20) return 2;
    if (frame[12] != ETH_TYPE_IPV4_HI || frame[13] != ETH_TYPE_IPV4_LO) return 2;

    ip_available = length - 14;
    if (ip_available < (20 + 20)) return 2;

    {
        const uint8_t* ip = frame + 14;
        uint8_t version = (uint8_t)(ip[0] >> 4);
        uint8_t ihl_words = (uint8_t)(ip[0] & 0x0F);
        int ip_hlen = (int)ihl_words * 4;
        int total_len = (int)read_be16(ip + 2);

        if (version != 4 || ihl_words < 5 || ip_hlen > 60) {
            tcp_stats.parse_errors++;
            return -1;
        }

        if (total_len > ip_available || total_len < (ip_hlen + 20)) {
            tcp_stats.parse_errors++;
            return -2;
        }

        if (ip[9] != IP_PROTOCOL_TCP) return 3;

        {
            const uint8_t* tcp = ip + ip_hlen;
            int tcp_available = total_len - ip_hlen;
            uint16_t src_port = read_be16(tcp + 0);
            uint16_t dst_port = read_be16(tcp + 2);
            uint32_t seq = read_be32(tcp + 4);
            uint32_t ack = read_be32(tcp + 8);
            int tcp_hlen = (int)((tcp[12] >> 4) & 0x0F) * 4;
            uint8_t flags = tcp[13];
            int payload_len;
            uint8_t local_ip[4];
            int conn_idx;

            if (tcp_hlen < 20 || tcp_hlen > tcp_available) {
                tcp_stats.parse_errors++;
                return -3;
            }

            if (tcp_checksum(ip + 12, ip + 16, tcp, tcp_available) != 0) {
                tcp_stats.parse_errors++;
                return -4;
            }

            payload_len = tcp_available - tcp_hlen;
            tcp_stats.tcp_seen++;

            if (flags & TCP_FLAG_RST) tcp_stats.rst_seen++;

            if (!arp_get_local_ip(local_ip)) return 3;
            if (!bytes_equal(ip + 16, local_ip, 4)) return 3;

            conn_idx = tcp_find_conn(ip + 12, ip + 16, src_port, dst_port);
            if (conn_idx >= 0) {
                TcpConn* c = &tcp_conns[conn_idx];
                if (c->state == TCP_STATE_SYN_SENT) {
                    if (flags & TCP_FLAG_RST) {
                        c->state = TCP_STATE_FAILED;
                        return 1;
                    }

                    if ((flags & TCP_FLAG_SYN) &&
                        (flags & TCP_FLAG_ACK) &&
                        ack == c->snd_nxt) {
                        copy_bytes(c->peer_mac, frame + 6, 6);
                        c->rcv_nxt = seq + 1u;
                        c->snd_una = ack;

                        if (tcp_send_segment(
                            frame + 6,
                            ip + 16,
                            ip + 12,
                            dst_port,
                            src_port,
                            c->snd_nxt,
                            c->rcv_nxt,
                            TCP_FLAG_ACK,
                            tcp_receive_window(c),
                            0,
                            0
                        )) {
                            c->state = TCP_STATE_ESTABLISHED;
                            tcp_stats.established++;
                            tcp_stats.ack_sent++;
                            return 1;
                        }

                        c->state = TCP_STATE_FAILED;
                        return -5;
                    }

                    return 1;
                }

                if (c->state == TCP_STATE_FAILED) return 1;
                if (c->state == TCP_STATE_SYN_RCVD) {
                    if ((flags & TCP_FLAG_ACK) && !(flags & TCP_FLAG_SYN) && ack == c->snd_nxt) {
                        c->state = TCP_STATE_ESTABLISHED;
                        tcp_stats.established++;
                        return 1;
                    }
                    if (flags & TCP_FLAG_RST) {
                        c->used = 0;
                        return 1;
                    }
                    return 1;
                }

                if (c->state == TCP_STATE_ESTABLISHED ||c->state == TCP_STATE_FIN_WAIT_1 ||c->state == TCP_STATE_FIN_WAIT_2 ||c->state == TCP_STATE_CLOSING ||c->state == TCP_STATE_CLOSE_WAIT ||c->state == TCP_STATE_LAST_ACK || c->state == TCP_STATE_TIME_WAIT) {
                    if (flags & TCP_FLAG_RST) {
                        c->state = TCP_STATE_FAILED;
                        c->tx_length = 0;
                        c->tx_deadline = 0;
                        c->tx_retries = 0;
                        tcp_stats.rst_seen++;
                        return 1;
                    }
                    if ((flags & TCP_FLAG_SYN) &&(flags & TCP_FLAG_ACK) &&ack == c->snd_nxt &&seq + 1u == c->rcv_nxt) {
                        if (tcp_send_segment(frame + 6,ip + 16,ip + 12,dst_port,src_port,c->snd_nxt,c->rcv_nxt,TCP_FLAG_ACK,tcp_receive_window(c),0,0))
                            tcp_stats.ack_sent++;
                        return 1;
                    }
                    if (flags & TCP_FLAG_ACK) {
                        int ack_valid = (int32_t)(ack - c->snd_una) >= 0 && (int32_t)(c->snd_nxt - ack) >= 0;
                        int ack_advanced = ack_valid && (int32_t)(ack - c->snd_una) > 0;
                        if (ack_advanced)
                            c->snd_una = ack;
                        if (c->fin_sent && ack_advanced && (int32_t)(ack - (c->fin_seq + 1u)) >= 0) {
                            c->fin_deadline = 0;
                            c->fin_retries = 0;
                            if (c->state == TCP_STATE_FIN_WAIT_1) {
                                if (c->peer_fin) {
                                    c->state = TCP_STATE_TIME_WAIT;
                                    c->time_wait_deadline = (uint32_t)ticks + 2184u;
                                    c->fin_wait_2_deadline = 0;
                                }else {
                                    c->state = TCP_STATE_FIN_WAIT_2;
                                    c->fin_wait_2_deadline = (uint32_t)ticks + 131040u;
                                }
                            } else if (c->state == TCP_STATE_CLOSING) {
                                c->state = TCP_STATE_TIME_WAIT;
                                c->time_wait_deadline = (uint32_t)ticks + 2184u;
                                c->fin_wait_2_deadline = 0;
                            } else if (c->state == TCP_STATE_LAST_ACK)
                                c->state = TCP_STATE_CLOSED;
                        }
                        if (ack_valid && c->tx_length > 0 && (int32_t)(ack - c->tx_seq) > 0 && (int32_t)((c->tx_seq + c->tx_length) - ack) >= 0) {
                            uint32_t acknowledged = ack - c->tx_seq;
                            for (uint32_t j = acknowledged; j < c->tx_length; j++)
                                c->tx_buffer[j - acknowledged] = c->tx_buffer[j];
                            c->tx_seq = ack;
                            c->tx_length -= (uint8_t)acknowledged;
                            if (c->tx_length == 0) {
                                c->tx_deadline = 0;
                                c->tx_retries = 0;
                            } else {
                                c->tx_deadline = (uint32_t)ticks + 18u;
                                c->tx_retries = 0;
                            }
                        }
                    }   
                    int payload_accepted = 0;
                    uint32_t segment_seq = seq;
                    int fin_ready = 0;
                    if (payload_len > 0) {
                        if (segment_seq == c->rcv_nxt) {
                            int available = (int)sizeof(c->rx_buffer) - c->rx_length;
                            if (payload_len <= available) {
                                copy_bytes(c->rx_buffer + c->rx_length, tcp + tcp_hlen, payload_len);
                                c->rx_length += (uint16_t)payload_len;
                                c->rcv_nxt += (uint32_t)payload_len;
                                tcp_stats.rx_bytes += (uint32_t)payload_len;
                                payload_accepted = 1;
                            } else 
                                tcp_stats.rx_rejected++;
                        } else if ((int32_t)(segment_seq - c->rcv_nxt) > 0) {
                            uint32_t distance = segment_seq - c->rcv_nxt;
                            if (!c->ooo_valid &&distance <= sizeof(c->ooo_buffer) &&payload_len <= sizeof(c->ooo_buffer)) {
                                copy_bytes(c->ooo_buffer, tcp + tcp_hlen, payload_len);
                                c->ooo_seq = segment_seq;
                                c->ooo_length = (uint16_t)payload_len;
                                c->ooo_valid = 1;
                            }
                        }
                    }
                    if (c->ooo_valid && c->ooo_seq == c->rcv_nxt) {
                        int available = (int)sizeof(c->rx_buffer) - c->rx_length;
                        if (c->ooo_length <= available) {
                            copy_bytes(c->rx_buffer + c->rx_length,c->ooo_buffer,c->ooo_length);
                            c->rx_length += c->ooo_length;
                            c->rcv_nxt += c->ooo_length;
                            tcp_stats.rx_bytes += c->ooo_length;
                            c->ooo_valid = 0;
                            c->ooo_length = 0;
                        }
                    }
                    if (payload_len == 0)
                        payload_accepted = 1;
                    if (flags & TCP_FLAG_FIN) {
                        fin_ready = payload_accepted &&
                        segment_seq + (uint32_t)payload_len == c->rcv_nxt;
                        if (c->state == TCP_STATE_TIME_WAIT && c->peer_fin) {
                            c->time_wait_deadline = (uint32_t)ticks + 2184u;
                        } else if (fin_ready && !c->peer_fin) {
                            c->rcv_nxt++;
                            c->peer_fin = 1;
                            if (c->state == TCP_STATE_FIN_WAIT_1) {
                                c->state = (c->fin_deadline == 0)
                                    ? TCP_STATE_TIME_WAIT
                                    : TCP_STATE_CLOSING;
                                if (c->state == TCP_STATE_TIME_WAIT)
                                    c->time_wait_deadline = (uint32_t)ticks + 2184u;
                            } else if (c->state == TCP_STATE_FIN_WAIT_2) {
                                c->state = TCP_STATE_TIME_WAIT;
                                c->time_wait_deadline = (uint32_t)ticks + 2184u;
                                c->fin_wait_2_deadline = 0;
                            } else if (c->state == TCP_STATE_ESTABLISHED)
                                c->state = TCP_STATE_CLOSE_WAIT;
                        }
                    }
                    if (payload_len > 0 || (flags & TCP_FLAG_FIN)) {
                        if (tcp_send_segment(
                            frame + 6,
                            ip + 16,
                            ip + 12,
                            dst_port,
                            src_port,
                            c->snd_nxt,
                            c->rcv_nxt,
                            TCP_FLAG_ACK,
                            tcp_receive_window(c),
                            0,
                            0
                        )) {
                            tcp_stats.ack_sent++;
                        }
                    }

                    return 1;
                } 

                return 1;
            }

            if (tcp_listen_enabled && dst_port == tcp_listen_port && (flags & TCP_FLAG_SYN) && !(flags & TCP_FLAG_ACK)) {
                TcpConn* c;
                uint32_t isn = tcp_next_isn;
                int slot = tcp_alloc_conn();
                if (slot < 0) return -6;
                c = &tcp_conns[slot];
                c->is_client = 0;
                copy_bytes(c->peer_mac, frame + 6, 6);
                c->used = 1;
                c->state = TCP_STATE_SYN_RCVD;
                copy_bytes(c->src_ip, ip + 12, 4);
                copy_bytes(c->dst_ip, ip + 16, 4);
                c->src_port = src_port;
                c->dst_port = dst_port;
                c->rx_length = 0;
                c->ooo_length = 0;
                c->ooo_seq = 0;
                c->ooo_valid = 0;
                c->rcv_nxt = seq + 1u;
                c->snd_nxt = isn + 1u;

                if (tcp_send_segment(frame + 6, ip + 16, ip + 12, dst_port, src_port, isn, c->rcv_nxt, (uint8_t)(TCP_FLAG_SYN | TCP_FLAG_ACK), tcp_receive_window(c), 0, 0)) {
                    tcp_stats.syn_received++;
                    tcp_stats.synack_sent++;
                    tcp_next_isn += 0x101u;
                    return 1;
                }

                c->used = 0;
                return -4;
            }
        }
    }

    return 3;
}
int tcp_connect(const uint8_t remote_ip[4], uint16_t remote_port, uint16_t local_port) {
    uint8_t local_ip[4];
    uint8_t remote_mac[6];
    uint32_t isn;
    int slot;
    TcpConn* c;

    if (!remote_ip || remote_port == 0 || local_port == 0) return -1;
    if (!arp_get_local_ip(local_ip)) return -2;
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* existing = &tcp_conns[i];
        if (!existing->used || !existing->is_client) continue;
        if (existing->dst_port == local_port) return -7;
    }
    if (!tcp_get_route_mac(remote_ip, remote_mac)) return -3;

    slot = tcp_alloc_conn();
    if (slot < 0) return -4;

    isn = tcp_next_isn;
    tcp_next_isn += 0x101u;

    c = &tcp_conns[slot];

    c->used = 1;
    c->state = TCP_STATE_SYN_SENT;
    c->is_client = 1;
    copy_bytes(c->src_ip, remote_ip, 4);
    copy_bytes(c->dst_ip, local_ip, 4);

    c->src_port = remote_port;
    c->dst_port = local_port;
    c->fin_wait_2_deadline = 0;
    c->failed_deadline = 0;
    c->snd_nxt = isn + 1u;
    c->rcv_nxt = 0;
    c->syn_retries = 0;
    c->syn_deadline = (uint32_t)ticks + 18u;
    c->tx_length = 0;
    c->tx_seq = 0;
    c->rx_length = 0;
    c->ooo_length = 0;
    c->ooo_seq = 0;
    c->ooo_valid = 0;   
    c->tx_deadline = 0;
    c->tx_retries = 0;
    c->fin_deadline = 0;
    c->fin_retries = 0;
    c->fin_sent = 0;
    c->peer_fin = 0;
    c->time_wait_deadline = 0;
    if (!tcp_send_segment(
        remote_mac,
        local_ip,
        remote_ip,
        local_port,
        remote_port,
        isn,
        0,
        TCP_FLAG_SYN,
        tcp_receive_window(c),
        0,
        0
    )) {
        c->used = 0;
        return -5;
    }

    for (;;) {
        uint32_t now;

        tcp_poll_once();

        if (c->state == TCP_STATE_ESTABLISHED) return 1;

        if (c->state == TCP_STATE_FAILED) {
            c->used = 0;
            return -6;
        }

        now = (uint32_t)ticks;

        if ((int32_t)(now - c->syn_deadline) >= 0) {
            if (c->syn_retries >= 5) {
                c->used = 0;
                return 0;
            }

            if (!tcp_send_segment(
                remote_mac,
                local_ip,
                remote_ip,
                local_port,
                remote_port,
                c->snd_nxt - 1u,
                0,
                TCP_FLAG_SYN,
                tcp_receive_window(c),
                0,
                0
            )) {
                c->used = 0;
                return -5;
            }

            c->syn_retries++;
            tcp_stats.syn_retransmitted++;
            c->syn_deadline = now + (18u << c->syn_retries);
        }
    }
}
int tcp_send(uint16_t local_port, const uint8_t* payload, int payload_len) {
    uint8_t local_ip[4];

    if (!payload || payload_len <= 0) return -1;
    if (!arp_get_local_ip(local_ip)) return -2;

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* c = &tcp_conns[i];

        if (!c->used || !c->is_client) continue;
        if (c->dst_port != local_port) continue;
        if (c->state != TCP_STATE_ESTABLISHED && c->state != TCP_STATE_CLOSE_WAIT) return -3;

        if (c->tx_length > 0) return -4;

        if (payload_len > 32) payload_len = 32;

        copy_bytes(c->tx_buffer, payload, payload_len);
        c->tx_length = (uint8_t)payload_len;
        c->tx_seq = c->snd_nxt;
        c->tx_retries = 0;

        if (!tcp_send_segment(c->peer_mac,local_ip,c->src_ip,local_port,c->src_port,c->tx_seq,c->rcv_nxt,TCP_FLAG_ACK,tcp_receive_window(c),c->tx_buffer,c->tx_length)) {
            c->tx_length = 0;
            return -5;
        }

        c->snd_nxt += (uint32_t)payload_len;
        c->tx_deadline = (uint32_t)ticks + 18u;

        while (c->tx_length > 0) {
            uint32_t now;

            tcp_poll_once();

            if (c->state != TCP_STATE_ESTABLISHED && c->state != TCP_STATE_CLOSE_WAIT) return -6;
            if (c->tx_length == 0) return payload_len;

            now = (uint32_t)ticks;

            if ((int32_t)(now - c->tx_deadline) >= 0) {
                if (c->tx_retries >= 5) {
                    c->state = TCP_STATE_FAILED;
                    c->tx_length = 0;
                    return -7;
                }

                if (!tcp_send_segment(c->peer_mac,local_ip,c->src_ip,local_port,c->src_port,c->tx_seq,c->rcv_nxt,TCP_FLAG_ACK,tcp_receive_window(c),c->tx_buffer,c->tx_length)) {
                    c->state = TCP_STATE_FAILED;
                    c->tx_length = 0;
                    return -8;
                }

                c->tx_retries++;
                c->tx_deadline = now + (18u << c->tx_retries);
            }
        }

        return payload_len;
    }

    return -9;
}
int tcp_recv(uint16_t local_port, uint8_t* output, int max_length, int* out_length) {
    if (!output || max_length <= 0 || !out_length) return -1;

    *out_length = 0;

    for (int attempt = 0; attempt < 32768; attempt++) {
        tcp_poll_once();

        for (int i = 0; i < TCP_MAX_CONNS; i++) {
            TcpConn* c = &tcp_conns[i];

            if (!c->used || !c->is_client) continue;
            if (c->dst_port != local_port) continue;

            if (c->state == TCP_STATE_FAILED) return -2;

            if (c->rx_length > 0) {
                int count = c->rx_length;
                if (count > max_length) count = max_length;

                copy_bytes(output, c->rx_buffer, count);

                for (int j = count; j < c->rx_length; j++)
                    c->rx_buffer[j - count] = c->rx_buffer[j];

                c->rx_length -= (uint16_t)count;
                if (c->rx_length == 0 || tcp_receive_window(c) > 0) {
                    uint8_t local_ip[4];
                    if (arp_get_local_ip(local_ip) &&tcp_send_segment(c->peer_mac,local_ip,c->src_ip,local_port,c->src_port,c->snd_nxt,c->rcv_nxt,TCP_FLAG_ACK,tcp_receive_window(c),0,0)) {
                        tcp_stats.ack_sent++;
                        tcp_stats.window_updates++;
                    }
                }
                *out_length = count;
                return count;
            }

            if (c->peer_fin) return -3;

            if (c->state != TCP_STATE_ESTABLISHED &&c->state != TCP_STATE_CLOSE_WAIT &&c->state != TCP_STATE_FIN_WAIT_1 &&c->state != TCP_STATE_FIN_WAIT_2 &&c->state != TCP_STATE_CLOSING &&c->state != TCP_STATE_LAST_ACK &&c->state != TCP_STATE_TIME_WAIT)
                return -2;
        }
        for (volatile int delay = 0; delay < 500; delay++);
    }

    return 0;
}
int tcp_close_client(uint16_t local_port) {
    uint8_t local_ip[4];

    if (!arp_get_local_ip(local_ip)) return -1;

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* c = &tcp_conns[i];

        if (!c->used || !c->is_client) continue;
        if (c->dst_port != local_port) continue;

        if (c->state != TCP_STATE_ESTABLISHED &&c->state != TCP_STATE_CLOSE_WAIT)
            return -2;

        if (c->tx_length > 0) return -3;

        c->fin_seq = c->snd_nxt;
        c->fin_sent = 1;
        c->fin_retries = 0;
        c->fin_deadline = (uint32_t)ticks + 18u;
        c->state = c->peer_fin
            ? TCP_STATE_LAST_ACK
            : TCP_STATE_FIN_WAIT_1;

        if (!tcp_send_segment(c->peer_mac, local_ip, c->src_ip,local_port, c->src_port,c->fin_seq, c->rcv_nxt,TCP_FLAG_FIN | TCP_FLAG_ACK,tcp_receive_window(c), 0, 0)) {
            c->fin_sent = 0;
            c->fin_deadline = 0;
            c->state = c->peer_fin
                ? TCP_STATE_CLOSE_WAIT
                : TCP_STATE_ESTABLISHED;
            return -4;
        }

        c->snd_nxt++;
        return 1;
    }

    return 0;
}
int tcp_set_listen_port(uint16_t port) {
    if (port == 0) return 0;
    tcp_listen_enabled = 1;
    tcp_listen_port = port;
    return 1;
}

int tcp_clear_listen_port(void) {
    tcp_listen_enabled = 0;
    tcp_listen_port = 0;
    return 1;
}

int tcp_get_listen_port(uint16_t* out_port) {
    if (!out_port) return 0;
    *out_port = tcp_listen_port;
    return tcp_listen_enabled ? 1 : 0;
}

int tcp_get_stats(TCPStats* out_stats) {
    if (!out_stats) return 0;
    *out_stats = tcp_stats;
    return 1;
}

int tcp_get_conn_count(void) {
    int count = 0;
    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        if (tcp_conns[i].used) count++;
    }
    return count;
}

int tcp_get_conn_info(int index, TCPConnInfo* out_info) {
    int seen = 0;

    if (index < 0 || !out_info) return 0;

    for (int i = 0; i < TCP_MAX_CONNS; i++) {
        TcpConn* c = &tcp_conns[i];
        if (!c->used) continue;
        if (seen == index) {
            copy_bytes(out_info->src_ip, c->src_ip, 4);
            copy_bytes(out_info->dst_ip, c->dst_ip, 4);
            out_info->src_port = c->src_port;
            out_info->dst_port = c->dst_port;
            out_info->state = c->state;
            return 1;
        }
        seen++;
    }

    return 0;
}
