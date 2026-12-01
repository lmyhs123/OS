# Lab5 实验报告：用户程序

## 一、小组成员与实验目标

我们小组由李珉熠（2413982）、吴宇石（2411080）和赵亚鑫（2413715）组成。我们按代码标记安排复核和答辩：李珉熠负责系统调用与退出控制，吴宇石负责第一个用户程序的装载与进入，赵亚鑫负责 fork、页复制和写时复制。双重 GDB 流程与测试结果由小组一起核对。我们用 AI 辅助分析课程框架、实现、调试和整理报告。

Lab4 能切换内核线程。Lab5 在此基础上加入独立的用户地址空间、从内存装载 ELF、用户态系统调用，以及创建、等待和回收用户进程的完整流程。我们分为四个模块完成必做任务，再检查用户程序的位置、双重 GDB 和写时复制。

## 二、整体执行流程和实验环境

```text
OpenSBI -> kern_entry -> kern_init -> proc_init -> cpu_idle
 -> schedule -> init_main -> kernel_thread(user_main)
 -> kernel_execve -> do_execve -> load_icode
 -> forkrets -> __trapret -> sret -> 用户 _start -> main
 -> ecall -> __alltraps -> trap -> exception_handler -> syscall
 -> __trapret -> sret -> 用户程序继续运行
```

我们使用 Ubuntu 虚拟机内的 RISC-V GCC 15.1.0、QEMU 8.2.2 和 OpenSBI。本机默认单 hart。内核启用 Sv39，内核栈是两页。QEMU 把内核交接地址设为 0x80200000，内核继续使用高地址映射。构建同时产生带符号的内核 ELF、各用户 ELF 与供 QEMU 加载的二进制镜像。实验保留 Lab2 的物理页分配和 Lab4 的调度框架，课程评分要求的物理分配器是 default_pmm_manager，即 First Fit。

## 三、模块一：用户系统调用

### 3.1 需求规格与实现

我们保留课程的寄存器约定。用户执行 ecall 前，a0 是编号，a1～a5 是参数。内核把结果写回陷阱帧的 a0 槽，汇编恢复时交还用户寄存器。编号必须在表内，而且对应项已经注册。无效编号返回 -E_INVAL。参数包含用户指针时，由进程操作层检查地址范围、VMA 权限和实际页表映射。

SAVE_ALL 用 csrrw 交换 sp 和 sscratch。来自用户态时，sscratch 里预先放着内核栈顶，因此能切到内核栈并记录原用户 sp。内核态的 sscratch 为 0，入口继续沿用内核栈。陷阱帧占 36×8=288 字节。RESTORE_ALL 先读 status 和 epc，按 SPP 决定下一次 Trap 所需的 sscratch，写回 sstatus、sepc，再恢复通用寄存器，最后恢复 sp。统一的 sret 随后按 SPP 返回 U 或 S 态。

exception_handler 收到 CAUSE_USER_ECALL（8）先把 epc 加 4。ecall 是固定长度指令，提前推进能让 fork 复制到正确的子进程续跑地址。syscall 通过 current->tf 取编号与参数，进行分发后把结果写入原现场。用户封装用明确的寄存器和固定参数槽，未使用槽清零。这样可以消除原有变参无条件取五项和将 64 位结果写入 int 临时对象的问题。

| 系统调用 | 编号 | 参数与行为 |
| --- | --- | --- |
| exit | 1 | a1 是退出码，转入 do_exit |
| fork | 2 | 复制当前进程，父进程得到子 PID，子进程返回 0 |
| wait | 3 | a1 是 PID，0 表示任一孩子。a2 是可选的退出码指针 |
| exec | 4 | a1～a4 是名称、名称长度、内存中的 ELF 地址和长度 |
| yield | 10 | 标记当前需要重调度 |
| kill | 12 | a1 是目标 PID，设置待退出标志 |
| getpid | 18 | 返回当前 PID |
| putc | 30 | a1 是字符，交给控制台 |
| pgdir | 31 | 输出当前进程的用户页范围和权限 |

### 3.2 实现提示词

> 根据课程 RISC-V 框架补齐用户系统调用处理和 U/S 双向恢复。保持编号、a0 与 a1～a5 约定，先将 ecall 的 epc 加 4，再分发。检查编号与用户指针，说明 sscratch、SPP、SPIE 及最后恢复 sp 的原因。保留课程评分判据。

## 四、模块二：加载第一个用户进程

### 4.1 需求规格与实现

proc_init 先把正在使用的启动栈登记给 PID 0 的 idle，再创建 PID 1 的 init。init_main 创建 user_main 并等待其子进程收尾。此时 user_main 仍是内核线程，随后通过 kernel_execve 把自己变成执行用户程序的进程。exec 仍使用原 PID。

do_execve 对来自用户的名称和 ELF 数据检查内存可访问性，并将 ELF 暂存到内核。load_icode 检查 ELF64、RISC-V 机器类型、程序头范围、段文件大小和虚拟地址区间。对每个可加载段建立 VMA 和用户 PTE，把文件字节复制到页面，其余清零，这包括 BSS。用户栈顶是 0x80000000，栈区保留 1 MiB，实际先映射最上方四页。其余区域保持未映射。

新地址空间成功建立后才切换 satp、清理旧映像并执行 fence.i。若加载失败，我们回收已建的页和页表，原程序仍可收到错误返回。kernel_execve 把用户入口、用户 sp 和 SPP=0 放进栈顶现场，通过 forkrets 跳入共用恢复路径。用户程序从 _start 进入库入口，随后执行 main。

### 4.2 用户程序何时被预先加载

链接阶段已经把各用户 ELF 当作二进制数据放进内核镜像，链接器生成相应起始和大小符号。QEMU 加载内核镜像时，这些 ELF 字节也随镜像进入 RAM。直到 user_main 调用 exec，选中的 ELF 才会按程序头映射到用户地址空间，并真正开始执行。常见系统从文件系统打开可执行文件，按需建立映射，也可能由动态链接器加载共享库。本实验把 ELF 放入镜像，是为了在尚无文件系统的阶段也能启动和检验用户态。

### 4.3 实现提示词

> 保留 idle、init、user_main 的启动关系，按 ELF 程序头装载可加载段，检查所有文件和地址边界，明确 p_filesz 与 p_memsz。先搭好新 mm，成功后切换页表并释放旧 mm。构造可由 sret 恢复的用户上下文，并让 init 等待与回收子进程。

## 五、模块三：fork 和用户地址空间复制

### 5.1 需求规格与实现

do_fork 依次准备 PCB、内核栈、地址空间和子进程现场。资源齐备后，在关本核中断的区域内分配 PID，加入哈希表和父子链，再标为可运行。失败按逆序清理。copy_thread 将完整现场复制到子进程内核栈顶部，a0 设为 0，context.ra 指向 forkret，context.sp 指向保存的陷阱帧。

copy_mm 用 CLONE_VM 判断是否共享同一个 mm。共享时增加 mm 引用。普通 fork 使用新的根页表、逐个 VMA 复制元数据，再由 copy_range 按 4 KiB 页复制实际数据与映射权限。缺失的页保持未映射。父子进程拥有各自的用户页。默认评分使用这条立即复制路径。

### 5.2 实现提示词

> 复用 Lab4 的 PCB 与 switch_to，按 PCB、内核栈、mm、trapframe 的顺序建立子进程。普通 fork 确保父子隔离，CLONE_VM 走引用计数共享。先登记成功后再唤醒。每个失败出口回收已经取得的资源。父返回子 PID，子返回 0。

## 六、模块四：exit、wait、yield 和 kill

do_exit 先改用启动页表，再减少旧 mm 的引用，最后一个引用撤销时回收用户页、下级表、根表及 VMA。当前进程标记为 ZOMBIE，唤醒正在等待孩子的父进程，将孤儿移交 init 并调度出去。当前内核栈仍在使用，退出时会保留给父进程回收。

do_wait 检查目标是否为自己的子进程，也检查退出码地址。子进程尚未退出时，把检查子进程与登记 WT_CHILD 放在同一保护区，并睡眠等待。找到僵尸后，成功写回退出码才把它从哈希和父子链摘除，归还内核栈与 PCB。wakeup_proc 清除 wait_state，避免其他孩子紧接着退出时再次唤醒已经可运行的父进程。

do_yield 设置 need_resched，回用户前由 trap 调用 schedule。do_kill 标记 PF_EXITING，必要时把处于可中断等待的目标唤醒。用户进程在合适的 Trap 返回边界检查该标志并退出。时钟分支设置 need_resched，因此 spin 中始终循环的用户子进程也会让父进程获得执行机会。

> 实现 exit、wait、yield 和 kill 的状态转换。等待条件检查与睡眠登记应一起保护。exit 先切走要释放的页表，保留正在使用的内核栈，交给父进程 wait。kill 在安全边界生效。wake 清等待原因，并测试多个子进程先后退出。

## 七、Challenge：正常写时复制和验证

我们保留默认的立即复制，编译时加入 LAB5_COW 选用写时复制。原本可写的页在 fork 后由父子只读共享，并在 PTE 软件位 8 设置 COW 标志，同时刷新父页表已经缓存的翻译。原本只读的页可以共享，但保持无 COW 标志。CLONE_VM 是共享同一个地址空间，两者语义不同。

| 状态与事件 | 处理及结果 |
| --- | --- |
| 可写私有页发生 fork | 父子各有一个有效映射，清 W、置 COW，数据仍共用 |
| COW 页写入且引用大于 1 | 复制旧页，切换写入方的映射，恢复 W，旧页引用减一 |
| COW 页写入且引用等于 1 | 复用原物理页，清 COW、恢复 W |
| 真正只读页写入或普通非法访问 | 不满足修复条件，由异常处理终止该用户进程 |
| 子进程退出 | 撤销它的引用，最后一个引用撤销后释放物理页 |

resolve_cow 同时检查 VMA 可写、PTE 有效、用户位与 COW 状态。处理成功后保持原 sepc，用 sret 重试原来的写指令。内核代用户写退出码前也先解除相应 COW 映射。运行 cowcheck 时，子进程修改变量后父进程仍读到原值，wait 正确得到退出码，最后父进程可以写回自己独占的页。实测通过，init 内存对账也通过。该实现与测试针对本实验单 hart 和匿名用户页。历史漏洞的复现不在本次提交中。我们用正常的页权限、共享写入和回收场景验证设计。

> 为单 hart 实验添加可选 COW。只对原可写叶项标记 COW。验证页和 VMA 权限，在共享时复制、独占时恢复写权限，并区分真正只读与暂时只读。设计普通父子写入隔离测试和退出后回收验证。

## 八、实测、双重 GDB 与故障记录

### 8.1 整体测试

在 Ubuntu 虚拟机执行 make 和 make grade。课程用户用例与其注入检查均通过，总分 130/130。标准启动的 exit 打印 waitpid 成功、exit pass 和 init check memory pass。另行编译打开 LAB5_COW 的 cowcheck，验证父子写隔离、退出码和单引用恢复。

```text
Total Score: 130/130
exit pass.
init check memory pass.
cowcheck pass: write isolation, wait, and sole owner.
```

### 8.2 双重 GDB 证据

我们在两个终端同时调试。宿主的原生 GDB 控制带调试符号的 QEMU，来宾的 RISC-V GDB 加载内核 ELF 后再加载 hello 的 ELF，通过本机 GDB stub 调试 uCore。用户库和内核都有名为 syscall 的函数，因此用用户 ELF 中的 __lab5_user_ecall 定位实际 ecall，用内核符号定位 trap、syscall 和 __lab5_sret。

| 停点 | 实测结果 |
| --- | --- |
| 用户 ecall | PC=0x800074，a0=18，用户 sp=0x7fffffe0 |
| QEMU riscv_cpu_do_interrupt | exception_index=8，priv 从 0 变 1，sepc=0x800074 |
| 来宾内核 syscall | trapframe 的 epc 已为 0x800078，a0 仍为 18 |
| 来宾 sret / 宿主 helper_sret | sepc=0x800078，a0=2，SPP=0，宿主 priv 从 1 变 0 |
| 第一个返回的用户指令 | PC=0x800078，a0=2，sp 恢复为 0x7fffffe0 |

QEMU 的 TCG 会先翻译来宾指令，再执行生成的操作。我们在 trans_ecall 观察到翻译地址 0x800074，翻译生成异常操作。真正执行时，riscv_cpu_do_interrupt 根据异常来源与委托设置 sepc 和新 PC，并进入 S 态。QEMU 的 trans_sret 生成 helper_sret 调用，后者读取 sepc、依据 SPP 改写权限并恢复中断使能，再把返回地址交给 TCG。Lab2 的地址翻译实验也用到 TCG，内存访问的翻译操作在运行时可能进入软件 TLB 和页表遍历路径。指令翻译和虚拟地址翻译是两种不同工作。

### 8.3 遇到的实际问题与处理

| 现象 | 定位与修复 |
| --- | --- |
| 新版本编译时报陷阱帧字段不匹配 | Lab5 字段改为 tval，按本次框架读故障地址 |
| 多个子进程连续退出时，forktest 触发重复唤醒断言 | 检查 wait_state，发现唤醒后仍残留 WT_CHILD。改为唤醒时清等待原因 |
| divzero 输出 0，评分期望 -1 | GCC 15 将 C 的 1 / zero 优化掉。原题要观察 RISC-V 除零，改用明确的 DIVW，原评分条件保持 |
| 多个 VMA 共用下级表时，清理需要核对全表 | 只有整张中间表失去有效项才释放，保留其他 VMA 仍在使用的页表 |
| 内核堆增长后，仅还小块会留下空闲整页 | SLOB 小块限制在页内合并，实际回收完一整页后交回物理分配器。大块容量按页向上取整 |
| 宿主 helper_sret 用 finish 时回到了 TCG 调度环 | 保留宿主断点并在 helper 内切换完成后的 return retpc 设一次性停点，读到 priv=0 |

我们先通过 AI 理清 frame、寄存器与源码层次，再用原始日志确认推断。一次调试中，来宾在等待下一断点，宿主实际上先停在了 QEMU 异常处理入口。我们据此把手册编排成明确的 A、B 交替顺序。现场命令和每条说明独立放在答辩手册中，证据日志在虚拟机的 Lab5 evidence 目录。

## 九、与操作系统原理的对应与实验边界

系统调用体现受控的权限切换，内核对用户参数做软件检查，MMU 根据 PTE 守住实际访问权限。进程空间通过 ELF、VMA 和页表组织。fork 复制执行环境，exec 改换运行映像，exit 与 wait 分两阶段回收。COW 把页复制成本推迟到需要写入的时候。

本实验的用户程序来自内嵌静态 ELF，仍未进入文件系统装载、动态链接、完整按需分页、用户信号、多核同步或真实系统的多样调度策略。课程通过与单机调试记录证明列出的场景已经实测。

课程参考：[Lab5 练习](http://oslab.mobisys.top/lab2026/_book/lab5/lab5_2_1_exercises.html)、[双重 GDB 分支任务](http://oslab.mobisys.top/lab2026/_book/lab5/lab5_4_gdb_ecall.html)、[实验报告要求](http://oslab.mobisys.top/lab2026/_book/lab5/lab5_5_lab_requirement.html)。
