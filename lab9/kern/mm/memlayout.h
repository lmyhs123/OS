#ifndef __KERN_MM_MEMLAYOUT_H__
#define __KERN_MM_MEMLAYOUT_H__

/* 本文件定义内存管理使用的常量和数据结构。 */

/* *
 * 旧版虚拟内存布局示意，以本实验下方的实际宏为准。    访问权限
 *                                                              内核／用户
 *
 *     4G ------------------> +---------------------------------+
 *                            |                                 |
 *                            |          暂未使用的区域          |
 *                            |                                 |
 *                            +---------------------------------+ 0xFB000000
 *                            |        当前页表，内核可读写      | RW/-- PTSIZE
 *     VPT -----------------> +---------------------------------+ 0xFAC00000
 *                            |          禁止映射的区域          | --/--
 *     KERNTOP -------------> +---------------------------------+ 0xF8000000
 *                            |                                 |
 *                            |          物理内存映射区          | RW/-- KMEMSIZE
 *                            |                                 |
 *     KERNBASE ------------> +---------------------------------+ 0xC0000000
 *                            |          禁止映射的区域          | --/--
 *     USERTOP -------------> +---------------------------------+ 0xB0000000
 *                            |              用户栈              |
 *                            +---------------------------------+
 *                            |                                 |
 *                            :                                 :
 *                            |         ~~~~~~~~~~~~~~~~        |
 *                            :                                 :
 *                            |                                 |
 *                            ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~
 *                            |           用户程序和堆           |
 *     UTEXT ---------------> +---------------------------------+ 0x00800000
 *                            |          禁止映射的区域          | --/--
 *                            |  - - - - - - - - - - - - - - -  |
 *                            |        用户调试信息（可选）      |
 *     USERBASE, USTAB------> +---------------------------------+ 0x00200000
 *                            |          禁止映射的区域          | --/--
 *     0 -------------------> +---------------------------------+ 0x00000000
 * 图中禁止映射的区域始终不建立映射。
 *     暂未使用的区域通常没有映射，
 *     需要时用户程序可以申请建立映射。
 *
 * */

/* 内核直接映射区的起始虚拟地址 */
#define KERNBASE 0xFFFFFFFFC0200000
#define KMEMSIZE 0x7E00000 // 内核可映射的物理内存上限
#define KERNTOP (KERNBASE + KMEMSIZE)

#define PHYSICAL_MEMORY_OFFSET 0xFFFFFFFF40000000
/* *
 * 旧版虚拟页表的做法是在页目录中保留一项，
 * 让该项指回页目录自身。这样页目录也可以当作页表，
 * 从一段连续的虚拟地址访问全部页表项。
 * 旧示例中这段空间从 VPT 开始，占 4 MiB。
 * */

#define PHYSICAL_MEMORY_END 0x88000000
#define KERNEL_BEGIN_PADDR 0x80200000

#define KSTACKPAGE 2                     // 内核栈占用的页数
#define KSTACKSIZE (KSTACKPAGE * PGSIZE) // 内核栈占用的字节数

#define USERTOP 0x80000000
#define USTACKTOP USERTOP
#define USTACKPAGE 256                   // 用户栈占用的页数
#define USTACKSIZE (USTACKPAGE * PGSIZE) // 用户栈占用的字节数

#define USERBASE 0x00200000
#define UTEXT 0x00800000 // 用户程序通常从这里开始装载
#define USTAB USERBASE   // 用户调试信息所在的位置

#define USER_ACCESS(start, end) \
    (USERBASE <= (start) && (start) < (end) && (end) <= USERTOP)

#define KERN_ACCESS(start, end) \
    (KERNBASE <= (start) && (start) < (end) && (end) <= KERNTOP)

#ifndef __ASSEMBLER__

#include <defs.h>
#include <atomic.h>
#include <list.h>

typedef uintptr_t pte_t;
typedef uintptr_t pde_t;
typedef pte_t swap_entry_t; // 页表项也可用于记录换出信息

/* *
 * Page 是物理页描述符，每份描述符记录
 * 一个物理页的状态。pmm.h 提供了若干辅助函数，
 * 可以在描述符地址、物理地址等表示之间换算。
 * */
struct Page
{
    int ref;                    // 物理页的引用次数
    uint64_t flags;             // 表示物理页状态的标志位
    unsigned int property;      // 用作空闲块首页时，记录连续页数
    int visited; // Clock 第二次机会
    struct mm_struct *clock_owner; // 防止同一链表节点跨地址空间重复登记
    list_entry_t page_link;     // 将空闲块接入链表的节点
    list_entry_t pra_page_link; // 页面置换算法使用的字段
    uintptr_t pra_vaddr;        // 页面置换算法使用的字段
};

/* 描述物理页状态的标志 */
#define PG_reserved 0 // 置一表示内核保留页，普通分配器不能分配或释放它。
#define PG_property 1 // 置一表示连续空闲块的首页，清零可能表示已分配或只是块内其他页。

#define SetPageReserved(page) set_bit(PG_reserved, &((page)->flags))
#define ClearPageReserved(page) clear_bit(PG_reserved, &((page)->flags))
#define PageReserved(page) test_bit(PG_reserved, &((page)->flags))
#define SetPageProperty(page) set_bit(PG_property, &((page)->flags))
#define ClearPageProperty(page) clear_bit(PG_property, &((page)->flags))
#define PageProperty(page) test_bit(PG_property, &((page)->flags))

// 从链表节点找回物理页描述符
#define le2page(le, member) \
    to_struct((le), struct Page, member)

/* free_area_t 用双向链表管理空闲块 */
typedef struct
{
    list_entry_t free_list; // 链表头节点
    unsigned int nr_free;   // 链表中所有空闲块的页数之和
} free_area_t;

#endif /* !__ASSEMBLER__ */

#endif /* !__KERN_MM_MEMLAYOUT_H__ */
