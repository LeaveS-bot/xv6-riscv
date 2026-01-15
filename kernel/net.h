#ifndef NET_H
#define NET_H

#include "types.h"

#define MBUF_SIZE      2048
#define MBUF_HEADROOM  64

#define ETH_ADDR_LEN 6
#define ETH_TYPE_IP  0x0800
#define ETH_TYPE_ARP 0x0806
#define ETH_HDR_LEN 14
#define ETH_MIN_LEN 60

#define IP_PROTO_ICMP 1
#define IP_PROTO_UDP 17
#define UDP_MAX_PAYLOAD (MBUF_SIZE - MBUF_HEADROOM - ETH_HDR_LEN - 20 - 8)
#define IP_PROTO_TCP 6

#define TCP_MAX_PAYLOAD (MBUF_SIZE - MBUF_HEADROOM - ETH_HDR_LEN - 20 - 20)

// TCP flags
#define TCP_FLAG_FIN 0x01
#define TCP_FLAG_SYN 0x02
#define TCP_FLAG_RST 0x04
#define TCP_FLAG_PSH 0x08
#define TCP_FLAG_ACK 0x10

// Connection limits
#define TCP_MAX_CONN 8
#define TCP_RECV_MAX 4096

// Connection states
enum tcp_state {
  TCP_CLOSED = 0,
  TCP_SYN_SENT,
  TCP_ESTABLISHED,
  TCP_FIN_WAIT1,
  TCP_FIN_WAIT2,
  TCP_CLOSE_WAIT,
  TCP_LAST_ACK,
  TCP_TIME_WAIT,
};
struct eth_hdr {
  uint8 dst[ETH_ADDR_LEN];
  uint8 src[ETH_ADDR_LEN];
  uint16 type;
} __attribute__((packed));

struct mbuf {
  struct mbuf *next;
  char *head;
  uint len;
  char buf[MBUF_SIZE];
};

extern int net_debug;

struct mbuf *mbufalloc(void);
void mbuffree(struct mbuf *m);
void *mbufput(struct mbuf *m, uint len);
void *mbufpush(struct mbuf *m, uint len);
void *mbufpull(struct mbuf *m, uint len);
void mbuftrim(struct mbuf *m, uint len);

void net_init(void);
int net_tx(struct mbuf *m);
void net_rx(struct mbuf *m);
const uint8 *net_mac(void);
void net_set_hwaddr(const uint8 mac[ETH_ADDR_LEN]);
const uint8 *net_ip(void);
int net_send_ping(const uint8 ip[4]);
int net_udp_send(const uint8 dst_ip[4], uint16 sport, uint16 dport, const char *payload, int len);
int net_udp_recv(uint16 port, char *buf, int maxlen, uint8 src_ip[4], uint16 *src_port, int timeout_ticks);
int net_tcp_connect(const uint8 dst_ip[4], uint16 dport, uint16 sport);
int net_tcp_send(int cid, const char *buf, int len);
int net_tcp_recv(int cid, char *buf, int maxlen, int timeout_ticks);
int net_tcp_close(int cid);

#endif // NET_H
