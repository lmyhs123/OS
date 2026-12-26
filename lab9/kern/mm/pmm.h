#ifndef __KERN_MM_PMM_H__
#define __KERN_MM_PMM_H__

#include <defs.h>
#include <mmu.h>
#include <memlayout.h>
#include <atomic.h>
#include <assert.h>

// pmm_manager 定义了物理内存管理器的通用接口。
// 具体分配器实现这些操作后，
// 内核就能通过统一接口管理物理页。
struct pmm_manager
{
    const char *name;                                 // 物理页分配器名称
    void (*init)(void);                               // 初始化分配器内部的管理结构，
                                                      // 例如空闲块链表和空闲页计数。
    void (*init_memmap)(struct Page *base, size_t n); // 根据启动时可用的物理内存范围，
                                                      // 建立相应的页面管理信息。
    struct Page *(*alloc_pages)(size_t n);            // 按选定算法申请至少 n 个连续页
    void (*free_pages)(struct Page *base, size_t n);  // 从 base 指向的描述符开始归还连续页
    size_t (*nr_free_pages)(void);                    // 查询空闲页总数
    void (*check)(void);                              // 检查物理页管理器的行为
};

extern const struct pmm_manager *pmm_manager;
extern pde_t *boot_pgdir_va;
extern const size_t nbase;
extern uintptr_t boot_pgdir_pa;

void pmm_init(void);

struct Page *alloc_pages(size_t n);
void free_pages(struct Page *base, size_t n);
size_t nr_free_pages(void);

#define alloc_page() alloc_pages(1)
#define free_page(page) free_pages(page, 1)

pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create);
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store);
void page_remove(pde_t *pgdir, uintptr_t la);
int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm);

void load_esp0(uintptr_t esp0);
void tlb_invalidate(pde_t *pgdir, uintptr_t la);
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm);
void unmap_range(pde_t *pgdir, uintptr_t start, uintptr_t end);
void exit_range(pde_t *pgdir, uintptr_t start, uintptr_t end);
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share);

void print_pgdir(void);

/* *
 * PADDR 接收内核直接映射区的虚拟地址，
 * 计算它在物理内存中对应的位置，
 * 传入不合法的内核地址会触发错误。
 * */
#define PADDR(kva)                                                 \
    ({                                                             \
        uintptr_t __m_kva = (uintptr_t)(kva);                      \
        if (__m_kva < KERNBASE)                                    \
        {                                                          \
            panic("PADDR called with invalid kva %08lx", __m_kva); \
        }                                                          \
        __m_kva - va_pa_offset;                                    \
    })

/* *
 * KADDR 将物理地址转换为对应的内核虚拟地址，
 * 越过受管物理范围时会报错。
 * */
#define KADDR(pa)                                                \
    ({                                                           \
        uintptr_t __m_pa = (pa);                                 \
        size_t __m_ppn = PPN(__m_pa);                            \
        if (__m_ppn >= npage)                                    \
        {                                                        \
            panic("KADDR called with invalid pa %08lx", __m_pa); \
        }                                                        \
        (void *)(__m_pa + va_pa_offset);                         \
    })

extern struct Page *pages;
extern size_t npage;
extern uint_t va_pa_offset;

static inline ppn_t
page2ppn(struct Page *page)
{
    return page - pages + nbase;
}

static inline uintptr_t
page2pa(struct Page *page)
{
    return page2ppn(page) << PGSHIFT;
}

static inline struct Page *
pa2page(uintptr_t pa)
{
    if (PPN(pa) >= npage)
    {
        panic("pa2page called with invalid pa");
    }
    return &pages[PPN(pa) - nbase];
}

static inline void *
page2kva(struct Page *page)
{
    return KADDR(page2pa(page));
}

static inline struct Page *
kva2page(void *kva)
{
    return pa2page(PADDR(kva));
}

static inline struct Page *
pte2page(pte_t pte)
{
    if (!(pte & PTE_V))
    {
        panic("pte2page called with invalid pte");
    }
    return pa2page(PTE_ADDR(pte));
}

static inline struct Page *
pde2page(pde_t pde)
{
    return pa2page(PDE_ADDR(pde));
}

static inline int
page_ref(struct Page *page)
{
    return page->ref;
}

static inline void
set_page_ref(struct Page *page, int val)
{
    page->ref = val;
}

static inline int
page_ref_inc(struct Page *page)
{
    page->ref += 1;
    return page->ref;
}

static inline int
page_ref_dec(struct Page *page)
{
    page->ref -= 1;
    return page->ref;
}

static inline void flush_tlb()
{
    asm volatile("sfence.vma");
}

// 将物理页号和权限位组合成页表项
static inline pte_t pte_create(uintptr_t ppn, int type)
{
    return (ppn << PTE_PPN_SHIFT) | PTE_V | type;
}

static inline pte_t ptd_create(uintptr_t ppn)
{
    return pte_create(ppn, PTE_V);
}

extern char bootstack[], bootstacktop[];

#endif /* !__KERN_MM_PMM_H__ */
