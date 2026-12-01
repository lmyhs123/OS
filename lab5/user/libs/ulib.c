#include <defs.h>
#include <syscall.h>
#include <stdio.h>
#include <ulib.h>
#include <string.h>

void
exit(int error_code) {
    sys_exit(error_code);
    cprintf("BUG: exit failed.\n");
    while (1);
}

int
fork(void) {
    return sys_fork();
}

int
wait(void) {
    return sys_wait(0, NULL);
}

int
waitpid(int pid, int *store) {
    return sys_wait(pid, store);
}

// 本实验从内存中的 ELF 执行程序，调用接口不需要文件系统。
int exec(const char *name, unsigned char *binary, size_t size) {
    return sys_exec(name, strlen(name), binary, size);
}

void
yield(void) {
    sys_yield();
}

int
kill(int pid) {
    return sys_kill(pid);
}

int
getpid(void) {
    return sys_getpid();
}

//print_pgdir - print the PDT&PT
void
print_pgdir(void) {
    sys_pgdir();
}
