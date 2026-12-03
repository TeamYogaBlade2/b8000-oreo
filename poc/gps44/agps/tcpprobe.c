#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
int main(int argc,char**argv){
    const char*host=argv[1]; int port=atoi(argv[2]);
    struct addrinfo h,*r=NULL; memset(&h,0,sizeof h);
    h.ai_family=AF_INET; h.ai_socktype=SOCK_STREAM;
    int g=getaddrinfo(host,NULL,&h,&r);
    if(g||!r){ printf("%s: resolve fail (%s)\n",host,gai_strerror(g)); return 1; }
    char ip[64]; inet_ntop(AF_INET,&((struct sockaddr_in*)r->ai_addr)->sin_addr,ip,sizeof ip);
    int fd=socket(AF_INET,SOCK_STREAM,0);
    fcntl(fd,F_SETFL,fcntl(fd,F_GETFL,0)|O_NONBLOCK);
    struct sockaddr_in sin; memset(&sin,0,sizeof sin); sin.sin_family=AF_INET; sin.sin_port=htons(port);
    inet_pton(AF_INET,ip,&sin.sin_addr);
    int c=connect(fd,(void*)&sin,sizeof sin);
    const char*st;
    if(c==0) st="ok";
    else if(errno==EINPROGRESS){ fd_set w; FD_ZERO(&w); FD_SET(fd,&w); struct timeval tv={3,0};
        int s=select(fd+1,NULL,&w,NULL,&tv);
        if(s>0){int e=0;socklen_t l=sizeof e;getsockopt(fd,SOL_SOCKET,SO_ERROR,&e,&l);st=e?strerror(e):"ok";}
        else st=(s==0)?"timeout":strerror(errno);}
    else st=strerror(errno);
    printf("%s (%s):%d -> %s\n",host,ip,port,st);
    close(fd); return 0;
}
