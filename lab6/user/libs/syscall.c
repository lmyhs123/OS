#include <defs.h>
#include <unistd.h>
// 固定五个参数槽，未使用的槽传零。寄存器变量与内核分发器的约定一致。
static __attribute__((noinline, noclone)) int
syscall(int64_t num, uint64_t arg1, uint64_t arg2, uint64_t arg3,
        uint64_t arg4, uint64_t arg5) {
    register uint64_t a0 asm("a0") = num;
    register uint64_t a1 asm("a1") = arg1;
    register uint64_t a2 asm("a2") = arg2;
    register uint64_t a3 asm("a3") = arg3;
    register uint64_t a4 asm("a4") = arg4;
    register uint64_t a5 asm("a5") = arg5;
    // a0 在进入前是编号，返回后是结果。标签让 GDB 能直接停在 ecall。
    asm volatile (".globl __lab5_user_ecall\n"
                  "__lab5_user_ecall:\n"
                  "ecall" : "+r"(a0) : "r"(a1), "r"(a2), "r"(a3), "r"(a4), "r"(a5) : "memory");
    return (int)a0;
}

int
sys_exit(int64_t error_code) {
    return syscall(SYS_exit, error_code, 0, 0, 0, 0);
}

int
sys_fork(void) {
    return syscall(SYS_fork, 0, 0, 0, 0, 0);
}

int
sys_wait(int64_t pid, int *store) {
    return syscall(SYS_wait, pid, (uintptr_t)store, 0, 0, 0);
}

int
sys_yield(void) {
    return syscall(SYS_yield, 0, 0, 0, 0, 0);
}

int
sys_kill(int64_t pid) {
    return syscall(SYS_kill, pid, 0, 0, 0, 0);
}

int
sys_getpid(void) {
    return syscall(SYS_getpid, 0, 0, 0, 0, 0);
}

int
sys_putc(int64_t c) {
    return syscall(SYS_putc, c, 0, 0, 0, 0);
}

int
sys_pgdir(void) {
    return syscall(SYS_pgdir, 0, 0, 0, 0, 0);
}

// exec 接收内存中的 ELF 映像，由内核复制并检查用户参数。
int sys_exec(const char *name, size_t len, unsigned char *binary, size_t size) {
    return syscall(SYS_exec, (uintptr_t)name, len, (uintptr_t)binary, size, 0);
}

// 从内核读取毫秒数，或者设置当前进程的调度权重。
int sys_gettime(void) { return syscall(SYS_gettime, 0, 0, 0, 0, 0); }
void sys_lab6_set_priority(uint64_t n) {
    syscall(SYS_lab6_set_priority, n, 0, 0, 0, 0);
}
