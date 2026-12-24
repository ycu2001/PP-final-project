import resource, subprocess, sys, time
t = time.time(); r = subprocess.run(sys.argv[1:]).returncode
ru = resource.getrusage(resource.RUSAGE_CHILDREN)
print(f"[time] wall={time.time()-t:.2f}s maxrss={ru.ru_maxrss//1024}MB rc={r}", flush=True)
sys.exit(r)
