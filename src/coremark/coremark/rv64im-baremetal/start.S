    .option norvc
    .option norelax
    .section .text.start, "ax", @progbits
    .align 2
    .globl _start
    .type _start, @function
_start:
    la      sp, __stack_top
    la      t0, __bss_start
    la      t1, __bss_end
1:
    bgeu    t0, t1, 2f
    sd      zero, 0(t0)
    addi    t0, t0, 8
    jal     zero, 1b
2:
    call    main
3:
    jal     zero, 3b
    .size _start, .-_start

