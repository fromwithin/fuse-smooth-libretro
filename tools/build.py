#!/usr/bin/env python3
"""Compile the core's sources, as listed in build/Makefile.common (read as
text, not run through make), and optionally link them.

usage: build.py [--link] [PATTERN...]
  PATTERN  only compile sources whose path contains one of these strings
  --link   link all objects into $OUT (a Linux or Windows shared library;
           Android cores are linked with android/linkandroid.sh instead)

Environment:
  CORE     the core's source tree (default: the tree this script is in)
  WORK     work directory (default: ~/fuse-smooth-work)
  OBJ      object directory (default: $WORK/obj)
  OUT      linked core (default: $WORK/fuse_smooth_libretro.so)
  CC       compiler, may include options (default: gcc)
  EXTRA    extra compile options
  LDEXTRA  extra link options; when set, -Wl,-no-undefined is left out
           (needed for -fsanitize builds)
  SKIPLINKONLY=1  with --link, link without compiling first
  ERRLEN   characters of compiler output shown per file (default 3000)
"""
import os, re, shlex, subprocess, sys, shutil
from concurrent.futures import ThreadPoolExecutor

HERE = os.path.dirname(os.path.abspath(__file__))
CORE = os.path.abspath(os.environ.get('CORE', os.path.join(HERE, '..')))
WORK = os.path.expanduser(os.environ.get('WORK', '~/fuse-smooth-work'))
OBJ = os.environ.get('OBJ', os.path.join(WORK, 'obj'))
OUT = os.environ.get('OUT', os.path.join(WORK, 'fuse_smooth_libretro.so'))
CC = shlex.split(os.environ.get('CC', 'gcc'))
EXTRA = shlex.split(os.environ.get('EXTRA', ''))

mk = open(os.path.join(CORE, 'build/Makefile.common')).read()
srcs = [m.replace('$(CORE_DIR)', CORE) for m in re.findall(r'^SOURCES_C \+= (\S+)', mk, re.M)]
incs = ['-I' + d.replace('$(CORE_DIR)', CORE) for d in re.findall(r'-I(\$\(CORE_DIR\)\S*)', mk)]

# The generated files that the core's Makefile would otherwise make
shutil.copy(os.path.join(CORE, 'src/config_fuse.h'), os.path.join(CORE, 'fuse/config.h'))
shutil.copy(os.path.join(CORE, 'src/config_libspectrum.h'), os.path.join(CORE, 'libspectrum/config.h'))
try:
    head = subprocess.run(['git', '-C', CORE, 'rev-parse', 'HEAD'], capture_output=True,
                          text=True, check=True).stdout.strip()
except (OSError, subprocess.CalledProcessError):
    head = 'unknown'
templ = open(os.path.join(CORE, 'etc/version.c.templ')).read()
version_c = os.path.join(CORE, 'src/version.c')
new = templ.replace('HASH', head)
if not os.path.exists(version_c) or open(version_c).read() != new:
    open(version_c, 'w').write(new)

flags = ['-O2', '-g', '-fPIC', '-DHAVE_CONFIG_H', '-Wall', '-ffunction-sections',
         '-fdata-sections'] + EXTRA + incs
only = [a for a in sys.argv[1:] if not a.startswith('-')]
link = '--link' in sys.argv

def objname(s):
    return os.path.join(OBJ, os.path.relpath(s, CORE)).rsplit('.', 1)[0] + '.o'

def comp(s):
    o = objname(s)
    os.makedirs(os.path.dirname(o), exist_ok=True)
    r = subprocess.run(CC + ['-c', s, '-o', o] + flags, capture_output=True, text=True)
    return s, r.returncode, r.stderr

todo = [s for s in srcs if not only or any(p in s for p in only)]
if os.environ.get('SKIPLINKONLY') != '1' or not link:
    fails = warns = 0
    with ThreadPoolExecutor(os.cpu_count()) as ex:
        for s, rc, err in ex.map(comp, todo):
            if rc:
                fails += 1
            if err.strip():
                warns += 1
                print('=====', os.path.relpath(s, CORE), 'FAILED' if rc else '')
                print(err[:int(os.environ.get('ERRLEN', '3000'))])
    print(f'{len(todo)} compiled, {fails} failed, {warns} with diagnostics')
    if fails:
        sys.exit(1)

if link:
    ldextra = shlex.split(os.environ.get('LDEXTRA', ''))
    cmd = (CC + ['-shared', '-o', OUT] + [objname(s) for s in srcs] + ldextra +
           ['-Wl,-version-script=' + os.path.join(CORE, 'build/link.T')] +
           ([] if ldextra else ['-Wl,-no-undefined']) + ['-Wl,--gc-sections', '-lm'])
    os.makedirs(os.path.dirname(os.path.abspath(OUT)), exist_ok=True)
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.stderr.strip():
        print(r.stderr[:20000])
    print('link', 'ok' if r.returncode == 0 else 'FAILED', OUT)
    sys.exit(r.returncode)
