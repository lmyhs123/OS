#include <list.h>
#include <sync.h>
#include <proc.h>
#include <sched.h>
#include <assert.h>

// 将线程标为可运行，供下一次调度选择。
void
wakeup_proc(struct proc_struct *proc) {
    assert(proc->state != PROC_ZOMBIE && proc->state != PROC_RUNNABLE);
    // 进程离开等待态时清掉原因，防止其他孩子退出时重复唤醒。
    proc->wait_state = 0;
    proc->state = PROC_RUNNABLE;
}

//LAB4 function3 2413715
// 沿进程链表从当前线程之后循环查找，第一个可运行线程被选中；无候选时用 idle。
void schedule(void) {
    bool intr_flag;
    local_intr_save(intr_flag);
    current->need_resched = 0;
    list_entry_t *head = &proc_list;
    list_entry_t *start = current == idleproc ? head : &current->list_link;
    list_entry_t *le = start;
    struct proc_struct *next = idleproc;
    do {
        le = list_next(le);
        if (le != head) {
            struct proc_struct *p = le2proc(le, list_link);
            if (p->state == PROC_RUNNABLE) { next = p; break; }
        }
    } while (le != start);
    next->runs++;
    proc_run(next);
    local_intr_restore(intr_flag);
}
