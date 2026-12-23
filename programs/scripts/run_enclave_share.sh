#!/bin/sh
# Guest init for the enclave-share recipe (w12): each server beside a program that never sleeps.
# The ordinary nginx goes first: it is the control, and says what this VM's scheduling gives anyone.
set -u
echo "cos-vmimg: enclave-share"
eval "$(/programs/encnginx info)"
insmod /modules/errandbuf.ko gpa=${GPA:-0} len=${LEN:-0} || echo "errandbuf: insmod FAILED"
ip link set lo up 2>/dev/null || ifconfig lo 127.0.0.1 up
mkdir -p /nginx/html /nginx/logs; head -c 4096 /dev/urandom > /nginx/html/4k.bin
wait_port() { i=0; while [ $i -lt 100 ] && ! grep -q ":$1 .* 0A " /proc/net/tcp; do sleep 0.1; i=$((i + 1)); done; [ $i -lt 100 ]; }
/programs/encnginx serve & wait_port 20FB && echo "ENCLAVE: listening on 8443"
/nginx/sbin/nginx -c /nginx/conf/nginx.conf; wait_port 01BB && echo "STOCK: listening on 443"
ticks() { grep "^ *LOC\|timer" /proc/interrupts | head -2 | tr -s " " | cut -c1-40; }

echo "SHARE: a sleeper beside a hog (no nginx)"; ticks
( while :; do :; done ) & HOG=$!
sleep 1; echo "SHARE: slept 1 s beside the hog"; ticks
for p in 443 8443; do
	for n in 10 200; do
		echo "SHARE: port $p, $n requests beside the hog"
		/programs/tlsbench -port $p -n $n -s 4096 -p /4k.bin -c 1
	done
done
kill $HOG
echo "ENCLAVE_NGINX DONE"
exec /bin/sh
