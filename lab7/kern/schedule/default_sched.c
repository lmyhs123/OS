#include <defs.h>
#include <list.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function2 2411080

static void RR_init(struct run_queue *rq) {  // 轮转调度只按排队先后选人，所有进程共用同一时间片上限。
    list_init(&rq->run_list);                // 空队列的头节点指向自己。
    rq->lab6_run_pool = NULL;  // 轮转用链表，斜堆不挂任何节点。
    rq->proc_num = 0;  // 刚建好的队列没有等待者。
    rq->max_time_slice = MAX_TIME_SLICE;  // 每个新进程第一次排队时最多领这么多拍。
}

static void RR_enqueue(struct run_queue *rq, struct proc_struct *proc) {  // rq 是目标队列，proc 是要排到末尾的进程。
    assert(proc->rq == NULL && list_empty(&proc->run_link));  // 既要没有所属队列，链表节点也要独立，防止重复挂链。
    list_add_before(&rq->run_list, &proc->run_link); // 哨兵前面就是队尾。
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)  // 第一次排队、刚好用完或数值异常时才发新时间片。
        proc->time_slice = rq->max_time_slice;      // 补满五拍，有合法余量时不执行本行。
    proc->rq = rq;  // 记录归属，供出队时核对。
    rq->proc_num++;  // 插入成功，等待人数加一。
}

static void RR_dequeue(struct run_queue *rq, struct proc_struct *proc) {
    assert(proc->rq == rq && rq->proc_num > 0 && !list_empty(&proc->run_link));  // 同时确认所属队列、人数和节点状态，避免删错。
    list_del_init(&proc->run_link);           // 摘下来并恢复成独立节点。
    proc->rq = NULL;  // 已经脱离就绪队列，下一次可以重新入队。
    rq->proc_num--;  // 等待人数相应减少。
}

static struct proc_struct *RR_pick_next(struct run_queue *rq) {
    if (list_empty(&rq->run_list)) return NULL;  // 空表只有哨兵，不能把它当进程返回。
    return le2proc(list_next(&rq->run_list), run_link); // 从队首节点找回进程。
}

static void RR_proc_tick(struct run_queue *rq, struct proc_struct *proc) {
    if (proc->time_slice > 0) proc->time_slice--; // 防止减成负数。
    if (proc->time_slice == 0) proc->need_resched = 1;  // 只做请求标记，返回用户态前再由框架选人。
}

struct sched_class default_sched_class = {  // 把五个轮转函数注册为一套策略，名称沿用课程框架。
    .name = "RR_scheduler", .init = RR_init, .enqueue = RR_enqueue,
    .dequeue = RR_dequeue, .pick_next = RR_pick_next, .proc_tick = RR_proc_tick,
};
