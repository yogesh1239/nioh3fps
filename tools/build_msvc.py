"""Build nioh3fps dinput8.dll with clang (x86_64-pc-windows-msvc) + MSVC link.exe + rc.exe.

Produces a standard MSVC-linked PE DLL with VERSIONINFO, Rich header, PE checksum,
and sanitized RSDS PDB metadata to minimize false positives on VirusTotal / Nexus Mods.

Usage:
  python tools/build_msvc.py [--release] [--out-dir build/msvc] [--package 0.3.2]
"""
import argparse
import os
import pathlib
import shutil
import subprocess
import sys
import zipfile

REPO = pathlib.Path(__file__).resolve().parents[1]

SRC_COMMON = [
    'src/proxy.c', 'src/init.c', 'src/hooks.c', 'src/factor.c', 'src/stubs.c',
    'src/config.c', 'src/logring.c', 'src/trace.c', 'src/writer.c', 'src/probe.c',
    'src/crash.c', 'src/aob.c', 'src/sysinfo.c', 'src/resolve.c', 'src/gate.c',
    'src/heartbeat.c', 'src/lockstep.c', 'src/consumer_probe.c',
    'src/consumer_math.c', 'src/overlay.c', 'src/cpu_fix.c',
]
ASM_SRC = [
    'src/probe_thunk.S',
    'src/heartbeat_leaf.S',
    'src/consumer_thunk.S',
    'src/cpu_walk.S',
]
MH_SRC = [
    'third_party/minhook/src/buffer.c',
    'third_party/minhook/src/hook.c',
    'third_party/minhook/src/trampoline.c',
    'third_party/minhook/src/hde/hde64.c',
]


def find_vcvars():
    vswhere = pathlib.Path(os.environ.get('ProgramFiles(x86)', r'C:\Program Files (x86)')) / \
        'Microsoft Visual Studio' / 'Installer' / 'vswhere.exe'
    if vswhere.exists():
        out = subprocess.check_output(
            [str(vswhere), '-latest', '-products', '*', '-requires',
             'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
             '-property', 'installationPath'],
            text=True,
        ).strip()
        if out:
            p = pathlib.Path(out) / 'VC' / 'Auxiliary' / 'Build' / 'vcvars64.bat'
            if p.exists():
                return p
    for yr in ('2022', '18', '2019'):
        for ed in ('Enterprise', 'Professional', 'Community', 'BuildTools'):
            p = pathlib.Path(rf'C:\Program Files\Microsoft Visual Studio\{yr}\{ed}\VC\Auxiliary\Build\vcvars64.bat')
            if p.exists():
                return p
            p = pathlib.Path(rf'C:\Program Files (x86)\Microsoft Visual Studio\{yr}\{ed}\VC\Auxiliary\Build\vcvars64.bat')
            if p.exists():
                return p
    return None


def load_msvc_env():
    if shutil.which('link') and shutil.which('rc') and os.environ.get('INCLUDE'):
        return dict(os.environ)
    vcvars = find_vcvars()
    if not vcvars:
        sys.exit('ERROR: Visual Studio C++ Build Tools (vcvars64.bat) not found')
    out = subprocess.check_output(
        f'cmd /s /c ""{vcvars}" >nul && set"',
        shell=True,
        text=True,
    )
    env = {}
    for line in out.splitlines():
        if '=' in line:
            k, v = line.split('=', 1)
            env[k] = v
    return env


def find_clang(env):
    for cand in [
        shutil.which('clang', path=env.get('PATH', '')),
        r'C:\Program Files\LLVM\bin\clang.exe',
        r'C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Tools\Llvm\x64\bin\clang.exe',
        r'C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Tools\Llvm\x64\bin\clang.exe',
    ]:
        if cand and pathlib.Path(cand).exists():
            return str(cand)
    sys.exit('ERROR: clang.exe not found (install LLVM or Visual Studio Clang component)')


def git_build_id():
    try:
        rev = subprocess.check_output(
            ['git', '-C', str(REPO), 'rev-parse', '--short=8', 'HEAD'],
            stderr=subprocess.DEVNULL, text=True
        ).strip()
        dirty = subprocess.check_output(
            ['git', '-C', str(REPO), 'status', '--porcelain', '--untracked-files=no',
             '--', 'src', 'third_party', 'Makefile', 'tests', 'tools'],
            stderr=subprocess.DEVNULL, text=True
        ).strip()
        return f'{rev}-dirty' if dirty else rev
    except Exception:
        return 'nogit'


def run(cmd, env):
    print('>', ' '.join(str(c) for c in cmd), flush=True)
    subprocess.run(cmd, env=env, cwd=str(REPO), check=True)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--release', action='store_true')
    ap.add_argument('--out-dir', default=None)
    ap.add_argument('--package', default=None, help='Version string (e.g. 0.3.2) to write nioh3fps-<ver>.zip')
    args = ap.parse_args()

    env = load_msvc_env()
    clang = find_clang(env)
    rc = shutil.which('rc', path=env.get('PATH', ''))
    link = shutil.which('link', path=env.get('PATH', ''))
    if not rc or not link:
        sys.exit('ERROR: rc.exe or link.exe not found in MSVC environment')

    bdir = REPO / (args.out_dir or ('build/msvc-release' if args.release else 'build/msvc'))
    odir = bdir / 'obj'
    mh_odir = odir / 'mh'
    odir.mkdir(parents=True, exist_ok=True)
    mh_odir.mkdir(parents=True, exist_ok=True)

    build_id = git_build_id()
    cflags = [
        '--target=x86_64-pc-windows-msvc',
        '-O2', '-mno-avx', '-std=gnu11', '-Wall', '-Wextra', '-fno-strict-aliasing',
        '-fms-extensions', '-fms-compatibility',
        '-D_CRT_SECURE_NO_WARNINGS', '-D_MD',
        '-Ithird_party/minhook/include',
        f'-DBUILD_ID="{build_id}"',
    ]
    if args.release:
        cflags.append('-DRELEASE')

    srcs = list(SRC_COMMON)
    if not args.release:
        srcs.append('src/toggle_file.c')

    objs = []
    for s in srcs:
        obj = odir / (pathlib.Path(s).stem + '.obj')
        run([clang, *cflags, '-c', s, '-o', str(obj)], env)
        objs.append(obj)

    for s in ASM_SRC:
        obj = odir / (pathlib.Path(s).stem + '.obj')
        run([clang, '--target=x86_64-pc-windows-msvc', '-Isrc', '-c', s, '-o', str(obj)], env)
        objs.append(obj)

    cl = shutil.which('cl', path=env.get('PATH', ''))
    for s in MH_SRC:
        obj = mh_odir / (pathlib.Path(s).stem + '.obj')
        if cl:
            run([cl, '/nologo', '/O2', '/MD', '/W0', '/Ithird_party/minhook/include', '/c', s, f'/Fo{obj}'], env)
        else:
            mh_flags = [
                '--target=x86_64-pc-windows-msvc',
                '-O2', '-mno-avx', '-std=gnu11', '-w', '-fms-extensions', '-fms-compatibility',
                '-include', 'intrin.h', '-D_CRT_SECURE_NO_WARNINGS', '-D_MD',
                '-Ithird_party/minhook/include',
            ]
            run([clang, *mh_flags, '-c', s, '-o', str(obj)], env)
        objs.append(obj)

    res = odir / 'version.res'
    rc_cmd = [rc, '/nologo', '/Isrc']
    if args.release:
        rc_cmd.append('/DRELEASE')
    rc_cmd += ['/fo', str(res), 'src/version.rc']
    run(rc_cmd, env)

    dll = bdir / 'dinput8.dll'
    pdb = bdir / 'dinput8.pdb'
    mapf = bdir / 'dinput8.map'
    run([
        link, '/NOLOGO', '/DLL', '/MACHINE:X64', '/SUBSYSTEM:WINDOWS',
        '/RELEASE', '/OPT:REF', '/OPT:ICF',
        '/DYNAMICBASE', '/HIGHENTROPYVA', '/NXCOMPAT',
        '/DEBUG:FULL', f'/PDB:{pdb}', '/PDBALTPATH:%_PDB%',
        f'/MAP:{mapf}',
        '/DEF:src/dinput8.def',
        f'/OUT:{dll}',
        *[str(o) for o in objs],
        str(res),
        'user32.lib', 'gdi32.lib', 'kernel32.lib',
        'msvcrt.lib', 'vcruntime.lib', 'ucrt.lib',
    ], env)

    ini_src = REPO / ('src/nioh3fps.release.ini' if args.release else 'src/nioh3fps.ini')
    shutil.copyfile(ini_src, bdir / 'nioh3fps.ini')
    (bdir / 'BUILD_ID.txt').write_text(f'BUILD_ID={build_id}\n')
    print(f'Built {dll} ({dll.stat().st_size} bytes), BUILD_ID={build_id}')

    if args.package:
        ver = args.package
        out_zip = bdir / f'nioh3fps-{ver}.zip'
        readme_txt = (
            f'nioh3fps {ver}\r\n'
            '\r\n'
            'INSTALL / UPDATE\r\n'
            'Close Nioh 3. Back up any existing dinput8.dll and nioh3fps.ini.\r\n'
            'Copy dinput8.dll and nioh3fps.ini beside Nioh3.exe in your game folder.\r\n'
            'If you have custom settings, you can keep your existing nioh3fps.ini\r\n'
            '(new optional settings default to Indicator=Toast and AllowSlowStart=0).\r\n'
            'Turn off frame generation (including external frame generation tools).\r\n'
            'On launch, a brief "nioh3fps ON" badge appears in the top-right corner,\r\n'
            'and nioh3fps.log records STATUS: ACTIVE.\r\n'
            '\r\n'
            'CONTROLS\r\n'
            'F10: turn the fix on/off.\r\n'
            'F9: mark a problem in the log.\r\n'
            'Ctrl+F10: save recent timing data.\r\n'
            '\r\n'
            'BUG REPORTS\r\n'
            'Copy Collect-Nioh3FpsLogs.bat into the game folder and run it to collect logs.\r\n'
            'Attach the resulting ZIP to your GitHub issue.\r\n'
            '\r\n'
            f'Build {build_id} (MSVC-linked).\r\n'
            'Full instructions and known issues: https://github.com/yogesh1239/nioh3fps\r\n'
            'To uninstall, close the game and remove dinput8.dll and nioh3fps.ini.\r\n'
        )
        with zipfile.ZipFile(out_zip, 'w', compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
            z.write(dll, 'dinput8.dll')
            z.write(bdir / 'nioh3fps.ini', 'nioh3fps.ini')
            z.write(REPO / 'tools' / 'Collect-Nioh3FpsLogs.bat', 'Collect-Nioh3FpsLogs.bat')
            z.write(REPO / 'LICENSE', 'LICENSE')
            z.write(REPO / 'third_party' / 'minhook' / 'LICENSE.txt', 'MinHook-LICENSE.txt')
            z.writestr('README.txt', readme_txt)
        print(f'Packaged {out_zip} ({out_zip.stat().st_size} bytes)')


if __name__ == '__main__':
    main()
