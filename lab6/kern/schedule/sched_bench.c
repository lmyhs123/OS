#include <proc.h>
#include <default_sched.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

// 用真正的调度接口处理可重复的工作量。所有任务同时就绪，每轮模拟一个节拍。
static struct proc_struct jobs[3];
static void prepare(int i, int length) {
    struct proc_struct *p = &jobs[i];
    memset(p, 0, sizeof(*p));
    list_init(&p->run_link);
    skew_heap_init(&p->lab6_run_pool);
    p->lab6_priority = 1;
    p->burst_hint = length; // 对照实验给出准确长度，真实运行只能预测。
}

static void compare(struct sched_class *s, int id, int *length) {
    struct run_queue q;
    int left[3], now = 0, response = 0, turnaround = 0, switches = 0;
    struct proc_struct *prev = NULL;
    s->init(&q);
    assert(s->pick_next(&q) == NULL);
    for (int i = 0; i < 3; ++i) {
        prepare(i, length[i]);
        left[i] = length[i];
        s->enqueue(&q, &jobs[i]);
    }
    while (q.proc_num) {
        struct proc_struct *p = s->pick_next(&q);
        assert(p && p->rq == &q);
        s->dequeue(&q, p);
        int i = p - jobs;
        if (prev && prev != p) switches++;
        prev = p;
        if (left[i] == length[i]) response += now;
        p->need_resched = 0;
        do {
            s->proc_tick(&q, p);
            now++;
            left[i]--;
        } while (left[i] && !p->need_resched);
        if (left[i]) s->enqueue(&q, p);
        else turnaround += now;
    }
    assert(now == length[0] + length[1] + length[2]);
    assert(s->pick_next(&q) == NULL);
    cprintf("case%d %s response=%d turnaround=%d switches=%d\n",
            id, s->name, response, turnaround, switches);
}

void sched_bench(void) {
    int lengths[][3] = {{12, 2, 4}, {6, 6, 6}};
    struct sched_class *classes[] = {&fifo_class, &sjf_class, &default_sched_class,
                                     &stride_sched_class, &fair_class};
    for (int c = 0; c < 2; c++)
        for (int i = 0; i < 5; i++) compare(classes[i], c, lengths[c]);

    // 跨过 32 位回绕点后，旧值应先被选中。权重零也能前进。
    struct run_queue q;
    struct sched_class *s = &stride_sched_class;
    s->init(&q);
    prepare(0, 1);
    prepare(1, 1);
    jobs[0].lab6_stride = 0xfffffff0U;
    jobs[0].lab6_priority = 0;
    jobs[1].lab6_stride = 16;
    s->enqueue(&q, jobs);
    s->enqueue(&q, jobs + 1);
    assert(s->pick_next(&q) == jobs && jobs[0].lab6_stride == 0x7fffffefU);
    s->dequeue(&q, jobs);
    s->dequeue(&q, jobs + 1);
    assert(!q.proc_num && !q.lab6_run_pool);

    // 持续竞争 600 次，检查三个权重的长期选择次数。
    int count[3] = {0};
    for (int i = 0; i < 3; i++) {
        prepare(i, 1);
        jobs[i].lab6_priority = i + 1;
        s->enqueue(&q, jobs + i);
    }
    for (int i = 0; i < 600; i++) {
        struct proc_struct *p = s->pick_next(&q);
        s->dequeue(&q, p);
        count[p - jobs]++;
        s->enqueue(&q, p);
    }
    for (int i = 0; i < 3; i++) {
        assert(count[i] >= 100 * (i + 1) - 1 && count[i] <= 100 * (i + 1) + 1);
        s->dequeue(&q, jobs + i);
    }
    cprintf("stride counts %d %d %d, wrap and zero PASS\n", count[0], count[1], count[2]);
}
