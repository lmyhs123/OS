#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>
#include <stdio.h>

//lab6 function3 2413715

// 比较要求参与竞争的累计值实际相差不到半圈。长期休眠者重新入队时需特别留意。
#define BIG_STRIDE 0x7fffffffU  // 32 位计数半圈为 2 的 31 次方，最大步长取半圈减一。
static int proc_stride_comp_f(void *a, void *b) {  // a 和 b 是两个堆节点，比较时需要找到所属进程。
    struct proc_struct *x = le2proc(a, lab6_run_pool);  // 从第一个节点地址减去成员偏移，找到进程 x。
    struct proc_struct *y = le2proc(b, lab6_run_pool);  // 同理得到进程 y，比较的是各自的累计值。
    uint32_t diff = x->lab6_stride - y->lab6_stride;  // 无符号减法按 32 位回绕，比较要求实际差距小于半圈。
    if (diff == 0) return 0;  // 累计值相同，两者在本次比较中并列。
    return (diff & 0x80000000U) ? -1 : 1; // 最高位为一时 x 排前，斜堆要求此时返回 -1。
}

static void stride_init(struct run_queue *rq) {
    list_init(&rq->run_list);  // 把通用队列的链表头也设为空，实际选人用斜堆。
    rq->lab6_run_pool = NULL;                 // 没有候选进程，堆根为空。
    rq->proc_num = 0;  // 初始没有排队的进程。
    rq->max_time_slice = MAX_TIME_SLICE;  // 权重影响被选次数，每次时间片上限与轮转相同。
}

static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == NULL);  // 同一个进程不能同时出现在两处。
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool,  // 将现有堆与这个进程组成的单节点堆合并。
        &proc->lab6_run_pool, proc_stride_comp_f); // 合并后堆根可能变化。
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)  // 有合法余量就接着用，避免每次让出都重领一整片。
        proc->time_slice = rq->max_time_slice;  // 首次入队或时间片失效时补到上限。
    proc->rq = rq;  // 登记这个进程归哪一个队列管理。
    rq->proc_num++;  // 队中多了一名候选者。
}

static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == rq && rq->proc_num > 0);  // 删除前要确认归属和人数，防止重复删除。
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool,  // 删除时合并子树，把更新后的根写回队列。
        &proc->lab6_run_pool, proc_stride_comp_f);
    skew_heap_init(&proc->lab6_run_pool);     // 清理旧树指针，便于下次入队。
    proc->rq = NULL;  // 这个进程现在不再排队。
    rq->proc_num--;  // 等待人数减一。
}

static struct proc_struct *stride_pick_next(struct run_queue *rq) {
    if (rq->lab6_run_pool == NULL) return NULL;  // 没有可选节点时让框架回退到空闲线程。
    struct proc_struct *p = le2proc(rq->lab6_run_pool, lab6_run_pool);  // 堆根对应累计值最小的进程，先取出它的控制块。
    uint32_t weight = p->lab6_priority ? p->lab6_priority : 1;  // 正常用进程自己的权重，传入零时按一计算以避免除零。
    uint32_t step = BIG_STRIDE / weight;      // 权重越大，每次记账越少。
    p->lab6_stride += step ? step : 1;       // 整除得到零也至少加一，保证累计值前进。
    return p;                               // 框架紧接着移除这个根节点。
}

static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) proc->time_slice--;  // 剩余时间为正才扣一拍，避免出现负值。
    if (proc->time_slice == 0) proc->need_resched = 1;  // 时间片用完，通知框架下一次重新比较累计值。
}

struct sched_class stride_sched_class = {  // 给统一调度框架提供步幅调度的五个函数入口。
    .name = "stride_scheduler", .init = stride_init, .enqueue = stride_enqueue,
    .dequeue = stride_dequeue, .pick_next = stride_pick_next, .proc_tick = stride_proc_tick,
};
