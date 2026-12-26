#include <swap.h>
#include <default_pmm.h>
#include <proc.h>
#include <defs.h>
#include <error.h>
#include <kmalloc.h>
#include <memlayout.h>
#include <mmu.h>
#include <pmm.h>
#include <sbi.h>
#include <dtb.h>
#include <stdio.h>
#include <string.h>
#include <sync.h>
#include <vmm.h>
#include <riscv.h>

// 物理页描述符数组的内核虚拟地址
struct Page *pages;
// 受管物理内存上界对应的绝对页号
size_t npage = 0;
// 内核镜像在虚拟地址 KERNBASE 处建立映射
uint_t va_pa_offset;
// 本实验的物理内存从 0x80000000 开始
const size_t nbase = DRAM_BASE / PGSIZE;

// 启动根页表的内核虚拟地址
pde_t *boot_pgdir_va = NULL;
// 启动根页表的物理地址
uintptr_t boot_pgdir_pa;

// 物理内存管理
const struct pmm_manager *pmm_manager;

static void check_alloc_page(void);
static void check_pgdir(void);
static void check_boot_pgdir(void);

// init_pmm_manager 选择并初始化物理页分配器
static void init_pmm_manager(void)
{
    // 课程评分核对分配器名称，本版本使用前序 First Fit。
    pmm_manager = &default_pmm_manager;
    cprintf("memory management: %s\n", pmm_manager->name);
    pmm_manager->init();
}

// init_memmap 为可用物理内存建立空闲页记录
static void init_memmap(struct Page *base, size_t n)
{
    pmm_manager->init_memmap(base, n);
}

// alloc_pages 向分配器申请连续的 n 个物理页，
// 总大小为 n 乘以每页字节数。
struct Page *alloc_pages(size_t n)
{
    struct Page *page = NULL;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        page = pmm_manager->alloc_pages(n);
        // 单页不足时尝试换出，失败直接返回，避免无限重试。
        if (!page && n == 1 && swap_init_ok && current && current->mm &&
            swap_out(current->mm,1,0)==1) page=pmm_manager->alloc_pages(1);
    }
    if (page) for (size_t i=0; i<n; ++i) page[i].clock_owner=NULL;
    local_intr_restore(intr_flag);
    return page;
}

// free_pages 归还连续的 n 个物理页
void free_pages(struct Page *base, size_t n)
{
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        pmm_manager->free_pages(base, n);
    }
    local_intr_restore(intr_flag);
}

// nr_free_pages 向分配器查询
// 当前空闲物理页的数量。
size_t nr_free_pages(void)
{
    size_t ret;
    bool intr_flag;
    local_intr_save(intr_flag);
    {
        ret = pmm_manager->nr_free_pages();
    }
    local_intr_restore(intr_flag);
    return ret;
}

static void page_init(void) {
    // end 是链接器给出的内核静态布局结束地址，使用虚拟地址表示。
    extern char end[];
    // 读取此前解析 DTB 得到的 RAM 起始物理地址和总字节数。
    uint64_t base = get_memory_base(), size = get_memory_size();
    // 保存内核虚拟地址与物理地址之间的固定偏移。
    va_pa_offset = PHYSICAL_MEMORY_OFFSET;
    // 当前框架要求 RAM 从 DRAM_BASE 开始，同时检查零长度和地址加法溢出。
    if (base != DRAM_BASE || size == 0 || size > (~(uint64_t)0) - base)
        panic("invalid or unsupported DTB memory range");
    // 管理上界取实际 RAM 与框架上界的较小值，向下对齐到完整的 4 KiB 页。
    uintptr_t limit = ROUNDDOWN(((base + size < PHYSICAL_MEMORY_END) ? base + size : PHYSICAL_MEMORY_END), PGSIZE);
    if (limit <= KERNEL_BEGIN_PADDR) panic("RAM does not contain kernel");
    // npage 是管理上界的绝对物理页号，nbase 是 RAM 起点的物理页号。
    npage = limit / PGSIZE;
    // 把内核结束地址向上按页对齐，作为 Page 描述符数组的虚拟起点。
    uintptr_t desc = ROUNDUP((uintptr_t)end, PGSIZE);
    // 用固定偏移换算数组的物理地址，方便检查它是否落在受管 RAM 内。
    uintptr_t desc_pa = desc - va_pa_offset;
    // 每个物理页对应一个描述符，数组元素数为受管区间内的页数。
    size_t count = npage - nbase;
    // 检查数组是否放得下，用除法比较避免先计算数组字节数时溢出。
    if (desc_pa >= limit || count > (limit - desc_pa) / sizeof(struct Page))
        panic("RAM too small for Page descriptors");
    pages = (struct Page *)desc;
    // 初始化描述符并先将所有页标为保留，稍后只开放确认空闲的区域。
    for (size_t i = 0; i < count; i++) {
        pages[i].flags = 0; pages[i].property = 0;
        set_page_ref(&pages[i], 0); SetPageReserved(&pages[i]);
    }
    // 空闲起点放在描述符数组之后，向上对齐，避开前面的固件和内核占用。
    uintptr_t first = ROUNDUP(desc_pa + count * sizeof(struct Page), PGSIZE);
    // 找到 DTB 所在物理页，本机 QEMU 将 DTB 放在 RAM 顶部附近。
    uintptr_t dtb_page = ROUNDDOWN(boot_dtb, PGSIZE);
    uintptr_t free_end = limit;
    // 若 DTB 位于候选空闲区，保守保留它所在页及其后的整个尾段。
    if (dtb_page >= first && dtb_page < free_end) free_end = dtb_page;
    // 打印实际 RAM 范围、受管上界及描述符数组信息，便于现场核对。
    cprintf("physical memory: [0x%016lx, 0x%016lx), managed end=0x%016lx\n",
            base, base + size, limit);
    cprintf("Page descriptors: PA=0x%016lx count=%lu size=%lu\n", desc_pa, count, sizeof(struct Page));
    // 存在完整空闲页时，将起始描述符和页数交给当前分配器建立空闲块。
    if (first < free_end) init_memmap(pa2page(first), (free_end - first) / PGSIZE);
    cprintf("free pages: %lu, range=[0x%016lx, 0x%016lx)\n", nr_free_pages(), first, free_end);
}

// boot_map_segment 在启动时建立一段地址映射
// 参数说明
//  la 是待映射的起始虚拟地址
//  size 是映射区域的字节数
//  pa 是起始物理地址
//  perm 是映射的访问权限
static void boot_map_segment(pde_t *pgdir, uintptr_t la, size_t size,
                             uintptr_t pa, uint32_t perm)
{
    assert(PGOFF(la) == PGOFF(pa));
    size_t n = ROUNDUP(size + PGOFF(la), PGSIZE) / PGSIZE;
    la = ROUNDDOWN(la, PGSIZE);
    pa = ROUNDDOWN(pa, PGSIZE);
    for (; n > 0; n--, la += PGSIZE, pa += PGSIZE)
    {
        pte_t *ptep = get_pte(pgdir, la, 1);
        assert(ptep != NULL);
        *ptep = pte_create(pa >> PGSHIFT, PTE_V | perm);
    }
}

// boot_alloc_page 调用底层分配器申请一页
// 返回该页的内核虚拟地址
// 这个函数主要为各级页表
// 申请存储空间。
static void *boot_alloc_page(void)
{
    struct Page *p = alloc_page();
    if (p == NULL)
    {
        panic("boot_alloc_page failed.\n");
    }
    return page2kva(p);
}

// pmm_init 初始化物理页管理器，
// 准备各级页表和地址映射，
//         并检查物理页分配及映射是否正确。
void pmm_init(void)
{
    // 内核以页为单位申请和归还物理内存，
    // 本实验每页为 4 KiB。
    // 为了允许替换物理页分配算法，
    // pmm.h 定义了统一的管理器接口。
    // 先按这个接口选择一个具体分配器，
    // 再调用它的初始化函数，
    // 之后就能通过统一接口申请和归还物理页。
    // 常见策略包括首次适应、最佳适应、最坏适应和伙伴系统。
    init_pmm_manager();

    // 检测物理内存范围，保留已占用区域，
    // 再将其余可用页交给分配器建立空闲链表。
    page_init();

    // 调用分配器的自检函数，
    // 核对申请和释放是否正确。
    check_alloc_page();

    // 准备启动时使用的根页表
    extern char boot_page_table_sv39[];
    boot_pgdir_va = (pte_t *)boot_page_table_sv39;
    boot_pgdir_pa = PADDR(boot_pgdir_va);

    check_pgdir();

    static_assert(KERNBASE % PTSIZE == 0 && KERNTOP % PTSIZE == 0);

    // 基本虚拟地址布局可在 memlayout.h 中查看。
    // 检查基本虚拟地址映射。
    check_boot_pgdir();

    kmalloc_init();
}

// get_pte 查找虚拟地址对应的页表项，返回其内核虚拟地址
//        若中间页表缺失并允许创建，就为它申请新页。
// 参数含义
//  pgdir 是根页表的内核虚拟地址
//  la 是需要映射的虚拟地址
//  create 决定是否为缺失的页表申请页面
// 返回对应页表项的内核虚拟地址
pte_t *get_pte(pde_t *pgdir, uintptr_t la, bool create) {
    pde_t *upper = &pgdir[PDX1(la)];
    struct Page *new_upper = NULL;
    if (!(*upper & PTE_V)) {
        if (!create || (new_upper = alloc_page()) == NULL) return NULL;
        set_page_ref(new_upper, 1);
        memset(page2kva(new_upper), 0, PGSIZE);
        *upper = pte_create(page2ppn(new_upper), PTE_V);
    }
    // 大页叶项不能当作指向下一级页表的指针使用。
    if (*upper & (PTE_R | PTE_W | PTE_X)) return NULL;
    pde_t *lower = &((pte_t *)KADDR(PDE_ADDR(*upper)))[PDX0(la)];
    if (!(*lower & PTE_V)) {
        struct Page *page;
        if (!create || (page = alloc_page()) == NULL) {
            if (new_upper != NULL) {
                *upper = 0;
                tlb_invalidate(pgdir, la);
                set_page_ref(new_upper, 0);
                free_page(new_upper);
            }
            return NULL;
        }
        set_page_ref(page, 1);
        memset(page2kva(page), 0, PGSIZE);
        *lower = pte_create(page2ppn(page), PTE_V);
    }
    if (*lower & (PTE_R | PTE_W | PTE_X)) return NULL;
    return &((pte_t *)KADDR(PDE_ADDR(*lower)))[PTX(la)];
}

// get_page 根据根页表和虚拟地址查找物理页描述符
struct Page *get_page(pde_t *pgdir, uintptr_t la, pte_t **ptep_store)
{
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep_store != NULL)
    {
        *ptep_store = ptep;
    }
    if (ptep != NULL && *ptep & PTE_V)
    {
        return pte2page(*ptep);
    }
    return NULL;
}

// page_remove_pte 减少原物理页的引用，
//                并清除对应虚拟地址的有效映射。
// 页表已修改，需要清掉过期的地址翻译缓存。
static inline void page_remove_pte(pde_t *pgdir, uintptr_t la, pte_t *ptep)
{
    if (*ptep & PTE_V)
    {
        struct Page *page = pte2page(*ptep);
        *ptep = 0;
        tlb_invalidate(pgdir, la);
        if (page_ref_dec(page) == 0) free_page(page);
    }
}

void unmap_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    do
    {
        pte_t *ptep = get_pte(pgdir, start, 0);
        if (ptep == NULL)
        {
            start = ROUNDDOWN(start + PTSIZE, PTSIZE);
            continue;
        }
        if (*ptep != 0)
        {
            page_remove_pte(pgdir, start, ptep);
        }
        start += PGSIZE;
    } while (start != 0 && start < end);
}

void exit_range(pde_t *pgdir, uintptr_t start, uintptr_t end)
{
    assert(start % PGSIZE == 0 && end % PGSIZE == 0);
    assert(USER_ACCESS(start, end));

    uintptr_t d1start, d0start;
    int free_pt;
    pde_t *pd0, *pt, pde1, pde0;
    d1start = ROUNDDOWN(start, PDSIZE);
    d0start = ROUNDDOWN(start, PTSIZE);
    do
    {
        // 高一级的目录项
        pde1 = pgdir[PDX1(d1start)];
        // 目录项有效时进入下一级，
        // 依次检查它所指向的页表，
        // 尝试回收不再使用的页表页，
        // 然后检查这一层目录本身能否释放，
        // 并同步更新上一级目录项。
        if (pde1 & PTE_V)
        {
            pd0 = page2kva(pde2page(pde1));
            // 尝试释放各张页表
            do
            {
                pde0 = pd0[PDX0(d0start)];
                if (pde0 & PTE_V)
                {
                    pt = page2kva(pde2page(pde0));
                    // 检查当前这张页表
                    free_pt = 1;
                    for (int i = 0; i < NPTEENTRY; i++)
                        if (pt[i] != 0) // 交换项和 LRU 暂时失效的页也占用页表。
                        {
                            free_pt = 0;
                            break;
                        }
                    // 只有所有表项都无效时才释放该页。
                    if (free_pt)
                    {
                        free_page(pde2page(pde0));
                        pd0[PDX0(d0start)] = 0;
                    }
                }
                d0start += PTSIZE;
            } while (d0start != 0 && d0start < d1start + PDSIZE && d0start < end);
            // 整张中间表都空了才能释放，其他 VMA 也可能用到这张表。
            bool free_pd0 = 1;
            for (int i = 0; i < NPDEENTRY; i++) {
                if (pd0[i] & PTE_V) {
                    free_pd0 = 0;
                    break;
                }
            }
            if (free_pd0)
            {
                free_page(pde2page(pde1));
                pgdir[PDX1(d1start)] = 0;
            }
        }
        d1start += PDSIZE;
        d0start = d1start;
    } while (d1start != 0 && d1start < end);
}


//lab5 function3 2413715
int copy_range(pde_t *to, pde_t *from, uintptr_t start, uintptr_t end, bool share) {
    assert(start % PGSIZE == 0 && end % PGSIZE == 0 && USER_ACCESS(start, end));
    for (uintptr_t va = start; va < end; va += PGSIZE) {
        pte_t *src = get_pte(from, va, 0);
        if (src == NULL) {
            // 缺少下级页表，跳过整个未映射的 2 MiB 子区间。
            va = ROUNDUP(va + 1, PTSIZE) - PGSIZE;
            continue;
        }
        if (!(*src & PTE_V)) continue;
        struct Page *page = pte2page(*src);
        uint32_t perm = *src & (PTE_U | PTE_R | PTE_W | PTE_X | PTE_A | PTE_D | PTE_COW);
        if (share) {
            // 原本可写的页才增加 COW 标记。真正的只读页保持只读。
            if (perm & PTE_W) perm = (perm & ~PTE_W) | PTE_COW;
            int ret = page_insert(to, page, va, perm);
            if (ret != 0) return ret;
            if (*src & PTE_W) {
                *src = (*src & ~PTE_W) | PTE_COW;
                tlb_invalidate(from, va);
            }
        } else {
            struct Page *copy = alloc_page();
            if (copy == NULL) return -E_NO_MEM;
            memcpy(page2kva(copy), page2kva(page), PGSIZE);
            int ret = page_insert(to, copy, va, perm);
            if (ret != 0) {
                free_page(copy);
                return ret;
            }
        }
    }
    return 0;
}


int page_insert(pde_t *pgdir, struct Page *page, uintptr_t la, uint32_t perm) {
    // 找到 la 对应的页表项。最后的 1 表示缺少下级页表时可以创建。
    pte_t *ptep = get_pte(pgdir, la, 1);
    if (ptep == NULL) return -E_NO_MEM;

    // 先给目标物理页记一次引用，再处理原来的映射。
    page_ref_inc(page);
    if (*ptep & PTE_V) {
        // 还是同一页，就抵消刚才加的一次引用。换成别的页，就先撤销旧映射。
        if (pte2page(*ptep) == page) page_ref_dec(page);
        else page_remove(pgdir, la);
    }

    // 把物理页号、权限和有效位写到页表项里，再清掉快表中的旧翻译。
    *ptep = pte_create(page2ppn(page), perm | PTE_V);
    tlb_invalidate(pgdir, la);
    return 0;
}
// 撤销 la 所在页的映射。只有物理页的引用减到零时才归还它。
void page_remove(pde_t *pgdir, uintptr_t la) {
    // 最后的 0 表示只查已有页表。找不到有效映射就直接结束。
    pte_t *ptep = get_pte(pgdir, la, 0);
    if (ptep != NULL && (*ptep & PTE_V)) {
        // 先记住原来指向的物理页，再清空页表项并刷新快表。
        struct Page *page = pte2page(*ptep);
        *ptep = 0;
        tlb_invalidate(pgdir, la);
        // 引用还没减到零时，物理页要留给其他引用继续使用。
        if (page_ref_dec(page) == 0) free_page(page);
    }
}


// 页表映射改变后，清除对应的地址翻译缓存，
// 防止继续使用修改前的映射。
void tlb_invalidate(pde_t *pgdir, uintptr_t la)
{
    asm volatile("sfence.vma %0" : : "r"(la) : "memory");
}

// pgdir_alloc_page 调用 alloc_page 和 page_insert，
//                  先申请一个物理页，再使用根页表 pgdir
//                  把它映射到虚拟地址 la。
struct Page *pgdir_alloc_page(pde_t *pgdir, uintptr_t la, uint32_t perm)
{
    struct Page *page = alloc_page();
    if (page != NULL)
    {
        if (page_insert(pgdir, page, la, perm) != 0)
        {
            free_page(page);
            return NULL;
        }
        // swap_map_swappable(check_mm_struct, la, page, 0);
        page->pra_vaddr = la;
        assert(page_ref(page) == 1);
        // cprintf("get No. %d  page: pra_vaddr %x, pra_link.prev %x,
        // pra_link_next %x in pgdir_alloc_page\n", (page-pages),
        // page->pra_vaddr,page->pra_page_link.prev,
        // page->pra_page_link.next);
    }

    return page;
}

static void check_alloc_page(void)
{
    pmm_manager->check();
    cprintf("check_alloc_page() succeeded!\n");
}

static void check_pgdir(void)
{
    // assert(npage <= KMEMSIZE / PGSIZE);
    // 物理内存从 2 GiB 地址处开始，
    // 因此绝对页号上界包含这段起始偏移。
    size_t nr_free_store;

    nr_free_store = nr_free_pages();

    assert(npage <= KERNTOP / PGSIZE);
    assert(boot_pgdir_va != NULL && (uint32_t)PGOFF(boot_pgdir_va) == 0);
    assert(get_page(boot_pgdir_va, 0x0, NULL) == NULL);

    struct Page *p1, *p2;
    p1 = alloc_page();
    assert(page_insert(boot_pgdir_va, p1, 0x0, 0) == 0);

    pte_t *ptep;
    assert((ptep = get_pte(boot_pgdir_va, 0x0, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert(page_ref(p1) == 1);

    ptep = (pte_t *)KADDR(PDE_ADDR(boot_pgdir_va[0]));
    ptep = (pte_t *)KADDR(PDE_ADDR(ptep[0])) + 1;
    assert(get_pte(boot_pgdir_va, PGSIZE, 0) == ptep);

    p2 = alloc_page();
    assert(page_insert(boot_pgdir_va, p2, PGSIZE, PTE_U | PTE_W) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(*ptep & PTE_U);
    assert(*ptep & PTE_W);
    assert((boot_pgdir_va[0] & (PTE_V | PTE_U)) == PTE_V);
    assert(page_ref(p2) == 1);

    assert(page_insert(boot_pgdir_va, p1, PGSIZE, 0) == 0);
    assert(page_ref(p1) == 2);
    assert(page_ref(p2) == 0);
    assert((ptep = get_pte(boot_pgdir_va, PGSIZE, 0)) != NULL);
    assert(pte2page(*ptep) == p1);
    assert((*ptep & PTE_U) == 0);

    page_remove(boot_pgdir_va, 0x0);
    assert(page_ref(p1) == 1);
    assert(page_ref(p2) == 0);

    page_remove(boot_pgdir_va, PGSIZE);
    assert(page_ref(p1) == 0);
    assert(page_ref(p2) == 0);

    assert(page_ref(pde2page(boot_pgdir_va[0])) == 1);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_pgdir() succeeded!\n");
}

static void check_boot_pgdir(void)
{
    size_t nr_free_store;
    pte_t *ptep;
    int i;

    nr_free_store = nr_free_pages();

    for (i = ROUNDDOWN(KERNBASE, PGSIZE); i < npage * PGSIZE; i += PGSIZE)
    {
        assert((ptep = get_pte(boot_pgdir_va, (uintptr_t)KADDR(i), 0)) != NULL);
        assert(PTE_ADDR(*ptep) == i);
    }

    assert(boot_pgdir_va[0] == 0);

    struct Page *p;
    p = alloc_page();
    assert(page_insert(boot_pgdir_va, p, 0x100, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 1);
    assert(page_insert(boot_pgdir_va, p, 0x100 + PGSIZE, PTE_W | PTE_R) == 0);
    assert(page_ref(p) == 2);

    const char *str = "ucore: Hello world!!";
    strcpy((void *)0x100, str);
    assert(strcmp((void *)0x100, (void *)(0x100 + PGSIZE)) == 0);

    *(char *)(page2kva(p) + 0x100) = '\0';
    assert(strlen((const char *)0x100) == 0);

    pde_t *pd1 = boot_pgdir_va, *pd0 = page2kva(pde2page(boot_pgdir_va[0]));
    free_page(p);
    free_page(pde2page(pd0[0]));
    free_page(pde2page(pd1[0]));
    boot_pgdir_va[0] = 0;
    flush_tlb();

    assert(nr_free_store == nr_free_pages());

    cprintf("check_boot_pgdir() succeeded!\n");
}

// perm2str 把用户、读写等权限转换为便于查看的字符串
static const char *perm2str(int perm)
{
    static char str[4];
    str[0] = (perm & PTE_U) ? 'u' : '-';
    str[1] = 'r';
    str[2] = (perm & PTE_W) ? 'w' : '-';
    str[3] = '\0';
    return str;
}

// get_pgtable_items 在指定表项范围内寻找
// 一段连续且权限相同的虚拟地址，
//                  返回对应索引区间，乘以每项覆盖大小就得到地址范围。
//                  目录项与页表项覆盖的字节数取决于所在层级。
// 参数说明
//  left 是预留的左边界参数
//  right 是查找范围的上界
//  start 是本次查找的起点
//  table 指向表的起始位置
//  left_store 用于接收本段起始索引
//  right_store 用于接收本段结束边界
//  找不到有效区间时返回零，找到时
//  返回该区间的权限位。
static int get_pgtable_items(size_t left, size_t right, size_t start,
                             uintptr_t *table, size_t *left_store,
                             size_t *right_store)
{
    if (start >= right)
    {
        return 0;
    }
    while (start < right && !(table[start] & PTE_V))
    {
        start++;
    }
    if (start < right)
    {
        if (left_store != NULL)
        {
            *left_store = start;
        }
        int perm = (table[start++] & PTE_USER);
        while (start < right && (table[start] & PTE_USER) == perm)
        {
            start++;
        }
        if (right_store != NULL)
        {
            *right_store = start;
        }
        return perm;
    }
    return 0;
}

// 展示当前进程的用户虚拟页与权限，便于核对 ELF 段和用户栈。
void print_pgdir(void) {
    if (current == NULL || current->mm == NULL) return;
    struct mm_struct *mm = current->mm;
    list_entry_t *head = &mm->mmap_list;
    for (list_entry_t *le = list_next(head); le != head; le = list_next(le)) {
        struct vma_struct *vma = le2vma(le, list_link);
        for (uintptr_t va = vma->vm_start; va < vma->vm_end; va += PGSIZE) {
            pte_t *ptep = get_pte(mm->pgdir, va, 0);
            if (ptep != NULL && (*ptep & (PTE_V | PTE_U)) == (PTE_V | PTE_U)) {
                cprintf("user PTE %p %c%c%c\n", va, (*ptep & PTE_R) ? 'r' : '-',
                        (*ptep & PTE_W) ? 'w' : '-', (*ptep & PTE_X) ? 'x' : '-');
            }
        }
    }
}
