# Run ps of procps-ng on SaeOS (make procps-test), after our own.
/bin/ps -ef
/test/ps
/test/ps -ef
/test/ps aux
/test/ps -eLf
/test/ps -p 1 -o pid,ppid,pgid,sid,tty,stat,nlwp,psr,ni,comm,args
/test/ps -p 1 -o exe
/test/ps -C klog-screen -o args
echo "procps test: PASS"
