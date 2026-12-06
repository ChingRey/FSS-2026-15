# 实验五　用户进程与系统调用

## 实验基本信息

| 项目 | 内容 |
| --- | --- |
| 实验名称 | Lab 5 用户进程与系统调用 |
| 报告整理日期 | 2026-12-06 |
| 小组成员 | 2512885 李树青、2513387 胡博延、2513097 杨永琛 |

### 小组分工

以下分工参考 Lab 4 各成员负责的模块拟定。

| 成员 | 实验与验证 | 报告撰写 |
| --- | --- | --- |
| 2512885 李树青 | 负责练习三的地址空间复制和 COW 扩展，验证父子写隔离与物理页回收 | 撰写练习三的内存复制部分、COW 状态表和相关验证结果 |
| 2513387 胡博延 | 负责练习二的 ELF 装载、首个用户进程启动与 wait 回收，负责练习三的 PCB 和子进程现场准备 | 撰写实验整体逻辑、练习二及练习三的进程创建部分 |
| 2513097 杨永琛 | 负责练习一的系统调用分发、练习四的进程控制，并跟踪 ecall 与 sret | 撰写练习一、练习四及 GDB 调试记录，汇总课程评分结果 |

三人共同完成接口联调、默认模式回归测试和报告审阅。

## 一、实验目的

1. 理解 RISC-V 用户进程如何通过 `ecall` 请求内核服务，并由 `sret` 返回。
2. 实现用户 ELF 的装载、执行、复制、退出和回收，跟踪地址空间与进程状态在各阶段的变化。
3. 实现可选的写时复制，用用户程序和 GDB 验证进程隔离、资源回收和特权级切换。

## 二、实验环境

| 项目 | 环境 |
| --- | --- |
| 实验代码 | RISC-V uCore，Sv39 页表，QEMU `virt` 单核实验环境 |
| 构建与测试 | Linux/WSL、RISC-V 交叉工具链、GNU Make、QEMU |
| 调试 | 客体 GDB 连接 QEMU 远程调试端口。调试记录采用 QEMU 4.1.1 |
| AI 编程工具及底层模型 | 各成员的工具与模型版本待补录。已有记录包含 AI 辅助核对 ELF 符号地址与 QEMU 执行路径 |

## 三、实验整体逻辑分析

Lab 4 已经能建立页表映射、创建内核线程和切换执行流。Lab 5 在此基础上给用户程序建立独立的地址空间，并由内核管理进入用户态、处理请求和最终回收资源的过程。

```text
initproc → 创建过渡内核线程 → 装载用户 ELF → sret 进入 U 态
                                             ↓
用户程序执行 ecall → 保存 trapframe → 分发内核服务 → 恢复现场并返回
                                             ↓
                      fork 创建子进程 → exit 进入僵尸态 → wait 回收
```

系统调用约定先确定用户态如何向内核传递参数和接收结果。首个用户进程的装载使这条路径可以实际运行。随后，`fork` 将单个执行流扩展为具有父子关系的进程，`exit`、`wait`、`yield` 与 `kill` 补齐进程运行和退出时的状态转换。COW 在已有复制路径上调整物理页的分配时机，仍须保持普通 `fork` 的父子写隔离。

#### 从前几次实验迁入代码

开始做练习一之前，先迁入 Lab 2 的 First-Fit 和物理内存初始化、Lab 3 的异常入口和时钟、Lab 4 的页表操作、内核线程和调度。当时保留 Lab 4 的 `init_main` 作为编译基线，并把原来的计数关机改为通过时钟请求重新调度。Lab 3 的汇编原先面向内核态执行，因此这一步也重新处理了 `sscratch` 和栈指针。返回 U 态前写入内核栈顶，返回 S 态前清零，最后恢复 `sp`。WSL 中迁入及调整的 7 个目标文件率先通过交叉编译，整套构建随后在仍缺 9 个 `sys_*` 实现的分发表处停下。这个结果明确了下一步要先补练习一的系统调用入口和分发。

## 四、实验内容与实现

### 练习一　用户态系统调用功能

涉及 `exception_handler`、`syscall` 和 `sys_exit`、`sys_fork`、`sys_wait`、`sys_exec`、`sys_yield`、`sys_kill`、`sys_getpid`、`sys_putc`、`sys_pgdir`，对应 `kern/trap/trap.c` 与 `kern/syscall/syscall.c`。

用户库把系统调用号放入 `a0`，把最多五个参数放入 `a1`–`a5`。内核识别来自 U 态的 `ecall` 后将保存的 `epc` 加 4，使普通系统调用从下一条指令继续。分发表检查调用号范围及表项，有效请求交给具体服务处理，非法调用返回 `-E_INVAL`。返回值写入 trapframe 的 `a0`。例如 `getpid()` 从 `current->pid` 取值，`wait` 则在写退出码时检查目标缓冲区。

**实现迭代。** 评分初次在进程控制测试提前终止。对照注入测试检查错误码后，在系统调用入口对 PID 做范围检查，非法 PID 返回 `-E_BAD_PROC`，同时让非法退出码地址走地址校验路径。入口使用完整的寄存器参数校验范围，再转换为内核 PID 类型。

#### 最终提示词

**[PROMPT]**

完成用户态系统调用功能，把用户程序通过 `ecall` 发起的请求接入内核，再把内核的处理结果写回到用户态寄存器中。比如用户程序调用 `getpid()` 时，内核要认出这次是查询进程号，把当前进程的 PID 返回给用户程序。请修改 `kern/trap/trap.c` 和 `kern/syscall/syscall.c`，补齐异常入口、系统调用分发和各项内核服务的接口。

**[RELY]**

- `libs/unistd.h` 的系统调用号和 `user/libs/syscall.c` 的参数约定。
- `current->tf`、`trapframe`、`pushregs` 和 `CAUSE_USER_ECALL`，用于识别异常并读取保存的寄存器。
- `do_exit`、`do_fork`、`do_wait`、`do_execve`、`do_yield`、`do_kill`，以及用于输出的 `cputchar`、用于检查用户地址的 `user_mem_check`、用于排查异常的 `print_trapframe`。

**[GUARANTEE]**

- 在 `kern/trap/trap.c` 更新 `exception_handler` 的用户态系统调用分支。
- 在 `kern/syscall/syscall.c` 实现 `syscall`，补齐 `sys_exit`、`sys_fork`、`sys_wait`、`sys_exec`、`sys_yield`、`sys_kill`、`sys_getpid`、`sys_putc` 和 `sys_pgdir`。

**[SPECIFICATION]**

`a0` 传系统调用号，`a1`–`a5` 传参数。识别到 `CAUSE_USER_ECALL` 时将保存的 `epc` 加 4。分发前检查调用号是否越界或对应空表项，非法调用返回错误。涉及用户指针时，按当前进程的地址空间和读写方向检查合法性。正常返回时把结果写入 trapframe 的 `a0`。用 `hello` 检查输出和进程号，用 `badarg` 检查非法等待地址。

### 练习二　创建并加载第一个用户进程

涉及 `init_main`、`alloc_proc`、`kernel_thread`、`user_main`、`kernel_execve`、`do_execve`、`load_icode` 与 `do_wait`，主要在 `kern/process/proc.c`。

构建阶段先生成用户 ELF，再将其字节嵌入内核。运行阶段由 `init_main` 创建过渡内核线程并执行 `user_main`，默认装入 `hello`，测试构建可选择其他用户程序。`load_icode` 为新地址空间建立映射，按 ELF 装载段权限复制文件内容、清零 BSS 并建立用户栈。新映像准备成功后，`do_execve` 才安装它并释放旧映像，在 trapframe 中写入 ELF 入口与 `USTACKTOP`，将 SPP 清为 0。`kernel_execve` 通过 `enter_user` 把现场放到内核栈顶，再由 `__trapret` 恢复并执行 `sret`。

`do_wait(0, ...)` 可以等待任意子进程，指定 PID 时只搜索对应的子进程。有匹配子进程但尚未退出时，父进程睡眠并在唤醒后重新检查。找到僵尸进程时，先处理退出码写回，再摘除进程并释放 PCB 和内核栈。

**实现迭代。** 对照课程评分的结束条件，在所有用户进程被回收、空闲页检查通过之后，由评分构建调用 `readline(NULL)`，供评分用 GDB 在预期位置停下。

#### 最终提示词

**[PROMPT]**

把系统从“只有内核线程在运行”推进到“第一个用户程序真正开始执行”。请补齐 `kern/process/proc.c` 中从 `init_main` 创建 `user_main`，到装入内核镜像中预先嵌入的用户 ELF，再经异常返回进入 U 态的启动链。用户程序结束后，`init_main` 要能等待并回收用户进程。

**[RELY]**

- `proc_struct`、`mm_struct`、`vma_struct`、`trapframe`、`elfhdr`、`proghdr`，以及选择用户程序的 `KERNEL_EXECVE`、`KERNEL_EXECVE2`。
- `mm_map`、`page_insert`、`pgdir_alloc_page`、`exit_mmap`、`lsatp`、`user_mem_check`、`set_proc_name`、`wakeup_proc` 和 `schedule`。
- `KSTACKSIZE`、`USTACKTOP`、`USTACKSIZE`、`SSTATUS_SPP`、`SSTATUS_SPIE` 和页表权限位。

**[GUARANTEE]**

完善 `init_main`、`alloc_proc`、`kernel_thread`、`do_wait`、`user_main`、`kernel_execve`、`do_execve` 和 `load_icode`。

**[SPECIFICATION]**

`load_icode` 解析 ELF，按段权限装入代码和数据，清零 BSS，建立用户栈，并准备程序入口和用户栈指针。`do_execve` 完成进程映像替换和旧地址空间回收，装载失败要释放本次新建的资源。`kernel_execve` 要把控制流接到异常返回路径，使 `sret` 根据准备好的上下文进入 U 态。`do_wait` 支持等待指定子进程或任意子进程，并与僵尸态回收和睡眠唤醒配合。用 `hello`、`testbss` 和 `exit` 分别检查启动、BSS 和等待回收。

### 练习三　复制用户进程

涉及 `do_fork`、`copy_thread`、`copy_mm`、`dup_mmap` 与 `copy_range`，分布于 `kern/process/proc.c`、`kern/mm/vmm.c` 和 `kern/mm/pmm.c`。

`do_fork` 依次准备 PCB、内核栈、地址空间和子进程 trapframe，成功后才分配 PID、登记进程并置为可运行。默认路径先复制父进程的 VMA，再逐页复制已有映射的物理页内容，沿用原有用户权限。共享地址空间的路径增加 `mm` 引用计数。若创建失败，按已取得的资源回收。父进程通过系统调用返回获得子 PID，子进程的 trapframe 将 `a0` 置为 0，两者从相同的用户指令位置继续执行。

**实现迭代。** `forktest` 成功等待 32 个子进程后，系统仍在空闲页总数检查处失败。检查 SLOB 空闲链表后，补上对整页空闲空间的归还，让 PCB 等小对象占用的页在可回收时返回物理页分配器。初始化进程在记录前后空闲页数量前整理分配器，保留原有计数断言。

#### 最终提示词

**[PROMPT]**

完成用户进程的复制，把父进程的执行环境复制成一个可以独立运行的子进程。普通 `fork()` 要给子进程准备自己的进程控制块、内核栈、trapframe 和用户地址空间。请在 `kern/process/proc.c`、`kern/mm/vmm.c` 和 `kern/mm/pmm.c` 补齐从创建进程到复制内存页的功能。

**[RELY]**

- 创建进程可用 `alloc_proc`、`setup_kstack`、`copy_thread`、`get_pid`、`set_links`、`hash_proc` 和 `wakeup_proc`。
- 复制地址空间可用 `mm_create`、`setup_pgdir`、`lock_mm`、`unlock_mm`、`find_vma`、`get_pte`、`page_insert`、`page2kva`、`pte2page` 和 `alloc_page`。
- 根据 `current`、`proc_list`、进程哈希表、`proc_struct`、`mm_struct`、`vma_struct` 和 `trapframe` 维护进程及内存状态。

**[GUARANTEE]**

实现 `do_fork`、`copy_mm`、`dup_mmap` 和 `copy_range`。

**[SPECIFICATION]**

普通 `fork()` 要复制父进程的合法虚拟内存区间和已映射页，保持区间顺序、页面内容和权限一致。共享地址空间时正确维护引用计数，内核线程也能复用创建流程。子进程准备好后再登记 PID、接入进程树并唤醒。创建失败回收已分配的资源。成功时父进程得到子 PID，子进程返回 0。用 `forktest` 和 `forktree` 检查父子执行和退出回收。

### 练习四　完成其余进程控制系统调用

涉及 `do_exit`、`do_yield` 和 `do_kill`，主要在 `kern/process/proc.c`。

- `exit` 释放进程持有的用户地址空间引用，保存退出码并置为 `PROC_ZOMBIE`。若父进程正在等待则唤醒它，并把遗留子进程交给 `initproc`。之后调度其他进程，PCB 和内核栈保留到 `wait`。
- `yield` 设置 `need_resched`，使内核在适当的调度点重新选择运行进程。
- `kill` 在校验目标进程后设置 `PF_EXITING`，并唤醒处于可中断睡眠的目标，目标由内核的退出检查进入清理路径。

**实现迭代。** 将 PID 边界、等待条件和退出回收顺序一起对照注入测试检查。使用 `exit`、`yield`、`spin` 和 `waitkill` 分别覆盖主动退出、让出 CPU、终止运行进程和中断等待。

#### 最终提示词

**[PROMPT]**

把进程退出、主动让出 CPU 和终止指定进程这三个动作落到内核中。在 `kern/process/proc.c` 完成进程结束时的资源回收和状态切换、主动请求重新调度，以及向指定进程发出退出请求。退出后的资源回收要和练习二的 `do_wait` 接上。

**[RELY]**

- `current`、`schedule`、`wakeup_proc`、`need_resched` 和 `wait_state`，以及 `PF_EXITING`、`PROC_ZOMBIE`、`WT_CHILD`、`WT_INTERRUPTED`。
- `proc_struct`、`mm_struct`、`exit_mmap`、`put_pgdir`、`mm_destroy`，以及等待回收路径中的 `user_mem_check`、`unhash_proc`、`remove_links`。
- `local_intr_save` 和 `local_intr_restore` 用于保护进程状态和父子关系的更新。

**[GUARANTEE]**

实现 `do_exit`、`do_yield` 和 `do_kill`。

**[SPECIFICATION]**

保护 `idleproc` 和 `initproc`。普通进程退出时释放可回收的用户地址空间，记录退出码并进入僵尸态，唤醒正在等待的父进程，将遗留子进程交给 init，随后调度其他进程。内核栈和进程控制块由 `do_wait` 回收。`do_yield` 设置重新调度标记；`do_kill` 标记目标需要退出，并在目标处于可中断睡眠时将其唤醒。用 `exit`、`yield`、`spin` 和 `waitkill` 验证。

### 扩展练习　写时复制

默认构建使用逐页复制。`COW=1` 启用写时复制，利用 Sv39 页表项中的软件位记录可恢复的写权限。复制时可以共享原有物理页，用户写缺页和内核写用户缓冲区都进入同一处理路径。

| 初始状态 | 事件 | 页表与物理页变化 |
| --- | --- | --- |
| 私有可写 | fork | 父子共享，双方清 W 并置 COW，刷新父进程相关 TLB 项 |
| 原生只读 | fork | 共享物理页并保留只读权限 |
| COW，引用大于 1 | 写入 | 写入方分配并复制私有页，恢复 W、清 COW，旧页引用减 1 |
| COW，引用等于 1 | 写入 | 在原物理页上恢复 W、清 COW |
| 共享映射 | 一方退出 | 撤销该方映射并减少引用，引用归零时释放页 |
| COW，需复制 | 分配失败 | 保留旧映射。用户写缺页失败时终止进程，`wait` 写回失败时保留退出结果 |

页表权限修改后刷新 TLB。若 `wait` 直接由内核向用户缓冲区写退出码，写回前也要处理 COW。这样父进程收到退出码时，仍遵守父子地址空间的写隔离。

#### 最终提示词

**[PROMPT]**

在 uCore 中实现可选的 COW 写时复制。父子进程刚创建时先共享原来的物理页。当其中一个进程修改共享页时，由写入引起的缺页异常触发复制，使修改只在写入方可见。交付实现代码、测试用例和说明各种状态转换的设计记录。

**[RELY]**

沿用练习三的 `copy_range`、`get_pte`、`page_insert` 和物理页引用计数，使用 Sv39 页表项的 RSW 软件位、`PTE_W`、`tlb_invalidate`、`CAUSE_STORE_PAGE_FAULT` 和 `copy_to_user`。

**[GUARANTEE]**

补齐 fork 时的 COW 共享处理、写缺页处理和内核写用户缓冲区时的 COW 处理。提供 `user/cow.c` 和设计记录。

**[SPECIFICATION]**

原可写页设为只读并标记为 COW，原本只读的页保持只读。已有多个映射时，写入方取得内容相同的私有页；只剩一个映射时，在原页恢复写权限。页表权限改变后刷新 TLB，引用归零时释放物理页。分配失败时保留旧共享映射，内核写回也要保证父子进程隔离。测试父子分别写入、`wait` 写回退出码和退出后的内存回收，设计记录说明各状态的触发条件和变化。

### 调试分支　追踪 `exit` 测试输出的第一个字符

我们先用默认的 `hello` 做过一次客体 GDB 调试。`getpid` 发请求前，`a0 = 18`。执行 `sret` 后，PC 从原来 `ecall` 的位置 `0x800096` 回到了下一条指令 `0x80009a`，`a0` 变成 PID **2**。客体的往返走通之后，我们照着学长的三终端流程，继续看 QEMU 在宿主侧怎样处理这两条指令。

#### 前几轮为什么停错了

第一轮根据源码行设断点，GDB 显示停在写有 `ecall` 的那一行，`x/i $pc` 的箭头却指着 `sext.w`。对照左右两个终端才发现，左边实际跑的是 `hello`，右边加载的是 `exit` 的 ELF 符号。重新启动时，我们显式选择测试程序，再加载同名 ELF，用反汇编确认箭头确实指向 `ecall`。同一份 `exit` 测试程序里也有不同的系统调用。我们曾停在 `sys_exit` 的 `ecall` 上，退出调用会调度走，原进程没有这次调用的返回停点。要跟完一趟往返，就把断点放到 `sys_putc` 的 `ecall`，并核对 `a0 = 30`。

第二个卡点在中间的宿主 GDB。当时 `make debug` 启动的是 `/usr/local/bin/qemu-system-riscv64`，能运行 uCore，但宿主 GDB 找不到 `riscv_cpu_do_interrupt`，断点显示为 `pending`。我们核对了 QEMU 进程的命令行，改用 D 盘带调试符号的 QEMU 4.1.1，并用 `attach` 附加到本轮的 PID。此后宿主 GDB 成功命中了异常处理函数。

还有一次，右边仍停在用户态的 `ecall`，我们就试着对 `trapentry.S:131` 下断点。GDB 已经解析出了内核地址 `0xffffffffc0200e9c`，却报 `Cannot access memory`。对照当前停点和 QEMU 的调试地址转换过程，发现当时客体仍以 U 态权限访问内存。改成右边先用 `si` 执行 `ecall`，等中间的宿主断点观察完并用 `c` 放行，右边到达 `__alltraps` 后才设内核断点。右边曾经误按 `c`，结果程序一路跑到输出 `hello pass.`，再暂停已经在 `cpu_idle()` 里了。这也让我们记住了两边命令的区别：中间用 `c` 放行 QEMU，右边用 `si` 执行正在观察的那条指令。

#### 最后一轮怎样走通

最后一轮在独立 QEMU 会话中明确运行 `exit` 测试。右边停在 `0x800136` 时，反汇编显示当前位置是 `ecall`，`a0 = 30` 表示请求 `putc`，`a1 = 73` 是字符 **I**。右边执行一次 `si`，中间先停在 `riscv_cpu_do_interrupt`，看到异常原因为 8，对应 U 态发出的 `ecall`。中间继续执行后，右边停在 uCore 的 `__alltraps`，说明执行流已经进入内核。

接着，右边停在 `trapentry.S:131` 的 `sret`，此时 `sepc = 0x80013a`，`a0 = 0`。这个返回地址正好是 `0x800136` 加 4。右边再次单步，中间命中 `helper_sret`，确认客体此时还在 S 态，保存的 `SPP = 0`，接下来要回 U 态。中间再放行，右边读到 `PC = 0x80013a`、`a0 = 0`。这样就把字符 **I** 从用户寄存器送进内核、处理完成后回到下一条用户指令的全过程接了起来。

#### 复现时三个终端各做什么

| 终端 | 操作 |
| --- | --- |
| 左边，启动 QEMU | 在实验目录运行 `make clean`，再运行 `make debug DEFS='-DTEST=exit -DTESTSTART=_binary_obj___user_exit_out_start -DTESTSIZE=_binary_obj___user_exit_out_size'` |
| 中间，调试 QEMU | 用 `pgrep -af '[q]emu-system-riscv64'` 确认带符号的 QEMU 进程，在宿主 GDB 中执行 `attach 实际PID`，然后输入 `c` |
| 右边，调试 uCore | 在同一实验目录运行 `make gdb`，执行 `add-symbol-file obj/__user_exit.out 0x800020`、`thbreak *0x800136` 和 `c`，然后用 `x/i $pc` 与 `info registers a0 a1` 核对调用 |

1. 右边停在目标 `ecall` 后，中间按 Ctrl+C，输入 `tbreak riscv_cpu_do_interrupt if cs->exception_index == 8` 和 `c`。右边输入 `si`，中间命中后用 `list` 看源码，再用 `c` 放行。
2. 右边到达 `__alltraps` 后，输入 `thbreak *0xffffffffc0200e9c if $sepc == 0x80013a`，再输入 `c`。停住后用 `x/i $pc` 和 `info registers sepc a0` 核对 `sret` 与返回地址。
3. 中间再次按 Ctrl+C，输入 `tbreak helper_sret if env->sepc == 0x80013a` 和 `c`。右边输入 `si`，中间命中后观察并用 `c` 放行。最后在右边输入 `info registers pc a0`，确认已经回到用户程序。

这里的地址来自最后一轮实测，重新编译后以实际反汇编和寄存器为准。连接时用 `set remotetimeout unlimited` 避免远程等待超时。和 Lab 2 的双 GDB 调试一样，右边看到的是客体指令和寄存器，中间看到的是 QEMU 怎样模拟它。QEMU 4.1.1 的 `trans_ecall`、`trans_sret` 在 TCG 翻译阶段生成执行逻辑，前面实测命中的两个函数在运行阶段处理具体的陷入与返回。翻译块可以复用，观察每次执行时用运行阶段的断点。

## 五、测试与验证

以下结果来自 小组的 Lab 5 实验记录 和小组补充的调试对话记录。

| 验证项目 | 记录结果 |
| --- | --- |
| 默认逐页复制模式 `make grade` | 130/130 |
| COW 模式运行 `cow` | 输出 `cow pass.` 和 `init check memory pass.`，覆盖父子写隔离、`wait` 写回和单引用恢复写权限 |
| COW 模式运行 `forktest`、`forktree`、`waitkill` | 均通过空闲页回收检查 |
| 客体 GDB 单步 `getpid` | 从用户态进入内核，再经 `sret` 回到用户态，返回 PID 2 |
| `exit` 测试的双 GDB 调试 | 宿主命中 `riscv_cpu_do_interrupt` 和 `helper_sret`。客体执行 `sret` 后 `PC = 0x80013a`，`a0 = 0` |

默认模式可运行 `make clean`、`make qemu`，退出 QEMU 后运行 `make grade`。COW 测试在代码目录中按下列方式运行。

```bash
make clean
make COW=1 build-cow
make COW=1 qemu
```

复演其他 COW 用例时，将 `build-cow` 换成对应的 `build-forktest`、`build-forktree` 或 `build-waitkill`，重新构建后启动 QEMU。切换编译模式前运行 `make clean`，避免复用此前编译的对象文件。测试结束后可用 `make clean && make` 恢复默认构建。当前材料提供了文字验证记录，运行和评分截图待补录。

## 六、实验总结与收获

### 对操作系统原理的理解

| 实验机制 | 对应原理与本实验的实现 |
| --- | --- |
| `ecall`、trapframe、`sret` | 系统调用经过硬件陷入，由内核保存并修改现场。异常返回同时恢复执行地址和特权级 |
| ELF 装载与 `exec` | 程序映像由可装载段与用户栈构成。本实验从内核镜像中的 ELF 字节装载，普通系统通常经文件系统读取 |
| `fork`、COW 与引用计数 | 独立虚拟地址空间允许受控共享物理页。页表写权限和引用计数共同决定何时复制、何时回收 |
| `exit`、僵尸态、`wait` | 用户地址空间与退出结果具有不同的生命周期。父进程领取退出结果后，内核才清理剩余进程资源 |
| `yield` 与 `kill` | 一个通过调度标记主动让出 CPU，另一个通过退出标记与睡眠唤醒推动目标结束 |

本实验之外的相关原理包括文件系统支持的程序执行、文件页按需调入、完整的 Unix 信号递送机制，以及多核环境中跨 CPU 的 TLB 同步。

### AI 协作开发的经验

整理提示词时，初稿的函数和边界条件不容易与题目对应。我们回看讲义对各练习的说明，把功能目的直接写进 `[PROMPT]`，再按讲义和源码所用的结构、函数及约定填写其余各段。提示词沿用 Lab 4 用真实接口约束生成代码的做法，将任务、依赖、修改范围和可验证行为分别写入 `[PROMPT]`、`[RELY]`、`[GUARANTEE]` 和 `[SPECIFICATION]`。本次排错中，`kill` 和 `wait` 的返回值要用评分注入测试核对，`forktest` 成功等待到子进程后仍需检查空闲页是否归还。定位 GDB 断点时，AI 辅助核对了用户 ELF 符号和 QEMU 的处理路径，最终停点以本次反汇编和寄存器读数为准。

## 参考材料

- Lab 5 提示词原稿
- Lab 5 实验与调试记录
- 课程实验报告模板（本地参考）
- Lab 4 实验报告（本地参考）
