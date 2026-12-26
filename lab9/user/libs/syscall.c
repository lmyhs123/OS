#include <defs.h>
#include <unistd.h>
#include <stdarg.h>
#include <syscall.h>
#include <stat.h>
#include <dirent.h>


// 本次接口最多三个参数。显式绑定 RV64 寄存器，避免截断指针或读取不存在的变参。
static inline int syscall(uintptr_t n, uintptr_t x, uintptr_t y, uintptr_t z) {
    register uintptr_t a0 asm("a0") = n;
    register uintptr_t a1 asm("a1") = x;
    register uintptr_t a2 asm("a2") = y;
    register uintptr_t a3 asm("a3") = z;
    asm volatile("ecall" : "+r"(a0), "+r"(a1), "+r"(a2), "+r"(a3) :: "memory");
    return (int)a0;
}

int
sys_exit(int64_t error_code) {
    return syscall(SYS_exit, (uintptr_t)error_code, 0, 0);
}

int
sys_fork(void) {
    return syscall(SYS_fork, 0, 0, 0);
}

int
sys_wait(int64_t pid, int *store) {
    return syscall(SYS_wait, (uintptr_t)pid, (uintptr_t)store, 0);
}

int
sys_yield(void) {
    return syscall(SYS_yield, 0, 0, 0);
}

int
sys_kill(int64_t pid) {
    return syscall(SYS_kill, (uintptr_t)pid, 0, 0);
}

int
sys_getpid(void) {
    return syscall(SYS_getpid, 0, 0, 0);
}

int
sys_putc(int64_t c) {
    return syscall(SYS_putc, (uintptr_t)c, 0, 0);
}

int
sys_pgdir(void) {
    return syscall(SYS_pgdir, 0, 0, 0);
}

void
sys_lab6_set_priority(uint64_t priority)
{
    syscall(SYS_lab6_set_priority, (uintptr_t)priority, 0, 0);
}

int
sys_sleep(int64_t time) {
    return syscall(SYS_sleep, (uintptr_t)time, 0, 0);
}

int
sys_gettime(void) {
    return syscall(SYS_gettime, 0, 0, 0);
}

int
sys_open(const char *path, uint64_t open_flags) {
    return syscall(SYS_open, (uintptr_t)path, (uintptr_t)open_flags, 0);
}

int
sys_close(int64_t fd) {
    return syscall(SYS_close, (uintptr_t)fd, 0, 0);
}

int
sys_read(int64_t fd, void *base, size_t len) {
    return syscall(SYS_read, (uintptr_t)fd, (uintptr_t)base, (uintptr_t)len);
}

int
sys_write(int64_t fd, void *base, size_t len) {
    return syscall(SYS_write, (uintptr_t)fd, (uintptr_t)base, (uintptr_t)len);
}

int
sys_seek(int64_t fd, off_t pos, int64_t whence) {
    return syscall(SYS_seek, (uintptr_t)fd, (uintptr_t)pos, (uintptr_t)whence);
}

int
sys_fstat(int64_t fd, struct stat *stat) {
    return syscall(SYS_fstat, (uintptr_t)fd, (uintptr_t)stat, 0);
}

int
sys_fsync(int64_t fd) {
    return syscall(SYS_fsync, (uintptr_t)fd, 0, 0);
}

int
sys_getcwd(char *buffer, size_t len) {
    return syscall(SYS_getcwd, (uintptr_t)buffer, (uintptr_t)len, 0);
}

int
sys_getdirentry(int64_t fd, struct dirent *dirent) {
    return syscall(SYS_getdirentry, (uintptr_t)fd, (uintptr_t)dirent, 0);
}

int
sys_dup(int64_t fd1, int64_t fd2) {
    return syscall(SYS_dup, (uintptr_t)fd1, (uintptr_t)fd2, 0);
}

int sys_exec(const char *name, int64_t argc, const char **argv) {
    return syscall(SYS_exec, (uintptr_t)name, (uintptr_t)argc, (uintptr_t)argv);
}

// mmap 需要六个参数，a6 保留字节偏移，不能截断 RV64 指针。
int sys_mmap(void *addr, size_t len, int prot, int flags, int fd, off_t offset) {
    register uintptr_t a0 asm("a0") = SYS_mmap;
    register uintptr_t a1 asm("a1") = (uintptr_t)addr;
    register uintptr_t a2 asm("a2") = len;
    register uintptr_t a3 asm("a3") = prot;
    register uintptr_t a4 asm("a4") = flags;
    register uintptr_t a5 asm("a5") = fd;
    register uintptr_t a6 asm("a6") = offset;
    asm volatile("ecall" : "+r"(a0) : "r"(a1),"r"(a2),"r"(a3),"r"(a4),"r"(a5),"r"(a6) : "memory");
    return a0;
}
int sys_munmap(void *addr, size_t len) {
    return syscall(SYS_munmap, (uintptr_t)addr, len, 0);
}
