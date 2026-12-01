#include <stdio.h>
#include <ulib.h>

static volatile int value = 41;

int main(void) {
    int pid = fork();
    if (pid == 0) {
        assert(value == 41);
        value = 99;
        assert(value == 99);
        exit(17);
    }
    assert(pid > 0);
    int code = -1;
    assert(waitpid(pid, &code) == 0 && code == 17);
    assert(value == 41);
    // 子进程已退出。父进程是旧页的唯一引用，可恢复原页的写权限。
    value = 53;
    assert(value == 53);
    cprintf("cowcheck pass: write isolation, wait, and sole owner.\n");
    return 0;
}
