/* The relay's usb_task parser, copied from main/relay.c, on a pty. */
#define _GNU_SOURCE
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
static int fd;
static char s_ssid[33], s_pass[65];
static void improv_send(uint8_t type, const uint8_t *d, uint8_t n){
  uint8_t b[300]={'I','M','P','R','O','V',1,type,n}; memcpy(b+9,d,n);
  uint8_t sum=0; for(int i=0;i<9+n;i++) sum+=b[i]; b[9+n]=sum; b[10+n]='\n'; write(fd,b,11+n);}
static void improv_state(uint8_t st){improv_send(1,&st,1);}
static void improv_error(uint8_t e){improv_send(2,&e,1);}
static void improv_rpc(const uint8_t *d, uint8_t n){
  if(n<2||d[1]+2>n){improv_error(1);return;}
  if(d[0]==1){const uint8_t*p=d+2;uint8_t sl=p[0];
    if(sl>32||1+sl+1>d[1]){improv_error(1);return;}
    uint8_t pl=p[1+sl]; if(pl>64||2+sl+pl>d[1]){improv_error(1);return;}
    memset(s_ssid,0,33);memset(s_pass,0,65);memcpy(s_ssid,p+1,sl);memcpy(s_pass,p+2+sl,pl);
    improv_state(3);
    if(strcmp(s_pass,"wrong")){improv_state(4);}else{improv_error(3);improv_state(2);}
  } else improv_error(2);}
/* JOIN_AT (argv[1], seconds): the house is "down" until then, as on a relay
 * that has just started. */
static time_t t0; static int join_at;
static void line(char*l){
  long up=(long)(time(NULL)-t0);
  if(!strncmp(l,"status",6)){dprintf(fd,"relay 0.3.0: cell terrier-beef (open, v1), house %s (%s), Terrier terrier.example.com (%d address), "
    "rabbit none, 8 dBm, 0 packets refused, 0 joins refused, up %ld s, pass-len %zu%s\n",s_ssid[0]?s_ssid:"-",up>=join_at?"up":"down",up>=join_at,up,strlen(s_pass),
    /* RELAY_TAIL: what a board with no light adds to the line (relay.c, status_line) */
    getenv("RELAY_TAIL")?getenv("RELAY_TAIL"):"");}
  else if(!strncmp(l,"rabbit",6)){dprintf(fd,"rabbit set-up: started (its head held at power-on, belly blinking blue)\n"
    "rabbit: +0 ms  start: looking for a rabbit in setup mode (belly blinking blue), 120 s\nI (123) wifi: noise\n"
    "rabbit: +1620 ms  find: cell nabaztagEF on channel 11, rabbit ..beef, -41 dBm, after 1 round\nrabbit set-up: done\n");}
  else if(!strncmp(l,"cell ",5)){char a[65]={0},b[65]={0}; size_t n=0;
    if(sscanf(l,"cell %7s %64s",a,b)>=1&&!strcmp(a,"open")) dprintf(fd,"rabbit's cell open (a Nabaztag v1's): the rabbit bound is forgotten\n");
    else if(!strcmp(a,"wpa2")){ for(;b[n]&&b[n]>=0x21&&b[n]<=0x7e;n++); /* guard_key_ok */
      if(b[n]||n<8||n>63) dprintf(fd,"cell wpa2 KEY: the key is 8 to 63 characters, no space; nothing changed\n");
      else dprintf(fd,"rabbit's cell on WPA2 (a Nabaztag:tag's only, a v1 cannot join it): the rabbit bound is forgotten\n");}}
  else if(l[0]) dprintf(fd,"wifi SSID [PASSWORD] | host NAME | tx DBM (2-20) | rabbit [stop] | forget | status | "
    "cell open | cell wpa2 KEY (a v2 only)\n");}
int main(int argc,char**argv){
  t0=time(NULL); join_at=argc>1?atoi(argv[1]):0;
  fd=posix_openpt(O_RDWR|O_NOCTTY); grantpt(fd); unlockpt(fd);
  printf("%s\n",ptsname(fd)); fflush(stdout);
  uint8_t buf[300]; size_t have=0;
  for(;;){ int n=read(fd,buf+have,sizeof buf-have); if(n<=0){usleep(10000);continue;} have+=n;
    for(;;){ uint8_t*imp=memmem(buf,have,"IMPROV",6);
      if(imp&&imp==buf){ if(have<9||have<10+(size_t)buf[8])break; size_t len=10+buf[8]; uint8_t sum=0;
        for(size_t i=0;i<len-1;i++)sum+=buf[i];
        if(buf[6]==1&&buf[7]==3&&sum==buf[len-1])improv_rpc(buf+9,buf[8]); else if(buf[7]==3)improv_error(1);
        memmove(buf,buf+len,have-len); have-=len; continue;}
      uint8_t*nl=memchr(buf,'\n',imp?(size_t)(imp-buf):have);
      if(!nl&&imp){memmove(buf,imp,have-(size_t)(imp-buf));have-=(size_t)(imp-buf);continue;}
      if(!nl)break;
      *nl=0; if(nl>buf&&nl[-1]=='\r')nl[-1]=0; line((char*)buf);
      have-=(size_t)(nl+1-buf); memmove(buf,nl+1,have);}
    if(have==sizeof buf)have=0;}}
