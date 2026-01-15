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
  fprintf(2, "  tcp client <ip> <port> <data>\n");
  fprintf(2, "  tcp recv <cid> <maxlen> <timeout_ticks>\n");
  fprintf(2, "  tcp close <cid>\n");
  exit(1);
}

int
main(int argc, char *argv[])
{
  if(argc < 2)
    usage();

  if(strcmp(argv[1], "client") == 0){
    if(argc < 5)
      usage();
    uint32 ip;
    if(parse_ip(argv[2], &ip) < 0)
      usage();
    int port = atoi(argv[3]);
    char *data = argv[4];
    int cid = tcpconnect(ip, (uint16)port, 0);
    if(cid < 0){
      fprintf(2, "tcpconnect failed\n");
      exit(1);
    }
    if(tcpsend(cid, data, strlen(data)) < 0){
      fprintf(2, "tcpsend failed\n");
      tcpclose(cid);
      exit(1);
    }
    char buf[1024];
    int n = tcprecv(cid, buf, sizeof(buf)-1, 20);
    if(n >= 0){
      buf[n] = 0;
      printf("recv %d bytes: %s\n", n, buf);
    } else {
      printf("recv timeout\n");
    }
    tcpclose(cid);
    exit(0);
  } else if(strcmp(argv[1], "recv") == 0){
    if(argc < 5)
      usage();
    int cid = atoi(argv[2]);
    int maxlen = atoi(argv[3]);
    int timeout = atoi(argv[4]);
    char *buf = (char*)malloc(maxlen);
    if(!buf){
      fprintf(2, "oom\n");
      exit(1);
    }
    int n = tcprecv(cid, buf, maxlen, timeout);
    if(n >= 0){
      write(1, buf, n);
      write(1, "\n", 1);
    } else {
      fprintf(2, "tcprecv failed\n");
    }
    free(buf);
    exit(0);
  } else if(strcmp(argv[1], "close") == 0){
    if(argc < 3)
      usage();
    int cid = atoi(argv[2]);
    tcpclose(cid);
    exit(0);
  }

  usage();
  return 0;
}
