#include <swap_clock.h>
#include <error.h>
#include <assert.h>

//lab9 function1 2413982
// 每个地址空间独立一条环。表头的后继就是时钟指针。
static int _clock_init_mm(struct mm_struct *mm) {
    list_init(&mm->resident);
    mm->sm_priv = &mm->resident;
    return 0;
}

static int _clock_map_swappable(struct mm_struct *mm, uintptr_t addr,
                                struct Page *page, int swap_in) {
    list_entry_t *h = mm->sm_priv;
    if (!h || !page || page->clock_owner) return -E_INVAL;
    page->clock_owner=mm;
    page->pra_vaddr = addr;
    page->visited = 1; // 初次缺页和换入都算一次访问。
    list_add_before(h, &page->pra_page_link);
    return 0;
}

static int _clock_swap_out_victim(struct mm_struct *mm, struct Page **out, int tick) {
    list_entry_t *h = mm->sm_priv;
    if (tick || !out || !h) return -E_INVAL;
    while (!list_empty(h)) {
        list_entry_t *l = list_next(h);
        struct Page *p = le2page(l, pra_page_link);
        list_del_init(l);
        if (p->clock_owner!=mm) continue;
        p->clock_owner=NULL;
        // 纯算法测试没有页表；实际用户页还须检查反向映射和硬件访问位。
        pte_t *pte = mm->pgdir ? get_pte(mm->pgdir, p->pra_vaddr, 0) : NULL;
        if (mm->pgdir && (!pte || !(*pte & PTE_V) || pte2page(*pte) != p)) continue;
        if (!p->visited && (!pte || !(*pte & PTE_A))) {
            *out = p;
            return 0;
        }
        p->clock_owner=mm;
        p->visited = 0;
        if (pte) {
            *pte &= ~PTE_A;
            tlb_invalidate(mm->pgdir, p->pra_vaddr);
        }
        list_add_before(h, l);
    }
    return -E_NO_MEM; // 失败不覆盖调用者的输出指针。
}

static int remove_addr(struct mm_struct *mm, uintptr_t va) {
    list_entry_t *h = mm->sm_priv;
    for (list_entry_t *l = list_next(h); l != h; l = list_next(l)) {
        if (le2page(l, pra_page_link)->pra_vaddr == va) {
            le2page(l,pra_page_link)->clock_owner=NULL;
            list_del_init(l);
            return 0;
        }
    }
    return -E_INVAL;
}
static int init(void) { return 0; }
static int tick(struct mm_struct *mm) { return 0; }
extern int check_replacement(void);
struct swap_manager swap_manager_clock = {
    .name = "Clock", .init = init, .init_mm = _clock_init_mm,
    .map_swappable = _clock_map_swappable, .swap_out_victim = _clock_swap_out_victim,
    .set_unswappable = remove_addr, .tick_event = tick, .check_swap = check_replacement
};

// Challenge 1。仅让最近访问的候选页保留有效位。
// 另一个候选页下次被访问时，硬件会陷入内核，给我们精确更新顺序的机会。
static int lru_touch(struct mm_struct *mm, uintptr_t va, struct Page *p, int in) {
    list_entry_t *h = mm->sm_priv;
    remove_addr(mm, va);
    if (mm->pgdir && !list_empty(h)) {
        struct Page *last = le2page(list_prev(h), pra_page_link);
        pte_t *e = get_pte(mm->pgdir, last->pra_vaddr, 0);
        if (e) *e &= ~PTE_V; // 保留 PTE_U 和页号，区别于低八位全零的交换项。
    }
    p->pra_vaddr = va;
    list_add_before(h, &p->pra_page_link);
    if (mm->pgdir) flush_tlb();
    return 0;
}
static int lru_victim(struct mm_struct *mm, struct Page **out, int in_tick) {
    list_entry_t *h = mm->sm_priv;
    if (in_tick || list_empty(h)) return -E_NO_MEM;
    *out = le2page(list_next(h), pra_page_link);
    list_del_init(&(*out)->pra_page_link);
    return 0;
}
struct swap_manager swap_manager_lru = {
    .name = "LRU", .init = init, .init_mm = _clock_init_mm,
    .map_swappable = lru_touch, .swap_out_victim = lru_victim,
    .set_unswappable = remove_addr, .tick_event = tick, .check_swap = check_replacement
};
