#!/usr/bin/env python3
"""Run extra scheduler assertions in an isolated tree; leave course tests unchanged."""
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

source = Path(__file__).resolve().parents[1]
log_path = source.parent / 'scheduler-edges.log'
with tempfile.TemporaryDirectory(prefix='ucore-lab6-edges-') as tmp:
    tree = Path(tmp) / 'code'
    shutil.copytree(source, tree, ignore=shutil.ignore_patterns('obj', 'bin', '.git'))
    sys.argv = [str(tree / 'tools/inject.py'), str(tree)]
    injector = runpy.run_path(sys.argv[0])
    shutil.copy2(tree / 'tools/test_scheduler_edges.c', tree / 'kern/test/test_scheduler_edges.c')
    header = tree / 'kern/test/test_lab6.h'
    with header.open('a') as f:
        f.write('\nvoid test_scheduler_edges(void);\n')
    injector['insert_at_function_end'](str(tree / 'kern/schedule/sched.c'),
                                       'sched_init', 'test_scheduler_edges();')
    build = subprocess.run(['make', '-j4'], cwd=tree, capture_output=True, text=True)
    if build.returncode:
        log_path.write_text(build.stdout + build.stderr)
        raise SystemExit('Edge-test build failed; see ' + str(log_path))
    command = ['qemu-system-riscv64', '-machine', 'virt', '-nographic', '-bios', 'default',
               '-device', 'loader,file=bin/ucore.img,addr=0x80200000']
    try:
        run = subprocess.run(command, cwd=tree, capture_output=True, timeout=6)
        data = run.stdout + run.stderr
    except subprocess.TimeoutExpired as e:
        data = (e.stdout or b'') + (e.stderr or b'')
    log_path.write_bytes(data)
    text = data.decode(errors='replace')
    print('\n'.join(line for line in text.splitlines() if '[Test' in line or '[Edges]' in line))
    if '[Test Scheduler Edges] PASS' not in text or 'kernel panic' in text:
        raise SystemExit('Edge tests failed; see ' + str(log_path))
