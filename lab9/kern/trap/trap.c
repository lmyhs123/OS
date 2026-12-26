#include <console.h>
extern void dev_stdin_write(char c);
#include <defs.h>
#include <mmu.h>
#include <memlayout.h>
#include <clock.h>
#include <trap.h>
#include <riscv.h>
#include <stdio.h>
#include <assert.h>
#include <console.h>
#include <vmm.h>
#include <kdebug.h>
#include <unistd.h>
#include <syscall.h>
#include <error.h>
#include <sched.h>
#include <proc.h>
#include <sync.h>
#include <sbi.h>

/* idt_init 设置统一的陷阱入口 */
void idt_init(void)
{
    extern void __alltraps(void);
    /* 内核执行期间将 sscratch 清零，
     * 下次进入陷阱时就知道原先在内核态。 */
    write_csr(sscratch, 0);
    /* 将统一入口地址写入陷阱向量寄存器 */
    write_csr(stvec, &__alltraps);
    /* 允许内核按需访问用户内存 */
    set_csr(sstatus, SSTATUS_SUM);
}

/* trap_in_kernel 判断中断或异常发生前是否在内核态 */
bool trap_in_kernel(struct trapframe *tf)
{
    return (tf->status & SSTATUS_SPP) != 0;
}

void print_trapframe(struct trapframe *tf)
{
    cprintf("trapframe at %p\n", tf);
    // cprintf("trapframe at 0x%x\n", tf);
    print_regs(&tf->gpr);
    cprintf("  status   0x%08x\n", tf->status);
    cprintf("  epc      0x%08x\n", tf->epc);
    cprintf("  tval 0x%08x\n", tf->tval);
    cprintf("  cause    0x%08x\n", tf->cause);
}

void print_regs(struct pushregs *gpr)
{
    cprintf("  zero     0x%08x\n", gpr->zero);
    cprintf("  ra       0x%08x\n", gpr->ra);
    cprintf("  sp       0x%08x\n", gpr->sp);
    cprintf("  gp       0x%08x\n", gpr->gp);
    cprintf("  tp       0x%08x\n", gpr->tp);
    cprintf("  t0       0x%08x\n", gpr->t0);
    cprintf("  t1       0x%08x\n", gpr->t1);
    cprintf("  t2       0x%08x\n", gpr->t2);
    cprintf("  s0       0x%08x\n", gpr->s0);
    cprintf("  s1       0x%08x\n", gpr->s1);
    cprintf("  a0       0x%08x\n", gpr->a0);
    cprintf("  a1       0x%08x\n", gpr->a1);
    cprintf("  a2       0x%08x\n", gpr->a2);
    cprintf("  a3       0x%08x\n", gpr->a3);
    cprintf("  a4       0x%08x\n", gpr->a4);
    cprintf("  a5       0x%08x\n", gpr->a5);
    cprintf("  a6       0x%08x\n", gpr->a6);
    cprintf("  a7       0x%08x\n", gpr->a7);
    cprintf("  s2       0x%08x\n", gpr->s2);
    cprintf("  s3       0x%08x\n", gpr->s3);
    cprintf("  s4       0x%08x\n", gpr->s4);
    cprintf("  s5       0x%08x\n", gpr->s5);
    cprintf("  s6       0x%08x\n", gpr->s6);
    cprintf("  s7       0x%08x\n", gpr->s7);
    cprintf("  s8       0x%08x\n", gpr->s8);
    cprintf("  s9       0x%08x\n", gpr->s9);
    cprintf("  s10      0x%08x\n", gpr->s10);
    cprintf("  s11      0x%08x\n", gpr->s11);
    cprintf("  t3       0x%08x\n", gpr->t3);
    cprintf("  t4       0x%08x\n", gpr->t4);
    cprintf("  t5       0x%08x\n", gpr->t5);
    cprintf("  t6       0x%08x\n", gpr->t6);
}

extern struct mm_struct *check_mm_struct;

// 用户进程可在时钟返回边界让出 CPU，例如 spin 中长时间运行的子进程。
//lab6 function1-2 2413982 更新时钟中断处理
static void interrupt_handler(struct trapframe *tf) {
    uintptr_t cause = tf->cause & ~((uintptr_t)1 << 63);  // 清除最高位的中断标记，剩余位是中断编号。
    switch (cause) {
    case IRQ_S_TIMER:  // 监督态定时器到点，执行下面三步。
        clock_set_next_event();  // 先预约下一次，确保时钟持续触发。
        // 每拍轮询串口，送入标准输入并唤醒读者。
        int ch = cons_getc();
        if (ch > 0) dev_stdin_write(ch);
        ticks++;  // 全局计数加一，所有用户进程读取同一时间基准。
        // 持续计时，用户程序结束时再由父进程检查回收情况。
        if (current != NULL) run_timer_list(); // 由策略扣时间片，返回用户态前再调度。
        break;
    default:
        cprintf("Unhandled interrupt: %lu\n", cause);
        break;
    }
}

//lab5 function1 2413982 更新异常处理
void exception_handler(struct trapframe *tf) {
    if (tf->cause == CAUSE_USER_ECALL) {
        // ecall 固定 4 字节。先推进现场，让 fork 复制到的也是下一条指令。
        tf->epc += 4;
        syscall();
        return;
    }
#ifdef LAB5_COW
    if (!trap_in_kernel(tf) && tf->cause == CAUSE_STORE_PAGE_FAULT &&
        current != NULL && current->mm != NULL &&
        resolve_cow(current->mm, tf->tval) == 0) {
        // 修好写权限后重试原 store，因此保留原 sepc。
        return;
    }
#endif
    if (current && current->mm &&
        (tf->cause == 12 || tf->cause == 13 || tf->cause == 15)) {
        // 成功后原地重试取指、读或写，不递增 sepc。
        if (!do_pgfault(current->mm, tf->cause, tf->tval)) return;
    }
    if (!trap_in_kernel(tf) && current != NULL) {
        cprintf("user exception: cause=%lu, va=%p\n", tf->cause, tf->tval);
        do_exit(-E_FAULT);
    }
    print_trapframe(tf);
    panic("unhandled kernel exception");
}


static inline void trap_dispatch(struct trapframe *tf)
{
    if ((intptr_t)tf->cause < 0)
    {
        // 异步中断
        interrupt_handler(tf);
    }
    else
    {
        // 同步异常
        exception_handler(tf);
    }
}

/* *
 * trap 按原因分发中断或异常。处理结束后，
 * trapentry.S 按陷阱帧恢复寄存器，
 * 再执行 sret 回到保存的返回位置。
 * */
void trap(struct trapframe *tf)
{
    // 按陷阱原因选择处理路径
    //    cputs("some trap");
    if (current == NULL)
    {
        trap_dispatch(tf);
    }
    else
    {
        struct trapframe *otf = current->tf;  // 暂存上一层陷阱帧，处理完本层还要恢复。
        current->tf = tf;

        bool in_kernel = trap_in_kernel(tf);

        trap_dispatch(tf);

        current->tf = otf;
        if (!in_kernel)  // 这条抢占路径只在准备回用户态时检查。
        {
            if (current->flags & PF_EXITING)
            {
                do_exit(-E_KILLED);
            }
            if (current->need_resched)  // 时钟用完一片或进程主动让出都可能置位。
            {
                schedule();  // 可能切到另一进程，以后再从当前调用处继续。
            }
        }
    }
}
