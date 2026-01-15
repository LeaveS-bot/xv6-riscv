#include "kernel/types.h"
#include "kernel/stat.h"
#include "user/user.h"

static int
parse_ip(const char *s, uint32 *out)
{
  uint32 parts[4] = {0};
  int idx = 0;
  uint32 cur = 0;
  for(const char *p = s; ; p++){
    char c = *p;
    if(c >= '0' && c <= '9'){
      cur = cur * 10 + (c - '0');
      if(cur > 255)
        return -1;
    } else if(c == '.' || c == 0){
      if(idx >= 4)
        return -1;
      parts[idx++] = cur;
      cur = 0;
      if(c == 0)
        break;
    } else {
      return -1;
    }
  }
  if(idx != 4)
    return -1;
  *out = (parts[0] << 24) | (parts[1] << 16) | (parts[2] << 8) | parts[3];
  return 0;
}

static void
usage(void)
{
  fprintf(2, "usage:\n");
  fprintf(2, "  udp send <ip> <dport> <sport> <data>\n");
  fprintf(2, "  udp recv <port> [timeout_ticks]\n");
  exit(1);
}

int
main(int argc, char *argv[])
{
  if(argc < 2)
    usage();

  if(strcmp(argv[1], "send") == 0){
    if(argc < 6)
      usage();
    uint32 ip;
    if(parse_ip(argv[2], &ip) < 0)
      usage();
    int dport = atoi(argv[3]);
    int sport = atoi(argv[4]);
    char *data = argv[5];
    int len = strlen(data);
    if(udpsend(ip, (uint16)dport, (uint16)sport, data, len) < 0){
      fprintf(2, "udpsend failed\n");
      exit(1);
    }
    exit(0);
  } else if(strcmp(argv[1], "recv") == 0){
    if(argc < 3)
      usage();
    int port = atoi(argv[2]);
    int timeout = 0;
    if(argc >= 4)
      timeout = atoi(argv[3]);
    char buf[1024];
    uint32 sip = 0;
    uint16 sport = 0;
    int n = udprecv((uint16)port, buf, sizeof(buf) - 1, &sip, &sport, timeout);
    if(n < 0){
      fprintf(2, "udprecv failed\n");
      exit(1);
    }
    buf[n] = 0;
    printf("recv %d bytes from %d.%d.%d.%d:%d -> %d: %s\n",
           n,
           (sip >> 24) & 0xff, (sip >> 16) & 0xff,
           (sip >> 8) & 0xff, sip & 0xff,
           sport, port, buf);
    exit(0);
  }

  usage();
  return 0;
}
