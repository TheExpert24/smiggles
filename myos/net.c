#include "kernel.h"

#define IP_PROTOCOL_ICMP 1
#define IP_PROTOCOL_TCP 6
#define IP_PROTOCOL_UDP 17

int net_poll_once(void) {
    uint8_t frame[1600];
    int length = 0;

    int rx = rtl8139_poll_receive(frame, sizeof(frame), &length);
    if (rx <= 0) return rx;

    arp_process_frame(frame, length);

    int ipv4_result = ipv4_validate_frame(frame, length);
    if (ipv4_result != 1) return ipv4_result;

    const uint8_t* ip = frame + 14;
    uint8_t protocol = ip[9];

    if (protocol == IP_PROTOCOL_ICMP) {
        icmp_process_frame(frame, length);
        return 3;
    }

    if (protocol == IP_PROTOCOL_UDP) {
        udp_process_frame(frame, length);
        return 3;
    }

    if (protocol == IP_PROTOCOL_TCP) {
        tcp_process_frame(frame, length);
        return 3;
    }

    return 3;
}
