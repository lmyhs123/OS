// Challenge 2。单核双代读者计数，写者串行发布，宽限期结束后释放旧对象。
#include <proc.h>
#include <sem.h>
#include <sync.h>
#include <stdio.h>
#include <kmalloc.h>

typedef struct {
    void *ptr;
    unsigned epoch, readers[2];
    bool pending;
    semaphore_t writer, drained;
} rcu_t;

static void rcu_init(rcu_t *r, void *initial) {
    r->ptr = initial;
    r->epoch = r->readers[0] = r->readers[1] = 0;
    r->pending = 0;
    sem_init(&r->writer, 1);
    sem_init(&r->drained, 0);
}

static const void *rcu_read(rcu_t *r, unsigned *token) {
    bool flag;
    local_intr_save(flag);
    *token = r->epoch;
    r->readers[*token]++;
    const void *p = r->ptr; // 登记和取指针必须在同一保护区。
    local_intr_restore(flag);
    return p;
}

static void rcu_done(rcu_t *r, unsigned token) {
    bool flag;
    local_intr_save(flag);
    assert(token < 2 && r->readers[token]);
    if (--r->readers[token] == 0 && token != r->epoch && r->pending) {
        r->pending = 0;
        up(&r->drained);
    }
    local_intr_restore(flag);
}

static void rcu_replace(rcu_t *r, void *fresh) {
    down(&r->writer);
    bool flag;
    local_intr_save(flag);
    unsigned old = r->epoch;
    void *retired = r->ptr;
    assert(fresh != retired);
    r->ptr = fresh;
    r->epoch ^= 1; // 后来的读者只保护新版本。
    bool wait = r->pending = r->readers[old] != 0;
    local_intr_restore(flag);
    if (wait) down(&r->drained);
    assert(!r->readers[old]);
    if (retired) kfree(retired);
    up(&r->writer);
}

static rcu_t cell;
static volatile int finished;

static int *copy_plus(const int *p, int delta) {
    int *q = kmalloc(sizeof(*q));
    assert(q);
    *q = (p ? *p : 0) + delta;
    return q;
}

static int update(void *arg) {
    unsigned slot;
    const int *old = rcu_read(&cell, &slot);
    int *fresh = copy_plus(old, 1);
    rcu_done(&cell, slot);
    rcu_replace(&cell, fresh);
    finished = 1;
    return 0;
}

void check_rcu(void) {
    unsigned x, y, z;
    finished = 0;
    rcu_init(&cell, copy_plus(NULL, 41));
    const int *p = rcu_read(&cell, &x);
    const int *q = rcu_read(&cell, &y);
    int pid = kernel_thread(update, NULL, 0);
    assert(pid > 0);
    schedule(); // 写线程发布后必须等两份旧读引用。
    const int *now = rcu_read(&cell, &z);
    assert(cell.pending && !finished && *p == 41 && *now == 42);
    rcu_done(&cell, x);
    assert(cell.pending && *q == 41 && !finished);
    rcu_done(&cell, y);
    assert(do_wait(pid, NULL) == 0 && finished && *now == 42);
    rcu_done(&cell, z);
    rcu_replace(&cell, NULL); // 无读者时直接回收第二版。
    assert(!cell.readers[0] && !cell.readers[1] && !cell.pending);
    cprintf("[rcu] old=41 new=42 grace and reclaim PASS\n");
}
