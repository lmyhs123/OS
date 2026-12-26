#include <stdio.h>
#include <ulib.h>
#include <file.h>
#include <unistd.h>
#define RW (PROT_READ|PROT_WRITE)
#define P 4096
int main(void) {
    int fd=open("/scratch",O_RDWR);
    assert(fd>=0);
    char mark='A';
    assert(write(fd,&mark,1)==1);
    volatile char *s=mmap(NULL,P,RW,MAP_SHARED,fd,0);
    volatile char *p=mmap(NULL,P,RW,MAP_PRIVATE,fd,0);
    volatile char *a=mmap(NULL,P,RW,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    assert(s!=MAP_FAILED && p!=MAP_FAILED && a!=MAP_FAILED);
    assert(p[0]=='A');
    p[0]='P'; // 首次写触发私有复制。
    assert(s[0]=='A');
    close(fd);
    int pid=fork();
    assert(pid>=0);
    if (!pid) {
        assert(s[0]=='A' && p[0]=='P');
        s[0]='B';
        p[0]='C'; // fork 后再次写入，父进程应保留 P。
        a[0]=37;
        int other=open("/scratch",O_RDONLY);
        volatile char *alias=mmap(NULL,P,PROT_READ,MAP_SHARED,other,0);
        assert(alias!=MAP_FAILED);
        close(other);
        assert(alias[0]=='B');
        assert(!munmap((void *)alias,P));
        assert(!munmap((void *)s,P));
        exit(17);
    }
    int status=0;
    assert(!waitpid(pid,&status) && status==17);
    assert(s[0]=='B' && p[0]=='P' && a[0]==37);
    assert(!munmap((void *)s,P));
    assert(!munmap((void *)p,P));
    assert(!munmap((void *)a,P));
    fd=open("/scratch",O_RDONLY);
    assert(fd>=0 && read(fd,&mark,1)==1 && mark=='B');
    close(fd);
    cprintf("sharecheck PASS: shared=B private=P anon=37 file=B\n");
    volatile int *v=mmap(NULL,3*P,RW,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    assert(v!=MAP_FAILED);
    for (int i=0;i<3;i++) v[i*1024]=11+i;
    for (int i=0;i<30;i++) assert(v[i%3*1024]==11+i%3);
    assert(munmap((void *)v,P)<0 && v[0]==11);
    assert(!munmap((void *)v,3*P));
    cprintf("revisit and partial rejection PASS\n");
    // 映射从文件的第二页开始。先关 fd 再缺页，检查文件仍然有效。
    fd=open("/scratch",O_RDWR);
    mark='Z';
    assert(fd>=0 && !seek(fd,P,LSEEK_SET) && write(fd,&mark,1)==1);
    volatile char *second=mmap(NULL,P,RW,MAP_SHARED,fd,P);
    assert(second!=MAP_FAILED);
    close(fd);
    assert(second[0]=='Z');
    second[0]='Y';
    assert(!munmap((void *)second,P));
    fd=open("/scratch",O_RDONLY);
    assert(read(fd,&mark,1)==1 && mark=='B');
    assert(!seek(fd,P,LSEEK_SET) && read(fd,&mark,1)==1 && mark=='Y');
    assert(mmap(NULL,P,RW,MAP_SHARED,fd,0)==MAP_FAILED);
    close(fd);
    cprintf("offset 4096, close before fault and protection PASS\n");
    return 0;
}
