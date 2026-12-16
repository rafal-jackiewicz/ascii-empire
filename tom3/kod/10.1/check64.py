# Kompiluje podane pliki C jak dla procesora 64-bitowego i liczy ostrzeżenia oraz błędy.
#   python3 check64.py <kompilator> <MEMORY_GUARDS> plik.c ...
import subprocess, sys
compiler, guards, files = sys.argv[1], sys.argv[2], sys.argv[3:]
total = 0
for f in files:
    r = subprocess.run([compiler, '-m64', '-std=gnu11', '-ffreestanding', '-fno-builtin', '-mno-red-zone', '-Iinclude',
                        '-DMEMORY_GUARDS=' + guards, '-Wall', '-Wextra', '-c', '-o', '/dev/null', f], capture_output=True, text=True)
    n = sum(1 for line in r.stderr.split('\n') if 'warning:' in line or 'rror:' in line)
    if n:
        print('%s: %d' % (f, n))
        total += n
print('Pliki przenośne: %d, komunikatów przy kompilacji 64-bitowej: %d' % (len(files), total))
