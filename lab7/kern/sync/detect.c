// Challenge 1。单核、单实例互斥锁，跟踪线程正在等待的锁。
#include <proc.h>
#include <sync.h>
#include <sem.h>
#include <kmonitor.h>
#include <stdio.h>

typedef struct {
    const char *name;
    struct proc_struct *owner;
    wait_queue_t queue;
} checked_lock;

static checked_lock *waiting[MAX_PID];
static checked_lock a = {.name="A"}, b = {.name="B"};
static struct proc_struct *inside;
static semaphore_t ready, go;

static void stop_here(const char *why, int owner) {
    cprintf("[detect] %s pid=%d owner=%d\n", why, current->pid, owner);
    kmonitor(NULL); // 保留出错现场，不让线程继续破坏共享状态。
    panic("unsafe resume");
}

static void acquire(checked_lock *l) {
    bool flag;
    local_intr_save(flag);
    if (!l->owner) {
        l->owner = current;
    } else {
        waiting[current->pid] = l;
        // 从当前请求开始沿“等待锁 -> 锁主”走，回到自己即成环。
        struct proc_struct *p = current;
        while (waiting[p->pid]) {
            checked_lock *edge = waiting[p->pid];
            cprintf("[edge] %d -> %s -> %d\n", p->pid, edge->name, edge->owner->pid);
            p = edge->owner;
            if (p == current)
                stop_here(l->owner == current ? "recursive lock" : "deadlock", l->owner->pid);
        }
        wait_t w;
        wait_current_set(&l->queue, &w, WT_KSEM);
        schedule();
        assert(l->owner == current && !waiting[current->pid]);
    }
    local_intr_restore(flag);
}

static void release(checked_lock *l) {
    bool flag;
    local_intr_save(flag);
    assert(l->owner == current);
    wait_t *w = wait_queue_first(&l->queue);
    // 先移交所有权再唤醒，防止第三人插队。
    l->owner = w ? w->proc : NULL;
    if (w) {
        waiting[w->proc->pid] = NULL;
        wakeup_first(&l->queue, WT_KSEM, 1);
    }
    local_intr_restore(flag);
}

// 临界区另设探针。即使调用方漏加锁，也能发现重叠进入。
static void enter(void) {
    bool flag;
    local_intr_save(flag);
    if (inside) stop_here("overlap", inside->pid);
    inside = current;
    local_intr_restore(flag);
}

static void leave(void) {
    bool flag;
    local_intr_save(flag);
    assert(inside == current);
    inside = NULL;
    local_intr_restore(flag);
}

static int peer(void *arg) {
    acquire(&b);
    up(&ready);
    down(&go);
#ifdef DEMO_OVERLAP
    enter();
#else
    acquire(&a);
    enter();
    leave();
    release(&a);
#endif
    release(&b);
    return 0;
}

void check_detect(void) {
    wait_queue_init(&a.queue);
    wait_queue_init(&b.queue);
    sem_init(&ready, 0);
    sem_init(&go, 0);
    acquire(&a);
#ifdef DEMO_RECURSE
    acquire(&a);
#endif
    enter();
    int pid = kernel_thread(peer, NULL, 0);
    assert(pid > 0);
    down(&ready);
    up(&go);
#ifdef DEMO_OVERLAP
    do_wait(pid, NULL);
#else
    schedule(); // 使对方持有 B、阻塞在 A。
    assert(waiting[pid] == &a);
#ifdef DEMO_CYCLE
    acquire(&b);
#endif
    leave();
    release(&a);
    assert(do_wait(pid, NULL) == 0);
    assert(!a.owner && !b.owner && !inside);
    cprintf("[detect] contention and handoff PASS\n");
#endif
}
