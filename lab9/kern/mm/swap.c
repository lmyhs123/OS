#include <swap.h>
#include <proc.h>
extern free_area_t free_area;
#include <swap_clock.h>
#include <swap_fifo.h>
#include <swapfs.h>
#include <assert.h>
#include <error.h>
#include <stdio.h>
#include <string.h>

extern struct swap_manager swap_manager_lru;
static struct swap_manager *sm;
volatile int swap_init_ok;
size_t max_swap_offset;
// 各地址空间可能使用相同虚拟地址，按空闲槽分配，不能直接用虚拟页号。
static bool used[256];
int swap_init_mm(struct mm_struct *m) { return sm->init_mm(m); }
int swap_tick_event(struct mm_struct *m) { return sm->tick_event(m); }
int swap_map_swappable(struct mm_struct *m, uintptr_t a, struct Page *p, int in) {
    if (p->clock_owner) return -E_INVAL;
    p->pra_vaddr = a;
    return sm->map_swappable(m,a,p,in);
}
int swap_set_unswappable(struct mm_struct *m, uintptr_t a) {
    if (!m->sm_priv) return 0;
    list_entry_t *h = m->sm_priv;
    for (list_entry_t *l = list_next(h); l != h; l = list_next(l))
        if (le2page(l,pra_page_link)->pra_vaddr == a) {
            le2page(l,pra_page_link)->clock_owner=NULL;
            list_del_init(l);
            break;
        }
    return 0;
}

void swap_release(pte_t entry) {
    size_t i = swap_offset(entry);
    assert(i < sizeof(used)/sizeof(used[0]) && used[i]);
    used[i] = 0;
}

int swap_out(struct mm_struct *m, int n, int tick) {
    int done = 0;
    while (m && done < n) {
        size_t i = 1;
        while (i < max_swap_offset && used[i]) i++;
        struct Page *p;
        if (i == max_swap_offset || sm->swap_out_victim(m,&p,tick)) break;
        uintptr_t va = p->pra_vaddr;
        pte_t *e = get_pte(m->pgdir,va,0);
        if (!e || !(*e & PTE_U) || pte2page(*e | PTE_V) != p || page_ref(p) != 1) continue;
        used[i] = 1;
        if (swapfs_write(i << 8,p)) {
            used[i] = 0;
            *e |= PTE_V;
            swap_map_swappable(m,va,p,0);
            break;
        }
        *e = i << 8;
        tlb_invalidate(m->pgdir,va);
        page_ref_dec(p);
        free_page(p);
        done++;
    }
    return done;
}

int swap_in(struct mm_struct *m, uintptr_t va, struct Page **out) {
    pte_t *e = get_pte(m->pgdir,va,0);
    if (!e || !*e || (*e & 255)) return -E_INVAL;
    struct Page *p = alloc_page();
    if (!p) return -E_NO_MEM;
    int r = swapfs_read(*e,p);
    if (r) { free_page(p); return r; }
    *out = p;
    return 0;
}

// 三页依次写入，再访问第一页；强制一次换出并读回原数据。
int check_replacement(void) {
    size_t before = nr_free_pages();
    struct mm_struct *m = mm_create();
    assert(m);
    m->pgdir = boot_pgdir_va;
    uintptr_t a = 0x50000000;
    assert(do_mmap(m,a,4*PGSIZE,VM_READ|VM_WRITE,NULL,0)==a);
    assert(current && !current->mm);
    current->mm=m; // 开中断前借用 idle，真实的访存异常沿 trap 进入 do_pgfault。
    for (int i=0;i<3;i++) {
        uintptr_t va=a+i*PGSIZE;

        *(volatile int *)va = 41+i;
    }

    assert(*(volatile int *)a == 41);
    // 临时隔离剩余空闲页，第四页必须通过 alloc_pages 的换出分支取得页框。
    free_area_t saved=free_area;
    list_init(&free_area.free_list);
    free_area.nr_free=0;
    // 触发异常时处理器会隐式进入 C 函数，禁止编译器把空闲表更新跨过这次访存。
    asm volatile("" ::: "memory");
    *(volatile int *)(a+3*PGSIZE)=44;
    asm volatile("" ::: "memory");
    assert(!free_area.nr_free);
    free_area=saved;
    int victim = sm == &swap_manager_lru ? 1 : 0;
    uintptr_t va=a+victim*PGSIZE;
    assert(!(*get_pte(m->pgdir,va,0)&255));
    assert(*(volatile int *)va == 41+victim);
    for (int i=0;i<4;i++) assert(*(volatile int *)(a+i*PGSIZE)==41+i);
    current->mm=NULL;
    assert(!do_munmap(m,a,4*PGSIZE));

    mm_destroy(m);
    assert(before == nr_free_pages());
    cprintf("[swap] %s victim=%d restore=%d pages balanced PASS\n",sm->name,victim+1,41+victim);
    return 0;
}

int swap_init(void) {
    swapfs_init();
    assert(max_swap_offset > 1 && max_swap_offset <= sizeof(used)/sizeof(used[0]));
    swap_init_ok = 1;
    struct swap_manager *all[] = {&swap_manager_fifo,&swap_manager_lru,&swap_manager_clock};
    for (int i=0;i<3;i++) {
        sm = all[i];
        sm->init();
        sm->check_swap();
    }
#ifdef USE_LRU
    sm = &swap_manager_lru;
#endif
    cprintf("SWAP: manager = %s\n",sm->name);
    return 0;
}
