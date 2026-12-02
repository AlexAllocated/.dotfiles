#!/usr/bin/env python3
"""Build and test the isolated Wine spatial proof. Does not install or activate it.

Requires Nix, Python, a C compiler, make, patch, and a running PipeWire-Pulse server.
All source, generated FIR data, binaries, prefix state and logs stay in --workdir.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess as S
import tarfile
import urllib.request

REV = 'dc26e61847081a1b5cb0733dc30feba6ee575482'
TAR_SHA256 = 'a07652adb965e657837e8013ecb525303fc733555c78a5295a63d48b0ca9a120'
HERE = Path(__file__).resolve().parent


def run(args, *, cwd=None, env=None, log=None, timeout=180):
    if log:
        with log.open('w') as output:
            S.run(list(map(str, args)), cwd=cwd, env=env, stdout=output,
                  stderr=S.STDOUT, check=True, timeout=timeout)
    else:
        S.run(list(map(str, args)), cwd=cwd, env=env, check=True, timeout=timeout)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--workdir', type=Path, default=Path.home()/'.cache/amps-spatial-proof-repro')
    parser.add_argument('--nixpkgs', default='nixpkgs', help='Nix flake reference; resolved metadata is recorded')
    args = parser.parse_args()
    work = args.workdir.resolve()
    marker = work/'.amps-proof'
    if work.exists() and any(work.iterdir()) and not marker.is_file():
        raise SystemExit('Refusing a nonempty directory that was not created by this proof runner')
    work.mkdir(parents=True, exist_ok=True)
    marker.touch()
    env = os.environ.copy()
    # Suppress per-user shell compiler flags; this is a dedicated build.
    for key in ('CC', 'CXX', 'CFLAGS', 'CPPFLAGS', 'LDFLAGS', 'WINEDLLPATH', 'WINEPREFIX'):
        env.pop(key, None)
    print('Resolving isolated build tools...', flush=True)
    packages = {}
    for name in ('autoconf', 'perl', 'bison', 'flex', 'libmysofa',
                 'pkgsCross.mingwW64.stdenv.cc', 'pkgsCross.mingwW64.windows.mcfgthreads',
                 'wineWow64Packages.stable'):
        output = S.check_output(['nix', 'build', '--no-link', '--print-out-paths',
                                 f'{args.nixpkgs}#{name}'], text=True)
        packages[name] = Path(output.strip().splitlines()[-1])
    metadata = json.loads(S.check_output(['nix', 'flake', 'metadata', '--json', args.nixpkgs]))
    (work/'toolchain.json').write_text(json.dumps({'nixpkgs': metadata['locked'],
        'packages': {k: str(v) for k, v in packages.items()}, 'wine_source': REV}, indent=2)+'\n')
    env['PATH'] = ':'.join(str(p/'bin') for p in packages.values())+':'+env['PATH']
    archive = work/'wine.tar.gz'
    if not archive.exists():
        print('Downloading pinned Valve Wine source...', flush=True)
        urllib.request.urlretrieve(f'https://codeload.github.com/ValveSoftware/wine/tar.gz/{REV}', archive)
    if hashlib.sha256(archive.read_bytes()).hexdigest() != TAR_SHA256:
        raise SystemExit('Wine archive checksum mismatch')
    source = work/f'wine-{REV}'
    if not source.exists():
        with tarfile.open(archive) as tar:
            tar.extractall(work, filter='data')
    # Restore only our single source file, then apply the checked-in patch.
    with tarfile.open(archive) as tar:
        original = tar.extractfile(f'wine-{REV}/dlls/mmdevapi/spatialaudio.c').read()
    (source/'dlls/mmdevapi/spatialaudio.c').write_bytes(original)
    run(['patch', '-p1', '-i', HERE/'wine-spatial.patch'], cwd=source, log=work/'patch.log')
    shutil.copyfile(HERE/'renderer.h', source/'dlls/mmdevapi/amps_renderer.h')
    sofa = packages['libmysofa']
    run(['python3', HERE/'generate_hrtf.py', sofa/'lib/libmysofa.so',
         sofa/'share/libmysofa/MIT_KEMAR_normal_pinna.sofa', source/'dlls/mmdevapi/hrtf_data.h'],
        log=work/'hrtf.json')
    print('Generating and building only mmdevapi...', flush=True)
    run(['perl', 'tools/make_requests'], cwd=source, env=env, log=work/'requests.log')
    run(['perl', 'tools/make_specfiles'], cwd=source, env=env, log=work/'specfiles.log')
    run(['python3', 'dlls/winevulkan/make_vulkan', '-x', 'vk.xml', '-X', 'video.xml'],
        cwd=source, env=env, log=work/'vulkan.log')
    run(['autoreconf', '-f'], cwd=source, env=env, log=work/'autoconf.log')
    build = work/'build'
    build.mkdir(exist_ok=True)
    run(['bash', source/'configure', '--enable-win64', '--without-x', '--without-wayland',
         '--without-freetype', '--without-alsa', '--without-pulse'], cwd=build, env=env,
        log=work/'configure.log')
    run(['make', '-j8', 'dlls/mmdevapi/x86_64-windows/mmdevapi.dll'], cwd=build, env=env,
        log=work/'build.log', timeout=600)
    cc = packages['pkgsCross.mingwW64.stdenv.cc']/'bin/x86_64-w64-mingw32-gcc'
    threads = packages['pkgsCross.mingwW64.windows.mcfgthreads']
    run([cc, '-O2', '-Wall', HERE/'client.c', '-o', work/'client.exe',
         f'-L{threads}/lib', '-lole32', '-luuid', '-static'], env=env, log=work/'client-build.log')
    for label, options in [('release', ['-O3']), ('sanitized', ['-O1', '-g', '-fsanitize=address,undefined'])]:
        run(['gcc', *options, '-Wall', '-Wextra', f'-I{source}/dlls/mmdevapi',
             HERE/'test_renderer.c', '-lm', '-o', work/f'renderer-{label}'], env=env)
        run([work/f'renderer-{label}'], log=work/f'renderer-{label}.log')
    wine = packages['wineWow64Packages.stable']/'bin/wine'
    wineserver = packages['wineWow64Packages.stable']/'bin/wineserver'
    prefix = work/'prefix'
    env.update(WINEPREFIX=str(prefix), WINEDEBUG='-all',
               WINEDLLOVERRIDES='winemenubuilder.exe=d')
    print('Running Windows API and signal tests through a temporary silent sink...', flush=True)
    sink = f'amps_spatial_proof_{os.getpid()}'
    module = S.check_output(['pactl', 'load-module', 'module-null-sink', f'sink_name={sink}',
                            'rate=48000', 'channels=2'], text=True).strip()
    env['PULSE_SINK'] = sink
    try:
        run([wine, 'wineboot', '-u'], env=env, log=work/'wineboot.log', timeout=90)
        run([wine, work/'client.exe', 'baseline'], env=env, log=work/'baseline.log', timeout=45)
        run([wineserver, '-w'], env=env, timeout=45)
        dll = prefix/'drive_c/windows/system32/mmdevapi.dll'
        if dll.is_symlink():
            dll.unlink()  # Never follow a runtime symlink into Steam or the Nix store.
        data = (build/'dlls/mmdevapi/x86_64-windows/mmdevapi.dll').read_bytes()
        # Wine refuses builtin-marked PE files in a native DLL override. Change
        # only the DOS stub label; no code, imports or executable sections change.
        assert data[64:80] == b'Wine builtin DLL'
        dll.write_bytes(data[:64]+b'AMPS proof DLL  '+data[80:])
        env.update(WINEDLLOVERRIDES='mmdevapi=n;winemenubuilder.exe=d', WINEDEBUG='+mmdevapi',
                   AMPS_PROOF_CAPTURE='Z:'+str(work/'render.f32').replace('/', '\\'))
        run([wine, work/'client.exe'], env=env, log=work/'client.log', timeout=45)
        run(['python3', HERE/'check_capture.py', work/'render.f32'], log=work/'capture-check.json')
    finally:
        # The prefix and sink belong exclusively to this runner.
        S.run([str(wineserver), '-k'], env=env, check=False)
        S.run(['pactl', 'unload-module', module], check=False)
    print(f'PASS. Inspect {work}/capture-check.json, client.log and renderer-release.log.')


if __name__ == '__main__':
    main()
