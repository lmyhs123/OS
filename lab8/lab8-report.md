# Lab8 文件系统实验报告

李珉熠（组长，2413982）、吴宇石（2411080）、赵亚鑫（2413715）

## 一、实验目标与逐项核对

我们要让内核从磁盘找到程序，读出程序内容，建立可以运行的用户地址空间，再让用户通过终端继续启动其他程序。本次使用课程 lab8.zip 中的 lab8_new。我们按照下列两页核对编程、分析与提交要求。

- 练习 http://oslab.mobisys.top/lab2026/_book/lab8/lab8_2_1_exercises.html
- 报告要求 http://oslab.mobisys.top/lab2026/_book/lab8/lab8_4_lab_requirement.html

我们按模块安排复核。李珉熠负责进程和文件表，吴宇石负责 SFS 及跨块读写，赵亚鑫负责 ELF 加载与参数栈。我们将 AI 用于辅助生成代码、排查编译问题、运行测试和整理报告。下面给出按本次实现整理的完整可复现提示词，运行结果取自 Ubuntu 虚拟机。

- 前序实验。接回 Lab2 物理页管理、Lab3 中断、Lab4 线程与页表、Lab5 用户进程和系统调用、Lab6 调度、Lab7 信号量及管程。保留本次的文件系统、设备、文件表辅助函数和测试注入入口。
- 模块一。完成 kern/process/proc.c 的 function1-1、1-2、1-3。覆盖新进程初始化、页表切换、文件表继承和失败清理。
- 模块二。完成 kern/fs/sfs/sfs_inode.c 的 function2。验证文件增长、整块和非对齐读写、短读、EOF。
- 模块三。完成 kern/process/proc.c 的 function3。验证 sh、hello、exit、forktest、yield、带参程序和无效 ELF。五处 lab8 注释均保留并填入学号。
- Challenge 1 和 2。按题意提交概要设计、C 结构体、接口语义、互斥方案和预期测试。两题不要求实现系统调用，设计与运行结果分开记录。
- 报告。第二至四节给出五个任务的规格和提示词，第五节记录现场输出和排错，第六、七节分析扩展，第八节对照原理。

### 整体执行顺序

kern_init 先准备物理内存、异常入口、虚拟内存和调度器。本次包的 kern/init/init.c 先调用 proc_init 创建 idle 和 init，再调用 ide_init、fs_init 完成设备和文件系统初始化。直到开中断并进入 cpu_idle，init 才有机会运行。所以创建线程和执行线程要分开看。

init_main 通过 vfs_set_bootfs 选定 disk0 根目录。user_main 调用 KERNEL_EXECVE(sh)，由 kernel_execve 准备陷阱帧，再经 do_execve、load_icode 装入程序。forkrets 复用陷阱返回路径，sret 进入用户态。运行中的 sh 读入命令，fork 出子进程执行新程序，父进程在 waitpid 等待。

用户读文件时，sysfile_read 负责系统调用缓冲和用户地址检查，file_read 从文件描述符找到打开文件及偏移，经 VFS 的操作表进入 sfs_read。sfs_io 持有 inode 锁，sfs_io_nolock 分块传输，底层访问 disk0。终端也使用文件接口，stdin: 和 stdout: 走设备操作表。时钟中断轮询 cons_getc，把字符送到 dev_stdin_write 并唤醒读者。

## 二、模块一 进程文件表和地址空间

### 任务 1-1 初始化 alloc_proc

规格。新分配的进程控制块不能包含不确定的文件表指针。普通进程和 idle 的文件表创建位置不同。

完整提示词：请在课程 Lab8 的 kern/process/proc.c 中恢复 Lab4 到 Lab6 的 alloc_proc，检查 kmalloc 返回值，显式清理控制块并初始化状态、PID、启动根表、链表和调度字段。保留 lab8 function1-1 标记并填入 2413982。新增部分只设 proc->filesp = NULL，不在 alloc_proc 创建文件表。让 proc_init 为 idle 创建文件表并增加引用，其他子进程等待 copy_files。说明失败时谁负责回收。

我们先清零，再设 PROC_UNINIT、负 PID 和默认页表，初始化队列节点。filesp 为空表示还没有获得表的引用。idle 是进程树起点，必须先取得一份有效表，之后创建的 init 才有来源。分配失败时 alloc_proc 返回空，后续步骤不应访问它。

### 任务 1-2 进程切换 proc_run

规格。若目标就是 current 则直接返回。切换时 current、satp 和目标执行现场必须一致。

完整提示词：请在 proc_run 保留 lab8 function1-2 标记并填入 2413982，沿用 Lab4 的 switch_to。对同一进程直接返回。用 local_intr_save 保存和关闭中断，保存 prev，更新 current，以目标 pgdir 的物理地址调用 lsatp，接着 flush_tlb，再 switch_to 两份 context。原进程恢复后用 local_intr_restore 还原先前中断状态。不要把内核虚拟地址直接写进 satp。

我们把写入和刷新集中在 use_pgdir。lsatp 组合 Sv39 模式和物理页号。TLB 缓存近来的地址翻译，在没有用不同地址空间标识隔离缓存时，切表后必须使旧翻译失效。例如父子各自的栈顶虚拟地址相同，物理页可以不同。只换寄存器就可能访问另一方的栈。文件表由 current->filesp 查到，不由 TLB 缓存。系统调用必须同时用到调用者自己的描述符表和用户缓冲区映射。

### 任务 1-3 创建 do_fork

规格。文件表成功复制后再复制地址空间。任何失败分支只释放已经得到的资源。

完整提示词：请恢复 do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)，保留 lab8 function1-3 标记并填入 2413982。保留框架 copy_files、put_files 与已有 copy_mm。检查进程数，分配 PCB、内核栈，先 copy_files 后 copy_mm。若 copy_files 出错只清栈和 PCB，若 copy_mm 出错先 put_files。成功后 copy_thread，在关中断区分配 PID、登记散列表和家族关系、唤醒，父进程得到子 PID，子进程返回零。退出时释放文件表，解释 CLONE_FS 两条路径。

设置 CLONE_FS 时共用一张 files_struct，增加表引用。普通 fork 调用 files_create 和 dup_files，分别保存文件槽。kern/fs/file.c 的 fd_array_dup 复制 pos 和可读写标记并增加 inode 引用及打开计数。因此这里父子最初偏移相同，后续各自移动，和常见 UNIX 共享打开文件描述的语义有区别。put_files 只在表引用降为零时销毁表。do_exit 释放表后再进入僵尸状态，父进程 wait 回收内核栈和控制块。

## 三、模块二 SFS 文件读写

规格。偏移和长度以字节计，块映射以逻辑块号计。成功返回零，失败返回错误码，两条路径都要报告实际完成长度。

完整提示词：请在 kern/fs/sfs/sfs_inode.c 的 lab8 function2 标记后写出完整的 static int sfs_io_nolock(struct sfs_fs *sfs, struct sfs_inode *sin, void *buf, off_t offset, size_t *alenp, bool write)，学号 2411080。声明 din、endpos、blkoff、缓冲与整块函数指针、返回值及实际长度。拒绝负偏移和非法范围，先限长防止溢出，处理零长度与 EOF。每段先通过 sfs_bmap_load_nolock 映射，非对齐首尾用 sfs_rbuf 或 sfs_wbuf，中间整块用 sfs_rblock 或 sfs_wblock。错误跳到 out，保留已完成字节，只按写成功的新终点扩展 size 和 dirty。不要重锁 inode，不改上层 iobuf 或包装函数。

我们用一个循环判断每次可以处理多少字节。当前偏移除以 4096 得到逻辑块号，取余得到块内偏移。传输量取本块剩余空间和请求余量中的较小值。只有一次正好处理 4096 字节时才走整块操作。每轮先映射再传输，不能假设相邻逻辑块必然在磁盘上连续。

举例，在偏移 4093 写 4200 字节，按整个区间看，块 0 末尾占 3 字节，块 1 占 4096 字节，块 2 开头占 101 字节，终点为 8293。实际上 sysfile_write 会先按 4096 字节缓冲拆请求，所以底层可能分两次收到这段区间。测试还从 0 开始写 9000 字节，覆盖两个完整块和 808 字节尾块。

读写共用偏移换算和出错收尾，只换操作函数及长度上限。读以文件长度为界，读到 EOF 后返回零字节。写先限制到 SFS_MAX_FILE_SIZE，写入成功才累计 done。若第二次映射失败，第一次已经完成的部分仍然有效。out 回填实际长度，外层按该值推进 iobuf。覆盖原有数据不缩短文件。本实现不在该函数里跳过多块创建稀疏文件。

## 四、模块三 从 ELF 到用户态

规格。装载器从已打开的文件读取程序，区分磁盘内容与内存长度。失败时释放新映像，成功时建立用户态入口。

完整提示词：请在 lab8 function3 标记处填入 2413715，完整实现 static int load_icode(int fd, int argc, char **kargv)。保留 load_icode_read，按文件大小检查 ELF64 小端 RISC-V 头、程序头表范围和可执行入口。用 mm_create、setup_pgdir 创建地址空间，遍历 PT_LOAD，检查 p_filesz 不超过 p_memsz，限制用户地址范围。按 R、W、X 设置 VMA 和 PTE 权限，按页分配、清零、读取页与文件段的交集。建立 USTACKTOP 以下 USTACKSIZE 的栈，把字符串、空指针结尾的 argv、argc 入栈并按 16 字节对齐。提交 mm、页表并刷新，配置 trapframe 的 epc、sp、a0、a1、SPP 和 SPIE。读取、映射或分配失败按层释放。补齐 do_execve 和用户系统调用衔接，成功时不要以系统调用返回值覆盖 argc，失败恢复旧程序。

### 文件与页的对应关系

do_execve 先把参数复制到内核并打开文件，再暂时切回内核地址空间。这样 load_icode_read 通过 sysfile_seek 和 sysfile_read 读到的内核缓冲区能按内核地址检查。我们保留旧 mm 的引用，直到成功才释放。失败时恢复旧页表，临时文件描述符和内核参数都会回收。

ELF 头告诉我们入口地址和程序头表的位置。我们只处理可装载段。VMA 描述哪段虚拟地址具有什么访问权限，页表项给出实际映射。写页同时允许读，避免 RISC-V 中只写不读的非法权限组合。栈可读写、不可执行。

对每页先清零，再把需要读的起点取为页首与段首的较大值，终点取为页尾边界与文件数据末尾的较小值。起点小于终点才读，文件偏移为 p_offset 加起点减段首。p_memsz 超出 p_filesz 的区域保持零，即 BSS。装载器检查入口位于可执行段，避免跳进数据区。

### 参数、返回和清理

本实验预映射 256 张 4 KiB 栈页。字符串从栈顶向下复制，下面排 argv 指针数组和 argc，栈指针对齐到 16 字节。用户入口通过 a0 取得数量，a1 取得指针数组。执行 fscheck alpha beta 时 argc 为 3，argv[3] 为空。更新页表后用 fence.i 同步取指。epc 指向入口，SPP 清零使 sret 返回用户态，SPIE 置位。内核首次启动走 forkrets，用户 exec 成功沿原陷阱返回路径使用新现场。

未建立根页表时只销毁 mm；已建立映射后失败则 exit_mmap、put_pgdir、mm_destroy 依次释放。失败不会安装半成品。课程程序使用静态 ELF，本实验未实现动态链接器。

## 五、测试结果、证据和排错

### 复现步骤

在虚拟机执行 cd ~/os/lab8 和 export PATH="$HOME/riscv-elf-toolchains/bin:$PATH"。运行 make clean、make -j6、make qemu。看到美元提示符后逐条输入 hello、exit、fscheck alpha beta。按 Ctrl+A，松开后按 x 离开模拟器。在 Ubuntu 终端单独执行 make grade。

```text
vfs: mount disk0.
kernel_execve: pid = 2, name = "sh".
user sh is running!!!
$ hello
Hello world!!.
I am process 3.
hello pass.
$ exit
I am the parent. Forking the child...
I am parent, fork a child pid 5
I am the parent, waiting now..
I am the child.
waitpid 5 ok.
exit pass.
$ fscheck alpha beta
fscheck PASS: argv bss 9000 bytes cross-block EOF fork fd
```

这里的 exit 是磁盘上的测试程序。它验证子进程退出及父进程等待，完成后仍回到 sh。fscheck 使用镜像内预置的 scratch，不修改其他程序。它检查两项参数、静态数组初值、零长度写、写后文件大小、非对齐覆盖、逐字节回读、EOF、子进程继承描述符及退出码 37。子进程关闭自己的描述符后父进程仍能读取。

我们接着把数据文件 scratch 当程序执行，得到 error: -8 - invalid elf file。随后 hello 和 fscheck alpha beta 再次通过。这证明异常输入被拒绝且 Shell 仍可继续，无法单凭这一现象证明所有分配失败分支均无泄漏。

### 课程评分

```text
sh execve                         OK   10
user sh                           OK   10
SFS read path                     OK   25
load_icode / sh runs hello        OK   15
fork / wait / file table          OK   20
yield / scheduler                 OK   10
no kernel failures                OK   10
Total Score: 100/100
```

以上按评分脚本整理。脚本在临时副本中注入 208 字节 canary 校验，并经标准输入依次运行 hello、exit、forktest、yield。forktest 创建并等待 32 个子进程。评分输出中出现 Killed，脚本对模拟器与调试器设置限时并结束后台进程，七项检查均为 OK。写入和无效 ELF 由我们另测。未注入真实磁盘故障，也未单独压测 CLONE_FS 并发共享。

### 集成时遇到的问题

第一次构建发现用户 waitpid 传入 int 指针，sys_wait 却声明为 64 位整数指针。我们按内核返回的 int 统一声明。用户调用原有封装固定读取五个变参，存在读取未提供参数和用 32 位指令截断指针的问题，改用 RV64 寄存器显式传递三项以内的参数。成功 exec 时保留新帧的 a0。

另一次编译在 swapfs.c 报 swap_offset 未声明。我们补回槽号提取和边界检查，该预留模块不代表已实现页面置换。脚本统一使用 LF，启动参数与本机 OpenSBI 配合使用 -kernel，测试断言和评分标准未改动。课程 testbss.c 的越界测试和 mksfs 的宏重定义仍会产生编译告警。

## 六、Challenge 1 UNIX 管道设计

### 规格与提示词

规格。两个文件描述符分别代表读端和写端。字节流有容量上限，读写可阻塞，关闭最后一端不能让对端永远睡眠。

提示词：请参照 Linux 的 pipe(7) 与 fs/pipe.c，为现有 ucore 文件表、VFS 和 Lab7 管程设计匿名管道。给出具体 C 结构体、接口语义、小写入原子性、端点计数、阻塞条件和关闭唤醒。说明 fork、dup、退出和失败回滚。不要求实现系统调用。

### 数据结构和接口

我们用内存中的环形缓冲区作为两端共享的对象。下面的结构为设计草案。约定容量 4096 字节，小写入原子上限也为 4096 字节。两个条件变量分别表示可以读和可以写。

```c
struct pipe_state {
    monitor_t mon;
    unsigned char data[4096];
    size_t head, tail, used;
    unsigned readers, writers;
    unsigned active_ops;
};
struct pipe_end {
    struct pipe_state *shared;
    bool writable;
    unsigned refs;
};
```

pipe(fd) 先校验用户数组并预留两个空槽，再初始化管程和端点，最后一次交付读写描述符。任一步失败都撤销已安装槽、引用和内存。每个方向建立一个匿名 inode，通过它的私有信息定位 pipe_end。read、write、close 经原文件接口分派，seek 返回不支持。fork 和 dup 新增描述符时增加端点 refs，最后一个引用关闭才减少方向计数。共享同一张文件表时只增加表引用，避免重复计算。

### 同步、关闭和测试

读者进管程后，若 used 为零且写者仍存在，就在可读条件上等待。若缓冲已空且无写者，返回零表示 EOF。否则最多取出请求量和 used 中较小的一项，跨尾端时分两段复制，更新 head 和 used，通知写者。

写者若发现无读端，返回拟新增的 E_PIPE 错误。小写入必须等到空间足以装下整段才一次写完，防止多写者交错。大写入可以分批写，已经写过部分数据后对端关闭则返回已写长度。每次更新 tail 和 used 后唤醒读者。无论哪种等待，醒来均重新检查条件。不同写者所需空间不同，释放空间时通知等待写者重新判断，避免只唤醒放不下的大请求。

关闭最后一个写端要通知全部读者；关闭最后一个读端要通知全部写者。可在管程中按本轮等待人数逐个 signal，交接结束时优先归还 next。执行读写前取得对象引用并增加 active_ops，返回时归还。仅当两个方向都关闭且无在途操作才销毁。拿到端点引用后先释放文件表锁再等待，避免阻塞关闭路径。

设计验证计划。空管道先读应睡眠，写入后得到原字节；满管道写者应等到读者腾出空间；两个写者写入小记录不能交叉；复制写端后只关一次不应触发 EOF；最后一个写端关闭后应先读完余量再见 EOF。当前 sh 对管道符明确提示尚未实现，避免使用框架里未初始化的端点数组。

参考资料。Linux 的管道手册说明字节流、阻塞、EOF 与原子写边界，我们借鉴内核源码中区分读写等待和端点状态的做法，缓冲区简化为固定数组。

- https://man7.org/linux/man-pages/man7/pipe.7.html
- https://github.com/torvalds/linux/blob/master/fs/pipe.c

## 七、Challenge 2 UNIX 软链接和硬链接设计

### 规格与提示词

规格。硬链接为同一 inode 增加名字，软链接有自己的 inode 和路径字符串。目录更新必须避免重名、链接数失配和提前回收。

提示词：请结合 Linux 的路径解析和目录锁规则，使用课程 SFS 已有的目录项、nlinks 与 SFS_TYPE_LINK 设计 link、unlink、symlink 和 readlink。给出具体 C 结构体、相对路径处理、循环上限、锁顺序、失败撤销及打开后删除测试。区分本次设计和实际已运行功能。

### 数据结构与接口

```c
struct link_name {
    uint32_t ino;
    char name[SFS_MAX_FNAME_LEN + 1];
};
struct symlink_payload {
    uint32_t len;
    char target[FS_MAX_FPATH_LEN + 1];
};
struct walk_state {
    struct inode *dir;
    unsigned followed;
    bool follow_last;
};
```

link_name 表达已有 sfs_disk_entry 的核心信息，沿用磁盘目录项格式。symlink_payload 是内存临时对象，磁盘只把有效路径字节写入链接 inode 的数据块，长度使用 din->size。walk_state 持有当前目录引用和跟随次数，不写入磁盘。

link(old,new) 查原 inode 与新父目录，检查同一文件系统、目标名不存在、原对象非目录、nlinks 未达上限。创建指向同一 ino 的目录项并增加 nlinks。不复制数据块。跨设备返回 E_XDEV。以 a、b 两个名字为例，初始 nlinks 为 1，创建 b 后变为 2，删除 a 后 b 仍能读原数据。

unlink(path) 删除的是末级目录项，不跟随最后一个软链接。减少对应 nlinks 并标脏。若 nlinks 已为零但仍有打开引用，已有描述符仍可访问。直到最后引用释放才通过回收路径释放数据块和 inode。目录另走受限的删除目录接口。

symlink(target,new) 分配独立的 SFS_TYPE_LINK 节点，先写入路径内容再发布新名字，不增加目标的 nlinks，允许目标暂不存在。readlink(path,buf,n) 不跟随末级链接，返回最多 n 个路径字节，不自动补字符串结束符。

### 路径解析和并发

普通 open 遇到软链接，把目标路径与未解析后缀拼接。绝对目标从根目录重新开始，相对目标从链接所在目录开始。例如 /a/b 指向 ../c，解析 /a/b/x 要继续走 /c/x，与调用者工作目录无关。每次检查拼接长度并累计跟随次数，本方案超过 40 次返回拟新增的 E_LOOP。目标消失会留下悬空链接，readlink 仍可读取原路径。

我们给 SFS 增加文件系统级命名空间互斥锁，统一串行修改目录。进入后按 inode 号从小到大锁住涉及的父目录和目标，重复节点只锁一次。加锁后复查名字和引用，按相反顺序解锁。路径遍历在目录锁内取得下一节点引用后释放旧锁，避免持锁递归跟随软链接。查找与修改使用同一套目录锁。若底层辅助函数会再次加锁，则在已加锁路径使用对应的无锁内部版本。

新建链接失败要撤销目录项、计数和新分配的块。删除失败恢复原目录项及计数。上述互斥和回滚只处理正常运行中的并发与错误，断电恢复还需要日志或其他持久化协议。

设计验证计划。两个线程同时创建同名链接只允许一个成功；跨设备硬链接失败；打开后删掉最后一个名字仍能通过旧描述符读，关闭后回收；删除软链接不改目标；悬空链接、相对链接、双向循环和多级路径分别检查错误与终止条件。

参考资料。我们参考 Linux 的符号链接语义、目录操作锁规则及路径查找实现。课程版采用较粗的串行修改策略，限定为教学场景。

- https://man7.org/linux/man-pages/man7/symlink.7.html
- https://docs.kernel.org/filesystems/directory-locking.html
- https://github.com/torvalds/linux/blob/master/fs/namei.c

## 八、原理对照和实现范围

文件描述符是进程表中的小整数，inode 表示文件对象，目录项将名字关联到 inode。只看一个 fd 数字无法判断它属于哪一个文件。VFS 将通用操作分派给具体文件系统，SFS 再把逻辑块翻译成磁盘块。统一接口降低了应用对具体设备的依赖，设备和普通文件支持的操作仍有区别。

fork 复制执行环境，exec 在原进程内替换映像。进程标识可以不变，执行地址和用户栈则完全改变。虚拟地址空间描述、页表、TLB 分别负责范围与权限、具体翻译和翻译缓存，这三者必须协调更新。

本实验 disk0 来自随内核链接的内存镜像，运行中回读成功不能证明重启后数据持久化。完整操作系统还需要崩溃恢复、日志事务、页缓存一致性、访问控制、动态链接和多核 TLB 失效同步。两项 Challenge 是设计方案，未将其测试计划算入本次 100 分实测结果。
