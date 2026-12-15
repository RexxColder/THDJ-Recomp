# Differential test program for ioprecomp / the IOP AOT fast path.
#
# This is our own code (MIT, like the rest of this tree), not a game module: it exercises every
# MIPS I instruction the translation supports, with real work in branch delay slots (including
# delay slots that write the registers a branch just read), calls and returns, HI/LO, unaligned
# loads and stores, signed and unsigned comparisons and shifts.  The harness copies the assembled
# .text to 0x20000, sets $sp to a data area at 0x100000, and stops when pc reaches 0x100000.
#
# Regenerate with tests/iop_aot_program.sh (clang's MIPS backend; no game data).
    .set noreorder
    .set noat
    .text
    .globl _start
_start:
    # --- loads and stores, signed and unsigned ------------------------------------------------
    addiu   $t0, $zero, 0x7fff
    addiu   $t1, $zero, -1
    sw      $t0, 0($sp)
    sw      $t1, 4($sp)
    sh      $t0, 8($sp)
    sb      $t1, 10($sp)
    lw      $t2, 0($sp)
    lw      $t3, 4($sp)
    lh      $t4, 8($sp)
    lh      $t5, 10($sp)          # 0xFFFF -> -1
    lb      $t6, 10($sp)          # -1
    lbu     $t7, 10($sp)          # 255
    lhu     $s0, 10($sp)          # 0xFFFF
    lb      $s1, 9($sp)           # 0x7F
    lbu     $s2, 9($sp)           # 0x7F
    sh      $t1, 12($sp)          # 0xFFFF
    lhu     $s3, 12($sp)
    lh      $s4, 12($sp)          # -1
    addu    $k0, $t2, $t3
    addu    $k0, $k0, $t4
    addu    $k0, $k0, $t5
    addu    $k0, $k0, $t6
    addu    $k1, $t7, $s0
    addu    $k1, $k1, $s1
    addu    $k1, $k1, $s2
    addu    $k1, $k1, $s3
    addu    $k1, $k1, $s4

    # --- arithmetic and logic -----------------------------------------------------------------
    addu    $s5, $t0, $t1         # 0x7FFE
    subu    $s6, $t0, $t1         # 0x8000
    and     $s7, $t0, $t1
    or      $a0, $t0, $t1
    xor     $a1, $t0, $t1
    nor     $a2, $t0, $t1
    slt     $a3, $t1, $t0         # 1
    sltu    $v0, $t1, $t0         # 0
    slti    $v1, $t1, 0           # 1
    sltiu   $t8, $t1, 0           # 0
    andi    $t9, $t0, 0x0ff0
    ori     $k0, $t0, 0x000f
    xori    $k1, $t0, 0xffff
    lui     $gp, 0x1234
    ori     $gp, $gp, 0x5678
    addu    $k0, $k0, $s5
    addu    $k0, $k0, $s6
    addu    $k0, $k0, $s7
    addu    $k0, $k0, $a0
    addu    $k1, $k1, $a1
    addu    $k1, $k1, $a2
    addu    $k1, $k1, $a3
    addu    $k1, $k1, $v0
    addu    $k1, $k1, $v1
    addu    $k1, $k1, $t8
    addu    $k1, $k1, $t9
    addu    $k1, $k1, $gp

    # --- shifts -------------------------------------------------------------------------------
    sll     $t0, $t0, 3
    srl     $t1, $t1, 4
    sra     $t2, $t1, 4
    sllv    $t3, $t0, $s0         # $s0 & 31 = 31
    srlv    $t4, $t1, $s4         # -1 & 31 = 31
    srav    $t5, $t1, $s3         # 0xFFFF & 31 = 31
    sll     $t6, $t0, 0
    srl     $t7, $t1, 0
    addu    $k0, $k0, $t0
    addu    $k0, $k0, $t1
    addu    $k0, $k0, $t2
    addu    $k0, $k0, $t3
    addu    $k0, $k0, $t4
    addu    $k0, $k0, $t5
    addu    $k0, $k0, $t6
    addu    $k0, $k0, $t7

    # --- HI/LO: mult, multu, div, divu, mthi, mtlo --------------------------------------------
    addiu   $a0, $zero, 1234
    addiu   $a1, $zero, -56
    mult    $a0, $a1
    mfhi    $t0
    mflo    $t1
    multu   $a0, $a1
    mfhi    $t2
    mflo    $t3
    div     $a0, $a1
    mfhi    $t4
    mflo    $t5
    divu    $a0, $a1
    mfhi    $t6
    mflo    $t7
    mthi    $a0
    mtlo    $a1
    mfhi    $s0
    mflo    $s1
    div     $a0, $zero            # divide by zero: the interpreter's own rule
    mfhi    $s2
    mflo    $s3
    divu    $a0, $zero
    mfhi    $s4
    mflo    $s5
    addiu   $a1, $zero, -1
    lui     $a0, 0x8000           # INT32_MIN
    div     $a0, $a1             # INT32_MIN / -1
    mfhi    $s6
    mflo    $s7
    addu    $k1, $k1, $t0
    addu    $k1, $k1, $t1
    addu    $k1, $k1, $t2
    addu    $k1, $k1, $t3
    addu    $k1, $k1, $t4
    addu    $k1, $k1, $t5
    addu    $k1, $k1, $t6
    addu    $k1, $k1, $t7
    addu    $k1, $k1, $s0
    addu    $k1, $k1, $s1
    addu    $k1, $k1, $s2
    addu    $k1, $k1, $s3
    addu    $k1, $k1, $s4
    addu    $k1, $k1, $s5
    addu    $k1, $k1, $s6
    addu    $k1, $k1, $s7

    # --- unaligned loads and stores -----------------------------------------------------------
    lui     $t0, 0x1122
    ori     $t0, $t0, 0x3344
    sw      $t0, 16($sp)
    lwl     $t1, 16($sp)
    lwr     $t2, 16($sp)
    lwl     $t3, 19($sp)
    lwr     $t4, 19($sp)
    lwl     $t5, 17($sp)
    lwr     $t6, 17($sp)
    sw      $zero, 20($sp)
    swl     $t0, 23($sp)
    swr     $t0, 20($sp)
    lw      $t7, 20($sp)
    sw      $zero, 24($sp)
    swl     $t0, 24($sp)
    swr     $t0, 27($sp)
    lw      $s0, 24($sp)
    addu    $k0, $k0, $t1
    addu    $k0, $k0, $t2
    addu    $k0, $k0, $t3
    addu    $k0, $k0, $t4
    addu    $k0, $k0, $t5
    addu    $k0, $k0, $t6
    addu    $k0, $k0, $t7
    addu    $k0, $k0, $s0

    # --- branches: taken and not taken, with work in the delay slots --------------------------
    addiu   $a0, $zero, 1
    addiu   $a1, $zero, 2
    beq     $a0, $a1, 1f          # not taken
    addiu   $t0, $t0, 5           # delay slot always executes
    bne     $a0, $a1, 2f          # taken
    addiu   $t0, $t0, 7
    addiu   $t0, $t0, 100         # skipped
2:
1:
    # the condition is read before the delay slot: this one must NOT branch, although the delay
    # slot makes $a1 equal to $a0
    addiu   $a0, $zero, 0
    addiu   $a1, $zero, 1
    beq     $a0, $a1, 3f
    addu    $a1, $a0, $zero
    addiu   $t1, $zero, 1         # reached only when the branch was not taken
3:
    blez    $zero, 4f
    addiu   $t2, $zero, 1
    addiu   $t2, $zero, 100
4:
    bgtz    $a0, 5f               # not taken ($a0 = 0)
    addiu   $t3, $zero, 1
    addiu   $t3, $zero, 2
5:
    addiu   $a0, $zero, -5
    bltz    $a0, 6f
    addiu   $t4, $zero, 1
    addiu   $t4, $zero, 2
6:
    bgez    $a0, 7f               # not taken
    addiu   $t5, $zero, 1
    addiu   $t5, $zero, 2
7:
    bgez    $zero, 8f
    addiu   $t6, $zero, 1
    addiu   $t6, $zero, 2
8:
    # bltzal/bgezal set $ra even when the branch is taken (the interpreter's rule)
    addiu   $a0, $zero, -9
    bltzal  $a0, 9f
    nop
    addiu   $t7, $zero, 100
9:
    addiu   $a0, $zero, 9
    bgezal  $a0, 10f
    nop
    addiu   $t7, $zero, 200
10:
    bgezal  $zero, 11f
    nop
11:
    addiu   $a0, $zero, -9
    bgezal  $a0, 12f              # not taken
    nop
    addiu   $t7, $zero, 300
12:

    # --- a finite loop with a taken backward branch and a delay slot --------------------------
    addiu   $s0, $zero, 5
13:
    addiu   $s0, $s0, -1
    bgtz    $s0, 13b
    addiu   $s1, $s1, 3
    addiu   $s2, $zero, 42

    # --- j with a delay slot ------------------------------------------------------------------
    j       14f
    addiu   $s3, $zero, 7
    addiu   $s3, $zero, 100
14:

    # --- function calls: jal/jr and a return value --------------------------------------------
    addiu   $a0, $zero, 10
    addiu   $a1, $zero, 20
    jal     func_add
    nop
    addiu   $s4, $v0, 1           # 31
    jal     func_leaf
    addiu   $a0, $zero, 5         # delay slot sets the argument
    addiu   $s5, $v0, 0           # 15

    # --- jalr (a function pointer built from the PC) ------------------------------------------
    bgezal  $zero, 15f
    nop
15:
    addiu   $t9, $ra, (func_jalr - 15b)
    addiu   $a0, $zero, 7
    jalr    $t9
    nop
    addiu   $s6, $v0, 0           # 10
    bgezal  $zero, 16f
    nop
16:
    addiu   $t9, $ra, (func_jalr_s0 - 16b)
    addiu   $a0, $zero, 11
    jalr    $s0, $t9              # rd = $s0, and the function returns through $s0
    nop
    addiu   $s7, $s0, 0           # the return address itself

    # --- done: jump to the sentinel address; the harness stops there ---------------------------
    sw      $k0, 32($sp)
    sw      $k1, 36($sp)
    lui     $t9, 0x0010
    ori     $t9, $t9, 0x0000
    jr      $t9
    nop

func_add:
    addu    $v0, $a0, $a1
    jr      $ra
    nop

func_leaf:
    addiu   $v0, $a0, 10
    jr      $ra
    nop

func_jalr:
    addiu   $v0, $a0, 3
    jr      $ra
    nop

func_jalr_s0:
    addiu   $v0, $a0, 1
    jr      $s0
    nop
