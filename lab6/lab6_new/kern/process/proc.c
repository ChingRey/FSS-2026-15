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



// 模块二将在此完善进程初始化。
static struct proc_struct *alloc_proc(void)
{
    struct proc_struct *proc = kmalloc(sizeof(struct proc_struct));
    if (proc == NULL)
    {
        return NULL;
    }

    memset(proc, 0, sizeof(struct proc_struct));
    proc->state = PROC_UNINIT;
    proc->pid = -1;
    proc->runs = 0;
    proc->kstack = 0;
    proc->need_resched = 0;
    proc->parent = NULL;
    proc->mm = NULL;
    proc->tf = NULL;
    proc->pgdir = boot_pgdir_pa;
    proc->flags = 0;
    list_init(&(proc->list_link));
    list_init(&(proc->hash_link));
    //lab6 function1-1 2512885_2513387_2513097 update alloc_proc
    proc->rq = NULL;
    list_init(&proc->run_link);
    proc->time_slice = 0;
    skew_heap_init(&proc->lab6_run_pool);
    proc->lab6_stride = 0;
    proc->lab6_priority = 1;
    return proc;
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

int kernel_thread(int (*fn)(void *), void *arg, uint32_t clone_flags)
{
    struct trapframe tf;
    memset(&tf, 0, sizeof(tf));
    tf.gpr.s0 = (uintptr_t)fn;
    tf.gpr.s1 = (uintptr_t)arg;
    tf.status = (read_csr(sstatus) & ~SSTATUS_SIE) | SSTATUS_SPP | SSTATUS_SPIE;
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

static void release_mm(struct mm_struct *mm)
{
    if (mm != NULL && mm_count_dec(mm) == 0)
    {
        exit_mmap(mm);
        put_pgdir(mm);
        mm_destroy(mm);
    }
}

static void install_mm(struct mm_struct *mm)
{
    current->mm = mm;
    current->pgdir = mm == NULL ? boot_pgdir_pa : PADDR(mm->pgdir);
    lsatp(current->pgdir);
    flush_tlb();
}

static int copy_mm(uint32_t clone_flags, struct proc_struct *proc)
{
    struct mm_struct *old = current->mm;
    if (old == NULL)
    {
        return 0;
    }
    struct mm_struct *mm = old;
    if (!(clone_flags & CLONE_VM))
    {
        mm = mm_create();
        if (mm == NULL)
        {
            return -E_NO_MEM;
        }
        if (setup_pgdir(mm) != 0)
        {
            mm_destroy(mm);
            return -E_NO_MEM;
        }
        lock_mm(old);
        int ret = dup_mmap(mm, old);
        unlock_mm(old);
        if (ret != 0)
        {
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

static void copy_thread(struct proc_struct *proc, uintptr_t esp,
                        struct trapframe *tf)
{
    proc->tf = (struct trapframe *)(proc->kstack + KSTACKSIZE) - 1;
    *proc->tf = *tf;
    proc->tf->gpr.a0 = 0;
    proc->tf->gpr.sp = esp;
    if (esp == 0 && trap_in_kernel(tf))
    {
        proc->tf->gpr.sp = proc->kstack + KSTACKSIZE;
    }
    proc->context.ra = (uintptr_t)forkret;
    proc->context.sp = (uintptr_t)proc->tf;
}



//lab5 function2 2512885_2513387_2513097


int do_fork(uint32_t clone_flags, uintptr_t stack, struct trapframe *tf)
{
    bool intr_flag;
    struct proc_struct *proc = NULL;
    int pid = -E_NO_MEM;

    local_intr_save(intr_flag);
    {
        if (nr_process >= MAX_PROCESS)
        {
            pid = -E_NO_FREE_PROC;
            goto fork_out;
        }
        proc = alloc_proc();
        if (proc == NULL)
        {
            goto fork_out;
        }

        if (setup_kstack(proc) != 0)
        {
            goto bad_fork_cleanup_proc;
        }
        pid = copy_mm(clone_flags, proc);
        if (pid != 0)
        {
            goto bad_fork_cleanup_kstack;
        }

        copy_thread(proc, stack, tf);
        proc->parent = current;

        proc->pid = get_pid();
        hash_proc(proc);
        set_links(proc);
        wakeup_proc(proc);
        pid = proc->pid;
        goto fork_out;

bad_fork_cleanup_kstack:
        put_kstack(proc);
bad_fork_cleanup_proc:
        kfree(proc);
fork_out:
        local_intr_restore(intr_flag);
    }
    return pid;
}


int do_exit(int error_code)
{
    if (current == idleproc || current == initproc)
    {
        panic("cannot exit idle or init");
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    struct mm_struct *mm = current->mm;
    install_mm(NULL);
    release_mm(mm);

    current->exit_code = error_code;
    current->state = PROC_ZOMBIE;
    if (current->parent->wait_state == WT_CHILD)
    {
        wakeup_proc(current->parent);
    }

    while (current->cptr != NULL)
    {
        struct proc_struct *child = current->cptr;
        current->cptr = child->optr;
        if (current->cptr != NULL)
        {
            current->cptr->yptr = NULL;
        }

        child->parent = initproc;
        child->yptr = NULL;
        child->optr = initproc->cptr;
        if (child->optr != NULL)
        {
            child->optr->yptr = child;
        }
        initproc->cptr = child;
        if (child->state == PROC_ZOMBIE && initproc->wait_state == WT_CHILD)
        {
            wakeup_proc(initproc);
        }
    }

    schedule();
    local_intr_restore(intr_flag);
    panic("zombie process resumed");
}

int do_yield(void)
{
    current->need_resched = 1;
    return 0;
}

int do_kill(int pid)
{
    if (pid <= 0 || pid >= MAX_PID)
    {
        return -E_INVAL;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    struct proc_struct *proc = find_proc(pid);
    int ret = -E_BAD_PROC;
    if (proc != NULL && proc != initproc && proc->state != PROC_ZOMBIE &&
        !(proc->flags & PF_EXITING))
    {
        proc->flags |= PF_EXITING;
        if (proc->wait_state & WT_INTERRUPTED)
        {
            wakeup_proc(proc);
        }
        ret = 0;
    }
    local_intr_restore(intr_flag);
    return ret;
}

int do_wait(int pid, int *code_store)
{
    if (pid < 0 || pid >= MAX_PID)
    {
        return -E_BAD_PROC;
    }
    if (code_store != NULL &&
        !user_mem_check(current->mm, (uintptr_t)code_store, sizeof(*code_store), 1))
    {
        return -E_INVAL;
    }

    for (;;)
    {
        bool intr_flag;
        local_intr_save(intr_flag);
        bool have_child = 0;
        for (struct proc_struct *child = current->cptr; child != NULL; child = child->optr)
        {
            if (pid != 0 && child->pid != pid)
            {
                continue;
            }
            have_child = 1;
            if (child->state != PROC_ZOMBIE)
            {
                continue;
            }
            if (code_store != NULL &&
                !copy_to_user(current->mm, code_store, &child->exit_code, sizeof(*code_store)))
            {
                local_intr_restore(intr_flag);
                return -E_INVAL;
            }
            unhash_proc(child);
            remove_links(child);
            put_kstack(child);
            kfree(child);
            local_intr_restore(intr_flag);
            return 0;
        }
        if (!have_child)
        {
            local_intr_restore(intr_flag);
            return -E_BAD_PROC;
        }
        current->state = PROC_SLEEPING;
        current->wait_state = WT_CHILD;
        schedule();
        local_intr_restore(intr_flag);
        if (current->flags & PF_EXITING)
        {
            do_exit(-E_KILLED);
        }
    }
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


static int load_icode(const unsigned char *binary, size_t size,
                      struct mm_struct **result, uintptr_t *entry)
{
    struct elfhdr elf;
    if (size < sizeof(elf))
    {
        return -E_INVAL_ELF;
    }
    memcpy(&elf, binary, sizeof(elf));
    if (elf.e_magic != ELF_MAGIC || elf.e_elf[0] != 2 || elf.e_elf[1] != 1 ||
        elf.e_machine != 243 || elf.e_phentsize != sizeof(struct proghdr) ||
        elf.e_phoff > size || elf.e_phnum > (size - elf.e_phoff) / sizeof(struct proghdr))
    {
        return -E_INVAL_ELF;
    }

    struct mm_struct *mm = mm_create();
    if (mm == NULL)
    {
        return -E_NO_MEM;
    }
    int ret = setup_pgdir(mm);
    if (ret != 0)
    {
        mm_destroy(mm);
        return ret;
    }

    bool valid_entry = 0;
    for (size_t i = 0; i < elf.e_phnum; i++)
    {
        struct proghdr ph;
        memcpy(&ph, binary + elf.e_phoff + i * sizeof(ph), sizeof(ph));
        if (ph.p_type != ELF_PT_LOAD || (ph.p_memsz == 0 && ph.p_filesz == 0))
        {
            continue;
        }
        ret = -E_INVAL_ELF;
        if (ph.p_filesz > ph.p_memsz || ph.p_offset > size ||
            ph.p_filesz > size - ph.p_offset || ph.p_va < USERBASE ||
            ph.p_va >= USTACKTOP - USTACKSIZE ||
            ph.p_memsz > USTACKTOP - USTACKSIZE - ph.p_va)
        {
            goto failed;
        }
        uint32_t flags = 0, perm = PTE_U;
        if (ph.p_flags & (ELF_PF_R | ELF_PF_W))
        {
            flags |= VM_READ;
            perm |= PTE_R;
        }
        if (ph.p_flags & ELF_PF_W)
        {
            flags |= VM_WRITE;
            perm |= PTE_W;
        }
        if (ph.p_flags & ELF_PF_X)
        {
            flags |= VM_EXEC;
            perm |= PTE_X;
        }
        if (flags == 0)
        {
            goto failed;
        }
        ret = mm_map(mm, ph.p_va, ph.p_memsz, flags, NULL);
        if (ret != 0)
        {
            goto failed;
        }

        uintptr_t end = ph.p_va + ph.p_memsz;
        uintptr_t file_end = ph.p_va + ph.p_filesz;
        if ((flags & VM_EXEC) && elf.e_entry >= ph.p_va && elf.e_entry < end)
        {
            valid_entry = 1;
        }
        for (uintptr_t va = ROUNDDOWN(ph.p_va, PGSIZE); va < end; va += PGSIZE)
        {
            struct Page *page = pgdir_alloc_page(mm->pgdir, va, perm);
            if (page == NULL)
            {
                ret = -E_NO_MEM;
                goto failed;
            }
            unsigned char *dst = page2kva(page);
            memset(dst, 0, PGSIZE);
            uintptr_t first = (va > ph.p_va ? va : ph.p_va);
            uintptr_t last = (va + PGSIZE < file_end ? va + PGSIZE : file_end);
            if (first < last)
            {
                memcpy(dst + (first - va), binary + ph.p_offset + (first - ph.p_va),
                       last - first);
            }
        }
    }
    if (!valid_entry)
    {
        ret = -E_INVAL_ELF;
        goto failed;
    }
    ret = mm_map(mm, USTACKTOP - USTACKSIZE, USTACKSIZE,
                 VM_READ | VM_WRITE | VM_STACK, NULL);
    if (ret != 0)
    {
        goto failed;
    }
    for (uintptr_t va = USTACKTOP - 4 * PGSIZE; va < USTACKTOP; va += PGSIZE)
    {
        struct Page *page = pgdir_alloc_page(mm->pgdir, va, PTE_U | PTE_R | PTE_W);
        if (page == NULL)
        {
            ret = -E_NO_MEM;
            goto failed;
        }
        memset(page2kva(page), 0, PGSIZE);
    }
    *result = mm;
    *entry = elf.e_entry;
    return 0;

failed:
    exit_mmap(mm);
    put_pgdir(mm);
    mm_destroy(mm);
    return ret;
}

int do_execve(const char *name, size_t len, unsigned char *binary, size_t size)
{
    struct mm_struct *old = current->mm;
    char proc_name[PROC_NAME_LEN + 1] = {0};
    if (len > PROC_NAME_LEN)
    {
        len = PROC_NAME_LEN;
    }
    if ((len != 0 && !copy_from_user(old, proc_name, name, len, 0)) ||
        !user_mem_check(old, (uintptr_t)binary, size, 0))
    {
        return -E_INVAL;
    }

    struct mm_struct *mm;
    uintptr_t entry;
    int ret = load_icode(binary, size, &mm, &entry);
    if (ret != 0)
    {
        return ret;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    mm_count_inc(mm);
    install_mm(mm);
    release_mm(old);
    struct trapframe *tf = current->tf;
    memset(tf, 0, sizeof(*tf));
    tf->gpr.sp = USTACKTOP;
    tf->epc = entry;
    tf->status = SSTATUS_SPIE | SSTATUS_SUM;
    set_proc_name(current, proc_name);
    asm volatile("fence.i" ::: "memory");
    local_intr_restore(intr_flag);
    return 0;
}

void enter_user(struct trapframe *tf, uintptr_t kstack_top) __attribute__((noreturn));

static int kernel_execve(const char *name, unsigned char *binary, size_t size)
{
    struct trapframe tf;
    struct trapframe *previous = current->tf;
    current->tf = &tf;
    int ret = do_execve(name, strlen(name), binary, size);
    current->tf = previous;
    if (ret != 0)
    {
        return ret;
    }
    intr_disable();
    enter_user(&tf, current->kstack + KSTACKSIZE);
}

static int user_main(void *arg)
{
#ifdef TEST
    return KERNEL_EXECVE2(TEST, TESTSTART, TESTSIZE);
#else
    return KERNEL_EXECVE(priority);
#endif
}

static int init_main(void *arg)
{
    kmalloc_trim();
    size_t free_pages_before = nr_free_pages();
    int pid = kernel_thread(user_main, NULL, 0);
    if (pid <= 0)
    {
        panic("create user process failed: %e", pid);
    }
    int wait_result;
    do
    {
        wait_result = do_wait(0, NULL);
    } while (wait_result == 0);
    assert(wait_result == -E_BAD_PROC);

    cprintf("all user-mode processes have quit.\n");
    assert(initproc->cptr == NULL && nr_process == 2);
    kmalloc_trim();
    assert(free_pages_before == nr_free_pages());
    cprintf("init check memory pass.\n");
#ifdef DEBUG_GRADE
    // The course grader stops QEMU at readline after all children are reaped.
    readline(NULL);
#endif
    for (;;)
    {
        current->state = PROC_SLEEPING;
        schedule();
    }
}

void proc_init(void)
{
    list_init(&proc_list);
    for (int i = 0; i < HASH_LIST_SIZE; i++)
    {
        list_init(hash_list + i);
    }

    idleproc = alloc_proc();
    if (idleproc == NULL)
    {
        panic("cannot alloc idleproc.\n");
    }
    idleproc->pid = 0;
    idleproc->state = PROC_RUNNABLE;
    idleproc->kstack = (uintptr_t)bootstack;
    idleproc->need_resched = 1;
    idleproc->pgdir = boot_pgdir_pa;
    set_proc_name(idleproc, "idle");

    nr_process = 1;
    current = idleproc;

    int pid = kernel_thread(init_main, NULL, 0);
    if (pid <= 0)
    {
        panic("create initproc failed.\n");
    }
    initproc = find_proc(pid);
    if (initproc == NULL)
    {
        panic("cannot find initproc.\n");
    }
    set_proc_name(initproc, "init");

    cprintf("idleproc pid = %d, name = \"%s\"\n", idleproc->pid,
            get_proc_name(idleproc));
    cprintf("initproc pid = %d, name = \"%s\"\n", initproc->pid,
            get_proc_name(initproc));
}


void cpu_idle(void)
{
    while (1)
    {
        if (current->need_resched)
        {
            schedule();
        }
        asm volatile("wfi");
    }
}

void proc_run(struct proc_struct *proc)
{
    if (proc == current)
    {
        return;
    }

    bool intr_flag;
    local_intr_save(intr_flag);
    {
        struct proc_struct *prev = current;
        current = proc;
        lsatp(proc->pgdir);
        flush_tlb();
        switch_to(&(prev->context), &(proc->context));
    }
    local_intr_restore(intr_flag);
}

void lab6_set_priority(uint32_t priority)
{
    cprintf("set priority to %d\n", priority);
    current->lab6_priority = priority == 0 ? 1 : priority;
}
