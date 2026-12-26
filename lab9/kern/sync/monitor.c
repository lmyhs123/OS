#include <stdio.h>
#include <monitor.h>
#include <kmalloc.h>
#include <assert.h>


// Initialize monitor.
void     
monitor_init (monitor_t * mtp, size_t num_cv) {
    int i;
    assert(num_cv>0);
    mtp->next_count = 0;
    mtp->cv = NULL;
    sem_init(&(mtp->mutex), 1); //unlocked
    sem_init(&(mtp->next), 0);
    mtp->cv =(condvar_t *) kmalloc(sizeof(condvar_t)*num_cv);
    assert(mtp->cv!=NULL);
    for(i=0; i<num_cv; i++){
        mtp->cv[i].count=0;
        sem_init(&(mtp->cv[i].sem),0);
        mtp->cv[i].owner=mtp;
    }
}

// Free monitor.
void
monitor_free (monitor_t * mtp, size_t num_cv) {
    kfree(mtp->cv);
}

//lab7 function1 2413982

// 调用者已经在管程内。先登记等待，再把执行权交回给通知者或入口。
void cond_wait(condvar_t *cv) {
    monitor_t *m = cv->owner;
    cv->count++;
    up(m->next_count ? &m->next : &m->mutex);
    down(&cv->sem);
    // 通知者已让出管程，醒来后直接接手，不能重复申请 mutex。
    cv->count--;
}

void cond_signal(condvar_t *cv) {
    if (!cv->count) return; // 空通知不留下许可。
    monitor_t *m = cv->owner;
    m->next_count++;
    up(&cv->sem);  // 一次只交给一个等待者。
    down(&m->next); // 等对方退出或再次等待。
    m->next_count--;
}
