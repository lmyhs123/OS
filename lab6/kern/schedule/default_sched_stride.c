#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2413715

// 单次步长小于计数环的一半。比较时只看两者在环上的相对距离。
#define BIG_STRIDE 0x7fffffffU
static int proc_stride_comp_f(void *a, void *b) {
    struct proc_struct *x = le2proc(a, lab6_run_pool);
    struct proc_struct *y = le2proc(b, lab6_run_pool);
    uint32_t diff = x->lab6_stride - y->lab6_stride;
    if (diff == 0) return 0;
    return (diff & 0x80000000U) ? -1 : 1; // 斜堆接口需要精确返回 -1。
}

static void stride_init(struct run_queue *rq) {
    list_init(&rq->run_list);
    rq->lab6_run_pool = NULL;                 // 没有候选进程，堆根为空。
    rq->proc_num = 0;
    rq->max_time_slice = MAX_TIME_SLICE;
}

static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == NULL);
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool,
        &proc->lab6_run_pool, proc_stride_comp_f); // 合并后堆根可能变化。
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
        proc->time_slice = rq->max_time_slice;
    proc->rq = rq;
    rq->proc_num++;
}

static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == rq && rq->proc_num > 0);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool,
        &proc->lab6_run_pool, proc_stride_comp_f);
    skew_heap_init(&proc->lab6_run_pool);     // 清理旧树指针，便于下次入队。
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *stride_pick_next(struct run_queue *rq) {
    if (rq->lab6_run_pool == NULL) return NULL;
    struct proc_struct *p = le2proc(rq->lab6_run_pool, lab6_run_pool);
    uint32_t weight = p->lab6_priority ? p->lab6_priority : 1;
    uint32_t step = BIG_STRIDE / weight;      // 权重越大，每次记账越少。
    p->lab6_stride += step ? step : 1;       // 极大权重也必须向前走。
    return p;                               // 框架紧接着移除这个根节点。
}

static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) proc->time_slice--;
    if (proc->time_slice == 0) proc->need_resched = 1;
}

struct sched_class stride_sched_class = {
    .name = "stride_scheduler", .init = stride_init, .enqueue = stride_enqueue,
    .dequeue = stride_dequeue, .pick_next = stride_pick_next, .proc_tick = stride_proc_tick,
};
