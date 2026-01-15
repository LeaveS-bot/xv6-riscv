#include "types.h"
#include "param.h"
#include "memlayout.h"
#include "riscv.h"
#include "spinlock.h"
#include "defs.h"
#include "virtio.h"
#include "net.h"

#define RNET(r) ((volatile uint32 *)(VIRTIO1 + (r)))
#define NET_DESC NUM
#define RXQ 0
#define TXQ 1

static struct {
  struct spinlock lock;

  struct virtq_desc *rx_desc;
  struct virtq_avail *rx_avail;
  struct virtq_used *rx_used;
  struct virtq_desc *tx_desc;
  struct virtq_avail *tx_avail;
  struct virtq_used *tx_used;

  uint16 rx_used_idx;
  uint16 tx_used_idx;

  struct mbuf *rx_mbuf[NET_DESC];
  char tx_free[NET_DESC];
  struct {
    struct mbuf *mbuf;
    int next;
    struct virtio_net_hdr hdr;
  } tx_info[NET_DESC];
} vnet;

static void vq_init(int qsel, struct virtq_desc **desc,
                    struct virtq_avail **avail, struct virtq_used **used);
static void add_rxbuf(int i);
static int alloc_tx_desc(void);
static void free_tx_desc(int i);
static int alloc_tx_chain(int *idx);
static void free_tx_chain(int i);
static void handle_rx_used(void);
static void handle_tx_used(void);

void
virtio_net_poll(void)
{
  acquire(&vnet.lock);
  handle_rx_used();
  handle_tx_used();
  release(&vnet.lock);
}

void
virtio_net_init(uint8 mac_out[ETH_ADDR_LEN])
{
  uint32 status = 0;

  initlock(&vnet.lock, "virtio_net");

  if(*RNET(VIRTIO_MMIO_MAGIC_VALUE) != 0x74726976 ||
     *RNET(VIRTIO_MMIO_VERSION) != 2 ||
     *RNET(VIRTIO_MMIO_DEVICE_ID) != VIRTIO_ID_NET ||
     *RNET(VIRTIO_MMIO_VENDOR_ID) != 0x554d4551){
    panic("could not find virtio net");
  }

  *RNET(VIRTIO_MMIO_STATUS) = status;
  status |= VIRTIO_CONFIG_S_ACKNOWLEDGE;
  *RNET(VIRTIO_MMIO_STATUS) = status;
  status |= VIRTIO_CONFIG_S_DRIVER;
  *RNET(VIRTIO_MMIO_STATUS) = status;

  uint64 features = *RNET(VIRTIO_MMIO_DEVICE_FEATURES);
  features &= ~(1 << VIRTIO_NET_F_CSUM);
  features &= ~(1 << VIRTIO_NET_F_GUEST_CSUM);
  features &= ~(1 << VIRTIO_NET_F_GSO);
  features &= ~(1 << VIRTIO_NET_F_MRG_RXBUF);
  features &= ~(1 << VIRTIO_NET_F_STATUS);
  features &= ~(1 << VIRTIO_NET_F_CTRL_VQ);
  features &= ~(1 << VIRTIO_NET_F_MQ);
  features &= ~(1 << VIRTIO_RING_F_INDIRECT_DESC);
  features &= ~(1 << VIRTIO_RING_F_EVENT_IDX);
  uint64 driver_features = features;
  *RNET(VIRTIO_MMIO_DRIVER_FEATURES) = driver_features;
  status |= VIRTIO_CONFIG_S_FEATURES_OK;
  *RNET(VIRTIO_MMIO_STATUS) = status;

  status = *RNET(VIRTIO_MMIO_STATUS);
  if((status & VIRTIO_CONFIG_S_FEATURES_OK) == 0)
    panic("virtio net FEATURES_OK unset");

  vq_init(RXQ, &vnet.rx_desc, &vnet.rx_avail, &vnet.rx_used);
  vq_init(TXQ, &vnet.tx_desc, &vnet.tx_avail, &vnet.tx_used);

  vnet.rx_used_idx = 0;
  vnet.tx_used_idx = 0;

  for(int i = 0; i < NET_DESC; i++){
    vnet.tx_free[i] = 1;
    add_rxbuf(i);
  }

  __sync_synchronize();
  *RNET(VIRTIO_MMIO_QUEUE_NOTIFY) = RXQ;

  volatile struct virtio_net_config *cfg = (struct virtio_net_config *)(VIRTIO1 + VIRTIO_MMIO_CONFIG);
  for(int i = 0; i < ETH_ADDR_LEN; i++)
    mac_out[i] = cfg->mac[i];
  net_set_hwaddr(mac_out);

  status |= VIRTIO_CONFIG_S_DRIVER_OK;
  *RNET(VIRTIO_MMIO_STATUS) = status;
}

int
virtio_net_send(struct mbuf *m)
{
  int idx[2];

  acquire(&vnet.lock);
  while(alloc_tx_chain(idx) < 0)
    sleep(&vnet.tx_free[0], &vnet.lock);

  struct virtio_net_hdr *hdr = &vnet.tx_info[idx[0]].hdr;
  memset(hdr, 0, sizeof(*hdr));

  vnet.tx_info[idx[0]].mbuf = m;
  vnet.tx_info[idx[0]].next = idx[1];

  vnet.tx_desc[idx[0]].addr = (uint64)hdr;
  vnet.tx_desc[idx[0]].len = VIRTIO_NET_HDR_LEN;
  vnet.tx_desc[idx[0]].flags = VRING_DESC_F_NEXT;
  vnet.tx_desc[idx[0]].next = idx[1];

  vnet.tx_desc[idx[1]].addr = (uint64)m->head;
  vnet.tx_desc[idx[1]].len = m->len;
  vnet.tx_desc[idx[1]].flags = 0;
  vnet.tx_desc[idx[1]].next = 0;

  uint32 pktlen = m->len;
  int head_id = idx[0];
  vnet.tx_avail->ring[vnet.tx_avail->idx % NET_DESC] = idx[0];
  __sync_synchronize();
  vnet.tx_avail->idx++;
  __sync_synchronize();

  *RNET(VIRTIO_MMIO_QUEUE_NOTIFY) = TXQ;
  release(&vnet.lock);
  if(net_debug)
    printf("vnet: tx submit len %d head %d\n", pktlen, head_id);
  return 0;
}

void
virtio_net_intr(void)
{
  acquire(&vnet.lock);

  *RNET(VIRTIO_MMIO_INTERRUPT_ACK) = *RNET(VIRTIO_MMIO_INTERRUPT_STATUS) & 0x3;
  __sync_synchronize();

  handle_rx_used();
  handle_tx_used();

  release(&vnet.lock);
}

static void
vq_init(int qsel, struct virtq_desc **desc,
        struct virtq_avail **avail, struct virtq_used **used)
{
  *RNET(VIRTIO_MMIO_QUEUE_SEL) = qsel;
  if(*RNET(VIRTIO_MMIO_QUEUE_READY))
    panic("virtio net queue in use");

  uint32 max = *RNET(VIRTIO_MMIO_QUEUE_NUM_MAX);
  if(max == 0)
    panic("virtio net has no queue");
  if(max < NET_DESC)
    panic("virtio net queue too short");

  *desc = (struct virtq_desc *)kalloc();
  *avail = (struct virtq_avail *)kalloc();
  *used = (struct virtq_used *)kalloc();
  if(!*desc || !*avail || !*used)
    panic("virtio net kalloc");
  memset(*desc, 0, PGSIZE);
  memset(*avail, 0, PGSIZE);
  memset(*used, 0, PGSIZE);

  *RNET(VIRTIO_MMIO_QUEUE_NUM) = NET_DESC;
  *RNET(VIRTIO_MMIO_QUEUE_DESC_LOW) = (uint64)(*desc);
  *RNET(VIRTIO_MMIO_QUEUE_DESC_HIGH) = (uint64)(*desc) >> 32;
  *RNET(VIRTIO_MMIO_DRIVER_DESC_LOW) = (uint64)(*avail);
  *RNET(VIRTIO_MMIO_DRIVER_DESC_HIGH) = (uint64)(*avail) >> 32;
  *RNET(VIRTIO_MMIO_DEVICE_DESC_LOW) = (uint64)(*used);
  *RNET(VIRTIO_MMIO_DEVICE_DESC_HIGH) = (uint64)(*used) >> 32;

  *RNET(VIRTIO_MMIO_QUEUE_READY) = 0x1;
}

static void
add_rxbuf(int i)
{
  struct mbuf *m = mbufalloc();
  if(m == 0)
    panic("virtio net mbuf");

  vnet.rx_mbuf[i] = m;
  vnet.rx_desc[i].addr = (uint64)m->buf;
  vnet.rx_desc[i].len = MBUF_SIZE;
  vnet.rx_desc[i].flags = VRING_DESC_F_WRITE;
  vnet.rx_desc[i].next = 0;

  vnet.rx_avail->ring[vnet.rx_avail->idx % NET_DESC] = i;
  __sync_synchronize();
  vnet.rx_avail->idx++;
  __sync_synchronize();
  *RNET(VIRTIO_MMIO_QUEUE_NOTIFY) = RXQ;
}

static int
alloc_tx_desc(void)
{
  for(int i = 0; i < NET_DESC; i++){
    if(vnet.tx_free[i]){
      vnet.tx_free[i] = 0;
      return i;
    }
  }
  return -1;
}

static void
free_tx_desc(int i)
{
  if(i < 0 || i >= NET_DESC)
    panic("free_tx_desc");
  vnet.tx_desc[i].addr = 0;
  vnet.tx_desc[i].len = 0;
  vnet.tx_desc[i].flags = 0;
  vnet.tx_desc[i].next = 0;
  vnet.tx_free[i] = 1;
  wakeup(&vnet.tx_free[0]);
}

static int
alloc_tx_chain(int *idx)
{
  for(int i = 0; i < 2; i++){
    idx[i] = alloc_tx_desc();
    if(idx[i] < 0){
      for(int j = 0; j < i; j++)
        free_tx_desc(idx[j]);
      return -1;
    }
  }
  return 0;
}

static void
free_tx_chain(int i)
{
  while(1){
    int flags = vnet.tx_desc[i].flags;
    int nxt = vnet.tx_desc[i].next;
    free_tx_desc(i);
    if(flags & VRING_DESC_F_NEXT)
      i = nxt;
    else
      break;
  }
}

static void
handle_rx_used(void)
{
  while(vnet.rx_used_idx != vnet.rx_used->idx){
    __sync_synchronize();
    int id = vnet.rx_used->ring[vnet.rx_used_idx % NET_DESC].id;
    int len = vnet.rx_used->ring[vnet.rx_used_idx % NET_DESC].len;
    if(len > MBUF_SIZE)
      len = MBUF_SIZE;
    struct mbuf *m = vnet.rx_mbuf[id];
    vnet.rx_mbuf[id] = 0;
    vnet.rx_used_idx++;

    if(len < VIRTIO_NET_HDR_LEN){
      mbuffree(m);
      add_rxbuf(id);
      continue;
    }

    m->head = m->buf + VIRTIO_NET_HDR_LEN;
    m->len = len - VIRTIO_NET_HDR_LEN;
    if(net_debug)
      printf("vnet: rx id %d len %d\n", id, m->len);
    net_rx(m);
    add_rxbuf(id);
  }
}

static void
handle_tx_used(void)
{
  while(vnet.tx_used_idx != vnet.tx_used->idx){
    __sync_synchronize();
    int id = vnet.tx_used->ring[vnet.tx_used_idx % NET_DESC].id;
    struct mbuf *m = vnet.tx_info[id].mbuf;
    vnet.tx_info[id].mbuf = 0;
    if(m)
      mbuffree(m);
    if(net_debug)
      printf("vnet: tx complete id %d\n", id);
    free_tx_chain(id);
    vnet.tx_used_idx++;
  }
}
