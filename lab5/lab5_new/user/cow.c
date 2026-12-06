#include <stdio.h>
#include <ulib.h>

static volatile int value __attribute__((aligned(4096)));
static int status __attribute__((aligned(4096)));
static volatile int sole_owner __attribute__((aligned(4096)));

int main(void)
{
    value = 10;
    status = 20;
    sole_owner = 70;
    int writer = fork();
    assert(writer >= 0);
    if (writer == 0)
    {
        assert(value == 10);
        value = 30;
        assert(value == 30);
        exit(41);
    }

    int observer = fork();
    assert(observer >= 0);
    if (observer == 0)
    {
        yield();
        assert(value == 10);
        assert(*(volatile int *)&status == 20);
        exit(42);
    }

    assert(waitpid(writer, &status) == 0 && status == 41);
    assert(value == 10);
    value = 50;
    assert(waitpid(observer, &status) == 0 && status == 42);
    assert(value == 50);
    assert(sole_owner == 70);
    sole_owner = 71;
    assert(sole_owner == 71);
    cprintf("cow pass.\n");
    return 0;
}
