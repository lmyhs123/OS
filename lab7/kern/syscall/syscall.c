#include <unistd.h>
#include <proc.h>
#include <syscall.h>
#include <trap.h>
#include <stdio.h>
#include <pmm.h>
#include <assert.h>
#include <error.h>

//lab5 function1 2413982
// a1 到 a5 保存的参数从 arg[0] 开始。各包装函数只解释自己需要的参数。
static int sys_exit(uint64_t arg[]) { return do_exit((int)arg[0]); }
static int sys_fork(uint64_t arg[]) {
    struct trapframe *tf = current->tf;
    return do_fork(0, tf->gpr.sp, tf);
}
static int sys_wait(uint64_t arg[]) {
    return do_wait((int)arg[0], (int *)(uintptr_t)arg[1]);
}
static int sys_exec(uint64_t arg[]) {
    return do_execve((const char *)(uintptr_t)arg[0], (size_t)arg[1],
                     (unsigned char *)(uintptr_t)arg[2], (size_t)arg[3]);
}
static int sys_yield(uint64_t arg[]) { return do_yield(); }
static int sys_kill(uint64_t arg[]) { return do_kill((int)arg[0]); }
static int sys_getpid(uint64_t arg[]) { return current->pid; }
static int sys_putc(uint64_t arg[]) {
    cputchar((int)arg[0]);
    return 0;
}
static int sys_pgdir(uint64_t arg[]) {
    print_pgdir();
    return 0;
}

#include <clock.h>
static int sys_sleep(uint64_t arg[]) { return do_sleep((unsigned int)arg[0]); }
static int sys_gettime(uint64_t arg[]){
    return (int)ticks*10;  // 本机每拍约 10 毫秒，向用户程序返回系统计时。
}
static int sys_lab6_set_priority(uint64_t arg[]){
    uint64_t priority = (uint64_t)arg[0];  // 取出用户程序传入的第一个参数，也就是权重。
    lab6_set_priority(priority);  // 让进程管理模块更新当前进程的权重。
    return 0;
}
static int (*syscalls[])(uint64_t arg[]) = {
    [SYS_sleep] sys_sleep,
    [SYS_exit]              sys_exit,
    [SYS_fork]              sys_fork,
    [SYS_wait]              sys_wait,
    [SYS_exec]              sys_exec,
    [SYS_yield]             sys_yield,
    [SYS_kill]              sys_kill,
    [SYS_getpid]            sys_getpid,
    [SYS_putc]              sys_putc,
    [SYS_pgdir]             sys_pgdir,
    [SYS_gettime]           sys_gettime,  // 系统调用号 17 对应读取时间。
    [SYS_lab6_set_priority]  sys_lab6_set_priority,  // 系统调用号 255 对应设置当前进程的权重。
};

#define NUM_SYSCALLS        ((sizeof(syscalls)) / (sizeof(syscalls[0])))

void syscall(void) {
    struct trapframe *tf = current->tf;
    uint64_t num = tf->gpr.a0;
    uint64_t arg[] = {tf->gpr.a1, tf->gpr.a2, tf->gpr.a3, tf->gpr.a4, tf->gpr.a5};
    // 编号既要在表的范围内，也必须指向实际存在的处理函数。
    int ret = -E_INVAL;
    if (num < NUM_SYSCALLS && syscalls[num] != NULL) {
        ret = syscalls[num](arg);
    }
    // trap 汇编返回时把这个槽位恢复到用户 a0。
    tf->gpr.a0 = (uintptr_t)(intptr_t)ret;
}
