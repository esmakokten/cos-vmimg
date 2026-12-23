#!/bin/sh
# Guest init for the enclave-split recipe (w12): where does the enclave's software cost go?
# Nine servers run for the whole boot; each arm differs from the one before it in one thing.
#   stock 443     the ordinary nginx
#   settings 8441 + the enclave's nginx settings: one process, no sendfile, OpenSSL without AVX-512
#   small 8445    + the component's C library (musl) and OpenSSL options; ordinary compiler flags,
#                   glibc's copy routines, system calls made directly
#   large 8446    + the component's compiler flags
#   musl 8447     + musl's memcpy, memmove and memset
#   layer 8448    + the copies through the shared buffer and the checks
#   host 8444     + the request record, the guest's loop, register clearing, stack switch
#   enclave 8443  + the component
#   hfast 8449    host with glibc's copy routines
# Round 2 runs the arms in reverse order. Nothing prints while a client runs.
set -u
echo "cos-vmimg: enclave-split"
eval "$(/programs/encnginx info)"
insmod /modules/errandbuf.ko gpa=${GPA:-0} len=${LEN:-0} || echo "errandbuf: insmod FAILED"
ip link set lo up 2>/dev/null || ifconfig lo 127.0.0.1 up
mkdir -p /nginx/html /nginx/logs
for s in 4 64; do head -c $((s * 1024)) /dev/urandom > /nginx/html/${s}k.bin; done
wait_port() { i=0; while [ $i -lt 100 ] && ! grep -q ":$1 .* 0A " /proc/net/tcp; do sleep 0.1; i=$((i + 1)); done; [ $i -lt 100 ]; }
up() { wait_port $(printf %04X $(port_of $1)) && echo "UP: $1" || echo "UP: $1 FAILED"; }
port_of() { case $1 in stock) echo 443 ;; settings) echo 8441 ;; small) echo 8445 ;; large) echo 8446 ;; musl) echo 8447 ;;
	layer) echo 8448 ;; host) echo 8444 ;; enclave) echo 8443 ;; hfast) echo 8449 ;; esac; }
FWD="stock settings small large musl layer host enclave hfast"
REV="hfast enclave host layer musl large small settings stock"

/programs/encnginx serve & up enclave
/nginx/sbin/nginx -c /nginx/conf/nginx.conf; up stock
{ echo "daemon off; master_process off;"
  sed -e 's/127.0.0.1:443/127.0.0.1:8441/' -e 's/sendfile on/sendfile off/' -e 's/error\.log/settings.log/' \
	-e 's/nginx\.pid/settings.pid/' /nginx/conf/nginx.conf; } > /nginx/conf/settings.conf
OPENSSL_ia32cap=":~0xd0230000" /nginx/sbin/nginx -c /nginx/conf/settings.conf & up settings
cd /
for a in small large musl layer hfast; do /programs/v-$a & up $a; done
/programs/hostnginx & up host

echo "=== CORRECT: every byte, 50 requests per size and arm"
for a in $FWD; do for s in 4 64; do /programs/filecheck $(port_of $a) /${s}k.bin /nginx/html/${s}k.bin 50; done; done

echo "=== TABLE: 10,000 keep-alive GETs over 10 connections, 1,000 handshakes"
for round in 1 2; do
	[ $round = 1 ] && order=$FWD || order=$REV
	for s in 4 64; do for a in $order; do
		echo "--- TABLE round=$round arm=$a size=${s}k"
		/programs/tlsbench -port $(port_of $a) -n 10000 -s $((s * 1024)) -p /${s}k.bin -c 10
	done; done
	for a in $order; do
		echo "--- TABLE round=$round arm=$a handshakes"
		/programs/tlsbench -port $(port_of $a) -n 1000 -s 4096 -p /4k.bin -new
	done
done
echo "ENCLAVE_NGINX DONE"
exec /bin/sh
