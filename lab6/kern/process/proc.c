#include <proc.h>
#include <kmalloc.h>
#include <string.h>
#include <sync.h>
#include <pmm.h>
#include <error.h>
#include <sched.h>
#include <elf.h>
#include <vmm.h>
#include <trap.h>
#include <stdio.h>
#include <stdlib.h>
#include <assert.h>
#include <unistd.h>

/* ------------- process/thread mechanism design&implementation -------------
(an simplified Linux process/thread mechanism )
introduction:
  ucore implements a simple process/thread mechanism. process contains the independent memory sapce, at least one threads
for execution, the kernel data(for management), processor state (for context switch), files(in lab6), etc. ucore needs to
manage all these details efficiently. In ucore, a thread is just a special kind of process(share process's memory).
------------------------------
process state       :     meaning               -- reason
    PROC_UNINIT     :   uninitialized           -- alloc_proc
    PROC_SLEEPING   :   sleeping                -- try_free_pages, do_wait, do_sleep
    PROC_RUNNABLE   :   runnable(maybe running) -- proc_init, wakeup_proc,
    PROC_ZOMBIE     :   almost dead             -- do_exit

-----------------------------
process state changing:

  alloc_proc                                 RUNNING
      +                                   +--<----<--+
      +                                   + proc_run +
      V                                   +-->---->--+
PROC_UNINIT -- proc_init/wakeup_proc --> PROC_RUNNABLE -- try_free_pages/do_wait/do_sleep --> PROC_SLEEPING --
                                           A      +                                                           +
                                           |      +--- do_exit --> PROC_ZOMBIE                                +
                                           +                                                                  +
                                           -----------------------wakeup_proc----------------------------------
-----------------------------
process relations
parent:           proc->parent  (proc is children)
children:         proc->cptr    (proc is parent)
older sibling:    proc->optr    (proc is younger sibling)
younger sibling:  proc->yptr    (proc is older sibling)
-----------------------------
related syscall for process:
SYS_exit        : process exit,                           -->do_exit
SYS_fork        : create child process, dup mm            -->do_fork-->wakeup_proc
SYS_wait        : wait process                            -->do_wait
SYS_exec        : after fork, process execute a program   -->load a program and refresh the mm
SYS_clone       : create child thread                     -->do_fork-->wakeup_proc
SYS_yield       : process flag itself need resecheduling, -- proc->need_sched=1, then scheduler will rescheule this process
SYS_sleep       : process sleep                           -->do_sleep
SYS_kill        : kill process                            -->do_kill-->proc->flags |= PF_EXITING
                                                                 -->wakeup_proc-->do_wait-->do_exit
SYS_getpid      : get the process's pid

*/

// the process set's list
list_entry_t proc_list;

#define HASH_SHIFT 10
#define HASH_LIST_SIZE (1 << HASH_SHIFT)
#define pid_hashfn(x) (hash32(x, HASH_SHIFT))

// has list for process set based on pid
static list_entry_t hash_list[HASH_LIST_SIZE];

// idle proc
struct proc_struct *idleproc = NULL;
// init proc
struct proc_struct *initproc = NULL;
// current proc
struct proc_struct *current = NULL;

static int nr_process = 0;

void kernel_thread_entry(void);
void forkrets(struct trapframe *tf);
void switch_to(struct context *from, struct context *to);

//lab5 function2 2411080 update alloc_proc
// 清零同时初始化父子链、等待原因、退出码及尚未建立的用户地址空间。
static struct proc_struct *alloc_proc(void) {
    struct proc_struct *proc = kmalloc(sizeof(*proc));
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->pgdir = boot_pgdir_pa;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);
        //lab6 function1-1 2413982 update alloc_proc
        proc->rq = NULL;                     // 尚未入队，不能让调度器提前选中。
        list_init(&proc->run_link);          // 双向链表节点先指向自己。
        proc->time_slice = 0;                // 第一次入队才领取时间片。
        skew_heap_init(&proc->lab6_run_pool);// 清空斜堆节点的父、左、右指针。
        proc->lab6_stride = 0;               // 还没有获得过运行机会。
        proc->lab6_priority = 1;             // 默认权重为一，避免除零。
    }
    return proc;
}

// satp 放页表的物理页号。内核地址一直映射，切换页表后仍能访问内核栈。
static void use_pgdir(uintptr_t pa) {
    write_csr(satp, ((uintptr_t)SATP_MODE_SV39 << 60) | (pa >> PGSHIFT));
    flush_tlb();
}

void proc_run(struct proc_struct *proc) {
    if (proc == current) {
        return;
    }
    bool intr_flag;
    local_intr_save(intr_flag);
    struct proc_struct *prev = current;
    current = proc;
    use_pgdir(proc->pgdir);
    // 等 prev 再次被选中时，这次 switch_to 才从调用处返回。
    switch_to(&prev->context, &proc->context);
    local_intr_restore(intr_flag);
}

void cpu_idle(void) {
    while (1) {
        if (current->need_resched) {
            schedule();
        }
    }
}


// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, strnlen(name, PROC_NAME_LEN));
}

// get_proc_name - get the name of proc
char *
get_proc_name(struct proc_struct *proc)
{
    static char name[PROC_NAME_LEN + 1];
    memset(name, 0, sizeof(name));
    return memcpy(name, proc->name, PROC_NAME_LEN);
}

// set_links - set the relation links of process
static void
set_links(struct proc_struct *proc)
{
    list_add(&proc_list, &(proc->list_link));
    proc->yptr = NULL;
    if ((proc->optr = proc->parent->cptr) != NULL)
    {
        proc->optr->yptr = proc;
    }
    proc->parent->cptr = proc;
    nr_process++;
}

// remove_links - clean the relation links of process
static void
remove_links(struct proc_struct *proc)
{
    list_del(&(proc->list_link));
    if (proc->optr != NULL)
    {
        proc->optr->yptr = proc->yptr;
    }
    if (proc->yptr != NULL)
    {
        proc->yptr->optr = proc->optr;
    }
    else
    {
        proc->parent->cptr = proc->optr;
    }
    nr_process--;
}

// get_pid - alloc a unique pid for process
static int
get_pid(void)
{
    static_assert(MAX_PID > MAX_PROCESS);
    struct proc_struct *proc;
    list_entry_t *list = &proc_list, *le;
    static int next_safe = MAX_PID, last_pid = MAX_PID;
    if (++last_pid >= MAX_PID)
    {
        last_pid = 1;
        goto inside;
    }
    if (last_pid >= next_safe)
    {
    inside:
        next_safe = MAX_PID;
    repeat:
        le = list;
        while ((le = list_next(le)) != list)
        {
            proc = le2proc(le, list_link);
            if (proc->pid == last_pid)
            {
                if (++last_pid >= next_safe)
                {
                    if (last_pid >= MAX_PID)
                    {
                        last_pid = 1;
                    }
                    next_safe = MAX_PID;
                    goto repeat;
                }
            }
            else if (proc->pid > last_pid && next_safe > proc->pid)
            {
                next_safe = proc->pid;
            }
        }
    }
    return last_pid;
}






// forkret -- the first kernel entry point of a new thread/process
// NOTE: the addr of forkret is setted in copy_thread function
//       after switch_to, the current proc will execute here.
static void
forkret(void)
{
    forkrets(current->tf);
}

// hash_proc - add proc into proc hash_list
static void
hash_proc(struct proc_struct *proc)
{
    list_add(hash_list + pid_hashfn(proc->pid), &(proc->hash_link));
}

// unhash_proc - delete proc from proc hash_list
static void
unhash_proc(struct proc_struct *proc)
{
    list_del(&(proc->hash_link));
}

// find_proc - find proc frome proc hash_list according to pid
struct proc_struct *
find_proc(int pid)
{
    if (0 < pid && pid < MAX_PID)
    {
        list_entry_t *list = hash_list + pid_hashfn(pid), *le = list;
        while ((le = list_next(le)) != list)
        {
            struct proc_struct *proc = le2proc(le, hash_link);
            if (proc->pid == pid)
            {
                return proc;
            }
        }
    }
    return NULL;
}

//lab5 function2 2411080 update kernel_thread
int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags) {
    struct trapframe tf;
    memset(&tf, 0, sizeof(tf));
    // 首次 sret 仍进入 S 态，汇编入口再把 s1 作为参数交给 s0 指向的函数。
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    tf.status = (read_csr(sstatus) | SSTATUS_SPP | SSTATUS_SPIE) & ~SSTATUS_SIE;
    tf.epc = (uintptr_t)kernel_thread_entry;
    return do_fork(clone_flags | CLONE_VM, 0, &tf);
}


// setup_kstack - alloc pages with size KSTACKPAGE as process kernel stack
static int
setup_kstack(struct proc_struct *proc)
{
    struct Page *page = alloc_pages(KSTACKPAGE);
    if (page != NULL)
    {
        proc->kstack = (uintptr_t)page2kva(page);
        return 0;
    }
    return -E_NO_MEM;
}

// put_kstack - free the memory space of process kernel stack
static void
put_kstack(struct proc_struct *proc)
{
    free_pages(kva2page((void *)(proc->kstack)), KSTACKPAGE);
}

// setup_pgdir - alloc one page as PDT
static int
setup_pgdir(struct mm_struct *mm)
{
    struct Page *page;
    if ((page = alloc_page()) == NULL)
    {
        return -E_NO_MEM;
    }
    pde_t *pgdir = page2kva(page);
    memcpy(pgdir, boot_pgdir_va, PGSIZE);

    mm->pgdir = pgdir;
    return 0;
}

// put_pgdir - free the memory space of PDT
static void
put_pgdir(struct mm_struct *mm)
{
    free_page(kva2page(mm->pgdir));
}

//lab5 function3 2413715 update copy_mm
static void drop_mm(struct mm_struct *mm) {
    if (mm != NULL && mm_count_dec(mm) == 0) {
        exit_mmap(mm);
        put_pgdir(mm);
        mm_destroy(mm);
    }
}

static int copy_mm(uint32_t clone_flags, struct proc_struct *proc) {
    struct mm_struct *from = current->mm;
    if (from == NULL) {
        return 0;
    }
    struct mm_struct *mm = from;
    if (!(clone_flags & CLONE_VM)) {
        mm = mm_create();
        if (mm == NULL) return -E_NO_MEM;
        if (setup_pgdir(mm) != 0) {
            mm_destroy(mm);
            return -E_NO_MEM;
        }
        lock_mm(from);
        int ret = dup_mmap(mm, from);
        unlock_mm(from);
        if (ret != 0) {
            exit_mmap(mm);
            put_pgdir(mm);
            mm_destroy(mm);
            return ret;
        }
    }
    mm_count_inc(mm);
    proc->mm = mm;
    proc->pgdir = PADDR(mm->pgdir);
    return 0;
}

static void copy_thread(struct proc_struct *proc, uintptr_t stack, struct trapframe *tf) {
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE) - 1;
    *proc->tf = *tf;
    // fork 在父进程返回新 PID，在子进程恢复现场时从 0 返回。
    proc->tf->gpr.a0 = 0;
    proc->tf->gpr.sp = stack ? stack : (uintptr_t)proc->tf;
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}

//lab5 function3 2413715
int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf) {
    if (nr_process >= MAX_PROCESS) return -E_NO_FREE_PROC;
    struct proc_struct *proc = alloc_proc();
    if (proc == NULL) return -E_NO_MEM;
    proc->parent = current;
    int ret = setup_kstack(proc);
    if (ret != 0) goto fail_proc;
    ret = copy_mm(clone_flags, proc);
    if (ret != 0) goto fail_stack;
    copy_thread(proc, stack, tf);

    // 只有栈、页表与现场都就绪，才登记到进程树并允许调度。
    bool intr_flag;
    local_intr_save(intr_flag);
    proc->pid = get_pid();
    hash_proc(proc);
    set_links(proc);
    wakeup_proc(proc);
    local_intr_restore(intr_flag);
    return proc->pid;
fail_stack:
    put_kstack(proc);
fail_proc:
    kfree(proc);
    return ret;
}

//lab5 function2 2411080
// 加载前校验文件边界；使用新页的内核直映地址填充内容，不依赖新页表已启用。
static int load_icode(unsigned char *binary, size_t size) {
    if (size < sizeof(struct elfhdr)) return -E_INVAL_ELF;
    struct elfhdr *elf = (struct elfhdr *)binary;
    if (elf->e_magic != ELF_MAGIC || elf->e_elf[0] != 2 || elf->e_elf[1] != 1 ||
        elf->e_type != 2 || elf->e_machine != 243 ||
        elf->e_phentsize != sizeof(struct proghdr) || elf->e_phoff > size ||
        elf->e_phoff % sizeof(uint64_t) != 0 ||
        elf->e_phnum > (size - elf->e_phoff) / sizeof(struct proghdr)) {
        return -E_INVAL_ELF;
    }
    struct mm_struct *mm = mm_create();
    if (mm == NULL) return -E_NO_MEM;
    int ret = setup_pgdir(mm);
    if (ret != 0) goto fail_mm;
    struct proghdr *ph = (struct proghdr *)(binary + elf->e_phoff);
    bool entry_ok = 0;
    for (int i = 0; i < elf->e_phnum; i++, ph++) {
        if (ph->p_type != ELF_PT_LOAD || ph->p_memsz == 0) continue;
        uintptr_t va = ph->p_va;
        ret = -E_INVAL_ELF;
        if (ph->p_filesz > ph->p_memsz || ph->p_offset > size ||
            ph->p_filesz > size - ph->p_offset || va < USERBASE ||
            va >= USTACKTOP - USTACKSIZE ||
            ph->p_memsz > USTACKTOP - USTACKSIZE - va) goto fail_map;

        uint32_t flags = 0, perm = PTE_U | PTE_A;
        if (ph->p_flags & ELF_PF_R) { flags |= VM_READ; perm |= PTE_R; }
        if (ph->p_flags & ELF_PF_W) { flags |= VM_WRITE; perm |= PTE_R | PTE_W | PTE_D; }
        if (ph->p_flags & ELF_PF_X) { flags |= VM_EXEC; perm |= PTE_X; }
        if (flags == 0) goto fail_map;
        if ((flags & VM_EXEC) && elf->e_entry >= va && elf->e_entry < va + ph->p_memsz) {
            entry_ok = 1;
        }
        ret = mm_map(mm, va, ph->p_memsz, flags, NULL);
        if (ret != 0) goto fail_map;
        for (uintptr_t addr = ROUNDDOWN(va, PGSIZE); addr < va + ph->p_memsz; addr += PGSIZE) {
            struct Page *page = pgdir_alloc_page(mm->pgdir, addr, perm);
            if (page == NULL) { ret = -E_NO_MEM; goto fail_map; }
            char *dst = page2kva(page);
            // 整页清零后仅覆盖 ELF 提供的字节，BSS 与页内剩余部分自然为 0。
            memset(dst, 0, PGSIZE);
            uintptr_t begin = addr > va ? addr : va;
            uintptr_t limit = addr + PGSIZE;
            if (limit > va + ph->p_filesz) limit = va + ph->p_filesz;
            if (limit > begin) {
                memcpy(dst + (begin - addr), binary + ph->p_offset + (begin - va), limit - begin);
            }
        }
    }
    ret = -E_INVAL_ELF;
    if (!entry_ok) goto fail_map;
    ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL);
    if (ret != 0) goto fail_map;
    // 预先映射栈顶四页。栈底保护区和其余未映射区域仍会触发缺页。
    for (uintptr_t va = USTACKTOP - 4 * PGSIZE; va < USTACKTOP; va += PGSIZE) {
        struct Page *page = pgdir_alloc_page(mm->pgdir, va, PTE_U | PTE_R | PTE_W | PTE_A | PTE_D);
        if (page == NULL) { ret = -E_NO_MEM; goto fail_map; }
        memset(page2kva(page), 0, PGSIZE);
    }
    struct mm_struct *old = current->mm;
    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    use_pgdir(current->pgdir);
    // 新映像准备成功才丢弃旧 mm，失败的 exec 保留原程序。
    drop_mm(old);
    asm volatile("fence.i" ::: "memory");
    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(*tf));
    tf->epc = elf->e_entry;
    tf->gpr.sp = USTACKTOP;
    // SPP 清零使 sret 进入 U 态，SPIE 使返回后的中断处于可响应状态。
    tf->status = (read_csr(sstatus) | SSTATUS_SPIE) & ~(SSTATUS_SPP | SSTATUS_SIE);
    return 0;
fail_map:
    exit_mmap(mm);
    put_pgdir(mm);
fail_mm:
    mm_destroy(mm);
    return ret;
}

int do_execve(const char *name, size_t len, unsigned char *binary, size_t size) {
    if (size < sizeof(struct elfhdr) || size > ((size_t)PGSIZE << KMALLOC_MAX_ORDER)) return -E_INVAL_ELF;
    struct mm_struct *mm = current->mm;
    char saved_name[PROC_NAME_LEN + 1] = {0};
    if (len > PROC_NAME_LEN) len = PROC_NAME_LEN;
    if (len != 0 && !copy_from_user(mm, saved_name, name, len, 0)) return -E_INVAL;
    if (!user_mem_check(mm, (uintptr_t)binary, size, 0)) return -E_INVAL;
    // 用户传来的 ELF 先快照到内核，换页表后也能继续读取文件头和入口。
    unsigned char *image = binary;
    if (mm != NULL) {
        image = kmalloc(size);
        if (image == NULL) return -E_NO_MEM;
        if (!copy_from_user(mm, image, binary, size, 0)) {
            kfree(image);
            return -E_INVAL;
        }
    }
    int ret = load_icode(image, size);
    if (mm != NULL) kfree(image);
    if (ret == 0) set_proc_name(current, saved_name);
    return ret;
}

int do_wait(int pid, int *code_store) {
    struct mm_struct *mm = current->mm;
    if (pid < 0) return -E_BAD_PROC;
    if (code_store != NULL && !user_mem_check(mm, (uintptr_t)code_store, sizeof(int), 1)) {
        return -E_INVAL;
    }
    for (;;) {
        bool intr_flag, has_child = 0;
        local_intr_save(intr_flag);
        struct proc_struct *child = pid ? find_proc(pid) : current->cptr;
        while (child != NULL && child->parent == current) {
            has_child = 1;
            if (child->state == PROC_ZOMBIE) break;
            child = pid ? NULL : child->optr;
        }
        if (child != NULL && child->parent == current && child->state == PROC_ZOMBIE) {
            // 写回成功才摘除僵尸。失败时父进程可以换一个合法指针再等。
            if (code_store != NULL && !copy_to_user(mm, code_store, &child->exit_code, sizeof(int))) {
                local_intr_restore(intr_flag);
                return -E_INVAL;
            }
            unhash_proc(child);
            remove_links(child);
            local_intr_restore(intr_flag);
            put_kstack(child);
            kfree(child);
            return 0;
        }
        if (!has_child) {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        // 检查子进程与进入等待态放在同一保护区，避免丢掉退出唤醒。
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        local_intr_restore(intr_flag);
        if (current->flags & PF_EXITING) do_exit(-E_KILLED);
    }
}

//lab5 function4 2413982
int do_exit(int error_code) {
    if (current == idleproc || current == initproc) panic("cannot exit idle/init");
    struct mm_struct *mm = current->mm;
    if (mm != NULL) {
        // 切走正在使用的根表后才能释放它。内核栈要留到父进程 wait。
        current->mm = NULL;
        current->pgdir = boot_pgdir_pa;
        use_pgdir(boot_pgdir_pa);
        drop_mm(mm);
    }
    bool intr_flag;
    local_intr_save(intr_flag);
    current->state = PROC_ZOMBIE;
    current->exit_code = error_code;
    if (current->parent->wait_state == WT_CHILD) wakeup_proc(current->parent);
    while (current->cptr != NULL) {
        struct proc_struct *child = current->cptr;
        // 孤儿交给 init。移接兄弟链，保留全局进程表和计数。
        current->cptr = child->optr;
        if (current->cptr != NULL) current->cptr->yptr = NULL;
        child->parent = initproc;
        child->yptr = NULL;
        if ((child->optr = initproc->cptr) != NULL) child->optr->yptr = child;
        initproc->cptr = child;
        if (child->state == PROC_ZOMBIE && initproc->wait_state == WT_CHILD) wakeup_proc(initproc);
    }
    schedule();
    panic("zombie resumed");
}

int do_yield(void) {
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid) {
    bool intr_flag;
    local_intr_save(intr_flag);
    struct proc_struct *proc = find_proc(pid);
    int ret = -E_INVAL;
    if (proc != NULL && proc != idleproc && proc != initproc) {
        ret = -E_KILLED;
        if (!(proc->flags & PF_EXITING) && proc->state != PROC_ZOMBIE) {
            proc->flags |= PF_EXITING;
            if (proc->wait_state & WT_INTERRUPTED) wakeup_proc(proc);
            ret = 0;
        }
    }
    local_intr_restore(intr_flag);
    return ret;
}


#define __KERNEL_EXECVE(name, binary, size) ({           \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, binary, (size_t)(size));         \
})

#define KERNEL_EXECVE(x) ({                                    \
    extern unsigned char _binary_obj___user_##x##_out_start[], \
        _binary_obj___user_##x##_out_size[];                   \
    __KERNEL_EXECVE(#x, _binary_obj___user_##x##_out_start,    \
                    _binary_obj___user_##x##_out_size);        \
})

#define __KERNEL_EXECVE2(x, xstart, xsize) ({   \
    extern unsigned char xstart[], xsize[];     \
    __KERNEL_EXECVE(#x, xstart, (size_t)xsize); \
})

#define KERNEL_EXECVE2(x, xstart, xsize) __KERNEL_EXECVE2(x, xstart, xsize)


//lab5 function2 2411080
static int kernel_execve(const char *name, unsigned char *binary, size_t size) {
    // 内核线程直接构造返回帧，复用 sret，无须在 S 态伪造系统调用。
    struct trapframe *tf = (struct trapframe *)(current->kstack + KSTACKSIZE) - 1;
    current->tf = tf;
    int ret = do_execve(name, strlen(name), binary, size);
    if (ret == 0) forkrets(tf);
    return ret;
}

static int user_main(void *arg) {
#if defined(TEST) && defined(TESTSTART) && defined(TESTSIZE)
    return KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    return KERNEL_EXECVE(priority);
#endif
}

static int init_main(void *arg) {
    size_t free_before = nr_free_pages(), heap_before = kallocated();
    int pid = kernel_thread(user_main, NULL, 0);
    assert(pid > 0);
    while (do_wait(0, NULL) == 0) {}
    cprintf("all user-mode processes have quit.\n");
    assert(current->cptr == NULL && nr_process == 2);
    assert(nr_free_pages() == free_before && kallocated() == heap_before);
    cprintf("init check memory pass.\n");
    // 保留课程评分用的 readline 停点，也保持普通启动可在终端等待。
    readline("K> ");
    while (1) asm volatile("wfi");
}

void proc_init(void) {
    list_init(&proc_list);
    for (int i = 0; i < HASH_LIST_SIZE; i++) list_init(&hash_list[i]);
    idleproc = alloc_proc();
    assert(idleproc != NULL);
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    set_proc_name(idleproc, "idle");
    current = idleproc;
    nr_process++;
    int pid = kernel_thread(init_main, NULL, 0);
    assert(pid > 0 && (initproc = find_proc(pid)) != NULL);
    set_proc_name(initproc, "init");
}

// 权重越大，长期获得的处理器时间越多。
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}
