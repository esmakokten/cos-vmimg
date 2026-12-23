#!/bin/sh
# Guest init for the enclave-nginx recipe (w12). Three servers run for the whole boot and serve the
# same files to the same client on this one vCPU; the arms are alternated size by size:
#   stock    443   the ordinary nginx
#   host     8444  the enclave's code, copies and checks in an ordinary process: no crossing
#   enclave  8443  the same code in the component
# host - stock is the cost of the software, enclave - host the cost of the crossing. Nothing prints
# while a client runs.
set -u
echo "cos-vmimg: enclave-nginx"
eval "$(/programs/encnginx info)"
echo "enclave: gpa ${GPA:-none} len ${LEN:-none}"
insmod /modules/errandbuf.ko gpa=${GPA:-0} len=${LEN:-0} || echo "errandbuf: insmod FAILED"
ip link set lo up 2>/dev/null || ifconfig lo 127.0.0.1 up
mkdir -p /nginx/html /nginx/logs
for s in 1 4 16 64; do head -c $((s * 1024)) /dev/urandom > /nginx/html/${s}k.bin; done

wait_port() { i=0; while [ $i -lt 100 ] && ! grep -q ":$1 .* 0A " /proc/net/tcp; do sleep 0.1; i=$((i + 1)); done; [ $i -lt 100 ]; }

echo "=== CROSSING: the errand alone"
/programs/encnginx null 10000

echo "=== START: nginx in the enclave"
/programs/encnginx serve & EP=$!
if wait_port 20FB; then echo "ENCLAVE: listening on 8443"; else
	echo "ENCLAVE: NOT listening"; cat /nginx/logs/enclave.log; /programs/encnginx stats failed; exec /bin/sh; fi
/programs/encnginx stats started
/nginx/sbin/nginx -c /nginx/conf/nginx.conf; wait_port 01BB && echo "STOCK: listening on 443"
( cd / && exec /programs/hostnginx ) & wait_port 20FC && echo "HOST: listening on 8444"
port_of() { case $1 in stock) echo 443 ;; host) echo 8444 ;; enclave) echo 8443 ;; esac; }

echo "=== CORRECT: every byte, 200 requests per size"
for s in 1 4 16 64; do /programs/filecheck 8443 /${s}k.bin /nginx/html/${s}k.bin 200; done
/programs/encnginx stats correct

echo "=== PERREQ: system calls of 1,000 keep-alive requests"
for s in 4 64; do
	/programs/encnginx stats before-${s}k
	/programs/tlsbench -port 8443 -n 1000 -s $((s * 1024)) -p /${s}k.bin -c 1
	/programs/encnginx stats after-${s}k
done

echo "=== TABLE: 10,000 keep-alive GETs over 10 connections, two rounds, arms alternated"
for round in 1 2; do
	for s in 1 4 16 64; do
		for arm in stock host enclave; do
			port=$(port_of $arm)
			echo "--- TABLE round=$round arm=$arm size=${s}k"
			/programs/tlsbench -port $port -n 10000 -s $((s * 1024)) -p /${s}k.bin -c 10
		done
	done
	for arm in stock host enclave; do
		port=$(port_of $arm)
		echo "--- TABLE round=$round arm=$arm handshakes"
		/programs/tlsbench -port $port -n 1000 -s 4096 -p /4k.bin -new
	done
done
/programs/encnginx stats end

echo "=== SHARE: does Linux still run others while nginx waits, and nginx while others run?"
# a CPU hog beside an idle enclave, then beside a loaded one
( i=0; while [ $i -lt 200000 ]; do i=$((i + 1)); done; echo "SHARE: hog finished beside the idle enclave" )
( while :; do :; done ) & HOG=$!
/programs/tlsbench -port 8443 -n 1000 -s 4096 -p /4k.bin -c 1
kill $HOG
kill -0 $EP 2>/dev/null && echo "ENCLAVE: still running"
echo "ENCLAVE_NGINX DONE"
exec /bin/sh
