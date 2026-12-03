set pagination off
set confirm off
set remote hardware-watchpoint-limit 2
target remote :3333
mon reset halt
flushregs
thb *0x42015d9c
thb *0x42015daf
c
printf ">>> HIT pc=0x%x a10=0x%x\n", $pc, $a10
