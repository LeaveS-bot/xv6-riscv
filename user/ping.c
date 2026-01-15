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

int
main(int argc, char *argv[])
{
  if(argc < 2){
    fprintf(2, "usage: ping ipaddr\n");
    exit(1);
  }
  uint32 ip;
  if(parse_ip(argv[1], &ip) < 0){
    fprintf(2, "ping: invalid ip %s\n", argv[1]);
    exit(1);
  }
  if(netping(ip) < 0){
    fprintf(2, "ping: send or reply failed\n");
    exit(1);
  }
  printf("ping %s ok\n", argv[1]);
  exit(0);
}
