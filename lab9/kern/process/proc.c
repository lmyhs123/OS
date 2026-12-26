#include <stat.h>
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
#include <fs.h>
#include <vfs.h>
#include <sysfile.h>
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


// LAB4:沿用lab4中实现的代码

// LAB5:沿用lab5中实现的代码

// LAB6:沿用lab6中实现的代码

static struct proc_struct *alloc_proc(void) {
    struct proc_struct *proc = kmalloc(sizeof(*proc));
    if (proc != NULL) {
        memset(proc, 0, sizeof(*proc));
        //lab8 function1-1 2413982 update alloc_proc
        proc->filesp = NULL; // 普通进程由 copy_files 接手，idle 单独创建文件表。
        proc->state = PROC_UNINIT;
        proc->pid = -1;
        proc->pgdir = boot_pgdir_pa;
        list_init(&proc->list_link);
        list_init(&proc->hash_link);
        //lab6 function1-1 2413982 初始化调度字段
        proc->rq = NULL;                     // 尚未入队，不能让调度器提前选中。
        list_init(&proc->run_link);          // 双向链表节点先指向自己。
        proc->time_slice = 0;                // 第一次入队才领取时间片。
        skew_heap_init(&proc->lab6_run_pool);// 清空斜堆节点的父、左、右指针。
        proc->lab6_stride = 0;               // 还没有获得过运行机会。
        proc->lab6_priority = 1;             // 默认权重为一，避免除零。
    }
    return proc;
}



// set_proc_name - set the name of proc
char *
set_proc_name(struct proc_struct *proc, const char *name)
{
    memset(proc->name, 0, sizeof(proc->name));
    return memcpy(proc->name, name, PROC_NAME_LEN);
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

//lab8 function1-2 2413982 update proc_run
// satp 放页表的物理页号。内核地址一直映射，切换页表后仍能访问内核栈。
static void use_pgdir(uintptr_t pa) {
    lsatp(pa);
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

// copy_files&put_files function used by do_fork in LAB8
// copy the files_struct from current to proc
static int
copy_files(uint32_t clone_flags, struct proc_struct *proc)
{
    struct files_struct *filesp, *old_filesp = current->filesp;
    assert(old_filesp != NULL);

    if (clone_flags & CLONE_FS)
    {
        filesp = old_filesp;
        goto good_files_struct;
    }

    int ret = -E_NO_MEM;
    if ((filesp = files_create()) == NULL)
    {
        goto bad_files_struct;
    }

    if ((ret = dup_files(filesp, old_filesp)) != 0)
    {
        goto bad_dup_cleanup_fs;
    }

good_files_struct:
    files_count_inc(filesp);
    proc->filesp = filesp;
    return 0;

bad_dup_cleanup_fs:
    files_destroy(filesp);
bad_files_struct:
    return ret;
}

// decrease the ref_count of files, and if ref_count==0, then destroy files_struct
static void
put_files(struct proc_struct *proc)
{
    struct files_struct *filesp = proc->filesp;
    if (filesp != NULL)
    {
        if (files_count_dec(filesp) == 0)
        {
            files_destroy(filesp);
        }
    }
}

//lab8 function1-3 2413982 update do_fork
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
    // 文件表先于地址空间取得，失败时按反方向释放。
    ret = copy_files(clone_flags, proc);
    if (ret != 0) goto fail_stack;
    ret = copy_mm(clone_flags, proc);
    if (ret != 0) goto fail_files;
    copy_thread(proc, stack, tf);

    // 只有栈、页表与现场都就绪，才登记到进程树并允许调度。
    bool intr_flag;
    local_intr_save(intr_flag);
    proc->pid = get_pid();
    hash_proc(proc);
    set_links(proc);
    wakeup_proc(proc);  // 新进程已准备好，改成可运行并交给调度器排队。
    local_intr_restore(intr_flag);
    return proc->pid;
fail_files:
    put_files(proc);
fail_stack:
    put_kstack(proc);
fail_proc:
    kfree(proc);
    return ret;
}


// load_icode_read is used by load_icode in LAB8
static int
load_icode_read(int fd, void *buf, size_t len, off_t offset)
{
    int ret;
    if ((ret = sysfile_seek(fd, offset, LSEEK_SET)) != 0)
    {
        return ret;
    }
    if ((ret = sysfile_read(fd, buf, len)) != len)
    {
        return (ret < 0) ? ret : -1;
    }
    return 0;
}

//lab8 function3 2413715 update load_icode
// 文件已经打开，旧映像由调用者暂存。新地址空间准备完整后才提交。
static int load_icode(int fd, int argc, char **kargv) {
    struct elfhdr header, *elf = &header;
    struct stat st;
    int err = sysfile_fstat(fd, &st);
    if (err) return err;
    size_t size = st.st_size;
    err = load_icode_read(fd, elf, sizeof(*elf), 0);
    if (err) return err;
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
    struct proghdr segment, *ph = &segment;
    bool entry_ok = 0;
    for (int i = 0; i < elf->e_phnum; i++) {
        ret = load_icode_read(fd, ph, sizeof(*ph), elf->e_phoff + i * sizeof(*ph));
        if (ret) goto fail_map;
        if (ph->p_type != ELF_PT_LOAD) continue;
        if (ph->p_filesz > ph->p_memsz) { ret = -E_INVAL_ELF; goto fail_map; }
        if (!ph->p_memsz) continue;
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
                ret = load_icode_read(fd, dst + (begin - addr), limit - begin,
                                      ph->p_offset + (begin - va));
                if (ret) goto fail_map;
            }
        }
    }
    ret = -E_INVAL_ELF;
    if (!entry_ok) goto fail_map;
    ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE, VM_READ | VM_WRITE | VM_STACK, NULL);
    if (ret != 0) goto fail_map;
    // 栈容量由课程常量限定，参数区最坏情况也必须能容纳。
    if (argc < 1 || argc > EXEC_MAX_ARG_NUM ||
        (size_t)argc * (EXEC_MAX_ARG_LEN + 1 + sizeof(char *)) + 32 > USTACKSIZE)
        { ret = -E_INVAL; goto fail_map; }
    for (uintptr_t va = USTACKTOP - USTACKSIZE; va < USTACKTOP; va += PGSIZE) {
        struct Page *page = pgdir_alloc_page(mm->pgdir, va, PTE_U | PTE_R | PTE_W | PTE_A | PTE_D);
        if (page == NULL) { ret = -E_NO_MEM; goto fail_map; }
        memset(page2kva(page), 0, PGSIZE);
    }

    mm_count_inc(mm);
    current->mm = mm;
    current->pgdir = PADDR(mm->pgdir);
    use_pgdir(current->pgdir);
    // 栈向低地址生长。字符串、指针数组和 argc 放在新栈，入口也通过 a0/a1 取参数。
    uintptr_t sp = USTACKTOP;
    uintptr_t args[EXEC_MAX_ARG_NUM + 1];
    args[argc] = 0;
    for (int i = argc - 1; i >= 0; --i) {
        size_t n = strlen(kargv[i]) + 1;
        sp -= n;
        memcpy((void *)sp, kargv[i], n);
        args[i] = sp;
    }
    sp = ROUNDDOWN(sp - (argc + 2) * sizeof(uintptr_t), 16);
    *(uintptr_t *)sp = argc;
    uintptr_t argv = sp + sizeof(uintptr_t);
    memcpy((void *)argv, args, (argc + 1) * sizeof(uintptr_t));

    asm volatile("fence.i" ::: "memory");
    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(*tf));
    tf->epc = elf->e_entry;
    tf->gpr.sp = sp;
    tf->gpr.a0 = argc;
    tf->gpr.a1 = argv;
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


// 释放已成功复制的内核参数。
static void
put_kargv(int argc, char **kargv)
{
    while (argc > 0)
    {
        kfree(kargv[--argc]);
    }
}

static int
copy_kargv(struct mm_struct *mm, int argc, char **kargv, const char **argv)
{
    int i, ret = -E_INVAL;
    if (!user_mem_check(mm, (uintptr_t)argv, sizeof(const char *) * argc, 0))
    {
        return ret;
    }
    for (i = 0; i < argc; i++)
    {
        char *buffer;
        if ((buffer = kmalloc(EXEC_MAX_ARG_LEN + 1)) == NULL)
        {
            goto failed_nomem;
        }
        if (!copy_string(mm, buffer, argv[i], EXEC_MAX_ARG_LEN + 1))
        {
            kfree(buffer);
            goto failed_cleanup;
        }
        kargv[i] = buffer;
    }
    return 0;

failed_nomem:
    ret = -E_NO_MEM;
failed_cleanup:
    put_kargv(i, kargv);
    return ret;
}



#define __KERNEL_EXECVE(name, path, ...) ({              \
    const char *argv[] = {path, ##__VA_ARGS__, NULL};    \
    cprintf("kernel_execve: pid = %d, name = \"%s\".\n", \
            current->pid, name);                         \
    kernel_execve(name, argv);                           \
})

#define KERNEL_EXECVE(x, ...) __KERNEL_EXECVE(#x, #x, ##__VA_ARGS__)

#define KERNEL_EXECVE2(x, ...) KERNEL_EXECVE(x, ##__VA_ARGS__)

#define __KERNEL_EXECVE3(x, s, ...) KERNEL_EXECVE(x, #s, ##__VA_ARGS__)

#define KERNEL_EXECVE3(x, s, ...) __KERNEL_EXECVE3(x, s, ##__VA_ARGS__)



int do_execve(const char *name, int argc, const char **argv) {
    if (argc <= 0 || argc > EXEC_MAX_ARG_NUM) return -E_INVAL;
    struct mm_struct *old = current->mm;
    char *args[EXEC_MAX_ARG_NUM];
    int ret = copy_kargv(old, argc, args, argv);
    if (ret) return ret;
    // 先在原地址空间打开文件。后续读取使用内核缓冲，暂时切回内核根表。
    int fd = sysfile_open(name, O_RDONLY);
    if (fd < 0) { put_kargv(argc, args); return fd; }
    current->mm = NULL;
    current->pgdir = boot_pgdir_pa;
    use_pgdir(current->pgdir);
    ret = load_icode(fd, argc, args);
    sysfile_close(fd);
    if (ret) {
        // 失败时原页表和参数所属的地址空间仍可继续使用。
        current->mm = old;
        current->pgdir = old ? PADDR(old->pgdir) : boot_pgdir_pa;
        use_pgdir(current->pgdir);
    } else {
        drop_mm(old);
        files_closeall(current->filesp);
        set_proc_name(current, args[0]);
    }
    put_kargv(argc, args);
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
    put_files(current);
    current->filesp = NULL;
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

static int kernel_execve(const char *name, const char **argv) {
    int argc = 0;
    while (argv[argc]) argc++;
    struct trapframe *tf = (struct trapframe *)(current->kstack + KSTACKSIZE) - 1;
    current->tf = tf;
    int ret = do_execve(argv[0], argc, argv);
    if (!ret) forkrets(tf);
    return ret;
}

static int user_main(void *arg) {
    KERNEL_EXECVE(sh);
    panic("sh exec failed");
}

static int init_main(void *arg) {
    char boot[] = "disk0:";
    assert(vfs_set_bootfs(boot) == 0);
    assert(kernel_thread(user_main, NULL, 0) > 0);
    while (do_wait(0, NULL) == 0) {}
    fs_cleanup();
    readline("K> ");
    while (1) schedule();
}
void proc_init(void) {
    list_init(&proc_list);
    for (int i = 0; i < HASH_LIST_SIZE; i++) list_init(&hash_list[i]);
    idleproc = alloc_proc();
    assert(idleproc != NULL);
    idleproc->filesp = files_create();
    assert(idleproc->filesp);
    files_count_inc(idleproc->filesp);
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;  // 进入空闲循环就选人，第一次调度不用等时钟。
    set_proc_name(idleproc, "idle");
    current = idleproc;  // 先由空闲线程代表当前执行流。
    nr_process++;
    int pid = kernel_thread(init_main, NULL, 0);  // 创建首个内核线程，之后由它启动用户程序。
    assert(pid > 0 && (initproc = find_proc(pid)) != NULL);
    set_proc_name(initproc, "init");
}

// FOR LAB6, set the process's priority (bigger value will get more CPU time)
void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    if (priority == 0)
        current->lab6_priority = 1;
    else
        current->lab6_priority = priority;
}
// do_sleep - set current process state to sleep and add timer with "time"
//          - then call scheduler. if process run again, delete timer first.
int do_sleep(unsigned int time)
{
    if (time == 0)
    {
        return 0;
    }
    bool intr_flag;
    local_intr_save(intr_flag);
    timer_t __timer, *timer = timer_init(&__timer, current, time);
    current->state = PROC_SLEEPING;
    current->wait_state = WT_TIMER;
    add_timer(timer);
    local_intr_restore(intr_flag);

    schedule();

    del_timer(timer);
    return 0;
}
