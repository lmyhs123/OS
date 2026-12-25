#include <vmm.h>
#include <sync.h>
#include <string.h>
#include <assert.h>
#include <stdio.h>
#include <error.h>
#include <pmm.h>
#include <riscv.h>
#include <kmalloc.h>

/*
  虚拟内存管理分为地址空间和虚拟内存区间两部分。
  mm_struct 管理共用同一根页表的一组区间，
  vma_struct 描述其中一段连续的虚拟地址。
  本实验用链表记录这些区间，其他实现还可用红黑树。
---------------
  地址空间相关函数
   对外接口
     struct mm_struct * mm_create(void)
     void mm_destroy(struct mm_struct *mm)
     int do_pgfault(struct mm_struct *mm, uint32_t error_code, uintptr_t addr)
--------------
  虚拟内存区域相关函数
   对外接口
     struct vma_struct * vma_create (uintptr_t vm_start, uintptr_t vm_end,...)
     void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma)
     struct vma_struct * find_vma(struct mm_struct *mm, uintptr_t addr)
   文件内部接口
     inline void check_vma_overlap(struct vma_struct *prev, struct vma_struct *next)
---------------
   正确性检查函数
     void check_vmm(void);
     void check_vma_struct(void);
     void check_pgfault(void);
*/

static void check_vmm(void);
static void check_vma_struct(void);

// mm_create 分配并初始化地址空间管理结构
struct mm_struct *
mm_create(void)
{
    struct mm_struct *mm = kmalloc(sizeof(struct mm_struct));

    if (mm != NULL)
    {
        list_init(&(mm->mmap_list));
        mm->mmap_cache = NULL;
        mm->pgdir = NULL;
        mm->map_count = 0;

        mm->sm_priv = NULL;

        set_mm_count(mm, 0);
        sem_init(&(mm->mm_sem), 1);
    }
    return mm;
}

// vma_create 创建从 vm_start 到 vm_end 的左闭右开区间
struct vma_struct *
vma_create(uintptr_t vm_start, uintptr_t vm_end, uint32_t vm_flags)
{
    struct vma_struct *vma = kmalloc(sizeof(struct vma_struct));

    if (vma != NULL)
    {
        vma->vm_start = vm_start;
        vma->vm_end = vm_end;
        vma->vm_flags = vm_flags;
    }
    return vma;
}

// find_vma 查找包含给定虚拟地址的区域
struct vma_struct *
find_vma(struct mm_struct *mm, uintptr_t addr)
{
    struct vma_struct *vma = NULL;
    if (mm != NULL)
    {
        vma = mm->mmap_cache;
        if (!(vma != NULL && vma->vm_start <= addr && vma->vm_end > addr))
        {
            bool found = 0;
            list_entry_t *list = &(mm->mmap_list), *le = list;
            while ((le = list_next(le)) != list)
            {
                vma = le2vma(le, list_link);
                if (vma->vm_start <= addr && addr < vma->vm_end)
                {
                    found = 1;
                    break;
                }
            }
            if (!found)
            {
                vma = NULL;
            }
        }
        if (vma != NULL)
        {
            mm->mmap_cache = vma;
        }
    }
    return vma;
}

// check_vma_overlap 检查相邻两个区间是否重叠
static inline void
check_vma_overlap(struct vma_struct *prev, struct vma_struct *next)
{
    assert(prev->vm_start < prev->vm_end);
    assert(prev->vm_end <= next->vm_start);
    assert(next->vm_start < next->vm_end);
}

// insert_vma_struct 将新区域插到有序链表
void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma)
{
    assert(vma->vm_start < vma->vm_end);
    list_entry_t *list = &(mm->mmap_list);
    list_entry_t *le_prev = list, *le_next;

    list_entry_t *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *mmap_prev = le2vma(le, list_link);
        if (mmap_prev->vm_start > vma->vm_start)
        {
            break;
        }
        le_prev = le;
    }

    le_next = list_next(le_prev);

    /* 检查相邻区间是否重叠 */
    if (le_prev != list)
    {
        check_vma_overlap(le2vma(le_prev, list_link), vma);
    }
    if (le_next != list)
    {
        check_vma_overlap(vma, le2vma(le_next, list_link));
    }

    vma->vm_mm = mm;
    list_add_after(le_prev, &(vma->list_link));

    mm->map_count++;
}

// mm_destroy 释放地址空间及其内部记录
void mm_destroy(struct mm_struct *mm)
{
    assert(mm_count(mm) == 0);

    list_entry_t *list = &(mm->mmap_list), *le;
    while ((le = list_next(list)) != list)
    {
        list_del(le);
        kfree(le2vma(le, list_link)); // 释放区域描述符
    }
    kfree(mm); // 释放地址空间管理结构
    mm = NULL;
}

int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len, uint32_t vm_flags,
           struct vma_struct **vma_store)
{
    uintptr_t start = ROUNDDOWN(addr, PGSIZE), end = ROUNDUP(addr + len, PGSIZE);
    if (!USER_ACCESS(start, end))
    {
        return -E_INVAL;
    }

    assert(mm != NULL);

    int ret = -E_INVAL;

    struct vma_struct *vma;
    if ((vma = find_vma(mm, start)) != NULL && end > vma->vm_start)
    {
        goto out;
    }
    ret = -E_NO_MEM;

    if ((vma = vma_create(start, end, vm_flags)) == NULL)
    {
        goto out;
    }
    insert_vma_struct(mm, vma);
    if (vma_store != NULL)
    {
        *vma_store = vma;
    }
    ret = 0;

out:
    return ret;
}

//lab5 function3 2413715
int dup_mmap(struct mm_struct *to, struct mm_struct *from) {
    list_entry_t *head = &from->mmap_list;
    for (list_entry_t *le = list_next(head); le != head; le = list_next(le)) {
        struct vma_struct *src = le2vma(le, list_link);
        struct vma_struct *dst = vma_create(src->vm_start, src->vm_end, src->vm_flags);
        if (dst == NULL) return -E_NO_MEM;
        // 先登记区域，失败时才能按已登记的范围回收映射。
        insert_vma_struct(to, dst);
#ifdef LAB5_COW
        bool share = 1;
#else
        bool share = 0;
#endif
        int ret = copy_range(to->pgdir, from->pgdir, src->vm_start, src->vm_end, share);
        if (ret != 0) return ret;
    }
    return 0;
}

#ifdef LAB5_COW
int resolve_cow(struct mm_struct *mm, uintptr_t addr) {
    struct vma_struct *vma = find_vma(mm, addr);
    if (vma == NULL || !(vma->vm_flags & VM_WRITE)) return -E_FAULT;
    uintptr_t va = ROUNDDOWN(addr, PGSIZE);
    pte_t *ptep = get_pte(mm->pgdir, va, 0);
    if (ptep == NULL || (*ptep & (PTE_V | PTE_U | PTE_COW | PTE_W)) !=
                        (PTE_V | PTE_U | PTE_COW)) return -E_FAULT;
    struct Page *old = pte2page(*ptep);
    uint32_t perm = (*ptep & (PTE_U | PTE_R | PTE_X)) | PTE_W | PTE_A | PTE_D;
    // 只有一个引用时原地恢复写权限。还有共享者时先复制再换映射。
    if (page_ref(old) == 1) return page_insert(mm->pgdir, old, va, perm);
    struct Page *page = alloc_page();
    if (page == NULL) return -E_NO_MEM;
    memcpy(page2kva(page), page2kva(old), PGSIZE);
    int ret = page_insert(mm->pgdir, page, va, perm);
    if (ret != 0) free_page(page);
    return ret;
}
#endif



void exit_mmap(struct mm_struct *mm)
{
    assert(mm != NULL && mm_count(mm) == 0);
    pde_t *pgdir = mm->pgdir;
    list_entry_t *list = &(mm->mmap_list), *le = list;
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        unmap_range(pgdir, vma->vm_start, vma->vm_end);
    }
    while ((le = list_next(le)) != list)
    {
        struct vma_struct *vma = le2vma(le, list_link);
        exit_range(pgdir, vma->vm_start, vma->vm_end);
    }
}

bool copy_from_user(struct mm_struct *mm, void *dst, const void *src, size_t len, bool writable)
{
    if (!user_mem_check(mm, (uintptr_t)src, len, writable))
    {
        return 0;
    }
    memcpy(dst, src, len);
    return 1;
}

bool copy_to_user(struct mm_struct *mm, void *dst, const void *src, size_t len)
{
    if (!user_mem_check(mm, (uintptr_t)dst, len, 1))
    {
        return 0;
    }
    // 内核代写退出码也须遵守 COW，先处理目标范围里的共享页。
#ifdef LAB5_COW
    if (mm != NULL) {
        uintptr_t end = (uintptr_t)dst + len;
        for (uintptr_t va = ROUNDDOWN((uintptr_t)dst, PGSIZE); va < end; va += PGSIZE) {
            pte_t *ptep = get_pte(mm->pgdir, va, 0);
            if ((*ptep & PTE_COW) && resolve_cow(mm, va) != 0) return 0;
        }
    }
#endif
    memcpy(dst, src, len);
    return 1;
}

// vmm_init 初始化虚拟内存管理
//          当前通过 check_vmm 执行自检。
void vmm_init(void)
{
    check_vmm();
}

// check_vmm 验证虚拟内存管理功能
static void
check_vmm(void)
{
    // size_t nr_free_pages_store = nr_free_pages();

    check_vma_struct();
    // check_pgfault();

    cprintf("check_vmm() succeeded.\n");
}

static void
check_vma_struct(void)
{
    // size_t nr_free_pages_store = nr_free_pages();

    struct mm_struct *mm = mm_create();
    assert(mm != NULL);

    int step1 = 10, step2 = step1 * 10;

    int i;
    for (i = step1; i >= 1; i--)
    {
        struct vma_struct *vma = vma_create(i * 5, i * 5 + 2, 0);
        assert(vma != NULL);
        insert_vma_struct(mm, vma);
    }

    for (i = step1 + 1; i <= step2; i++)
    {
        struct vma_struct *vma = vma_create(i * 5, i * 5 + 2, 0);
        assert(vma != NULL);
        insert_vma_struct(mm, vma);
    }

    list_entry_t *le = list_next(&(mm->mmap_list));

    for (i = 1; i <= step2; i++)
    {
        assert(le != &(mm->mmap_list));
        struct vma_struct *mmap = le2vma(le, list_link);
        assert(mmap->vm_start == i * 5 && mmap->vm_end == i * 5 + 2);
        le = list_next(le);
    }

    for (i = 5; i <= 5 * step2; i += 5)
    {
        struct vma_struct *vma1 = find_vma(mm, i);
        assert(vma1 != NULL);
        struct vma_struct *vma2 = find_vma(mm, i + 1);
        assert(vma2 != NULL);
        struct vma_struct *vma3 = find_vma(mm, i + 2);
        assert(vma3 == NULL);
        struct vma_struct *vma4 = find_vma(mm, i + 3);
        assert(vma4 == NULL);
        struct vma_struct *vma5 = find_vma(mm, i + 4);
        assert(vma5 == NULL);

        assert(vma1->vm_start == i && vma1->vm_end == i + 2);
        assert(vma2->vm_start == i && vma2->vm_end == i + 2);
    }

    for (i = 4; i >= 0; i--)
    {
        struct vma_struct *vma_below_5 = find_vma(mm, i);
        if (vma_below_5 != NULL)
        {
            cprintf("vma_below_5: i %x, start %x, end %x\n", i, vma_below_5->vm_start, vma_below_5->vm_end);
        }
        assert(vma_below_5 == NULL);
    }

    mm_destroy(mm);

    cprintf("check_vma_struct() succeeded!\n");
}
bool user_mem_check(struct mm_struct *mm, uintptr_t addr, size_t len, bool write)
{
    if (len == 0) return 1;
    if (len > (uintptr_t)-1 - addr) return 0;
    if (mm != NULL)
    {
        if (!USER_ACCESS(addr, addr + len))
        {
            return 0;
        }
        struct vma_struct *vma;
        uintptr_t start = addr, end = addr + len;
        while (start < end)
        {
            if ((vma = find_vma(mm, start)) == NULL || start < vma->vm_start)
            {
                return 0;
            }
            if (!(vma->vm_flags & ((write) ? VM_WRITE : VM_READ)))
            {
                return 0;
            }
            if (write && (vma->vm_flags & VM_STACK))
            {
                if (start < vma->vm_start + PGSIZE)
                { // 检查用户栈的起点和大小
                    return 0;
                }
            }
            start = vma->vm_end;
        }
        // VMA 可以存在而物理页尚未映射，例如栈的保留区域。
        for (uintptr_t va = ROUNDDOWN(addr, PGSIZE); va < end; va += PGSIZE) {
            pte_t *ptep = get_pte(mm->pgdir, va, 0);
            if (ptep == NULL || (*ptep & (PTE_V | PTE_U)) != (PTE_V | PTE_U)) return 0;
            if (write) {
                if (!(*ptep & (PTE_W | PTE_COW))) return 0;
            } else if (!(*ptep & PTE_R)) {
                return 0;
            }
        }
        return 1;
    }
    return KERN_ACCESS(addr, addr + len);
}

bool copy_string(struct mm_struct *mm, char *dst, const char *src,
                 size_t maxn)
{
    size_t alen,
        part = ROUNDDOWN((uintptr_t)src + PGSIZE, PGSIZE) - (uintptr_t)src;
    while (1)
    {
        if (part > maxn)
        {
            part = maxn;
        }
        if (!user_mem_check(mm, (uintptr_t)src, part, 0))
        {
            return 0;
        }
        if ((alen = strnlen(src, part)) < part)
        {
            memcpy(dst, src, alen + 1);
            return 1;
        }
        if (part == maxn)
        {
            return 0;
        }
        memcpy(dst, src, part);
        dst += part, src += part, maxn -= part;
        part = PGSIZE;
    }
}
