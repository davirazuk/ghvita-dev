#!/usr/bin/env python3
"""The game for a PS5 that runs homebrew: a title's folder, to go in /data/homebrew/ (ShadowMountPlus shows it on the home screen).

  tools/ps5/setup.sh                        once: what it's built with, into the kit's folder (GHV_PS5_KIT, ~/.cache/ghvita-ps5)
  tools/ps5/build.py elf                    compiled and linked, and looked over: kit/build/app.elf
  tools/ps5/build.py title [ASSETS] [OUT]   and made a title of: OUT/PPSA99477 (build/ps5): the program, its name (tools/ps5/sce_sys) and pictures (kit/art: art.py), the game's art
        ASSETS: the assets folder of a package that's out (the Linux one's), its disc/ loose: this console's library can't open a file inside another one, as the Vita's and the phones' do with the packs

What's drawn goes through OpenGL's core profile (src/gl_core.c, proven on a PC by same.sh), SDL2 has the sound and the pads (tools/ps5/sdl), and tools/ps5/title.c what the console hasn't got.
The PS5 OpenGL SDK and the start-up code are GPL-3.0-or-later: a program made with this may only be given away with all of its source, as this repository is."""
import json, os, re, shutil, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
KIT = os.path.abspath(os.path.expanduser(os.environ.get('GHV_PS5_KIT') or '~/.cache/ghvita-ps5'))
TITLE = 'PPSA99477'
SDK, GL, PORTS, TMPL = (os.path.join(KIT, d) for d in ('sdk', 'gl/sdk', 'ports', 'template'))
OUT = os.path.join(KIT, 'build')
JOBS = os.environ.get('JOBS') or str(max(1, (os.cpu_count() or 2) // 2))
# not this console's: the Vita's own platform and Updater app
NOT_OURS = {'plat_vita.c', 'updater_main.c'}
PORT_LIBS = 'curl psl ssl crypto archive lzma zstd bz2 z xml2 iconv opus mpg123 vorbisfile vorbis ogg'.split()
# what the SDK's own C library has that a title can use as it is (the rest of it makes the kernel's calls itself, which only a payload may: title.c has those)
LIBC = 'arc4random assert fnmatch mktemp nl_langinfo no-locale strcasecmp'.split()
WRAP = 'malloc calloc realloc free posix_memalign malloc_usable_size fcntl pthread_create opendir readdir closedir'.split()


def run(*c, **k):
    return subprocess.run(c, check=True, text=True, stdout=subprocess.PIPE, **k).stdout


def audioin_stub():
    """an SDK-shaped import stub for libSceAudioIn, whose module the SDK has no stub for (audioin.s)"""
    os.makedirs(OUT, exist_ok=True)
    obj = os.path.join(OUT, 'libSceAudioIn.o')
    out = os.path.join(OUT, 'libSceAudioIn.so')
    run('clang', '--target=x86_64-unknown-linux-gnu', '-c', os.path.join(HERE, 'audioin.s'), '-o', obj)
    run(os.path.join(SDK, 'bin/ld.lld'), '-shared', '-soname', 'libSceAudioIn.sprx', '-o', out, obj)
    return out


def build_number():
    return int(os.environ.get('GHV_BUILD') or run('git', '-C', ROOT, 'rev-list', '--count', 'HEAD'))


def sources():
    """the same list every device is built from (CMakeLists.txt), and this one's own"""
    s = open(os.path.join(ROOT, 'CMakeLists.txt')).read()
    names = re.findall(r'src/[a-z0-9_]+\.c', re.search(r'set\(SRCS (.*?)\)', s, re.S).group(1))
    return [n for n in names if os.path.basename(n) not in NOT_OURS] + ['src/plat_sdl.c', 'src/gl_core.c']


def compile_all(build):
    obj = os.path.join(OUT, 'obj')
    os.makedirs(obj, exist_ok=True)
    cc = os.path.join(SDK, 'bin/prospero-clang')
    inc = ['-I%s/src' % ROOT, '-I%s/include' % GL] + ['-isystem' + os.path.join(KIT, d) for d in ('sdl/include', 'opusfile/include', 'ports/include', 'ports/include/opus')]
    flags = '-std=gnu99 -O2 -g1 -fno-math-errno -ffunction-sections -fdata-sections -fno-strict-aliasing -w -DGHV_CORE=1 -DSDL_MAIN_HANDLED -DGHV_BUILD=%d -DGHV_TITLE="\\"%s\\""' % (build, TITLE)
    rows = ['cc = %s' % cc, 'rule cc', '  command = $cc $flags $more %s -MD -MF $out.d -c $in -o $out' % ' '.join(inc), '  depfile = $out.d', '  deps = gcc', '  description = $in', 'flags = ' + flags]
    out = []
    for s in sources() + ['tools/ps5/title.c', os.path.join(KIT, 'gl/native-app/app_heap.c')]:
        o = os.path.join(obj, os.path.basename(s)[:-2] + '.o')
        rows += ['build %s: cc %s' % (o, os.path.join(ROOT, s))]
        if s in ('src/band3d.c', 'src/crowd3d.c'):
            rows += ['  more = -O3 -ffast-math']
        if s == 'src/aec.c':
            rows += ['  more = -ffast-math']
        if s == 'src/main.c':
            rows += ['  more = -Dmain=ghv_main']        # (title.c's main starts it)
        out.append(o)
    crt = os.path.join(obj, 'app_crt.o')
    rows += ['rule cxx', '  command = %s/bin/prospero-clang++ -std=c++20 -O2 -fno-exceptions -fno-rtti -c $in -o $out' % SDK, 'build %s: cxx %s/tooling/native/app_crt.cpp' % (crt, TMPL)]
    with open(os.path.join(OUT, 'build.ninja'), 'w') as f:
        f.write('\n'.join(rows) + '\n')
    subprocess.run(['nice', '-n', '19', 'ninja', '-j', JOBS, '-C', OUT], check=True)
    return [crt] + out


def link(objs):
    elf = os.path.join(OUT, 'app.elf')
    lc = os.path.join(OUT, 'libctitle.a')
    if not os.path.exists(lc):
        d = os.path.join(OUT, 'lc')
        os.makedirs(d, exist_ok=True)
        subprocess.run([os.path.join(SDK, 'bin/llvm-ar'), 'x', os.path.join(SDK, 'target/lib/libc.a')] + [n + '.o' for n in LIBC], check=True, cwd=d)
        subprocess.run([os.path.join(SDK, 'bin/llvm-ar'), 'rcs', lc] + [os.path.join(d, n + '.o') for n in LIBC], check=True)
    script = os.path.join(OUT, 'title.ld')
    with open(script, 'w') as f:
        f.write('INCLUDE %s/tooling/native/ps5-pie.ld\n' % TMPL + ''.join('PROVIDE(__%s_start = ADDR(.%s));\nPROVIDE(__%s_end = ADDR(.%s) + SIZEOF(.%s));\n' % (n, n, n, n, n) for n in ('eh_frame', 'eh_frame_hdr')))
    builtins = run('clang', '--print-resource-dir').strip() + '/lib/linux/libclang_rt.builtins-x86_64.a'
    lib = os.path.join(SDK, 'target/lib')
    agc = [os.path.join(GL, 'lib', n) for n in ('libSceAgc.so', 'libSceAgcDriver.so')]
    # (the two whose functions are nothing at run time come last, and look_over says if anything was taken from them)
    stubs = sorted(os.path.join(lib, n) for n in os.listdir(lib) if n.endswith('.so') and 'stub_weak' not in n and n not in NOWHERE) + [os.path.join(lib, n) for n in NOWHERE] + [audioin_stub()]
    c = [os.path.join(SDK, 'bin/prospero-lld'), '-T', script, '--eh-frame-hdr', '--gc-sections', '--version-script', os.path.join(TMPL, 'tooling/native/app-symbols.map'), '-e', '_start', '-u', 'ps5_agc_gate2_run',
         '-Map=' + os.path.join(OUT, 'app.map'), '-o', elf] + ['--wrap=' + w for w in WRAP] + objs + ['--start-group', os.path.join(KIT, 'sdl/libSDL2.a'), os.path.join(KIT, 'opusfile/libopusfile.a')]
    c += [os.path.join(PORTS, 'lib', 'lib%s.a' % n) for n in PORT_LIBS] + ['-L' + os.path.join(GL, 'lib'), '-L' + lib, '-lPS5OpenGL'] + [os.path.join(lib, n) for n in ('libunwind.a', 'libc++abi.a', 'libc++.a')]
    c += [builtins, lc, '--end-group'] + agc + ['--as-needed'] + stubs
    r = subprocess.run(c, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if r.returncode:
        sys.exit('it doesn\'t link:\n' + '\n'.join(sorted({l for l in r.stdout.splitlines() if 'error' in l})[:40]))
    return elf


# in the SDK's lists, but no library a title is given has them: what's taken from here is nothing at run time
NOWHERE = ['libkernel_sys.so', 'libScePosixForWebKit.so']


def names(*a):
    return {l.split()[-1].split('@')[0] for l in run(os.path.join(SDK, 'bin/llvm-nm'), *a, stderr=subprocess.DEVNULL).splitlines() if l.strip()}


def look_over(elf):
    """nothing it asks for may be missing on the console: it would start, and jump to address 0 the first time"""
    lib = os.path.join(SDK, 'target/lib')
    wants = names('-D', '--undefined-only', elf)
    there = set()
    for d, ns in ((lib, [n for n in os.listdir(lib) if n.endswith('.so') and 'stub_weak' not in n and n not in NOWHERE]), (os.path.join(GL, 'lib'), ['libSceAgc.so', 'libSceAgcDriver.so'])):
        for n in ns:
            there |= names('-D', '--defined-only', os.path.join(d, n))
    there |= names('-D', '--defined-only', audioin_stub())
    nothing = sorted(wants - there)
    if nothing:
        sys.exit('these would be nothing on the console (give them a stand-in in tools/ps5/title.c): ' + ' '.join(nothing))
    # (a kernel call made by the program itself is stopped on the spot)
    calls = [l for l in run('llvm-objdump', '-d', '--no-show-raw-insn', '--no-leading-addr', elf).splitlines() if l.strip() == 'syscall']
    print('%s: %.1f MB, asks the console for %d functions, all of them there%s' % (elf, os.path.getsize(elf) / 1048576, len(wants), '; %d KERNEL CALLS OF ITS OWN' % len(calls) if calls else ''))
    return elf


def title(elf, assets, to, build):
    tool, shim = os.path.join(KIT, 'host/ps5-native-tool'), os.path.join(KIT, 'host/libc.prx')
    if not os.path.exists(tool) or not os.path.exists(shim):
        sys.exit('the packer isn\'t built (tools/ps5/setup.sh packer): the program is linked and looked over, but it isn\'t a title yet')
    app = os.path.join(to, TITLE)
    import releases
    numbered = assets and os.path.realpath(app) == str(releases.folder(build))
    if numbered:
        releases.manifest(build).unlink(missing_ok=True)
    if os.path.isdir(app):
        shutil.rmtree(app)
    os.makedirs(os.path.join(app, 'sce_sys')), os.makedirs(os.path.join(app, 'sce_module'))
    raw = os.path.join(OUT, 'eboot.elf')
    lib = os.path.join(SDK, 'target/lib')
    subprocess.run([tool, 'link', '--in', elf, '--out', raw, '--stub-dir', lib, '--stub', audioin_stub(), '--stub', os.path.join(GL, 'lib/libSceAgc.so'), '--stub', os.path.join(GL, 'lib/libSceAgcDriver.so'),
                    '--module-sdk', '0x02000009', '--companion-sdk', '0x08050001', '--file-name', 'eboot.elf'], check=True)
    subprocess.run([tool, 'self', '--sign', '--in', raw, '--out', os.path.join(app, 'eboot.bin'), '--magic', '0x1D3D154F'], check=True)
    shutil.copy(shim, os.path.join(app, 'sce_module/libc.prx'))
    param = json.load(open(os.path.join(HERE, 'sce_sys/param.json')))
    param['contentVersion'] = '%02d.%03d.%03d' % (1 + build // 1000000, build // 1000 % 1000, build % 1000)
    with open(os.path.join(app, 'sce_sys/param.json'), 'w') as f:
        json.dump(param, f, indent=2)
    shutil.copy(os.path.join(ROOT, 'vita/icons/icon_512.png'), os.path.join(app, 'sce_sys/icon0.png'))
    for n in ('pic0.dds', 'pic1.dds'):              # (tools/ps5/art.py, from the game's own pictures)
        if os.path.exists(os.path.join(KIT, 'art', n)):
            shutil.copy(os.path.join(KIT, 'art', n), os.path.join(app, 'sce_sys', n))
    if assets:
        subprocess.run(['cp', '-r', '--reflink=auto', assets.rstrip('/'), os.path.join(app, 'assets')], check=True)
        for n in ('disc_bake.bin', 'disc_bake2.bin', 'update_token', 'ready_tex.bin', 'ready_tex.txt'):
            if os.path.exists(os.path.join(app, 'assets', n)):
                os.remove(os.path.join(app, 'assets', n))
    # (what's in its folders, for a console that won't let it look: title.c's by_list)
    seen = sorted((os.path.relpath(os.path.join(d, f), app).replace(os.sep, '/') for d, _, fs in os.walk(os.path.join(app, 'assets')) for f in fs), key=lambda r: r.encode('utf-8', 'surrogateescape'))
    with open(os.path.join(app, '.tree'), 'w', encoding='utf-8', errors='surrogateescape') as f:
        f.write(''.join(r + '\n' for r in seen))
    for d, _, fs in os.walk(app):
        os.chmod(d, 0o777)
        for f in fs:
            os.chmod(os.path.join(d, f), 0o777)     # (what isn't marked as a program isn't started, and FTP keeps none of this: ShadowMountPlus marks it again)
    print('%s: build %d, %d files, %.0f MB' % (app, build, sum(len(f) for _, _, f in os.walk(app)), sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(app) for f in fs) / 1048576))
    if numbered:
        releases.record(build)


def main():
    what, a = sys.argv[1] if len(sys.argv) > 1 else '', sys.argv[2:]
    if what not in ('elf', 'title'):
        sys.exit(__doc__)
    for d in (SDK, GL, PORTS, TMPL, os.path.join(KIT, 'sdl/libSDL2.a')):
        if not os.path.exists(d):
            sys.exit('%s isn\'t there: tools/ps5/setup.sh first' % d)
    n = build_number()
    elf = look_over(link(compile_all(n)))
    if what == 'title':
        title(elf, a[0] if a else None, a[1] if len(a) > 1 else os.path.join(ROOT, 'build/ps5'), n)


main()
