#include <defs.h>
struct mm_struct;
bool copy_string(struct mm_struct *mm, char *dst, const char *src, size_t maxn);
#ifndef __KERN_MM_VMM_H__
#define __KERN_MM_VMM_H__

#include <defs.h>
#include <list.h>
#include <memlayout.h>
#include <sync.h>
#include <sem.h>

// 提前声明类型
struct mm_struct;

// 虚拟内存区域是左闭右开区间，
// 地址必须大于等于起点且小于终点。
struct vma_struct
{
    struct file *vm_file;
    uintptr_t vm_pgoff;
    struct backing *back;
    bool mapped, shared, cow, file_copy;
    struct mm_struct *vm_mm; // 共用同一根页表的虚拟区域集合
    uintptr_t vm_start;      // 区域起始地址
    uintptr_t vm_end;        // 区域结束边界，本身不属于该区域
    uint32_t vm_flags;       // 区域访问权限等标志
    list_entry_t list_link;  // 按起始地址排序的链表节点
};

#define le2vma(le, member) \
    to_struct((le), struct vma_struct, member)

#define VM_SHARED 0x10
#define VM_PRIVATE 0x20

int do_pgfault(struct mm_struct *, uint32_t, uintptr_t);
uintptr_t do_mmap(struct mm_struct *, uintptr_t, size_t, uint32_t, struct file *, off_t);
int do_munmap(struct mm_struct *, uintptr_t, size_t);
#define VM_READ 0x00000001
#define VM_WRITE 0x00000002
#define VM_EXEC 0x00000004
#define VM_STACK 0x00000008

// 管理共用一张根页表的虚拟地址区域
struct mm_struct
{
    list_entry_t mmap_list;        // 按起始地址排序的链表节点
    struct vma_struct *mmap_cache; // 缓存最近访问的区域，减少查找次数
    pde_t *pgdir;                  // 这些区域共用的根页表
    int map_count;                 // 地址空间内的区域数量
    list_entry_t resident;
    void *sm_priv;                 // 换页管理器的私有数据
    int mm_count;                  // 共享这个地址空间的进程数
    semaphore_t mm_sem;                // 复制地址空间时使用的互斥锁
};

struct vma_struct *find_vma(struct mm_struct *mm, uintptr_t addr);
struct vma_struct *vma_create(uintptr_t vm_start, uintptr_t vm_end, uint32_t vm_flags);
void insert_vma_struct(struct mm_struct *mm, struct vma_struct *vma);

struct mm_struct *mm_create(void);
void mm_destroy(struct mm_struct *mm);

void vmm_init(void);
int mm_map(struct mm_struct *mm, uintptr_t addr, size_t len, uint32_t vm_flags,
           struct vma_struct **vma_store);
int mm_unmap(struct mm_struct *mm, uintptr_t addr, size_t len);
int dup_mmap(struct mm_struct *to, struct mm_struct *from);
#ifdef LAB5_COW
int resolve_cow(struct mm_struct *mm, uintptr_t addr);
#endif
void exit_mmap(struct mm_struct *mm);
uintptr_t get_unmapped_area(struct mm_struct *mm, size_t len);
int mm_brk(struct mm_struct *mm, uintptr_t addr, size_t len);

extern volatile unsigned int pgfault_num;
extern struct mm_struct *check_mm_struct;

bool user_mem_check(struct mm_struct *mm, uintptr_t start, size_t len, bool write);
bool copy_from_user(struct mm_struct *mm, void *dst, const void *src, size_t len, bool writable);
bool copy_to_user(struct mm_struct *mm, void *dst, const void *src, size_t len);

static inline int
mm_count(struct mm_struct *mm)
{
    return mm->mm_count;
}

static inline void
set_mm_count(struct mm_struct *mm, int val)
{
    mm->mm_count = val;
}

static inline int
mm_count_inc(struct mm_struct *mm)
{
    mm->mm_count += 1;
    return mm->mm_count;
}

static inline int
mm_count_dec(struct mm_struct *mm)
{
    mm->mm_count -= 1;
    return mm->mm_count;
}

static inline void
lock_mm(struct mm_struct *mm)
{
    if (mm != NULL)
    {
        down(&(mm->mm_sem));
    }
}

static inline void
unlock_mm(struct mm_struct *mm)
{
    if (mm != NULL)
    {
        up(&(mm->mm_sem));
    }
}

#endif /* !__KERN_MM_VMM_H__ */
