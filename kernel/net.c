#include "types.h"
#include "param.h"
#include "spinlock.h"
#include "defs.h"
#include "net.h"

#define NET_IP0 10
#define NET_IP1 0
#define NET_IP2 2
#define NET_IP3 15
#define NET_GW0 10
#define NET_GW1 0
#define NET_GW2 2
#define NET_GW3 2

struct ip_hdr {
  uint8 ver_ihl;
  uint8 tos;
  uint16 tot_len;
  uint16 id;
  uint16 frag_off;
  uint8 ttl;
  uint8 protocol;
  uint16 checksum;
  uint8 src[4];
  uint8 dst[4];
} __attribute__((packed));

struct arp_pkt {
  uint16 htype;
  uint16 ptype;
  uint8 hlen;
  uint8 plen;
  uint16 oper;
  uint8 sha[ETH_ADDR_LEN];
  uint8 spa[4];
  uint8 tha[ETH_ADDR_LEN];
  uint8 tpa[4];
} __attribute__((packed));

struct icmp_echo {
  uint8 type;
  uint8 code;
  uint16 checksum;
  uint16 id;
  uint16 seq;
} __attribute__((packed));

struct udp_hdr {
  uint16 src;
  uint16 dst;
  uint16 len;
  uint16 checksum;
} __attribute__((packed));

#define UDP_MAX_SOCK 16
#define UDP_MAX_QUEUE 32

// forward decls for TCP types used in prototypes
struct tcp_hdr;
struct tcp_conn;

static uint16 udp_checksum(const uint8 src[4], const uint8 dst[4],
                           struct udp_hdr *udp, const char *payload, int payload_len);
static void udp_enqueue(uint16 dport, const uint8 sip[4], uint16 sport,
                        const char *payload, int len);
static uint16 tcp_checksum(const uint8 src[4], const uint8 dst[4],
                           struct tcp_hdr *tcp, const char *payload, int len);
static void tcp_send_seg(struct tcp_conn *c, uint16 flags,
                         const char *payload, int len);
static struct tcp_conn *tcp_lookup(uint16 lport, const uint8 sip[4], uint16 sport);
static struct tcp_conn *tcp_lookup_syn(uint16 lport);

static struct spinlock net_lock;
static uint8 hw_mac[ETH_ADDR_LEN];
static uint8 host_ip[4] = {NET_IP0, NET_IP1, NET_IP2, NET_IP3};
static uint8 gw_ip[4] = {NET_GW0, NET_GW1, NET_GW2, NET_GW3};
int net_debug = 1;
static const uint8 gw_mac_fallback[ETH_ADDR_LEN] = {0x52, 0x54, 0x00, 0x12, 0x34, 0x02}; // qemu slirp default

static void
print_mac(const uint8 mac[ETH_ADDR_LEN])
{
  printf("%x:%x:%x:%x:%x:%x",
         (uint)mac[0], (uint)mac[1], (uint)mac[2],
         (uint)mac[3], (uint)mac[4], (uint)mac[5]);
}

struct arp_entry {
  uint8 ip[4];
  uint8 mac[ETH_ADDR_LEN];
  int valid;
};

#define ARP_CACHE_SIZE 8
static struct arp_entry arp_cache[ARP_CACHE_SIZE];
static struct spinlock arp_lock;
static char arp_wait_chan;

static struct {
  int waiting;
  uint16 id;
  uint16 seq;
  int reply;
} ping_state;
static uint16 next_ping_id = 1;
static uint16 next_ping_seq = 1;
static struct spinlock ping_lock;
static char ping_wait_chan;

struct udp_dgram {
  struct udp_dgram *next;
  uint16 len;
  uint16 sport;
  uint8 sip[4];
  char data[0];
};

struct udp_sock {
  struct spinlock lock;
  int used;
  uint16 port;
  int qlen;
  struct udp_dgram *head;
  struct udp_dgram *tail;
  char wait;
};

static struct udp_sock udp_socks[UDP_MAX_SOCK];
static uint16 udp_ephemeral = 40000;

struct tcp_hdr {
  uint16 src;
  uint16 dst;
  uint32 seq;
  uint32 ack;
  uint16 offset_flags; // data offset (4 bits) + flags (12 bits)
  uint16 win;
  uint16 checksum;
  uint16 urgptr;
} __attribute__((packed));

struct tcp_seg {
  struct tcp_seg *next;
  int len;
  char data[0];
};

struct tcp_conn {
  struct spinlock lock;
  int used;
  enum tcp_state state;
  uint16 lport;
  uint16 rport;
  uint8 rip[4];
  uint32 iss;
  uint32 snd_nxt;
  uint32 rcv_nxt;
  struct tcp_seg *head;
  struct tcp_seg *tail;
  int qlen;
  char wait;
};

static struct tcp_conn tcp_conns[TCP_MAX_CONN];
static uint16 tcp_ephemeral = 50000;

extern uint ticks;
extern struct spinlock tickslock;

static inline uint16
bswap16(uint16 x)
{
  return (x >> 8) | (x << 8);
}

static inline uint16
htons(uint16 x)
{
  return bswap16(x);
}

static inline uint16
ntohs(uint16 x)
{
  return bswap16(x);
}

static inline uint32
bswap32(uint32 x)
{
  return (x >> 24) | ((x >> 8) & 0xff00) | ((x << 8) & 0xff0000) | (x << 24);
}

static inline uint32
htonl(uint32 x)
{
  return bswap32(x);
}

static inline uint32
ntohl(uint32 x)
{
  return bswap32(x);
}

static uint16
cksum16(const void *data, int len)
{
  const uint8 *p = (const uint8 *)data;
  uint32 sum = 0;
  for(int i = 0; i < len - 1; i += 2){
    sum += ((uint16)p[i] << 8) | p[i+1];
  }
  if(len & 1){
    sum += ((uint16)p[len-1] << 8);
  }
  while(sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return ~sum;
}

static uint32
cksum_add(uint32 sum, const void *data, int len)
{
  const uint8 *p = (const uint8 *)data;
  for(int i = 0; i < len - 1; i += 2){
    sum += ((uint16)p[i] << 8) | p[i+1];
  }
  if(len & 1){
    sum += ((uint16)p[len-1] << 8);
  }
  return sum;
}

static uint16
cksum_finish(uint32 sum)
{
  while(sum >> 16)
    sum = (sum & 0xffff) + (sum >> 16);
  return ~sum;
}

static int
ip_is_me(const uint8 ip[4])
{
  return ip[0] == host_ip[0] && ip[1] == host_ip[1] &&
         ip[2] == host_ip[2] && ip[3] == host_ip[3];
}

static void
eth_swap(struct eth_hdr *e)
{
  uint8 tmp[ETH_ADDR_LEN];
  memmove(tmp, e->src, ETH_ADDR_LEN);
  memmove(e->src, e->dst, ETH_ADDR_LEN);
  memmove(e->dst, tmp, ETH_ADDR_LEN);
}

static int
arp_lookup(const uint8 ip[4], uint8 mac_out[ETH_ADDR_LEN])
{
  for(int i = 0; i < ARP_CACHE_SIZE; i++){
    if(arp_cache[i].valid &&
       arp_cache[i].ip[0] == ip[0] &&
       arp_cache[i].ip[1] == ip[1] &&
       arp_cache[i].ip[2] == ip[2] &&
       arp_cache[i].ip[3] == ip[3]){
      memmove(mac_out, arp_cache[i].mac, ETH_ADDR_LEN);
      return 0;
    }
  }
  return -1;
}

static void
arp_insert(const uint8 ip[4], const uint8 mac[ETH_ADDR_LEN])
{
  for(int i = 0; i < ARP_CACHE_SIZE; i++){
    if(!arp_cache[i].valid){
      memmove(arp_cache[i].ip, ip, 4);
      memmove(arp_cache[i].mac, mac, ETH_ADDR_LEN);
      arp_cache[i].valid = 1;
      wakeup(&arp_wait_chan);
      if(net_debug)
  printf("arp: add %d.%d.%d.%d -> %x:%x:%x:%x:%x:%x\n",
         ip[0], ip[1], ip[2], ip[3],
         (uint)mac[0], (uint)mac[1], (uint)mac[2],
         (uint)mac[3], (uint)mac[4], (uint)mac[5]);
      return;
    }
  }
  // replace first entry if full
  memmove(arp_cache[0].ip, ip, 4);
  memmove(arp_cache[0].mac, mac, ETH_ADDR_LEN);
  arp_cache[0].valid = 1;
  wakeup(&arp_wait_chan);
  if(net_debug)
    printf("arp: replace %d.%d.%d.%d -> %x:%x:%x:%x:%x:%x\n",
           ip[0], ip[1], ip[2], ip[3],
           (uint)mac[0], (uint)mac[1], (uint)mac[2],
           (uint)mac[3], (uint)mac[4], (uint)mac[5]);
}

static void
arp_request(const uint8 dst_ip[4])
{
  struct mbuf *m = mbufalloc();
  if(!m)
    return;
  struct arp_pkt *arp = (struct arp_pkt *)mbufput(m, sizeof(struct arp_pkt));
  if(!arp){
    mbuffree(m);
    return;
  }
  arp->htype = htons(1);
  arp->ptype = htons(ETH_TYPE_IP);
  arp->hlen = ETH_ADDR_LEN;
  arp->plen = 4;
  arp->oper = htons(1);
  memmove(arp->sha, hw_mac, ETH_ADDR_LEN);
  memmove(arp->spa, host_ip, 4);
  memset(arp->tha, 0, ETH_ADDR_LEN);
  memmove(arp->tpa, dst_ip, 4);

  struct eth_hdr *eth = (struct eth_hdr *)mbufpush(m, ETH_HDR_LEN);
  if(!eth){
    mbuffree(m);
    return;
  }
  memset(eth->dst, 0xff, ETH_ADDR_LEN);
  memmove(eth->src, hw_mac, ETH_ADDR_LEN);
  eth->type = htons(ETH_TYPE_ARP);
  if(net_debug)
    printf("arp: request who-has %d.%d.%d.%d\n",
           dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3]);
  net_tx(m);
}

static int
arp_resolve(const uint8 ip[4], uint8 mac_out[ETH_ADDR_LEN])
{
  acquire(&arp_lock);
  if(arp_lookup(ip, mac_out) == 0){
    release(&arp_lock);
    return 0;
  }
  release(&arp_lock);

  for(int attempt = 0; attempt < 3; attempt++){
    arp_request(ip);
    uint start;
    acquire(&tickslock);
    start = ticks;
    while(ticks - start < 10){
      virtio_net_poll();
      sleep(&ticks, &tickslock);
      release(&tickslock);
      acquire(&arp_lock);
      if(arp_lookup(ip, mac_out) == 0){
        release(&arp_lock);
        return 0;
      }
      release(&arp_lock);
      acquire(&tickslock);
    }
    release(&tickslock);
  }
  return -1;
}

static void
ping_handle_reply(uint16 id, uint16 seq)
{
  acquire(&ping_lock);
  if(ping_state.waiting &&
     ping_state.id == id &&
     ping_state.seq == seq){
    ping_state.reply = 1;
    wakeup(&ping_wait_chan);
  }
  release(&ping_lock);
}

static void
arp_reply(struct mbuf *m, struct eth_hdr *eth, struct arp_pkt *arp)
{
  // Build ARP reply in place.
  struct arp_pkt *out = arp;
  memmove(out->tha, out->sha, ETH_ADDR_LEN);
  memmove(out->tpa, out->spa, 4);
  memmove(out->sha, hw_mac, ETH_ADDR_LEN);
  memmove(out->spa, host_ip, 4);
  out->oper = htons(2);

  // Ethernet header: swap MACs.
  eth_swap(eth);
  memmove(eth->src, hw_mac, ETH_ADDR_LEN);
  eth->type = htons(ETH_TYPE_ARP);

  net_tx(m);
}

static void
handle_arp(struct mbuf *m)
{
  if(m->len < ETH_HDR_LEN + sizeof(struct arp_pkt)){
    mbuffree(m);
    return;
  }
  struct eth_hdr *eth = (struct eth_hdr *)m->head;
  struct arp_pkt *arp = (struct arp_pkt *)(m->head + ETH_HDR_LEN);
  if(ntohs(arp->htype) != 1 || ntohs(arp->ptype) != ETH_TYPE_IP ||
     arp->hlen != ETH_ADDR_LEN || arp->plen != 4){
    mbuffree(m);
    return;
  }
  if(net_debug)
    printf("arp: op %d spa %d.%d.%d.%d tha %x:%x:%x:%x:%x:%x tpa %d.%d.%d.%d\n",
           ntohs(arp->oper),
           arp->spa[0], arp->spa[1], arp->spa[2], arp->spa[3],
           (uint)arp->tha[0], (uint)arp->tha[1], (uint)arp->tha[2],
           (uint)arp->tha[3], (uint)arp->tha[4], (uint)arp->tha[5],
           arp->tpa[0], arp->tpa[1], arp->tpa[2], arp->tpa[3]);
  acquire(&arp_lock);
  arp_insert(arp->spa, arp->sha);
  release(&arp_lock);
  if(ntohs(arp->oper) == 1 && ip_is_me(arp->tpa)){
    arp_reply(m, eth, arp);
    return;
  } else if(ntohs(arp->oper) == 2){
    mbuffree(m);
    return;
  }
  // Not for us.
  mbuffree(m);
}

static void
handle_icmp(struct mbuf *m, struct eth_hdr *eth, struct ip_hdr *ip, int ip_header_len)
{
  int ip_payload_len = ntohs(ip->tot_len) - ip_header_len;
  if(ip_payload_len < (int)sizeof(struct icmp_echo)){
    mbuffree(m);
    return;
  }
  struct icmp_echo *icmp = (struct icmp_echo *)((char *)ip + ip_header_len);
  uint16 id = ntohs(icmp->id);
  uint16 seq = ntohs(icmp->seq);
  if(icmp->type == 0 && icmp->code == 0){
    if(net_debug)
      printf("icmp: reply id %d seq %d from %d.%d.%d.%d\n",
             id, seq, ip->src[0], ip->src[1], ip->src[2], ip->src[3]);
    ping_handle_reply(id, seq);
    mbuffree(m);
    return;
  }
  if(icmp->type != 8 || icmp->code != 0){
    mbuffree(m);
    return;
  }

  // Turn request into reply.
  icmp->type = 0;
  icmp->code = 0;
  icmp->checksum = 0;
  icmp->checksum = htons(cksum16(icmp, ip_payload_len));

  // Swap IP src/dst and recalc header checksum.
  uint8 tmp_ip[4];
  memmove(tmp_ip, ip->src, 4);
  memmove(ip->src, ip->dst, 4);
  memmove(ip->dst, tmp_ip, 4);
  ip->ttl = 64;
  ip->checksum = 0;
  ip->checksum = htons(cksum16(ip, ip_header_len));

  // Swap Ethernet src/dst.
  eth_swap(eth);
  memmove(eth->src, hw_mac, ETH_ADDR_LEN);

  net_tx(m);
}

static void
handle_udp(struct mbuf *m, struct ip_hdr *ip, int ip_header_len)
{
  int ip_payload_len = ntohs(ip->tot_len) - ip_header_len;
  if(ip_payload_len < (int)sizeof(struct udp_hdr)){
    mbuffree(m);
    return;
  }
  struct udp_hdr *udp = (struct udp_hdr *)((char *)ip + ip_header_len);
  uint16 udp_len = ntohs(udp->len);
  if(udp_len < sizeof(struct udp_hdr) || udp_len > ip_payload_len){
    mbuffree(m);
    return;
  }
  int payload_len = udp_len - sizeof(struct udp_hdr);
  char *payload = (char *)udp + sizeof(struct udp_hdr);
  uint16 recv_ck = udp->checksum;
  if(recv_ck){
    udp->checksum = 0;
    uint16 calc = udp_checksum(ip->src, ip->dst, udp, payload, payload_len);
    udp->checksum = recv_ck;
    if(calc != recv_ck){
      mbuffree(m);
      return;
    }
  }
  uint16 dport = ntohs(udp->dst);
  uint16 sport = ntohs(udp->src);
  if(net_debug)
    printf("udp: rx %d bytes from %d.%d.%d.%d:%d -> %d\n",
           payload_len, ip->src[0], ip->src[1], ip->src[2], ip->src[3], sport, dport);
  udp_enqueue(dport, ip->src, sport, payload, payload_len);
  mbuffree(m);
}

static void
tcp_send_ack(struct tcp_conn *c, uint16 flags)
{
  tcp_send_seg(c, TCP_FLAG_ACK | flags, 0, 0);
}

static void
tcp_enqueue_data(struct tcp_conn *c, const char *payload, int len)
{
  if(len <= 0 || len > TCP_RECV_MAX)
    return;
  struct tcp_seg *s = (struct tcp_seg *)kmalloc(sizeof(struct tcp_seg) + len);
  if(!s)
    return;
  s->next = 0;
  s->len = len;
  memmove(s->data, payload, len);

  if(c->qlen >= TCP_MAX_CONN){ // crude bound to avoid unbounded queue
    kmfree(s);
    return;
  }
  if(c->tail)
    c->tail->next = s;
  else
    c->head = s;
  c->tail = s;
  c->qlen++;
  wakeup(&c->wait);
}

static void
handle_tcp(struct mbuf *m, struct ip_hdr *ip, int ip_header_len)
{
  int ip_payload_len = ntohs(ip->tot_len) - ip_header_len;
  if(ip_payload_len < (int)sizeof(struct tcp_hdr)){
    mbuffree(m);
    return;
  }
  struct tcp_hdr *tcp = (struct tcp_hdr *)((char *)ip + ip_header_len);
  int data_off = (ntohs(tcp->offset_flags) >> 12) * 4;
  if(data_off < (int)sizeof(struct tcp_hdr) || data_off > ip_payload_len){
    mbuffree(m);
    return;
  }
  int tcp_payload_len = ip_payload_len - data_off;
  char *payload = (char *)tcp + data_off;

  uint16 recv_ck = tcp->checksum;
  tcp->checksum = 0;
  uint16 calc = tcp_checksum(ip->src, ip->dst, tcp, payload, tcp_payload_len);
  tcp->checksum = recv_ck;
  if(recv_ck && calc != recv_ck){
    mbuffree(m);
    return;
  }

  uint16 sport = ntohs(tcp->src);
  uint16 dport = ntohs(tcp->dst);
  uint32 seq = ntohl(tcp->seq);
  uint32 ack = ntohl(tcp->ack);
  uint16 flags = ntohs(tcp->offset_flags) & 0x01ff;

  struct tcp_conn *c = tcp_lookup(dport, ip->src, sport);
  if(!c){
    // Maybe SYN+ACK for SYN_SENT
    c = tcp_lookup_syn(dport);
    if(!c){
      mbuffree(m);
      return;
    }
  }

  acquire(&c->lock);

  if(c->state == TCP_SYN_SENT){
    if((flags & (TCP_FLAG_SYN | TCP_FLAG_ACK)) == (TCP_FLAG_SYN | TCP_FLAG_ACK) &&
       ack == c->iss + 1){
      c->rcv_nxt = seq + 1;
      c->snd_nxt = ack;
      c->state = TCP_ESTABLISHED;
      tcp_send_ack(c, 0);
      wakeup(&c->wait);
    }
    release(&c->lock);
    mbuffree(m);
    return;
  }

  if(c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT){
    if(tcp_payload_len > 0 && seq == c->rcv_nxt){
      c->rcv_nxt += tcp_payload_len;
      tcp_enqueue_data(c, payload, tcp_payload_len);
      tcp_send_ack(c, 0);
    }
    if(flags & TCP_FLAG_FIN){
      c->rcv_nxt += 1;
      tcp_send_ack(c, 0);
      c->state = TCP_CLOSE_WAIT;
      wakeup(&c->wait);
    }
    release(&c->lock);
    mbuffree(m);
    return;
  }

  release(&c->lock);
  mbuffree(m);
}

static void
handle_ip(struct mbuf *m)
{
  if(m->len < ETH_HDR_LEN + sizeof(struct ip_hdr)){
    mbuffree(m);
    return;
  }
  struct eth_hdr *eth = (struct eth_hdr *)m->head;
  struct ip_hdr *ip = (struct ip_hdr *)(m->head + ETH_HDR_LEN);
  int ihl = (ip->ver_ihl & 0x0f) * 4;
  if(ihl < (int)sizeof(struct ip_hdr) || m->len < ETH_HDR_LEN + ihl){
    mbuffree(m);
    return;
  }
  if(ntohs(ip->tot_len) > m->len - ETH_HDR_LEN){
    mbuffree(m);
    return;
  }
  if(!ip_is_me(ip->dst)){
    mbuffree(m);
    return;
  }

  if(ip->protocol == IP_PROTO_ICMP){
    handle_icmp(m, eth, ip, ihl);
    return;
  } else if(ip->protocol == IP_PROTO_UDP){
    handle_udp(m, ip, ihl);
    return;
  } else if(ip->protocol == IP_PROTO_TCP){
    handle_tcp(m, ip, ihl);
    return;
  }

  mbuffree(m);
}

static void
choose_nexthop(const uint8 dst_ip[4], uint8 out[4])
{
  // simplistic /24 subnet check
  if(dst_ip[0] == host_ip[0] &&
     dst_ip[1] == host_ip[1] &&
     dst_ip[2] == host_ip[2]){
    memmove(out, dst_ip, 4);
  } else {
    memmove(out, gw_ip, 4);
  }
}

static uint16
udp_checksum(const uint8 src[4], const uint8 dst[4], struct udp_hdr *udp, const char *payload, int payload_len)
{
  uint16 udp_len = ntohs(udp->len);
  uint32 sum = 0;
  sum = cksum_add(sum, src, 4);
  sum = cksum_add(sum, dst, 4);
  uint8 pseudo[4] = {0, IP_PROTO_UDP, (uint8)(udp_len >> 8), (uint8)(udp_len & 0xff)};
  sum = cksum_add(sum, pseudo, sizeof(pseudo));
  sum = cksum_add(sum, udp, sizeof(*udp));
  if(payload_len > 0)
    sum = cksum_add(sum, payload, payload_len);
  return cksum_finish(sum);
}

static uint16
tcp_checksum(const uint8 src[4], const uint8 dst[4], struct tcp_hdr *tcp, const char *payload, int len)
{
  int tcp_len = sizeof(struct tcp_hdr) + len;
  uint32 sum = 0;
  sum = cksum_add(sum, src, 4);
  sum = cksum_add(sum, dst, 4);
  uint8 pseudo[4] = {0, IP_PROTO_TCP, (uint8)(tcp_len >> 8), (uint8)(tcp_len & 0xff)};
  sum = cksum_add(sum, pseudo, sizeof(pseudo));
  sum = cksum_add(sum, tcp, sizeof(struct tcp_hdr));
  if(len > 0)
    sum = cksum_add(sum, payload, len);
  return cksum_finish(sum);
}

static int
resolve_dst_mac(const uint8 dst_ip[4], uint8 dst_mac[ETH_ADDR_LEN], int *is_gw_out)
{
  uint8 nexthop[4];
  choose_nexthop(dst_ip, nexthop);
  int is_gw = (nexthop[0] == gw_ip[0] && nexthop[1] == gw_ip[1] &&
               nexthop[2] == gw_ip[2] && nexthop[3] == gw_ip[3]);

  if(arp_resolve(nexthop, dst_mac) < 0){
    if(is_gw){
      memmove(dst_mac, gw_mac_fallback, ETH_ADDR_LEN);
      if(net_debug)
        printf("net: arp miss, fallback gw mac %x:%x:%x:%x:%x:%x\n",
               (uint)dst_mac[0], (uint)dst_mac[1], (uint)dst_mac[2],
               (uint)dst_mac[3], (uint)dst_mac[4], (uint)dst_mac[5]);
    } else {
      return -1;
    }
  } else if(is_gw && net_debug){
    printf("net: gw resolved mac %x:%x:%x:%x:%x:%x\n",
           (uint)dst_mac[0], (uint)dst_mac[1], (uint)dst_mac[2],
           (uint)dst_mac[3], (uint)dst_mac[4], (uint)dst_mac[5]);
  }
  if(is_gw_out)
    *is_gw_out = is_gw;
  return 0;
}

struct mbuf*
mbufalloc(void)
{
  struct mbuf *m = (struct mbuf *)kmalloc(sizeof(struct mbuf));
  if(m == 0)
    return 0;
  m->next = 0;
  m->head = m->buf + MBUF_HEADROOM;
  m->len = 0;
  return m;
}

void
mbuffree(struct mbuf *m)
{
  if(m)
    kmfree(m);
}

void *
mbufput(struct mbuf *m, uint len)
{
  char *old = m->head + m->len;
  if(m->head + m->len + len > m->buf + MBUF_SIZE)
    return 0;
  m->len += len;
  return old;
}

void *
mbufpush(struct mbuf *m, uint len)
{
  if(m->head < m->buf + len)
    return 0;
  m->head -= len;
  m->len += len;
  return m->head;
}

void *
mbufpull(struct mbuf *m, uint len)
{
  if(len > m->len)
    return 0;
  char *old = m->head;
  m->head += len;
  m->len -= len;
  return old;
}

void
mbuftrim(struct mbuf *m, uint len)
{
  if(len > m->len)
    m->len = 0;
  else
    m->len -= len;
}

static struct udp_sock *
udp_get_sock(uint16 port, int create)
{
  for(int i = 0; i < UDP_MAX_SOCK; i++){
    if(udp_socks[i].used && udp_socks[i].port == port)
      return &udp_socks[i];
  }
  if(!create)
    return 0;
  for(int i = 0; i < UDP_MAX_SOCK; i++){
    if(!udp_socks[i].used){
      udp_socks[i].used = 1;
      udp_socks[i].port = port;
      udp_socks[i].qlen = 0;
      udp_socks[i].head = udp_socks[i].tail = 0;
      return &udp_socks[i];
    }
  }
  return 0;
}

static void
udp_enqueue(uint16 dport, const uint8 sip[4], uint16 sport, const char *payload, int len)
{
  if(len < 0 || len > UDP_MAX_PAYLOAD)
    return;
  struct udp_sock *s = udp_get_sock(dport, 0);
  if(!s)
    return;
  struct udp_dgram *d = (struct udp_dgram *)kmalloc(sizeof(struct udp_dgram) + len);
  if(!d)
    return;
  d->next = 0;
  d->len = len;
  d->sport = sport;
  memmove(d->sip, sip, 4);
  if(len)
    memmove(d->data, payload, len);

  acquire(&s->lock);
  if(s->qlen >= UDP_MAX_QUEUE){
    // drop newest if queue is full
    release(&s->lock);
    kmfree(d);
    return;
  }
  if(s->tail)
    s->tail->next = d;
  else
    s->head = d;
  s->tail = d;
  s->qlen++;
  wakeup(&s->wait);
  release(&s->lock);
}

static int
udp_dequeue(struct udp_sock *s, char *buf, int maxlen, uint8 src_ip[4], uint16 *src_port)
{
  struct udp_dgram *d = s->head;
  if(!d)
    return -1;
  s->head = d->next;
  if(s->tail == d)
    s->tail = 0;
  s->qlen--;
  int copylen = d->len;
  if(copylen > maxlen)
    copylen = maxlen;
  if(copylen > 0 && buf)
    memmove(buf, d->data, copylen);
  if(src_ip)
    memmove(src_ip, d->sip, 4);
  if(src_port)
    *src_port = d->sport;
  kmfree(d);
  return copylen;
}

static uint16
udp_pick_ephemeral(void)
{
  uint16 port = udp_ephemeral;
  udp_ephemeral++;
  if(udp_ephemeral < 40000)
    udp_ephemeral = 40000;
  return port;
}

static uint16
tcp_pick_ephemeral(void)
{
  uint16 p = tcp_ephemeral++;
  if(tcp_ephemeral < 50000)
    tcp_ephemeral = 50000;
  return p;
}

static struct tcp_conn *
tcp_lookup(uint16 lport, const uint8 sip[4], uint16 sport)
{
  for(int i = 0; i < TCP_MAX_CONN; i++){
    struct tcp_conn *c = &tcp_conns[i];
    if(c->used && c->lport == lport && c->rport == sport &&
       c->rip[0] == sip[0] && c->rip[1] == sip[1] &&
       c->rip[2] == sip[2] && c->rip[3] == sip[3]){
      return c;
    }
  }
  return 0;
}

static struct tcp_conn *
tcp_lookup_syn(uint16 lport)
{
  for(int i = 0; i < TCP_MAX_CONN; i++){
    if(tcp_conns[i].used && tcp_conns[i].lport == lport &&
       tcp_conns[i].state == TCP_SYN_SENT)
      return &tcp_conns[i];
  }
  return 0;
}

int
net_send_ping(const uint8 dst_ip[4])
{
  uint8 dst_mac[ETH_ADDR_LEN];

  if(ip_is_me(dst_ip))
    return 0;

  acquire(&ping_lock);
  if(ping_state.waiting){
    release(&ping_lock);
    return -1;
  }
  ping_state.waiting = 1;
  ping_state.reply = 0;
  ping_state.id = next_ping_id++;
  ping_state.seq = next_ping_seq++;
  release(&ping_lock);

  if(resolve_dst_mac(dst_ip, dst_mac, 0) < 0){
    acquire(&ping_lock);
    ping_state.waiting = 0;
    release(&ping_lock);
    return -1;
  }

  struct mbuf *m = mbufalloc();
  if(!m){
    acquire(&ping_lock);
    ping_state.waiting = 0;
    release(&ping_lock);
    return -1;
  }

  struct icmp_echo *icmp = (struct icmp_echo *)mbufput(m, sizeof(struct icmp_echo));
  if(!icmp){
    mbuffree(m);
    acquire(&ping_lock);
    ping_state.waiting = 0;
    release(&ping_lock);
    return -1;
  }
  memset(icmp, 0, sizeof(*icmp));
  icmp->type = 8;
  icmp->code = 0;
  icmp->id = htons(ping_state.id);
  icmp->seq = htons(ping_state.seq);
  icmp->checksum = 0;
  icmp->checksum = htons(cksum16(icmp, sizeof(struct icmp_echo)));

  struct ip_hdr *ip = (struct ip_hdr *)mbufpush(m, sizeof(struct ip_hdr));
  if(!ip){
    mbuffree(m);
    acquire(&ping_lock);
    ping_state.waiting = 0;
    release(&ping_lock);
    return -1;
  }
  memset(ip, 0, sizeof(*ip));
  ip->ver_ihl = 0x45;
  ip->tos = 0;
  ip->tot_len = htons(sizeof(struct ip_hdr) + sizeof(struct icmp_echo));
  ip->id = 0;
  ip->frag_off = 0;
  ip->ttl = 64;
  ip->protocol = IP_PROTO_ICMP;
  ip->checksum = 0;
  memmove(ip->src, host_ip, 4);
  memmove(ip->dst, dst_ip, 4);
  ip->checksum = htons(cksum16(ip, sizeof(struct ip_hdr)));

  struct eth_hdr *eth = (struct eth_hdr *)mbufpush(m, ETH_HDR_LEN);
  if(!eth){
    mbuffree(m);
    acquire(&ping_lock);
    ping_state.waiting = 0;
    release(&ping_lock);
    return -1;
  }
  memmove(eth->dst, dst_mac, ETH_ADDR_LEN);
  memmove(eth->src, hw_mac, ETH_ADDR_LEN);
  eth->type = htons(ETH_TYPE_IP);

  uint expected_len = ETH_HDR_LEN + sizeof(struct ip_hdr) + sizeof(struct icmp_echo);
  if(m->len != expected_len){
    if(net_debug)
      printf("ping: fix len %d -> %d\n", m->len, expected_len);
    m->len = expected_len;
  }

  if(net_debug)
    printf("ping: send to %d.%d.%d.%d mac %x:%x:%x:%x:%x:%x\n",
           dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3],
           (uint)dst_mac[0], (uint)dst_mac[1], (uint)dst_mac[2],
           (uint)dst_mac[3], (uint)dst_mac[4], (uint)dst_mac[5]);

  net_tx(m);

  int ok = -1;
  for(int i = 0; i < 20; i++){
    virtio_net_poll();
    acquire(&ping_lock);
    if(ping_state.reply){
      ok = 0;
      ping_state.waiting = 0;
      release(&ping_lock);
      break;
    }
    release(&ping_lock);
    acquire(&tickslock);
    sleep(&ticks, &tickslock);
    release(&tickslock);
  }

  acquire(&ping_lock);
  ping_state.waiting = 0;
  release(&ping_lock);
  if(ok < 0 && net_debug)
    printf("ping: timeout to %d.%d.%d.%d\n",
           dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3]);
  return ok;
}

int
net_udp_send(const uint8 dst_ip[4], uint16 sport, uint16 dport, const char *payload, int len)
{
  uint8 dst_mac[ETH_ADDR_LEN];

  if(len < 0 || len > UDP_MAX_PAYLOAD)
    return -1;
  if(sport == 0)
    sport = udp_pick_ephemeral();

  if(resolve_dst_mac(dst_ip, dst_mac, 0) < 0)
    return -1;

  struct mbuf *m = mbufalloc();
  if(!m)
    return -1;

  if(len > 0){
    char *p = (char *)mbufput(m, len);
    if(!p){
      mbuffree(m);
      return -1;
    }
    memmove(p, payload, len);
  }

  struct udp_hdr *udp = (struct udp_hdr *)mbufpush(m, sizeof(struct udp_hdr));
  if(!udp){
    mbuffree(m);
    return -1;
  }
  uint16 udp_len = sizeof(struct udp_hdr) + len;
  udp->src = htons(sport);
  udp->dst = htons(dport);
  udp->len = htons(udp_len);
  udp->checksum = 0;

  struct ip_hdr *ip = (struct ip_hdr *)mbufpush(m, sizeof(struct ip_hdr));
  if(!ip){
    mbuffree(m);
    return -1;
  }
  memset(ip, 0, sizeof(*ip));
  ip->ver_ihl = 0x45;
  ip->tot_len = htons(sizeof(struct ip_hdr) + udp_len);
  ip->ttl = 64;
  ip->protocol = IP_PROTO_UDP;
  memmove(ip->src, host_ip, 4);
  memmove(ip->dst, dst_ip, 4);
  ip->checksum = htons(cksum16(ip, sizeof(struct ip_hdr)));

  udp->checksum = udp_checksum(ip->src, ip->dst, udp, (char *)udp + sizeof(struct udp_hdr), len);
  if(udp->checksum == 0)
    udp->checksum = 0xffff;

  struct eth_hdr *eth = (struct eth_hdr *)mbufpush(m, ETH_HDR_LEN);
  if(!eth){
    mbuffree(m);
    return -1;
  }
  memmove(eth->dst, dst_mac, ETH_ADDR_LEN);
  memmove(eth->src, hw_mac, ETH_ADDR_LEN);
  eth->type = htons(ETH_TYPE_IP);

  if(net_debug)
    printf("udp: send %d bytes %d -> %d.%d.%d.%d:%d\n",
           len, sport, dst_ip[0], dst_ip[1], dst_ip[2], dst_ip[3], dport);

  return net_tx(m);
}

static void
tcp_send_seg(struct tcp_conn *c, uint16 flags, const char *payload, int len)
{
  if(len < 0 || len > TCP_MAX_PAYLOAD)
    return;
  uint8 dst_mac[ETH_ADDR_LEN];
  if(resolve_dst_mac(c->rip, dst_mac, 0) < 0)
    return;

  struct mbuf *m = mbufalloc();
  if(!m)
    return;
  if(len > 0){
    char *p = (char *)mbufput(m, len);
    if(!p){
      mbuffree(m);
      return;
    }
    memmove(p, payload, len);
  }

  struct tcp_hdr *tcp = (struct tcp_hdr *)mbufpush(m, sizeof(struct tcp_hdr));
  if(!tcp){
    mbuffree(m);
    return;
  }
  tcp->src = htons(c->lport);
  tcp->dst = htons(c->rport);
  tcp->seq = htonl(c->snd_nxt);
  tcp->ack = htonl(c->rcv_nxt);
  tcp->offset_flags = htons((5 << 12) | (flags & 0x01ff));
  tcp->win = htons(4096);
  tcp->urgptr = 0;
  tcp->checksum = 0;

  struct ip_hdr *ip = (struct ip_hdr *)mbufpush(m, sizeof(struct ip_hdr));
  if(!ip){
    mbuffree(m);
    return;
  }
  memset(ip, 0, sizeof(*ip));
  ip->ver_ihl = 0x45;
  ip->tot_len = htons(sizeof(struct ip_hdr) + sizeof(struct tcp_hdr) + len);
  ip->ttl = 64;
  ip->protocol = IP_PROTO_TCP;
  memmove(ip->src, host_ip, 4);
  memmove(ip->dst, c->rip, 4);
  ip->checksum = htons(cksum16(ip, sizeof(struct ip_hdr)));

  tcp->checksum = tcp_checksum(ip->src, ip->dst, tcp, (char *)tcp + sizeof(struct tcp_hdr), len);

  struct eth_hdr *eth = (struct eth_hdr *)mbufpush(m, ETH_HDR_LEN);
  if(!eth){
    mbuffree(m);
    return;
  }
  memmove(eth->dst, dst_mac, ETH_ADDR_LEN);
  memmove(eth->src, hw_mac, ETH_ADDR_LEN);
  eth->type = htons(ETH_TYPE_IP);

  if(net_debug)
    printf("tcp: tx flags %x seq %d ack %d len %d lport %d -> %d.%d.%d.%d:%d\n",
           flags, c->snd_nxt, c->rcv_nxt, len, c->lport,
           c->rip[0], c->rip[1], c->rip[2], c->rip[3], c->rport);

  net_tx(m);
}

int
net_udp_recv(uint16 port, char *buf, int maxlen, uint8 src_ip[4], uint16 *src_port, int timeout_ticks)
{
  if(maxlen <= 0)
    return -1;
  if(port == 0)
    port = udp_pick_ephemeral();
  struct udp_sock *s = udp_get_sock(port, 1);
  if(!s)
    return -1;

  uint start = 0;
  if(timeout_ticks > 0){
    acquire(&tickslock);
    start = ticks;
    release(&tickslock);
  }

  for(;;){
    acquire(&s->lock);
    int n = udp_dequeue(s, buf, maxlen, src_ip, src_port);
    if(n >= 0){
      release(&s->lock);
      return n;
    }

    if(timeout_ticks == 0){
      sleep(&s->wait, &s->lock);
      release(&s->lock);
      continue;
    }
    release(&s->lock);

    if(timeout_ticks < 0)
      return -1;

    acquire(&tickslock);
    uint now = ticks;
    if(now - start >= (uint)timeout_ticks){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
    release(&tickslock);
  }
}

int
net_tcp_connect(const uint8 dst_ip[4], uint16 dport, uint16 sport)
{
  if(sport == 0)
    sport = tcp_pick_ephemeral();
  struct tcp_conn *c = 0;
  for(int i = 0; i < TCP_MAX_CONN; i++){
    if(!tcp_conns[i].used){
      c = &tcp_conns[i];
      c->used = 1;
      c->state = TCP_SYN_SENT;
      c->lport = sport;
      c->rport = dport;
      memmove(c->rip, dst_ip, 4);
      c->head = c->tail = 0;
      c->qlen = 0;
      c->iss = ticks;
      c->snd_nxt = c->iss;
      c->rcv_nxt = 0;
      break;
    }
  }
  if(!c)
    return -1;

  acquire(&c->lock);
  tcp_send_seg(c, TCP_FLAG_SYN, 0, 0);
  c->snd_nxt += 1;
  uint start;
  acquire(&tickslock);
  start = ticks;
  release(&tickslock);
  while(c->state == TCP_SYN_SENT){
    virtio_net_poll();
    sleep(&c->wait, &c->lock);
    release(&c->lock);
    acquire(&tickslock);
    uint now = ticks;
    if(now - start > 200){
      release(&tickslock);
      c->used = 0;
      return -1;
    }
    release(&tickslock);
    acquire(&c->lock);
  }
  release(&c->lock);
  return c - tcp_conns;
}

int
net_tcp_send(int cid, const char *buf, int len)
{
  if(cid < 0 || cid >= TCP_MAX_CONN || len < 0 || len > TCP_MAX_PAYLOAD)
    return -1;
  struct tcp_conn *c = &tcp_conns[cid];
  if(!c->used)
    return -1;
  acquire(&c->lock);
  if(c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT){
    release(&c->lock);
    return -1;
  }
  tcp_send_seg(c, TCP_FLAG_ACK | TCP_FLAG_PSH, buf, len);
  c->snd_nxt += len;
  release(&c->lock);
  return len;
}

int
net_tcp_recv(int cid, char *buf, int maxlen, int timeout_ticks)
{
  if(cid < 0 || cid >= TCP_MAX_CONN || maxlen <= 0)
    return -1;
  struct tcp_conn *c = &tcp_conns[cid];
  if(!c->used)
    return -1;

  uint start = 0;
  if(timeout_ticks > 0){
    acquire(&tickslock);
    start = ticks;
    release(&tickslock);
  }

  for(;;){
    acquire(&c->lock);
    if(c->head){
      struct tcp_seg *s = c->head;
      c->head = s->next;
      if(c->tail == s)
        c->tail = 0;
      c->qlen--;
      int n = s->len;
      if(n > maxlen)
        n = maxlen;
      if(n > 0)
        memmove(buf, s->data, n);
      kmfree(s);
      release(&c->lock);
      return n;
    }
    if(c->state == TCP_CLOSE_WAIT && !c->head){
      release(&c->lock);
      return 0;
    }
    if(timeout_ticks == 0){
      sleep(&c->wait, &c->lock);
      release(&c->lock);
      continue;
    }
    release(&c->lock);
    if(timeout_ticks < 0)
      return -1;
    acquire(&tickslock);
    uint now = ticks;
    if(now - start >= (uint)timeout_ticks){
      release(&tickslock);
      return -1;
    }
    sleep(&ticks, &tickslock);
    release(&tickslock);
  }
}

int
net_tcp_close(int cid)
{
  if(cid < 0 || cid >= TCP_MAX_CONN)
    return -1;
  struct tcp_conn *c = &tcp_conns[cid];
  if(!c->used)
    return -1;
  acquire(&c->lock);
  if(c->state == TCP_ESTABLISHED){
    tcp_send_seg(c, TCP_FLAG_FIN | TCP_FLAG_ACK, 0, 0);
    c->snd_nxt += 1;
    c->state = TCP_FIN_WAIT1;
  }
  c->used = 0;
  // free queued data
  struct tcp_seg *s = c->head;
  while(s){
    struct tcp_seg *n = s->next;
    kmfree(s);
    s = n;
  }
  c->head = c->tail = 0;
  c->qlen = 0;
  release(&c->lock);
  return 0;
}

// Upper-layer entry for received packets. Dispatch ARP/IP (ICMP/UDP).
void
net_rx(struct mbuf *m)
{
  if(m->len < ETH_HDR_LEN){
    mbuffree(m);
    return;
  }
  struct eth_hdr *eth = (struct eth_hdr *)m->head;
  uint16 etype = ntohs(eth->type);
  if(etype == ETH_TYPE_ARP){
    handle_arp(m);
  } else if(etype == ETH_TYPE_IP){
    handle_ip(m);
  } else {
    mbuffree(m);
  }
}

int
net_tx(struct mbuf *m)
{
  if(m->len < ETH_MIN_LEN){
    int pad = ETH_MIN_LEN - m->len;
    char *p = (char *)mbufput(m, pad);
    if(p == 0){
      mbuffree(m);
      return -1;
    }
    memset(p, 0, pad);
  }
  return virtio_net_send(m);
}

const uint8 *
net_mac(void)
{
  return hw_mac;
}

const uint8 *
net_ip(void)
{
  return host_ip;
}

void
net_set_hwaddr(const uint8 mac[ETH_ADDR_LEN])
{
  acquire(&net_lock);
  for(int i = 0; i < ETH_ADDR_LEN; i++)
    hw_mac[i] = mac[i];
  release(&net_lock);
}

void
net_init(void)
{
  initlock(&net_lock, "net");
  initlock(&arp_lock, "arp");
  initlock(&ping_lock, "ping");
  for(int i = 0; i < UDP_MAX_SOCK; i++){
    initlock(&udp_socks[i].lock, "udp");
    udp_socks[i].used = 0;
    udp_socks[i].port = 0;
    udp_socks[i].qlen = 0;
    udp_socks[i].head = udp_socks[i].tail = 0;
    udp_socks[i].wait = 0;
  }
  for(int i = 0; i < TCP_MAX_CONN; i++){
    initlock(&tcp_conns[i].lock, "tcp");
    tcp_conns[i].used = 0;
    tcp_conns[i].state = TCP_CLOSED;
    tcp_conns[i].head = tcp_conns[i].tail = 0;
    tcp_conns[i].qlen = 0;
    tcp_conns[i].wait = 0;
  }
  memset(arp_cache, 0, sizeof(arp_cache));
  memset(&ping_state, 0, sizeof(ping_state));
  virtio_net_init(hw_mac);
  // cache self for quick resolution (e.g., ping self)
  acquire(&arp_lock);
  arp_insert(host_ip, hw_mac);
  release(&arp_lock);
  printf("net: mac ");
  print_mac(hw_mac);
  printf(" ip %d.%d.%d.%d gw %d.%d.%d.%d\n",
         host_ip[0], host_ip[1], host_ip[2], host_ip[3],
         gw_ip[0], gw_ip[1], gw_ip[2], gw_ip[3]);
  if(net_debug)
    printf("net: debug logging enabled\n");
}
