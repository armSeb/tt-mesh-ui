/* start.S - process entry point for a static, libc-less binary (OABI kernel) */
    .syntax unified
    .arm
    .text
    .global _start
    .type   _start, %function
_start:
    mov     fp, #0
    mov     lr, #0
    ldr     r0, [sp]            @ argc
    add     r1, sp, #4          @ argv
    bic     sp, sp, #7          @ 8-byte stack alignment (AAPCS)
    bl      main
    @ exit_group(r0), then exit(r0) as a fallback
    swi     0x900000 + 248
    swi     0x900000 + 1
1:  b       1b
    .size   _start, . - _start
