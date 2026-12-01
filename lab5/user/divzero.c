#include <stdio.h>
#include <ulib.h>

int zero;

int
main(void) {
    // 课程要观察 RISC-V 的除零指令结果。C 的整数除零是未定义行为，
    // 新版编译器会改写 1 / zero，所以显式执行 DIVW 以固定测试语义。
    int quotient;
    asm volatile("divw %0, %1, %2" : "=r"(quotient) : "r"(1), "r"(zero));
    cprintf("value is %d.\n", quotient);
    panic("FAIL: T.T\n");
}
