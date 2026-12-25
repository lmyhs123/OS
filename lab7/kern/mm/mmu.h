#ifndef __KERN_MM_MMU_H__
#define __KERN_MM_MMU_H__

#ifndef __ASSEMBLER__
#include <defs.h>
#endif

// 本实验使用 Sv39。虚拟地址的低 39 位分为三个索引和一个页内偏移。
//
// 位号     38 到 30      29 到 21      20 到 12        11 到 0
// 含义     根页表索引    中间表索引    末级表索引      页内偏移
// 宽度        9 位          9 位          9 位           12 位
// 宏       PDX1(la)      PDX0(la)       PTX(la)       PGOFF(la)
// 每级索引用 9 位，所以每张页表有 512 项。
// 普通页的页内偏移为 12 位，对应 4096 字节。
//
// 图中的宏分别拆出目录索引、页表索引、页内偏移和页号。
// 把各级索引和页内偏移放回原来的位段，
// 就能拼回原始地址。

// 下图的 Sv32 模式用 32 位虚拟地址访问最多 34 位物理地址。
// Sv32 页表项布局
// +---------12----------+--------10-------+---2----+-------8-------+
// |       PPN[1]        |      PPN[0]     |保留位|D|A|G|U|X|W|R|V|
// +---------12----------+-----------------+--------+---------------+

/*
 * 旧版 RV32 的 Sv32 页表项示意
 * | 31 10 | 9             7 | 6 | 5 | 4  1 | 0
 *    物理页号    软件保留位   脏位   引用位   类型   有效位
 *
 * 本实验的 Sv39 基本页表项布局，扩展位按未启用处理。
 * 位号    63 到 54       53 到 10      9 到 8      7 到 0
 * 含义    保留位         物理页号      软件位      D A G U X W R V
 */

// 页目录索引
#define PDX1(la) ((((uintptr_t)(la)) >> PDX1SHIFT) & 0x1FF)
#define PDX0(la) ((((uintptr_t)(la)) >> PDX0SHIFT) & 0x1FF)

// 页表索引
#define PTX(la) ((((uintptr_t)(la)) >> PTXSHIFT) & 0x1FF)

// 地址中的页号部分
#define PPN(la) (((uintptr_t)(la)) >> PTXSHIFT)

// 页内偏移
#define PGOFF(la) (((uintptr_t)(la)) & 0xFFF)

// 根据索引和偏移拼出虚拟地址
#define PGADDR(d1, d0, t, o) ((uintptr_t)((d1) << PDX1SHIFT | (d0) << PDX0SHIFT | (t) << PTXSHIFT | (o)))

// 取出页表项或目录项中的地址
#define PTE_ADDR(pte) (((uintptr_t)(pte) & ~0x3FF) << (PTXSHIFT - PTE_PPN_SHIFT))
#define PDE_ADDR(pde) PTE_ADDR(pde)

/* 页目录和页表相关常量 */
#define NPDEENTRY 512 // 每张页目录表中的项数
#define NPTEENTRY 512 // 每张页表中的项数

#define PGSIZE 4096                 // 一页包含的字节数
#define PGSHIFT 12                  // 页内偏移所占的位数
#define PTSIZE (PGSIZE * NPTEENTRY) // 一个目录项覆盖的字节数
#define PTSHIFT 21                  // 页表覆盖范围对应的偏移位数
#define PDSIZE (PTSIZE * NPDEENTRY) // 一张页目录表能覆盖的字节数

#define PTXSHIFT 12  // 最低级页表索引在地址中的起始位
#define PDX0SHIFT 21 // 中间级索引从虚拟地址第 21 位开始。
#define PDX1SHIFT 30 // 根页表索引从虚拟地址第 30 位开始。
#define PTE_PPN_SHIFT 10 // 物理页号在页表项中从第 10 位开始，在物理地址中从第 12 位开始。

// 页表项的各个标志位
#define PTE_V 0x001    // 有效位
#define PTE_R 0x002    // 允许读取
#define PTE_W 0x004    // 允许写入
#define PTE_X 0x008    // 允许执行
#define PTE_U 0x010    // 允许用户态访问
#define PTE_G 0x020    // 全局映射
#define PTE_A 0x040    // 已访问
#define PTE_D 0x080    // 脏位，表示写过该页
#define PTE_SOFT 0x300 // 留给软件使用
#define PTE_COW  0x100 // 软件位 8：原本可写，当前以写时复制方式共享。

#define PAGE_TABLE_DIR (PTE_V)
#define READ_ONLY (PTE_R | PTE_V)
#define READ_WRITE (PTE_R | PTE_W | PTE_V)
#define EXEC_ONLY (PTE_X | PTE_V)
#define READ_EXEC (PTE_R | PTE_X | PTE_V)
#define READ_WRITE_EXEC (PTE_R | PTE_W | PTE_X | PTE_V)

#define PTE_USER (PTE_R | PTE_W | PTE_X | PTE_U | PTE_V)

#endif /* !__KERN_MM_MMU_H__ */
