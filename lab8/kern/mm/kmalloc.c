#include <defs.h>
#include <list.h>
#include <memlayout.h>
#include <assert.h>
#include <kmalloc.h>
#include <sync.h>
#include <pmm.h>
#include <stdio.h>

/*
 * SLOB 分配器用简单的块链表管理内存。
 *
 * Matt Mackall <mpm@selenic.com> 12/30/03
 *
 * SLOB 的工作方式
 *
 * 核心沿用传统堆分配方法，
 * 同时支持按边界对齐。旧版示例中，
 * x86 平台的分配粒度为 8 字节，
 * 有需要时还可以尝试缩小到 4 字节。
 * 堆空间由按需申请的页面组成，用单链表维护，
 * 分配时取第一个足够大的空闲块。
 *
 * 上层提供 kmalloc 和 kfree。原始设计中，
 * 小块前面留有管理头，返回的地址满足对齐要求。
 * 当申请的对象达到一页或更大时，
 * 直接向底层申请页，返回按页对齐的内存，
 * 再用链表记录这些大块及其分配阶数。
 * 释放时可根据页对齐情况辨认大块。
 *
 * 原始设计还可以在这层模拟对象缓存，
 * 每次分配和释放时分别调用构造与析构函数。
 * 一般按默认边界对齐，
 * 如果指定按硬件缓存行对齐，
 * 底层会拆分空闲块以满足对齐要求。
 * 大小达到一页的对象仍按页分配。
 * 对象缓存本身掌握对象大小，
 * 无需另外记录长度，减少了额外管理开销。
 */

// 辅助函数
#define spin_lock_irqsave(l, f) local_intr_save(f)
#define spin_unlock_irqrestore(l, f) local_intr_restore(f)
typedef unsigned int gfp_t;
#ifndef PAGE_SIZE
#define PAGE_SIZE PGSIZE
#endif

#ifndef L1_CACHE_BYTES
#define L1_CACHE_BYTES 64
#endif

#ifndef ALIGN
#define ALIGN(addr, size) (((addr) + (size) - 1) & (~((size) - 1)))
#endif

struct slob_block
{
	int units;
	struct slob_block *next;
};
typedef struct slob_block slob_t;

#define SLOB_UNIT sizeof(slob_t)
#define SLOB_UNITS(size) (((size) + SLOB_UNIT - 1) / SLOB_UNIT)
#define SLOB_ALIGN L1_CACHE_BYTES

struct bigblock
{
	int order;
	void *pages;
	struct bigblock *next;
};
typedef struct bigblock bigblock_t;

static slob_t arena = {.next = &arena, .units = 1};
static slob_t *slobfree = &arena;
static bigblock_t *bigblocks;

static void *__slob_get_free_pages(gfp_t gfp, int order)
{
	struct Page *page = alloc_pages(1 << order);
	if (!page)
		return NULL;
	return page2kva(page);
}

#define __slob_get_free_page(gfp) __slob_get_free_pages(gfp, 0)

static inline void __slob_free_pages(unsigned long kva, int order)
{
	free_pages(kva2page((void *)kva), 1 << order);
}

static void slob_free(void *b, int size);

static void *slob_alloc(size_t size, gfp_t gfp, int align)
{
	assert((size + SLOB_UNIT) < PAGE_SIZE);

	slob_t *prev, *cur, *aligned = 0;
	int delta = 0, units = SLOB_UNITS(size);
	unsigned long flags;

	spin_lock_irqsave(&slob_lock, flags);
	prev = slobfree;
	for (cur = prev->next;; prev = cur, cur = cur->next)
	{
		if (align)
		{
			aligned = (slob_t *)ALIGN((unsigned long)cur, align);
			delta = aligned - cur;
		}
		if (cur->units >= units + delta)
		{ /* 当前空闲块是否足够大 */
			if (delta)
			{ /* 是否要分出开头的一小段来满足对齐要求 */
				aligned->units = cur->units - delta;
				aligned->next = cur->next;
				cur->next = aligned;
				cur->units = delta;
				prev = cur;
				cur = aligned;
			}

			if (cur->units == units)	/* 是否刚好用完整个空闲块 */
				prev->next = cur->next; /* 从链表摘下 */
			else
			{ /* 分割原块并保留余量 */
				prev->next = cur + units;
				prev->next->units = cur->units - units;
				prev->next->next = cur->next;
				cur->units = units;
			}

			slobfree = prev;
			spin_unlock_irqrestore(&slob_lock, flags);
			return cur;
		}
		if (cur == slobfree)
		{
			spin_unlock_irqrestore(&slob_lock, flags);

			if (size == PAGE_SIZE) /* 是否可以缩小已占用的内存区域 */
				return 0;

			cur = (slob_t *)__slob_get_free_page(gfp);
			if (!cur)
				return 0;

			slob_free(cur, PAGE_SIZE);
			spin_lock_irqsave(&slob_lock, flags);
			cur = slobfree;
		}
	}
}

static void slob_free(void *block, int size)
{
	slob_t *cur, *b = (slob_t *)block;
	unsigned long flags;

	if (!block)
		return;

	if (size)
		b->units = SLOB_UNITS(size);

	/* 寻找归还块的插入位置 */
	spin_lock_irqsave(&slob_lock, flags);
	for (cur = slobfree; !(b > cur && b < cur->next); cur = cur->next)
		if (cur >= cur->next && (b > cur || b < cur->next))
			break;

	// 小块只在同一页内合并，整页空闲时可以独立归还。
	if (b + b->units == cur->next &&
	    ROUNDDOWN((uintptr_t)b, PAGE_SIZE) == ROUNDDOWN((uintptr_t)cur->next, PAGE_SIZE))
	{
		b->units += cur->next->units;
		b->next = cur->next->next;
	}
	else
		b->next = cur->next;

	if (cur != &arena && cur + cur->units == b &&
	    ROUNDDOWN((uintptr_t)cur, PAGE_SIZE) == ROUNDDOWN((uintptr_t)b, PAGE_SIZE))
	{
		cur->units += b->units;
		cur->next = b->next;
		b = cur;
	}
	else
		cur->next = b;

	slobfree = cur;
	// 新增整页用于紧接着的分配；用过的页重新完全空闲时归还 PMM。
	if (size != PAGE_SIZE && b->units == SLOB_UNITS(PAGE_SIZE) &&
	    (uintptr_t)b % PAGE_SIZE == 0) {
		slob_t *prev = &arena;
		while (prev->next != b) prev = prev->next;
		prev->next = b->next;
		slobfree = &arena;
		__slob_free_pages((uintptr_t)b, 0);
	}

	spin_unlock_irqrestore(&slob_lock, flags);
}

void slob_init(void)
{
	cprintf("use SLOB allocator\n");
}

inline void
kmalloc_init(void)
{
	slob_init();
	cprintf("kmalloc_init() succeeded!\n");
}

size_t
slob_allocated(void)
{
	return 0;
}

size_t
kallocated(void)
{
	return slob_allocated();
}

static int find_order(size_t size)
{
	int order = 0;
	// 用容量比较向上取整，避免 4097 字节只拿到一页。
	while (size > ((size_t)PAGE_SIZE << order))
		order++;
	return order;
}

static void *__kmalloc(size_t size, gfp_t gfp)
{
	slob_t *m;
	bigblock_t *bb;
	unsigned long flags;

	if (size > ((size_t)PAGE_SIZE << KMALLOC_MAX_ORDER)) return NULL;
	if (size < PAGE_SIZE - 2 * SLOB_UNIT)
	{
		m = slob_alloc(size + SLOB_UNIT, gfp, 0);
		return m ? (void *)(m + 1) : 0;
	}

	bb = slob_alloc(sizeof(bigblock_t), gfp, 0);
	if (!bb)
		return 0;

	bb->order = find_order(size);
	bb->pages = (void *)__slob_get_free_pages(gfp, bb->order);

	if (bb->pages)
	{
		spin_lock_irqsave(&block_lock, flags);
		bb->next = bigblocks;
		bigblocks = bb;
		spin_unlock_irqrestore(&block_lock, flags);
		return bb->pages;
	}

	slob_free(bb, sizeof(bigblock_t));
	return 0;
}

void *
kmalloc(size_t size)
{
	return __kmalloc(size, 0);
}

void kfree(void *block)
{
	bigblock_t *bb, **last = &bigblocks;
	unsigned long flags;

	if (!block)
		return;

	if (!((unsigned long)block & (PAGE_SIZE - 1)))
	{
		/* 可能属于按页分配的大块，需要查大块链表 */
		spin_lock_irqsave(&block_lock, flags);
		for (bb = bigblocks; bb; last = &bb->next, bb = bb->next)
		{
			if (bb->pages == block)
			{
				*last = bb->next;
				spin_unlock_irqrestore(&block_lock, flags);
				__slob_free_pages((unsigned long)block, bb->order);
				slob_free(bb, sizeof(bigblock_t));
				return;
			}
		}
		spin_unlock_irqrestore(&block_lock, flags);
	}

	slob_free((slob_t *)block - 1, 0);
	return;
}

unsigned int ksize(const void *block)
{
	bigblock_t *bb;
	unsigned long flags;

	if (!block)
		return 0;

	if (!((unsigned long)block & (PAGE_SIZE - 1)))
	{
		spin_lock_irqsave(&block_lock, flags);
		for (bb = bigblocks; bb; bb = bb->next)
			if (bb->pages == block)
			{
				spin_unlock_irqrestore(&slob_lock, flags);
				return PAGE_SIZE << bb->order;
			}
		spin_unlock_irqrestore(&block_lock, flags);
	}

	return ((slob_t *)block - 1)->units * SLOB_UNIT;
}
