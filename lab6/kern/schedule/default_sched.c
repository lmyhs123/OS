#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 2411080

static void RR_init(struct run_queue *rq) {
    list_init(&rq->run_list);                // 空队列的头节点指向自己。
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == NULL && list_empty(&proc->run_link));
    list_add_before(&rq->run_list, &proc->run_link); // 哨兵前面就是队尾。
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
        proc->time_slice = rq->max_time_slice;      // 合法的剩余时间片继续用。
    proc->rq = rq;
    rq->proc_num++;
}

static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == rq && rq->proc_num > 0 && !list_empty(&proc->run_link));
    list_del_init(&proc->run_link);           // 摘下来并恢复成独立节点。
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *RR_pick_next(struct run_queue *rq) {
    if (list_empty(&rq->run_list)) return NULL;
    return le2proc(list_next(&rq->run_list), run_link); // 从队首节点找回进程。
}

static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) proc->time_slice--; // 防止减成负数。
    if (proc->time_slice == 0) proc->need_resched = 1;
}

struct sched_class default_sched_class = {
    .name = "RR_scheduler", .init = RR_init, .enqueue = RR_enqueue,
    .dequeue = RR_dequeue, .pick_next = RR_pick_next, .proc_tick = RR_proc_tick,
};

// 扩展一。先来先服务和短作业优先均不因时间片到期强制抢占。
static void batch_tick(struct run_queue *rq, struct proc_struct *p) {
    p->burst_used++;
}

static void batch_enqueue(struct run_queue *rq, struct proc_struct *p) {
    if (p->burst_used) {
        p->burst_hint = p->burst_used; // 下次用上一段运行长度作估计。
        p->burst_used = 0;
    }
    RR_enqueue(rq, p);
}

static struct proc_struct *shortest(struct run_queue *rq) {
    struct proc_struct *best = NULL;
    list_entry_t *head = &rq->run_list;
    for (list_entry_t *it = list_next(head); it != head; it = list_next(it)) {
        struct proc_struct *p = le2proc(it, run_link);
        // 已知短作业优先。相等或都未知时保持到达顺序。
        if (!best || (p->burst_hint && (!best->burst_hint || p->burst_hint < best->burst_hint)))
            best = p;
    }
    return best;
}

struct sched_class fifo_class = {
    .name = "FIFO", .init = RR_init, .enqueue = batch_enqueue,
    .dequeue = RR_dequeue, .pick_next = RR_pick_next, .proc_tick = batch_tick,
};
struct sched_class sjf_class = {
    .name = "SJF", .init = RR_init, .enqueue = batch_enqueue,
    .dequeue = RR_dequeue, .pick_next = shortest, .proc_tick = batch_tick,
};

// 扩展二。用链表扫描代替红黑树，每个节拍按实际使用时间记账。
static struct proc_struct *fairest(struct run_queue *rq) {
    struct proc_struct *best = NULL;
    list_entry_t *head = &rq->run_list;
    for (list_entry_t *it = list_next(head); it != head; it = list_next(it)) {
        struct proc_struct *p = le2proc(it, run_link);
        if (!best || p->vruntime < best->vruntime) best = p;
    }
    return best;
}

static void fair_tick(struct run_queue *rq, struct proc_struct *p) {
    uint32_t cost = 1048576U / (p->lab6_priority ? p->lab6_priority : 1);
    p->vruntime += cost ? cost : 1; // 权重高的进程虚拟时间增加得慢。
    p->need_resched = 1;            // 下一次返回边界重新比较。
}

struct sched_class fair_class = {
    .name = "CFS_simple", .init = RR_init, .enqueue = RR_enqueue,
    .dequeue = RR_dequeue, .pick_next = fairest, .proc_tick = fair_tick,
};
