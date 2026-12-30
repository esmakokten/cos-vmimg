#!/bin/sh
# Guest init for the enclave-split2 recipe (w12): the rebuilt enclave's overhead, one part at a time.
# Each arm differs from the one before it in one thing.
#   stock 443     the ordinary nginx (glibc, static)
#   noavx 8441    + OpenSSL told not to use AVX-512
#   settings 8442 + one process, no sendfile
#   opts 8445     + OpenSSL configured with the enclave's options (no threads, and the rest)
#   optso2 8446   + OpenSSL at -O2 instead of its own -O3
#   musl 8447     + musl instead of glibc, with glibc's AVX copy routines; system calls made directly
#   check 8448    + the system-call layer and its checks, without copying nginx's bytes
#   copy 8449     + those copies, through the shared buffer
#   helper 8450   + the request record, and the helper that reads it and makes the call
#   host 8444     + register clearing and stack switch: the enclave's exact code, in a guest process
#   enclave 8443  + the component: the crossing
# Then the crossing measured in place: cycles inside the enclave and around it.
set -u
echo "cos-vmimg: enclave-split2"
eval "$(/programs/encnginx info)"
insmod /modules/errandbuf.ko gpa=${GPA:-0} len=${LEN:-0} || echo "errandbuf: insmod FAILED"
ip link set lo up 2>/dev/null || ifconfig lo 127.0.0.1 up
mkdir -p /nginx/html /nginx/logs
for s in 4 64; do head -c $((s * 1024)) /dev/urandom > /nginx/html/${s}k.bin; done
wait_port() { i=0; while [ $i -lt 100 ] && ! grep -q ":$1 .* 0A " /proc/net/tcp; do sleep 0.1; i=$((i + 1)); done; [ $i -lt 100 ]; }
up() { wait_port $(printf %04X $(port_of $1)) && echo "UP: $1" || echo "UP: $1 FAILED"; }
port_of() { case $1 in stock) echo 443 ;; noavx) echo 8441 ;; settings) echo 8442 ;; opts) echo 8445 ;; optso2) echo 8446 ;;
	musl) echo 8447 ;; check) echo 8448 ;; copy) echo 8449 ;; helper) echo 8450 ;; host) echo 8444 ;; enclave) echo 8443 ;; time) echo 8451 ;; esac; }
FWD="stock noavx settings opts optso2 musl check copy helper host enclave"
REV="enclave host helper copy check musl optso2 opts settings noavx stock"
conf() { sed -e "s/127.0.0.1:443/127.0.0.1:$(port_of $1)/" -e "s/error\.log/$1.log/" -e "s/nginx\.pid/$1.pid/" /nginx/conf/nginx.conf; }
one() { { echo "daemon off; master_process off;"; conf $1 | sed 's/sendfile on/sendfile off/'; } > /nginx/conf/$1.conf; }
MASK=":~0xd0230000"

/programs/encnginx null 10000
/programs/encnginx serve & up enclave
/nginx/sbin/nginx -c /nginx/conf/nginx.conf; up stock
conf noavx > /nginx/conf/noavx.conf; OPENSSL_ia32cap=$MASK /nginx/sbin/nginx -c /nginx/conf/noavx.conf; up noavx
one settings; OPENSSL_ia32cap=$MASK /nginx/sbin/nginx -c /nginx/conf/settings.conf & up settings
for a in opts optso2; do one $a; OPENSSL_ia32cap=$MASK /programs/g-$a -c /nginx/conf/$a.conf & up $a; done
cd /
for a in musl check copy helper time; do /programs/w-$a & up $a; done
/programs/hostnginx & up host

echo "=== CORRECT: every byte, 50 requests per size and arm"
for a in $FWD; do for s in 4 64; do /programs/filecheck $(port_of $a) /${s}k.bin /nginx/html/${s}k.bin 50; done; done

echo "=== TABLE: 10,000 keep-alive GETs over 10 connections, 1,000 handshakes"
for round in 1 2 3 4; do
	[ $((round % 2)) = 1 ] && order=$FWD || order=$REV
	for s in 4 64; do for a in $order; do
		echo "--- TABLE round=$round arm=$a size=${s}k"
		/programs/tlsbench -port $(port_of $a) -n 10000 -s $((s * 1024)) -p /${s}k.bin -c 10
	done; done
	[ $round -le 2 ] && for a in $order; do
		echo "--- TABLE round=$round arm=$a handshakes"
		/programs/tlsbench -port $(port_of $a) -n 1000 -s 4096 -p /4k.bin -new
	done
done

echo "=== TIMING: cycles inside the errand and around it, 10,000 requests"
for s in 4 64; do for r in 1 2; do
	/programs/encnginx time on
	echo "--- TIMING arm=enclave size=${s}k"
	/programs/tlsbench -port 8443 -n 10000 -s $((s * 1024)) -p /${s}k.bin -c 10
	/programs/encnginx time off
	echo "--- TIMING arm=host size=${s}k"
	/programs/tlsbench -port 8451 -n 10000 -s $((s * 1024)) -p /${s}k.bin -c 10
done; done
/programs/encnginx stats end
echo "ENCLAVE_NGINX DONE"
exec /bin/sh
