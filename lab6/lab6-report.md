# 操作系统 Lab6 实验报告 · 进程调度

## 实验基本信息与小组分工

我们在 RISC-V 64 位单核 QEMU 上，以课程网站的 lab6_new 为起点，把前序实验的内存、陷阱和进程管理接入调度框架。我们的目标是让同一批用户进程在不同规则下运行，并用实际工作量解释谁分到了更多 CPU 时间。

沿用小组的模块分工，李珉熠（组长，2413982）对应进程初始化、时钟与统一调度，吴宇石（2411080）对应 RR 和队列，赵亚鑫（2413715）对应 Stride 和权重验证。代码中的学号标识模块归属。我们借助 AI 辅助生成实现、注释、测试和报告初稿，以下提示词按实际约束整理，便于复现。实测数据取自本次 Ubuntu 虚拟机。

## 一、从用户进程到调度器

### 1.1 框架怎样接入

Lab5 的 schedule 从全局 proc_list 的当前位置向后查找可运行进程。这个表也登记睡眠、僵尸等进程，没有独立的运行队列。Lab6 保留全局登记表，另用 run_queue 组织正在等 CPU 的进程。只沿用旧的 wakeup_proc 改状态，会出现进程已经就绪、队列却找不到它的情况。

kern/schedule/sched.h 中的 run_list 是链表哨兵，lab6_run_pool 指向斜堆根，proc_num 统计等待数量，max_time_slice 给出时间片上限。RR 用链表保持先后，Stride 用斜堆找最小累计值。每个进程在对应结构里有自己的节点，一次运行选一种策略。正在运行的进程已经出队，仍可处于 PROC_RUNNABLE。

sched_class 将五个操作放在一张函数表里。init 在启动时建空队，enqueue 在唤醒或让出 CPU 后收下可运行者，pick_next 选出候选者，dequeue 将其摘下，proc_tick 处理一次时钟。函数指针保存这些操作的入口，框架只需传队列和进程。增加算法时实现同一套接口，在 default_sched.h 声明、sched_init 绑定并给 Makefile 增加选择项即可。

### 1.2 启动和一次完整调度

kern/init/init.c 的 kern_init 完成物理内存、中断入口和虚拟内存初始化后，依次调用 sched_init、proc_init、clock_init、intr_enable、cpu_idle。sched_init 初始化定时器链表，按编译选项选函数表，关联静态队列，设上限并调用 init。选择 rr 时绑定 default_sched_class，本次提交默认选择 stride_sched_class。proc_init 建立 idle 和 init，idle 首次主动请求调度。

```text
clock interrupt -> __alltraps -> trap -> interrupt_handler
  -> clock_set_next_event -> ticks++ -> sched_class_proc_tick
     -> idle: need_resched = 1
     -> other: proc_tick -> slice exhausted? request reschedule
  -> trap returning to user mode, after exit check
     -> no request: restore registers -> sret
     -> request: schedule
        -> save interrupt state -> clear request
        -> enqueue current if runnable and not idle
        -> pick_next -> dequeue selected, or fall back to idle
        -> runs++ -> different? proc_run -> switch_to
        -> resume a saved execution path -> restore interrupt state
```

need_resched 记录请求。来自内核态的时钟中断不在这条返回路径强行换人。阻塞等待和退出也能直接调用 schedule。wakeup_proc 在关本核中断期间清等待原因并把非当前的就绪者入队。schedule 在相同保护下修改队列，只有换人时才切换页表与寄存器。被切走的进程将来恢复时才从自己原先的 switch_to 调用返回。

### 1.3 准备工作的规格和提示词

我们把验收条件定为新进程未入队、时钟持续触发、调度决策只经过统一接口。沿用 Lab2 至 Lab5 的物理页分配、页表、地址空间复制、陷阱保存恢复、系统调用、创建和回收逻辑，保留本次新增的取时间和设置权重接口。

**前序衔接提示词**　以课程 Lab6 压缩包为基准，按旧实验标记移入本组已完成的页分配、虚拟内存、上下文切换、陷阱和用户进程代码。对照新头文件检查原型和地址常量，保留 Lab6 的调度字段与系统调用表。把 schedule 改为关中断、清请求、按状态回队、选人、出队、空队回退 idle、更新运行次数和按需切换。不得让睡眠、僵尸、idle 进入普通队列。恢复原中断状态，用 priority 检验父子进程退出和内存回收。

**功能 1-1 提示词**　在 kern/process/proc.c 的 alloc_proc 成功分配并保留原字段初始化后，将 rq 置空，用 list_init 初始化 run_link，用 skew_heap_init 初始化 lab6_run_pool，time_slice 和 lab6_stride 置零，lab6_priority 置一。分配失败返回空，不在此处入队，保留学号注释。

**功能 1-2 提示词**　修改 interrupt_handler，保留其他中断。IRQ_S_TIMER 分支先预约下一次中断，再递增 ticks，current 有效时调用 sched_class_proc_tick。不要写死算法、直接切换或在固定节拍停止内核。验证从用户态返回时按 need_resched 调度。

## 二、时间片轮转 RR

### 2.1 规格与完整提示词

在 kern/schedule/default_sched.c 按 sched.h 实现 RR_init、RR_enqueue、RR_dequeue、RR_pick_next、RR_proc_tick，导出名为 RR_scheduler 的 default_sched_class。空队哨兵自环，计数为零，上限 MAX_TIME_SLICE。入队断言未挂链，插到队尾，保留合法余量，耗尽或越界才重领。出队校验所属队列，摘除并重置节点，维护 rq 和计数。选人只读队首，空队返回 NULL。时钟只在余量为正时减一，到零置请求。禁止直接切换。用课程注入测试和五个不同权重的忙循环检查。

### 2.2 从链表到运行现象

list_add_before 把节点放在哨兵之前，等价于排到末尾。list_next 取哨兵后一个节点，le2proc 根据 run_link 在结构体内的偏移还原进程地址。list_del_init 同时修补前后链接并让节点重新自环。把选择和摘除分开，可以避免框架再次删除同一节点。队列为空时先判空，防止把哨兵当进程。

本机时钟频率 10 MHz，每次间隔 100000 个计数，约 10 毫秒。时间片 5 个节拍约 50 毫秒。三个持续就绪的进程按 A、B、C 循环。缩短时间片能降低首次等待，但更频繁地保存现场、换页表。拉长时间片可降低切换占比，交互进程可能等得更久。RR 简单且同等对待持续竞争者，不区分任务轻重。

### 2.3 扩展思考

支持优先级时我们会给提示词追加以下要求。为不同优先级分别维护先进先出队列，同级轮转，高级优先，等待过久则提升一级，选中后恢复原级。验证同级顺序、低级长期进展和空队回退。

本实现只有一份当前进程和队列，关闭本核中断不能阻止另一核并发修改。多核版还需指定每核 current、idle 和运行队列，使用自旋锁保护入队与状态变更，跨核迁移按核号固定加锁顺序，增加负载均衡和跨核唤醒，测试同一进程不在两核运行。

## 三、Stride 加权调度

### 3.1 规格与完整提示词

在 kern/schedule/default_sched_stride.c 实现 proc_stride_comp_f 和 stride 的 init、enqueue、dequeue、pick_next、proc_tick，导出名为 stride_scheduler 的 stride_sched_class。以进程内嵌斜堆节点组织最小堆，比较无符号差的最高位，返回负一、零或一。BIG_STRIDE 取 0x7fffffff，零权重按一处理，步长至少一。每次取最小者并累加常数除以权重，随后由框架立即摘根。插删必须接收新根，维护归属、计数、时间片和节点。空队返回 NULL，节拍到期只标记。用回绕、零权重、长期计数及 priority 验证，保留 RR 并默认启用 Stride。

### 3.2 数据结构、边界与比例推导

每个进程的 lab6_stride 是累计值，每次增加的量才是步长。斜堆合并时把较小的根留在上面，递归合并子树并交换左右分支。插入等于合并单节点，删除根等于合并两棵子树。选中进程后先增加累计值，框架必须紧接着删除该根，不能连续调用两次 pick_next 当作查询。

当旧值为 0xfffffff0、新值为 0x10 时，旧值减新值按 32 位回绕得 0xffffffe0，最高位为一，旧值排前。比较成立的前提是有效差距小于半个计数环。长期休眠后再加入、极端权重和整数截断会影响公平性，当前实现没有针对长睡眠重设基线。

设进程权重为 w，获得 n 个完整时间片，每次累加约 B/w，累计约为 nB/w。总选最小者会让落后者追上，在同时持续就绪、每片等长且忽略取整时，各进程 n/w 接近相同，所以次数接近权重之比。若主动提前让出，按选中次数记账与实际运行时间可能不同。

## 四、评分和运行证据

### 4.1 编译与评分

在项目目录使用 RISC-V 交叉工具链。我们分别运行 make grade SCHED=rr 与 make grade SCHED=stride，均为 60/60。下面保留 Stride 一次运行的输出顺序。

```text
lab6 injection complete
priority:                (3.3s)
  -check result:                               -RR Scheduler:                             OK
  -Stride Scheduler:                         OK
OK
  -check output:                             OK
Total Score: 60/60
```

tools/inject.py 在临时副本的 sched_init 末尾调用两组测试。两类接口各 10 分，用户进程输出与正常结束 30 分，启动输出 10 分。两项 OK 说明各自的模拟队列测试都通过，实际运行策略看 sched class。评分脚本未判断工作量比例。

### 4.2 同一程序的短窗口与长窗口

user/priority.c 的父进程设置权重 6，创建五个子进程后等待。孩子各自设置权重 1 到 5，做相同循环，每 4000 次查一次系统时间，超过阈值后用退出码交回 acc。父进程按创建顺序回收，除以第一个计数并四舍五入。acc 是工作量近似值，时间阈值从系统计时起点算起。

```sh
make clean
make qemu SCHED=rr DURATION=20000
# Exit QEMU with Ctrl+A, then X.
make qemu SCHED=stride DURATION=20000
```

按权重从 1 到 5 列出本次测量值。原程序保留 2000 毫秒默认阈值，DURATION 只用于延长对照实验。

```text
RR     20 s   10848000 10856000 10836000 10788000 10908000
Stride 20 s    3860000  7444000 11044000 14680000 18184000
Stride  2 s     536000   816000  1064000  1380000  1652000
```

RR 长窗口归一化为 1、1、1、1、1，Stride 长窗口约为 1、1.93、2.86、3.80、4.71，取整为 1、2、3、4、5。短窗口只有约 40 个完整时间片，孩子首次被选中时尚未执行设置权重的系统调用，加上结束采样误差，本次为 1、2、2、3、3。两种策略均输出 init check memory pass。我们用独立队列连续选择 600 次，权重 1、2、3 分别选中 100、200、300 次，回绕和零权重断言通过。

## 五、扩展实验

### 5.1 Challenge 1 与 Challenge 2

FIFO 按入队先后执行到阻塞、主动让出或结束。SJF 选预计执行时间最短者，同长按到达顺序，未知长度排在已知之后，后续可用上一段消耗的节拍估计。两者都不因时间片到期强制抢占。简化 CFS 每节拍按权重倒数增加虚拟运行时间，再扫描链表找最小者。我们实现了加权记账和选择，没有实现 Linux 的红黑树、唤醒补偿与多核负载均衡。

### 5.2 同样的输入下量化比较

运行 make qemu BENCH=1。kern/schedule/sched_bench.c 在独立队列调用真实策略接口，模拟三个同时到达、同权重且执行长度已知的任务。用首次运行时刻之和表示响应总量，用结束时刻之和表示周转总量，单位为节拍。换人次数不含首次启动和连续选中自己。这里不计真实切换耗时。

```text
               [12,2,4]                 [6,6,6]
Policy     response finish switches  response finish switches
FIFO          26      44      2         18      36      2
SJF            8      26      2         18      36      2
RR            12      36      3         15      51      5
Stride        10      28      2         15      51      4
CFS_simple     3      33     10          3      51     17
```

第一组 FIFO 的结束时刻为 12、14、18，SJF 为 2、6、18。短任务先跑降低平均周转，持续有短任务时长任务可能饥饿。第二组等长时两者相同，批处理可优先考虑简单的 FIFO。RR 适合同级交互，Stride 适合按权重共享，简化 CFS 首次响应快、换人频繁。相同累计值的斜堆节点不保证先进先出。

真实 priority 在 FIFO 和 SJF 下都出现 1、0、0、0、0。首次运行没有长度历史，第一个孩子跑到全局截止点，其他孩子只完成首批 4000 次便退出，取整显示零。固定工作量的独立队列更适合比较周转时间。

## 六、调试记录与原理对应

移入旧代码后，编译器先报告 current 未声明。我们显式包含 proc.h，统一物理内存边界常量、free_area 的链接属性和内核堆地址类型。针对本机 OpenSBI，我们在 Makefile 和实际使用的 tools/grade.sh 把仅写入地址的 loader 改为 -kernel 传镜像，评分断言、分值和匹配规则保持原样。

第一次评分为 30/60。两个接口测试通过，日志却在 100 ticks 打印 End of Test 并触发 panic。旧的调试分支约一秒就停止，用户测试至少要两秒。我们去掉固定节拍终止条件，保留预约、计数和调度通知，重跑后能正常回收。切换策略时还让构建系统重编译策略选择和测试时长对应的目标，避免沿用旧参数。

教材的就绪、运行和阻塞状态在本实验中由进程状态、current、队列归属共同表示。抢占依赖硬件时钟和内核返回路径，调度策略决定谁先跑，上下文切换负责恢复它。理论公平性常假设等长时间片与稳定负载，本实验还能观察到启动、等待和计数取整的影响。多核亲和性、实时截止期保证、优先级反转与优先级继承没有在本次框架中实现。

参考资料为[课程练习](http://oslab.mobisys.top/lab2026/_book/lab6/lab6_2_1_exercises.html)、[实验报告要求](http://oslab.mobisys.top/lab2026/_book/lab6/lab6_5_labs_requirement.html)和[课程源码](http://oslab.mobisys.top/lab2026/lab6.zip)。
