#include <defs.h>
#include <proc.h>
#include <assert.h>
#include <default_sched.h>

//lab6 function3 2512885_2513387_2513097
// Keep any pass strictly below the signed 32-bit half range.
#define BIG_STRIDE 0x7FFFFFFFU

static int proc_stride_comp_f(void *a, void *b)
{
    struct proc_struct *pa = le2proc(a, lab6_run_pool);
    struct proc_struct *pb = le2proc(b, lab6_run_pool);
    int32_t diff = (int32_t)(pa->lab6_stride - pb->lab6_stride);
    return diff < 0 ? -1 : diff > 0 ? 1 : 0;
}

static void stride_init(struct run_queue *rq)
{
    list_init(&rq->run_list);
    rq->lab6_run_pool = NULL;
    rq->proc_num = 0;
    if (rq->max_time_slice <= 0) rq->max_time_slice = MAX_TIME_SLICE;
}

static void stride_enqueue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc != idleproc && proc->rq == NULL);
    if (proc->time_slice <= 0 || proc->time_slice > rq->max_time_slice)
        proc->time_slice = rq->max_time_slice;
    if (proc->lab6_priority == 0) proc->lab6_priority = 1;
    rq->lab6_run_pool = skew_heap_insert(rq->lab6_run_pool,
                                       &proc->lab6_run_pool, proc_stride_comp_f);
    rq->lab6_run_pool->parent = NULL;
    proc->rq = rq;
    rq->proc_num++;
}

static void stride_dequeue(struct run_queue *rq, struct proc_struct *proc)
{
    assert(proc->rq == rq && rq->proc_num > 0);
    rq->lab6_run_pool = skew_heap_remove(rq->lab6_run_pool,
                                       &proc->lab6_run_pool, proc_stride_comp_f);
    if (rq->lab6_run_pool != NULL) rq->lab6_run_pool->parent = NULL;
    skew_heap_init(&proc->lab6_run_pool);
    proc->rq = NULL;
    rq->proc_num--;
}

static struct proc_struct *stride_pick_next(struct run_queue *rq)
{
    if (rq->lab6_run_pool == NULL) return NULL;
    struct proc_struct *proc = le2proc(rq->lab6_run_pool, lab6_run_pool);
    uint32_t priority = proc->lab6_priority == 0 ? 1 : proc->lab6_priority;
    uint32_t pass = BIG_STRIDE / priority;
    // Very large user priorities must still make progress.
    proc->lab6_stride += pass == 0 ? 1 : pass;
    // The framework immediately dequeues this root before any further heap use.
    return proc;
}

static void stride_proc_tick(struct run_queue *rq, struct proc_struct *proc)
{
    if (proc->time_slice > 0) proc->time_slice--;
    if (proc->time_slice == 0) proc->need_resched = 1;
}

struct sched_class stride_sched_class = {
    .name = "stride_scheduler",
    .init = stride_init, .enqueue = stride_enqueue, .dequeue = stride_dequeue,
    .pick_next = stride_pick_next, .proc_tick = stride_proc_tick,
};
