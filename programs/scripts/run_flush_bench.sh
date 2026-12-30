#!/bin/sh
# Guest init for the flush-bench recipe (w13): system calls as they are, then the errand, the
# system-call bounce and the safebox under each flush mode, with this kernel's own VERW on return
# to user on (as it boots) and off. Nothing prints inside a timed window.
set -u
N=${N:-10000}
MODES="0 4 2 1 3" # none, VERW, L1D, IBPB, IBPB+L1D (flush_abi.h)
echo "cos-vmimg: flush-bench"
for v in /sys/devices/system/cpu/vulnerabilities/*; do echo "VULN ${v##*/}: $(cat $v)"; done
echo "CLOCKSOURCE $(cat /sys/devices/system/clocksource/clocksource0/current_clocksource)"
mkdir -p /tmp && mount -t tmpfs tmpfs /tmp || echo "/tmp: tmpfs mount FAILED"
head -c 10240 /dev/zero > /tmp/bounce.txt
/programs/flushbench cost
/programs/flushbench check
eval "$(/programs/encbench info)"
for on in 1 0; do
	insmod /modules/mdsctl.ko on=$on && rmmod mdsctl || echo "mdsctl: FAILED"
	echo "=== GUESTVERW $on"
	/programs/flushbench mode 0
	/programs/flushbench vdso $N
	insmod /modules/errandbuf.ko gpa=${GPA:-0} len=${LEN:-0} || echo "errandbuf: insmod FAILED"
	for m in $MODES; do
		/programs/flushbench mode $m
		/programs/encbench anchor $N
		/programs/encbench run P3 $N
	done
	/programs/flushbench mode 0
	/programs/encbench anchor $N
	rmmod errandbuf || echo "errandbuf: rmmod FAILED"
	insmod /modules/errandbuf.ko || echo "errandbuf: insmod (safebox) FAILED"
	for m in $MODES; do
		/programs/flushbench mode $m
		/programs/tlsbench_raw n $N
	done
	/programs/flushbench mode 0
	rmmod errandbuf || echo "errandbuf: rmmod FAILED"
done
echo "FLUSHBENCH DONE"
exec /bin/sh
