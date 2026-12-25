#include <defs.h>
#include <assert.h>
#include <proc.h>
#include <sched.h>
#include <default_sched.h>
#include <string.h>
#include <stdio.h>

static void mock_init(struct proc_struct *p, int pid, uint32_t priority)
{
    memset(p, 0, sizeof(*p));
    list_init(&p->run_link);
    skew_heap_init(&p->lab6_run_pool);
    p->pid = pid;
    p->lab6_priority = priority;
}

void test_scheduler_edges(void)
{
    struct run_queue q;
    struct proc_struct p[3];
    memset(&q, 0, sizeof(q));
    default_sched_class.init(&q);
    assert(default_sched_class.pick_next(&q) == NULL);
    for (int i = 0; i < 3; ++i) {
        mock_init(&p[i], 100 + i, i + 1);
        p[i].time_slice = i == 0 ? -1 : i == 1 ? 2 : MAX_TIME_SLICE + 1;
        default_sched_class.enqueue(&q, &p[i]);
    }
    assert(p[0].time_slice == MAX_TIME_SLICE && p[1].time_slice == 2);
    assert(p[2].time_slice == MAX_TIME_SLICE && q.proc_num == 3);
    for (int i = 0; i < 12; ++i) {
        struct proc_struct *next = default_sched_class.pick_next(&q);
        assert(next == &p[i % 3]);
        default_sched_class.dequeue(&q, next);
        assert(next->rq == NULL && list_empty(&next->run_link));
        default_sched_class.enqueue(&q, next);
    }
    for (int i = 0; i < 3; ++i) default_sched_class.dequeue(&q, &p[i]);
    assert(q.proc_num == 0 && list_empty(&q.run_list));
    p[0].time_slice = 0;
    p[0].need_resched = 0;
    default_sched_class.proc_tick(&q, &p[0]);
    assert(p[0].time_slice == 0 && p[0].need_resched);

    stride_sched_class.init(&q);
    assert(stride_sched_class.pick_next(&q) == NULL);
    for (int i = 0; i < 3; ++i) {
        mock_init(&p[i], 100 + i, i + 1);
        stride_sched_class.enqueue(&q, &p[i]);
    }
    int counts[3] = {0, 0, 0};
    for (int i = 0; i < 6000; ++i) {
        struct proc_struct *next = stride_sched_class.pick_next(&q);
        assert(next >= p && next < p + 3);
        counts[next - p]++;
        stride_sched_class.dequeue(&q, next);
        assert(next->rq == NULL && next->lab6_run_pool.parent == NULL);
        assert(next->lab6_run_pool.left == NULL && next->lab6_run_pool.right == NULL);
        stride_sched_class.enqueue(&q, next);
        assert(q.proc_num == 3 && q.lab6_run_pool->parent == NULL);
    }
    for (int i = 0; i < 3; ++i) {
        int expected = (i + 1) * 1000;
        assert(counts[i] >= expected - 2 && counts[i] <= expected + 2);
        stride_sched_class.dequeue(&q, &p[i]);
    }
    assert(q.proc_num == 0 && q.lab6_run_pool == NULL);
    cprintf("[Edges] stride selections: %d %d %d\n", counts[0], counts[1], counts[2]);

    // Across unsigned wrap, 0xfffffff0 logically precedes 0x10.
    mock_init(&p[0], 100, 1);
    mock_init(&p[1], 101, 1);
    p[0].lab6_stride = 0xfffffff0U;
    p[1].lab6_stride = 0x10U;
    stride_sched_class.enqueue(&q, &p[0]);
    stride_sched_class.enqueue(&q, &p[1]);
    assert(stride_sched_class.pick_next(&q) == &p[0]);
    stride_sched_class.dequeue(&q, &p[0]);
    assert(stride_sched_class.pick_next(&q) == &p[1]);
    stride_sched_class.dequeue(&q, &p[1]);

    mock_init(&p[0], 100, 0);
    stride_sched_class.enqueue(&q, &p[0]);
    assert(p[0].lab6_priority == 1);
    assert(stride_sched_class.pick_next(&q) == &p[0]);
    stride_sched_class.dequeue(&q, &p[0]);
    mock_init(&p[0], 100, 0xffffffffU);
    stride_sched_class.enqueue(&q, &p[0]);
    assert(stride_sched_class.pick_next(&q) == &p[0]);
    assert(p[0].lab6_stride == 1);
    stride_sched_class.dequeue(&q, &p[0]);
    assert(q.proc_num == 0 && q.lab6_run_pool == NULL);
    cprintf("[Test Scheduler Edges] PASS\n");
}
