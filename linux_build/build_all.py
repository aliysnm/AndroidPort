#!/usr/bin/env python3
import glob
import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..'))
SRC = os.path.join(ROOT, 'src')
OUT = os.path.join(ROOT, 'output')
RUN = os.path.join(OUT, 'run')
BIN64 = os.path.join(OUT, 'bin64')
LIB32_LINK = os.path.join(OUT, 'lib32_link')
HOST_INC = os.path.join(OUT, 'host_inc')
COMPAT_INC = os.path.join(ROOT, 'compat', 'linux_include')
REDIRECT = os.path.join(ROOT, 'compat', 'redirect_linux.txt')
RPATH32 = f"-Wl,-rpath,'$$ORIGIN:$$ORIGIN/../lib32' -Wl,-rpath-link,{RUN}"
RPATH32_ARG = "-Wl,-rpath,$ORIGIN:$ORIGIN/../lib32"
RPATH32_SH = f"-Wl,-rpath,'$ORIGIN:$ORIGIN/../lib32' -Wl,-rpath-link,{RUN}"
JOBS = str(max(2, os.cpu_count() or 4))

BASE32 = (
    "-m32 -fPIC -U_FORTIFY_SOURCE -D_FORTIFY_SOURCE=0 -DHAVE_SYS_UIO_H=1 -w "
    "-fno-delete-null-pointer-checks -fno-strict-aliasing -fwrapv"
)


def run_cmd(cmd, cwd=None):
    res = subprocess.run(cmd, cwd=cwd, shell=isinstance(cmd, str))
    if res.returncode != 0:
        raise RuntimeError("Command failed: %s" % (cmd,))


def pkg_flags(pkgs, kind):
    res = subprocess.run(['pkg-config', kind] + pkgs, capture_output=True, text=True)
    return res.stdout.strip() if res.returncode == 0 else ''


def safe_inc_flags(pkgs):
    raw = pkg_flags(pkgs, '--cflags-only-I')
    out = []
    for tok in raw.split():
        if tok.startswith('-I') and '/x86_64-linux-gnu' not in tok and '/aarch64-linux-gnu' not in tok:
            if tok not in out:
                out.append(tok)
    return ' '.join(out)


def is_elf32(path):
    try:
        with open(path, 'rb') as f:
            return f.read(5) == b'\x7fELF\x01'
    except OSError:
        return False


def find_lib32(patterns):
    dirs = ['/usr/lib/i386-linux-gnu', '/lib/i386-linux-gnu', '/usr/lib32', '/usr/lib', '/lib']
    for d in dirs:
        if not os.path.isdir(d):
            continue
        for pat in patterns:
            matches = sorted(glob.glob(os.path.join(d, pat)), key=len)
            for m in matches:
                if os.path.isfile(m) and is_elf32(m):
                    return m
    return None


def prepare_host_compat():
    os.makedirs(LIB32_LINK, exist_ok=True)
    os.makedirs(HOST_INC, exist_ok=True)
    wanted = {
        'libSDL2.so': ['libSDL2.so', 'libSDL2-2.0.so*'],
        'libpng.so': ['libpng.so', 'libpng16.so*'],
        'libjpeg.so': ['libjpeg.so', 'libjpeg.so.*'],
        'libz.so': ['libz.so', 'libz.so.*'],
        'libGL.so': ['libGL.so', 'libGL.so.*'],
        'libX11.so': ['libX11.so', 'libX11.so.*'],
        'libavformat.so': ['libavformat.so', 'libavformat.so.*'],
        'libavcodec.so': ['libavcodec.so', 'libavcodec.so.*'],
        'libswscale.so': ['libswscale.so', 'libswscale.so.*'],
        'libswresample.so': ['libswresample.so', 'libswresample.so.*'],
        'libavutil.so': ['libavutil.so', 'libavutil.so.*'],
    }
    missing = []
    for link_name, pats in wanted.items():
        target = find_lib32(pats)
        dst = os.path.join(LIB32_LINK, link_name)
        if os.path.lexists(dst):
            os.unlink(dst)
        if target:
            os.symlink(target, dst)
        else:
            missing.append(link_name)

    if os.path.isdir('/usr/include/x86_64-linux-gnu/SDL2') and not os.path.isdir('/usr/include/i386-linux-gnu/SDL2'):
        sdl_d = os.path.join(HOST_INC, 'SDL2')
        os.makedirs(sdl_d, exist_ok=True)
        for fn in os.listdir('/usr/include/x86_64-linux-gnu/SDL2'):
            dst = os.path.join(sdl_d, fn)
            if os.path.lexists(dst):
                os.unlink(dst)
            os.symlink(os.path.join('/usr/include/x86_64-linux-gnu/SDL2', fn), dst)

    if os.path.isfile('/usr/include/x86_64-linux-gnu/jconfig.h') and not os.path.isfile('/usr/include/i386-linux-gnu/jconfig.h') and not os.path.isfile('/usr/include/jconfig.h'):
        dst = os.path.join(HOST_INC, 'jconfig.h')
        if os.path.lexists(dst):
            os.unlink(dst)
        os.symlink('/usr/include/x86_64-linux-gnu/jconfig.h', dst)

    for sub in ['libavcodec', 'libavformat', 'libavutil', 'libswresample', 'libswscale']:
        dst = os.path.join(HOST_INC, sub)
        if os.path.lexists(dst):
            os.unlink(dst)
        for base in ['/usr/include/i386-linux-gnu', '/usr/include', '/usr/include/ffmpeg', '/usr/include/x86_64-linux-gnu']:
            cand = os.path.join(base, sub)
            if os.path.isdir(cand):
                if base != '/usr/include':
                    os.symlink(cand, dst)
                break
    return missing


def check_toolchain(selected, missing_libs):
    for tool in ['gcc', 'g++', 'ninja', 'objcopy', 'pkg-config']:
        if not shutil.which(tool):
            raise RuntimeError(f"Missing build tool: {tool}. Run ./linux_build/setup_deps.sh first.")
    probe = subprocess.run(
        ['gcc', '-m32', '-x', 'c', '-', '-o', os.path.join(OUT, '.probe32')],
        input='int main(void){return 0;}\n',
        text=True,
        capture_output=True,
    )
    probe_bin = os.path.join(OUT, '.probe32')
    if os.path.exists(probe_bin):
        os.unlink(probe_bin)
    if probe.returncode != 0:
        raise RuntimeError(f"32-bit C compilation (gcc -m32) failed. Run ./linux_build/setup_deps.sh first.\n{probe.stderr.strip()}")
    need_libs = set()
    if 'camera' in selected:
        need_libs.update(['libavformat.so', 'libavcodec.so', 'libswscale.so', 'libavutil.so'])
    if 'audio' in selected:
        need_libs.update(['libavformat.so', 'libavcodec.so', 'libswresample.so', 'libavutil.so'])
    if 'gles' in selected:
        need_libs.update(['libGL.so', 'libX11.so'])
    if 'surface' in selected:
        need_libs.update(['libSDL2.so', 'libpng.so', 'libjpeg.so', 'libz.so'])
    still_missing = sorted(need_libs.intersection(missing_libs))
    if still_missing:
        raise RuntimeError(f"Missing 32-bit libraries: {', '.join(still_missing)}. Run ./linux_build/setup_deps.sh first.")
    if 'host_tools' in selected and not pkg_flags(['gtk+-3.0'], '--cflags'):
        raise RuntimeError("Missing GTK3 development headers (gtk+-3.0). Run ./linux_build/setup_deps.sh first.")


def write_ninja(path, lines):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    with open(path, 'w', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')


def ninja_escape(s):
    return s.replace('$', '$$').replace(' ', '$ ').replace(':', '$:')


def run_ninja(build_dir):
    run_cmd(['ninja', '-C', build_dir, '-j', JOBS])


def copy_files(files, dest_dirs):
    for d in dest_dirs:
        os.makedirs(d, exist_ok=True)
        for f in files:
            shutil.copy2(f, os.path.join(d, os.path.basename(f)))


def parse_mk_list(mk_path, var_name):
    text = open(mk_path, encoding='utf-8', errors='ignore').read()
    text = text.replace('\\\n', ' ')
    out = []
    pat = re.compile(r'^\s*' + re.escape(var_name) + r'\s*[:+]?=\s*(.*)$', re.M)
    for m in pat.finditer(text):
        for tok in m.group(1).split():
            if tok and not tok.startswith('$'):
                out.append(tok)
    return out


def build_dexdump():
    d = os.path.join(OUT, 'dexdump')
    os.makedirs(d, exist_ok=True)
    incs = (
        f"-I{SRC}/dalvik -I{SRC}/system-core/include "
        f"-I{SRC}/libnativehelper/include/nativehelper "
        f"-I{SRC}/safe-iop/include -I{SRC}/zlib/src"
    )
    lines = [
        f"rule cc\n  command = gcc -m32 -O2 -w -std=gnu99 -Wno-error=implicit-function-declaration -DHAVE_OFF64_T -DHAVE_SYS_UIO_H=1 $extra {incs} -c $in -o $out",
        f"rule cxx\n  command = g++ -m32 -O2 -w -std=gnu++98 -fpermissive -DHAVE_OFF64_T -DHAVE_SYS_UIO_H=1 $extra {incs} -c $in -o $out",
        "rule link\n  command = g++ -m32 -o $out $in -lpthread",
    ]
    objs = []
    for c in sorted(glob.glob(f"{SRC}/zlib/src/*.c")):
        o = os.path.join(d, 'z_' + os.path.basename(c) + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(c)}")
        objs.append(o)
    for c in [f"{SRC}/system-core/liblog/logd_write.c", f"{SRC}/system-core/liblog/fake_log_device.c"]:
        o = os.path.join(d, 'log_' + os.path.basename(c) + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(c)}\n  extra = -DFAKE_LOG_DEVICE=1")
        objs.append(o)
    for cpp in sorted(glob.glob(f"{SRC}/dalvik/libdex/*.cpp")):
        o = os.path.join(d, 'dex_' + os.path.basename(cpp) + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(cpp)}")
        objs.append(o)
    dexdump_cpp = f"{SRC}/dalvik/dexdump/DexDump.cpp"
    o = os.path.join(d, 'DexDump.o')
    lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(dexdump_cpp)}\n  extra = -DNDEBUG")
    objs.append(o)
    out_bin = os.path.join(OUT, 'dexdump_bin')
    lines.append(f"build {ninja_escape(out_bin)}: link " + ' '.join(ninja_escape(x) for x in objs))
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)


def build_dalvik():
    d = os.path.join(OUT, 'dalvik')
    os.makedirs(d, exist_ok=True)
    common = (
        f"{BASE32} -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN "
        f"-DHAVE_POSIX_FILEMAP -DNDEBUG "
        f"-I{COMPAT_INC} -I{SRC}/dalvik -I{SRC}/dalvik/vm -I{SRC}/system-core/include "
        f"-I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper "
        f"-I{SRC}/safe-iop/include -I{SRC}/zlib/src"
    )
    cxx_flags = (
        f"{common} -O1 -std=gnu++98 -fpermissive -DANDROID_SMP=1 -DDVM_SHOW_EXCEPTION=1 "
        f'-DARCH_VARIANT=\\"x86\\" -DDVM_JMP_TABLE_MTERP=1 -DMTERP_STUB '
        f"-include {COMPAT_INC}/compat.h"
    )
    cc_flags = (
        f"{common} -O2 -std=gnu99 -Wno-error=implicit-function-declaration "
        f"-Wno-error=incompatible-pointer-types -Wno-error=int-conversion -DFAKE_LOG_DEVICE=1"
    )

    dp_src = open(f"{SRC}/dalvik/vm/analysis/DexPrepare.cpp", encoding='utf-8').read()
    dp_src = 'extern "C" int compat_run_dexopt(const char* const* argv);\n' + dp_src
    dp_src = dp_src.replace('pid = fork();', 'pid = 0;')
    dp_src = dp_src.replace('execv(execFile, const_cast<char**>(argv));', 'return compat_run_dexopt(argv) == 0;')
    dp_out = os.path.join(d, 'vm_analysis_DexPrepare.cpp')
    open(dp_out, 'w', encoding='utf-8').write(dp_src)

    th_src = open(f"{SRC}/dalvik/vm/Thread.cpp", encoding='utf-8').read()
    th_src = th_src.replace('assert(self != NULL);', 'if (self == NULL) return;')
    th_out = os.path.join(d, 'vm_Thread.cpp')
    open(th_out, 'w', encoding='utf-8').write(th_src)

    iasm_src = open(f"{SRC}/dalvik/vm/mterp/out/InterpAsm-x86.S", encoding='utf-8').read()
    iasm_src = iasm_src.replace('#include "../common/', f'#include "{SRC}/dalvik/vm/mterp/common/')
    iasm_src = re.sub(r'(?m)^\s*\.section\s+\.rodata\b', '    .text', iasm_src)
    iasm_out = os.path.join(d, 'InterpAsm-x86.S')
    open(iasm_out, 'w', encoding='utf-8').write(iasm_src)

    lines = [
        f"rule cc_raw\n  command = gcc {cc_flags} $extra -c $in -o $out",
        f"rule cc_red\n  command = gcc {cc_flags} $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule cxx_red\n  command = g++ {cxx_flags} $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule asm\n  command = gcc -m32 -DANDROID_SMP=1 -DDVM_JMP_TABLE_MTERP=1 -DMTERP_STUB -I{SRC}/dalvik/vm -c $in -o $out",
        f"rule so\n  command = g++ -m32 -shared -Wl,-z,notext -Wl,-z,noexecstack -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{d} $libs\n  rspfile = $out.rsp\n  rspfile_content = $in",
        f"rule bin\n  command = g++ -m32 {RPATH32} -o $out $in -L{d} $libs",
    ]

    compat_objs = []
    for name in ['ashmem.c', 'binder_client.c', 'crash.c', 'cutils_extra.c', 'file_path.c', 'owner.c', 'process.c', 'properties.c', 'start.c']:
        src_f = os.path.join(ROOT, 'compat', 'src_linux', name)
        o = os.path.join(d, 'compat_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: cc_raw {ninja_escape(src_f)}\n  extra = -include {COMPAT_INC}/compat.h")
        compat_objs.append(o)
    for src_f in [f"{SRC}/system-core/liblog/logd_write.c", f"{SRC}/system-core/liblog/fake_log_device.c"] + sorted(glob.glob(f"{SRC}/zlib/src/*.c")):
        o = os.path.join(d, 'compat_ext_' + os.path.basename(src_f) + '.o')
        lines.append(f"build {ninja_escape(o)}: cc_red {ninja_escape(src_f)}")
        compat_objs.append(o)
    libcompat = os.path.join(d, 'libcompat.so')
    lines.append(f"build {ninja_escape(libcompat)}: so " + ' '.join(ninja_escape(x) for x in compat_objs) + "\n  libs = -lpthread -ldl -lrt")

    nh_objs = []
    for name in ['JniConstants.cpp', 'JNIHelp.cpp', 'toStringArray.cpp']:
        src_f = f"{SRC}/libnativehelper/{name}"
        o = os.path.join(d, 'nh_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx_red {ninja_escape(src_f)}")
        nh_objs.append(o)
    libnh = os.path.join(d, 'libnativehelper.so')
    lines.append(f"build {ninja_escape(libnh)}: so " + ' '.join(ninja_escape(x) for x in nh_objs) + f" | {ninja_escape(libcompat)}\n  libs = -lcompat -lpthread")

    dvm_objs = []
    excl = re.compile(r'/(compiler|arch)/|/test/(?!TestHash\.cpp)|/mterp/(?!Mterp\.cpp|out/InterpC-portable\.cpp)|/os/android\.cpp|/alloc/(Copying|DlMalloc)\.cpp|/interp/Jit\.cpp|/analysis/DexPrepare\.cpp|/vm/Thread\.cpp')
    for root_dir, _, files in os.walk(f"{SRC}/dalvik/vm"):
        for fn in sorted(files):
            if not fn.endswith('.cpp'):
                continue
            full = os.path.join(root_dir, fn)
            rel = '/' + os.path.relpath(full, f"{SRC}/dalvik").replace('\\', '/')
            if excl.search(rel):
                continue
            o = os.path.join(d, 'vm_' + rel.strip('/').replace('/', '_') + '.o')
            extra = '-DHAVE_POSIX_CLOCKS' if fn == 'Misc.cpp' else ''
            lines.append(f"build {ninja_escape(o)}: cxx_red {ninja_escape(full)}\n  extra = {extra}")
            dvm_objs.append(o)
    for src_f in sorted(glob.glob(f"{SRC}/dalvik/libdex/*.cpp")) + [
        f"{SRC}/dalvik/vm/arch/x86/Hints386ABI.cpp",
        f"{SRC}/dalvik/vm/mterp/out/InterpC-x86.cpp",
        dp_out,
        th_out,
        os.path.join(ROOT, 'compat', 'dvm', 'dlmalloc_wrap.cpp'),
    ]:
        o = os.path.join(d, 'dvm_' + os.path.basename(src_f) + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx_red {ninja_escape(src_f)}")
        dvm_objs.append(o)
    dlm_c = os.path.join(ROOT, 'compat', 'dvm', 'dlmalloc_extra.c')
    dlm_o = os.path.join(d, 'dlmalloc_extra.o')
    lines.append(f"build {ninja_escape(dlm_o)}: cc_raw {ninja_escape(dlm_c)}")
    dvm_objs.append(dlm_o)
    for asm_f, tag in [(f"{SRC}/dalvik/vm/arch/x86/Call386ABI.S", 'Call386ABI.o'), (iasm_out, 'InterpAsm-x86.o')]:
        o = os.path.join(d, tag)
        lines.append(f"build {ninja_escape(o)}: asm {ninja_escape(asm_f)}")
        dvm_objs.append(o)
    libdvm = os.path.join(d, 'libdvm.so')
    lines.append(f"build {ninja_escape(libdvm)}: so " + ' '.join(ninja_escape(x) for x in dvm_objs) + f" | {ninja_escape(libnh)} {ninja_escape(libcompat)}\n  libs = -lnativehelper -lcompat -lpthread -ldl -lm")

    dvm_main_o = os.path.join(d, 'dalvikvm.o')
    lines.append(f"build {ninja_escape(dvm_main_o)}: cxx_red {ninja_escape(os.path.join(ROOT, 'launcher', 'dalvikvm.cpp'))}")
    dalvikvm_bin = os.path.join(d, 'dalvikvm')
    lines.append(f"build {ninja_escape(dalvikvm_bin)}: bin {ninja_escape(dvm_main_o)} | {ninja_escape(libdvm)}\n  libs = -ldvm -lcompat -lpthread -ldl")

    dexopt_o = os.path.join(d, 'OptMain.o')
    lines.append(f"build {ninja_escape(dexopt_o)}: cxx_red {ninja_escape(f'{SRC}/dalvik/dexopt/OptMain.cpp')}")
    dexopt_bin = os.path.join(d, 'dexopt')
    lines.append(f"build {ninja_escape(dexopt_bin)}: bin {ninja_escape(dexopt_o)} | {ninja_escape(libdvm)} {ninja_escape(libnh)} {ninja_escape(libcompat)}\n  libs = -ldvm -lnativehelper -lcompat -lpthread -ldl")

    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libcompat, libnh, libdvm, dalvikvm_bin, dexopt_bin], [RUN])


def build_javacore():
    d = os.path.join(OUT, 'javacore')
    os.makedirs(d, exist_ok=True)
    common = f"{BASE32} -O2 -DNDEBUG"
    compat_f = f"-D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN -DHAVE_POSIX_FILEMAP -I{COMPAT_INC}"
    icu_base = f"-DU_STATIC_IMPLEMENTATION -DUCHAR_TYPE=uint16_t -D_REENTRANT -DU_HAVE_NL_LANGINFO_CODESET=0 -I{SRC}/icu4c/common -I{SRC}/icu4c/i18n"
    icu_data = '-DICU_DATA_DIR_PREFIX_ENV_VAR=\\"ANDROID_ROOT\\" -DICU_DATA_DIR=\\"/usr/icu\\"'
    c_warn = "-std=gnu99 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion"

    lines = [
        f"rule icu_cxx\n  command = g++ {common} -std=gnu++98 -fpermissive {icu_base} $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule icu_cc\n  command = gcc {common} {c_warn} {icu_base} $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule crypto_cc\n  command = gcc {common} {c_warn} -DL_ENDIAN -I{SRC}/openssl -I{SRC}/openssl/include -I{SRC}/openssl/crypto -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule expat_cc\n  command = gcc {common} -std=gnu99 -DHAVE_EXPAT_CONFIG_H -DXML_STATIC -I{SRC}/expat -I{SRC}/expat/lib -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule fdlibm_cc\n  command = gcc {common} -std=gnu99 -D_IEEE_LIBM -D__LITTLE_ENDIAN -ffloat-store -I{SRC}/fdlibm -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule java_cxx\n  command = g++ {common} -std=gnu++11 -fpermissive {compat_f} -I{COMPAT_INC}/relative/x/y {icu_base} -DXML_STATIC -include {COMPAT_INC}/compat.h -I{SRC}/libcore/include -I{SRC}/libcore/luni/src/main/native -I{SRC}/openssl/include -I{SRC}/zlib/src -I{SRC}/expat/lib -I{SRC}/fdlibm -I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper -I{SRC}/system-core/include -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        "rule ar\n  command = rm -f $out && ar rcs $out @$out.rsp\n  rspfile = $out.rsp\n  rspfile_content = $in",
        f"rule so\n  command = g++ -m32 -shared -Wl,-Bsymbolic -Wl,--exclude-libs,libcrypto.a,libicu.a,libexpat.a,libfdlibm.a -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{OUT}/dalvik -lnativehelper -lcompat -lpthread -ldl -lm\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]

    icu_objs = []
    for sub, extra in [('common', f'{icu_data} -DU_COMMON_IMPLEMENTATION'), ('i18n', '-DU_I18N_IMPLEMENTATION'), ('stubdata', f'{icu_data} -DU_COMMON_IMPLEMENTATION')]:
        for fn in sorted(glob.glob(f"{SRC}/icu4c/{sub}/*.c") + glob.glob(f"{SRC}/icu4c/{sub}/*.cpp")):
            rule = 'icu_cc' if fn.endswith('.c') else 'icu_cxx'
            o = os.path.join(d, f"icu_{sub}_{os.path.basename(fn)}.o")
            lines.append(f"build {ninja_escape(o)}: {rule} {ninja_escape(fn)}\n  extra = {extra}")
            icu_objs.append(o)
    libicu = os.path.join(d, 'libicu.a')
    lines.append(f"build {ninja_escape(libicu)}: ar " + ' '.join(ninja_escape(x) for x in icu_objs))

    crypto_objs = []
    inc_pat = re.compile(r'^crypto/(bn|err|lhash|stack|buffer|bio)/|^crypto/(cryptlib|mem|mem_dbg|mem_clr|ex_data|o_str|o_time|o_init|o_dir|o_fips)\.c$')
    exc_pat = re.compile(r'err_all|b_sock|bss_(acpt|conn|dgram|sock|log|bio)')
    for rel in parse_mk_list(f"{SRC}/openssl/Crypto-config.mk", 'common_src_files'):
        if inc_pat.search(rel) and not exc_pat.search(rel):
            full = os.path.join(SRC, 'openssl', rel)
            if os.path.exists(full):
                o = os.path.join(d, 'cr_' + rel.replace('/', '_') + '.o')
                lines.append(f"build {ninja_escape(o)}: crypto_cc {ninja_escape(full)}")
                crypto_objs.append(o)
    rnd_o = os.path.join(d, 'cr_random_linux.o')
    lines.append(f"build {ninja_escape(rnd_o)}: crypto_cc {ninja_escape(os.path.join(ROOT, 'compat', 'src_linux', 'random_linux.c'))}")
    crypto_objs.append(rnd_o)
    libcrypto = os.path.join(d, 'libcrypto.a')
    lines.append(f"build {ninja_escape(libcrypto)}: ar " + ' '.join(ninja_escape(x) for x in crypto_objs))

    expat_objs = []
    for name in ['xmlparse.c', 'xmlrole.c', 'xmltok.c']:
        full = f"{SRC}/expat/lib/{name}"
        o = os.path.join(d, 'ex_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: expat_cc {ninja_escape(full)}")
        expat_objs.append(o)
    libexpat = os.path.join(d, 'libexpat.a')
    lines.append(f"build {ninja_escape(libexpat)}: ar " + ' '.join(ninja_escape(x) for x in expat_objs))

    fdlibm_objs = []
    for full in sorted(glob.glob(f"{SRC}/fdlibm/*.c")):
        o = os.path.join(d, 'fd_' + os.path.basename(full) + '.o')
        lines.append(f"build {ninja_escape(o)}: fdlibm_cc {ninja_escape(full)}")
        fdlibm_objs.append(o)
    libfdlibm = os.path.join(d, 'libfdlibm.a')
    lines.append(f"build {ninja_escape(libfdlibm)}: ar " + ' '.join(ninja_escape(x) for x in fdlibm_objs))

    java_objs = []
    for rel in parse_mk_list(f"{SRC}/libcore/luni/src/main/native/sub.mk", 'LOCAL_SRC_FILES'):
        if 'libcore_net_RawSocket' in rel:
            continue
        full = os.path.join(SRC, 'libcore', 'luni', 'src', 'main', 'native', rel)
        if os.path.exists(full):
            o = os.path.join(d, 'jv_' + rel.replace('/', '_') + '.o')
            lines.append(f"build {ninja_escape(o)}: java_cxx {ninja_escape(full)}")
            java_objs.append(o)
    for full, tag in [
        (f"{SRC}/libcore/dalvik/src/main/native/org_apache_harmony_dalvik_NativeTestTarget.cpp", 'jv_NativeTestTarget.o'),
        (os.path.join(ROOT, 'compat', 'java', 'rawsocket_stub.cpp'), 'jv_rawsocket.o'),
    ]:
        o = os.path.join(d, tag)
        lines.append(f"build {ninja_escape(o)}: java_cxx {ninja_escape(full)}")
        java_objs.append(o)

    libjc = os.path.join(d, 'libjavacore.so')
    all_inputs = java_objs + [libicu, libcrypto, libexpat, libfdlibm]
    lines.append(f"build {ninja_escape(libjc)}: so " + ' '.join(ninja_escape(x) for x in all_inputs))
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libjc], [RUN])


def build_binder():
    d = os.path.join(OUT, 'binder')
    os.makedirs(d, exist_ok=True)
    common = (
        f"{BASE32} -O2 -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN "
        f"-DHAVE_POSIX_FILEMAP -DNDEBUG -DANDROID_SMP=1 "
        f"-I{COMPAT_INC} -I{SRC}/system-core/include -I{SRC}/frameworks-native/include "
        f"-I{SRC}/safe-iop/include -include {COMPAT_INC}/android.h"
    )
    lines = [
        f"rule cxx\n  command = g++ {common} -std=gnu++98 -fpermissive $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule cc\n  command = gcc {common} -std=gnu99 -Wno-error=implicit-function-declaration $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule daemon\n  command = gcc -m32 -O2 -Wall -I{COMPAT_INC} -c $in -o $out",
        f"rule so\n  command = g++ -m32 -shared -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{d} -L{OUT}/dalvik $libs\n  rspfile = $out.rsp\n  rspfile_content = $in",
        f"rule bin\n  command = g++ -m32 {RPATH32} -o $out $in -L{d} -L{OUT}/dalvik $libs",
    ]
    lib_objs = []
    utils_files = [
        'RefBase.cpp', 'SharedBuffer.cpp', 'Static.cpp', 'String8.cpp', 'String16.cpp', 'Unicode.cpp',
        'VectorImpl.cpp', 'Threads.cpp', 'Timers.cpp', 'misc.cpp', 'SystemClock.cpp', 'Looper.cpp',
        'BasicHashtable.cpp', 'JenkinsHash.cpp', 'FileMap.cpp', 'Log.cpp',
    ]
    for fn in utils_files:
        extra = '-DHAVE_POSIX_CLOCKS' if fn in ('Timers.cpp', 'SystemClock.cpp', 'Looper.cpp') else ''
        o = os.path.join(d, 'utils_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{SRC}/system-core/libutils/{fn}')}\n  extra = {extra}")
        lib_objs.append(o)
    cutils_files = [
        'atomic.c', 'strdup16to8.c', 'strdup8to16.c', 'native_handle.c',
        'threads.c', 'trace.c', 'socket_local_client.c', 'socket_local_server.c',
    ]
    for fn in cutils_files:
        extra = '-DHAVE_ANDROID_OS' if fn == 'trace.c' else ''
        o = os.path.join(d, 'cutils_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(f'{SRC}/system-core/libcutils/{fn}')}\n  extra = {extra}")
        lib_objs.append(o)
    binder_files = [
        'AppOpsManager.cpp', 'Binder.cpp', 'BpBinder.cpp', 'BufferedTextOutput.cpp', 'Debug.cpp',
        'IAppOpsCallback.cpp', 'IAppOpsService.cpp', 'IInterface.cpp', 'IMemory.cpp', 'IPCThreadState.cpp',
        'IPermissionController.cpp', 'IServiceManager.cpp', 'MemoryDealer.cpp', 'MemoryBase.cpp',
        'MemoryHeapBase.cpp', 'Parcel.cpp', 'PermissionCache.cpp', 'ProcessState.cpp', 'Static.cpp', 'TextOutput.cpp',
    ]
    for fn in binder_files:
        extra = '-DHAVE_ANDROID_OS' if fn == 'IPCThreadState.cpp' else ''
        o = os.path.join(d, 'binder_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{SRC}/frameworks-native/libs/binder/{fn}')}\n  extra = {extra}")
        lib_objs.append(o)

    libbinder = os.path.join(d, 'libbinder.so')
    lines.append(f"build {ninja_escape(libbinder)}: so " + ' '.join(ninja_escape(x) for x in lib_objs) + "\n  libs = -lcompat -lpthread -lrt")

    sm_objs = []
    for fn in ['service_manager.c', 'binder.c']:
        o = os.path.join(d, 'sm_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(f'{SRC}/frameworks-native/cmds/servicemanager/{fn}')}")
        sm_objs.append(o)
    sm_bin = os.path.join(d, 'servicemanager')
    lines.append(f"build {ninja_escape(sm_bin)}: bin " + ' '.join(ninja_escape(x) for x in sm_objs) + f" | {ninja_escape(libbinder)}\n  libs = -lbinder -lcompat -lpthread")

    for name, src_f in [
        ('service', f"{SRC}/frameworks-native/cmds/service/service.cpp"),
        ('dumpsys', f"{SRC}/frameworks-native/cmds/dumpsys/dumpsys.cpp"),
    ]:
        o = os.path.join(d, name + '.o')
        b = os.path.join(d, name)
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(src_f)}")
        lines.append(f"build {ninja_escape(b)}: bin {ninja_escape(o)} | {ninja_escape(libbinder)}\n  libs = -lbinder -lcompat -lpthread")

    bd_o = os.path.join(d, 'binderd.o')
    bd_bin = os.path.join(d, 'binderd')
    lines.append(f"build {ninja_escape(bd_o)}: daemon {ninja_escape(os.path.join(ROOT, 'binder', 'binderd.c'))}")
    lines.append(f"build {ninja_escape(bd_bin)}: bin {ninja_escape(bd_o)}\n  libs = -lpthread")

    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libbinder, sm_bin, os.path.join(d, 'service'), os.path.join(d, 'dumpsys'), bd_bin], [RUN])


def build_skia():
    d = os.path.join(OUT, 'skia')
    os.makedirs(d, exist_ok=True)
    cfg = open(f"{SRC}/skia/include/core/SkUserConfig.h", encoding='utf-8').read()
    cfg = cfg.replace('#define SK_SUPPORT_GPU 1', '#define SK_SUPPORT_GPU 0')
    cfg_out = os.path.join(d, 'SkUserConfig.h')
    open(cfg_out, 'w', encoding='utf-8').write(cfg)

    base = (
        f"{BASE32} -O2 -msse2 -mfpmath=sse -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS "
        f"-DHAVE_LITTLE_ENDIAN -DNDEBUG -Wno-error=implicit-function-declaration -Wno-error=int-conversion "
        f"-I{COMPAT_INC} -I{SRC}/system-core/include -I{SRC}/zlib/src"
    )
    skia_incs = ' '.join(f"-I{SRC}/skia/{p}" for p in [
        'include/core', 'include/config', 'include/effects', 'include/gpu', 'include/images',
        'include/lazy', 'include/pathops', 'include/pdf', 'include/pipe', 'include/ports',
        'include/utils', 'include/xml', 'src/core', 'src/image', 'src/images', 'src/lazy',
        'src/opts', 'src/sfnt', 'src/utils',
    ]) + f" -I{SRC}/skia -I{SRC}/freetype/include -I{SRC}/libpng -I{SRC}/giflib -I{SRC}/jpeg -I{SRC}/webp/include -I{SRC}/expat/lib"
    skia_defs = (
        f"-DANDROID -DSK_BUILD_FOR_ANDROID -DSK_BUILD_FOR_ANDROID_FRAMEWORK -DSK_RELEASE "
        f"-D__BYTE_ORDER=1234 -D__BIG_ENDIAN=4321 -DANDROID_LARGE_MEMORY_DEVICE -DDCT_IFAST_SUPPORTED "
        f"-DSK_USE_FREETYPE_EMBOLDEN -DSK_FONTHOST_FREETYPE_RUNTIME_VERSION=0x020400 -DSK_CAN_USE_DLOPEN=0 "
        f"-DXML_STATIC -include {COMPAT_INC}/android.h -include {cfg_out} -include sys/system_properties.h"
    )
    lines = [
        f"rule skia_cxx\n  command = g++ {base} -std=gnu++98 -fpermissive {skia_defs} {skia_incs} $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule skia_cc\n  command = gcc {base} -std=gnu99 {skia_defs} {skia_incs} -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule ft_cc\n  command = gcc {base} -std=gnu99 -DFT2_BUILD_LIBRARY -DDARWIN_NO_CARBON -I{SRC}/freetype/builds -I{SRC}/freetype/include -I{SRC}/libpng -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule png_cc\n  command = gcc {base} -std=gnu89 -I{SRC}/libpng -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule jpg_cc\n  command = gcc {base} -std=gnu99 -DUSE_ANDROID_ASHMEM -DAVOID_TABLES -DANDROID_TILE_BASED_DECODE -include {COMPAT_INC}/android.h -I{SRC}/jpeg -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule gif_cc\n  command = gcc {base} -std=gnu99 -DHAVE_CONFIG_H -I{SRC}/giflib -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule webp_cc\n  command = gcc {base} -std=gnu99 -I{SRC}/webp -I{SRC}/webp/include -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule z_cc\n  command = gcc {base} -std=gnu99 -include unistd.h -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule so\n  command = g++ -m32 -shared -Wl,-Bsymbolic -Wl,--exclude-libs,libexpat.a -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{OUT}/dalvik -L{OUT}/binder -lbinder -lcompat -lpthread -lm\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    objs = []
    mk = open(f"{SRC}/skia/Android.mk", encoding='utf-8', errors='ignore').read()
    excl = re.compile(r'(?i)(_arm|neon|SkUtilsArm|^src/gpu/|^src/pdf/|_PDF\.cpp|_Gpu\.cpp|utils/android/ashmem|Sk(BitmapProcState|BlitMask|BlitRow|BlurImage|Morphology|Utils)_opts_none)')
    for rel in sorted(set(re.findall(r'src/[\w/]+\.(?:cpp|c)', mk))):
        if excl.search(rel):
            continue
        full = os.path.join(SRC, 'skia', rel)
        if not os.path.exists(full):
            continue
        rule = 'skia_cc' if rel.endswith('.c') else 'skia_cxx'
        o = os.path.join(d, 'sk_' + rel.replace('/', '_') + '.o')
        lines.append(f"build {ninja_escape(o)}: {rule} {ninja_escape(full)}")
        objs.append(o)
    for name in ['opts_check_SSE2', 'SkBitmapFilter_opts_SSE2', 'SkBitmapProcState_opts_SSE2', 'SkBlitRect_opts_SSE2', 'SkBlitRow_opts_SSE2', 'SkBlurImage_opts_SSE2', 'SkMorphology_opts_SSE2', 'SkUtils_opts_SSE2']:
        full = f"{SRC}/skia/src/opts/{name}.cpp"
        o = os.path.join(d, 'sk_sse2_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: skia_cxx {ninja_escape(full)}")
        objs.append(o)
    ssse3 = f"{SRC}/skia/src/opts/SkBitmapProcState_opts_SSSE3.cpp"
    o = os.path.join(d, 'sk_ssse3.o')
    lines.append(f"build {ninja_escape(o)}: skia_cxx {ninja_escape(ssse3)}\n  extra = -mssse3")
    objs.append(o)

    ft_mk = open(f"{SRC}/freetype/Android.mk", encoding='utf-8', errors='ignore').read()
    for rel in sorted(set(re.findall(r'src/[\w/]+\.c', ft_mk))):
        full = os.path.join(SRC, 'freetype', rel)
        if os.path.exists(full):
            o = os.path.join(d, 'ft_' + rel.replace('/', '_') + '.o')
            lines.append(f"build {ninja_escape(o)}: ft_cc {ninja_escape(full)}")
            objs.append(o)
    for name in ['png', 'pngerror', 'pngget', 'pngmem', 'pngpread', 'pngread', 'pngrio', 'pngrtran', 'pngrutil', 'pngset', 'pngtrans', 'pngwio', 'pngwrite', 'pngwtran', 'pngwutil']:
        full = f"{SRC}/libpng/{name}.c"
        o = os.path.join(d, 'png_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: png_cc {ninja_escape(full)}")
        objs.append(o)
    for name in ['jcapimin', 'jcapistd', 'jccoefct', 'jccolor', 'jcdctmgr', 'jchuff', 'jcinit', 'jcmainct', 'jcmarker', 'jcmaster', 'jcomapi', 'jcparam', 'jcphuff', 'jcprepct', 'jcsample', 'jctrans', 'jdapimin', 'jdapistd', 'jdatadst', 'jdatasrc', 'jdcoefct', 'jdcolor', 'jddctmgr', 'jdhuff', 'jdinput', 'jdmainct', 'jdmarker', 'jdmaster', 'jdmerge', 'jdphuff', 'jdpostct', 'jdsample', 'jdtrans', 'jerror', 'jfdctflt', 'jfdctfst', 'jfdctint', 'jidctflt', 'jidctfst', 'jidctint', 'jidctred', 'jquant1', 'jquant2', 'jutils', 'jmemmgr', 'jmem-ashmem']:
        full = f"{SRC}/jpeg/{name}.c"
        o = os.path.join(d, 'jpg_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: jpg_cc {ninja_escape(full)}")
        objs.append(o)
    for name in ['dgif_lib', 'gifalloc', 'gif_err']:
        full = f"{SRC}/giflib/{name}.c"
        o = os.path.join(d, 'gif_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: gif_cc {ninja_escape(full)}")
        objs.append(o)
    for sub in ['dec', 'dsp', 'enc', 'utils']:
        for full in sorted(glob.glob(f"{SRC}/webp/src/{sub}/*.c")):
            bn = os.path.basename(full)
            if 'neon' in bn or 'cpu-features' in bn:
                continue
            o = os.path.join(d, f"wp_{sub}_{bn}.o")
            lines.append(f"build {ninja_escape(o)}: webp_cc {ninja_escape(full)}")
            objs.append(o)
    for name in ['adler32', 'compress', 'crc32', 'deflate', 'infback', 'inffast', 'inflate', 'inftrees', 'trees', 'uncompr', 'zutil']:
        full = f"{SRC}/zlib/src/{name}.c"
        o = os.path.join(d, 'z_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: z_cc {ninja_escape(full)}")
        objs.append(o)

    libskia = os.path.join(d, 'libskia.so')
    lines.append(f"build {ninja_escape(libskia)}: so " + ' '.join(ninja_escape(x) for x in objs + [f"{OUT}/javacore/libexpat.a"]))
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libskia], [RUN])


def build_crypto():
    d = os.path.join(OUT, 'crypto')
    inc_d = os.path.join(d, 'include')
    os.makedirs(inc_d, exist_ok=True)
    open(os.path.join(inc_d, 'buildinf.h'), 'w').write('#define CFLAGS "gcc -m32"\n#define PLATFORM "linux-x86"\n#define DATE "2026"\n')
    common = f"{BASE32} -O2 -DNDEBUG -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN -DHAVE_POSIX_FILEMAP -I{COMPAT_INC}"
    c_warn = "-std=gnu99 -Wno-error=implicit-function-declaration -Wno-error=incompatible-pointer-types -Wno-error=int-conversion"
    lines = [
        f"rule cr_cc\n  command = gcc {common} {c_warn} -include {COMPAT_INC}/compat.h -DL_ENDIAN -I{inc_d} -I{SRC}/openssl -I{SRC}/openssl/include -I{SRC}/openssl/crypto -I{SRC}/openssl/crypto/asn1 -I{SRC}/openssl/crypto/evp -I{SRC}/openssl/crypto/modes -I{SRC}/zlib/src -I{SRC}/system-core/include -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule jv_cxx\n  command = g++ {common} -std=gnu++11 -fpermissive -I{COMPAT_INC}/relative/x/y -include {COMPAT_INC}/compat.h -I{SRC}/libcore/include -I{SRC}/libcore/luni/src/main/native -I{SRC}/openssl/include -I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper -I{SRC}/system-core/include -DJNI_JARJAR_PREFIX=com/android/ -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        "rule ar\n  command = rm -f $out && ar rcs $out @$out.rsp\n  rspfile = $out.rsp\n  rspfile_content = $in",
        f"rule so\n  command = g++ -m32 -shared -Wl,-Bsymbolic -Wl,--exclude-libs,libopenssl.a -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{OUT}/dalvik -L{OUT}/javacore -ljavacore -lnativehelper -lcompat -lpthread -ldl\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    objs = []
    exc = re.compile(r'bss_log|ui_openssl|rand_unix')
    seen = set()
    for mk in [f"{SRC}/openssl/Crypto-config.mk", f"{SRC}/openssl/Ssl-config.mk"]:
        for rel in parse_mk_list(mk, 'common_src_files'):
            if rel in seen or exc.search(rel):
                continue
            seen.add(rel)
            full = os.path.join(SRC, 'openssl', rel)
            if os.path.exists(full):
                o = os.path.join(d, 'ossl_' + rel.replace('/', '_') + '.o')
                lines.append(f"build {ninja_escape(o)}: cr_cc {ninja_escape(full)}")
                objs.append(o)
    libossl = os.path.join(d, 'libopenssl.a')
    lines.append(f"build {ninja_escape(libossl)}: ar " + ' '.join(ninja_escape(x) for x in objs))

    nc_o = os.path.join(d, 'NativeCrypto.o')
    rs_o = os.path.join(d, 'random_linux.o')
    lines.append(f"build {ninja_escape(nc_o)}: jv_cxx {ninja_escape(f'{SRC}/libcore/crypto/src/main/native/org_conscrypt_NativeCrypto.cpp')}")
    lines.append(f"build {ninja_escape(rs_o)}: cr_cc {ninja_escape(os.path.join(ROOT, 'compat', 'src_linux', 'random_linux.c'))}")
    libjc = os.path.join(d, 'libjavacrypto.so')
    lines.append(f"build {ninja_escape(libjc)}: so {ninja_escape(nc_o)} {ninja_escape(rs_o)} {ninja_escape(libossl)}")
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libjc], [RUN, os.path.join(ROOT, 'image', 'system', 'lib')])


def build_gui():
    d = os.path.join(OUT, 'gui')
    os.makedirs(d, exist_ok=True)
    common = (
        f"{BASE32} -O2 -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN "
        f"-DNDEBUG -DANDROID_SMP=1 -DHAVE_ANDROID_OS -D__STDC_LIMIT_MACROS "
        f"-I{COMPAT_INC} -I{SRC}/system-core/include -I{SRC}/frameworks-native/include "
        f"-I{SRC}/frameworks-native/opengl/include -I{SRC}/libhardware/include -I{SRC}/safe-iop/include "
        f"-include {COMPAT_INC}/android.h"
    )
    sql_f = (
        f"-D_FILE_OFFSET_BITS=64 -DSQLITE_DISABLE_DIRSYNC -DSQLITE_OS_UNIX=1 -DSQLITE_OS_WIN=0 "
        f"-DSQLITE_THREADSAFE=2 -DSQLITE_TEMP_STORE=3 -DSQLITE_OMIT_LOAD_EXTENSION -DSQLITE_HAVE_ISNAN "
        f"-DHAVE_USLEEP=1 -DHAVE_UTIME -DHAVE_POSIX_FALLOCATE=1 -DSQLITE_DEFAULT_JOURNAL_SIZE_LIMIT=1048576 "
        f"-DSQLITE_POWERSAFE_OVERWRITE=1 -DSQLITE_DEFAULT_FILE_FORMAT=4 -DSQLITE_DEFAULT_AUTOVACUUM=1 "
        f"-DSQLITE_ENABLE_MEMORY_MANAGEMENT=1 -DSQLITE_ENABLE_FTS3 -DSQLITE_ENABLE_FTS3_BACKWARDS "
        f"-DSQLITE_ENABLE_FTS4 -DSQLITE_OMIT_BUILTIN_TEST -DSQLITE_OMIT_COMPILEOPTION_DIAGS "
        f"-DSQLITE_DEFAULT_FILE_PERMISSIONS=0600 -I{SRC}/sqlite/dist -I{SRC}/sqlite/android "
        f"-I{SRC}/icu4c/common -I{SRC}/icu4c/i18n -DU_STATIC_IMPLEMENTATION -DUCHAR_TYPE=uint16_t"
    )
    lines = [
        f"rule cxx\n  command = g++ {common} -std=gnu++98 -fpermissive $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule cc\n  command = gcc {common} -std=gnu99 -Wno-error=implicit-function-declaration $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule so\n  command = g++ -m32 -shared -Wl,-Bsymbolic -Wl,--exclude-libs,libicu.a -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{d} -L{OUT}/dalvik -L{OUT}/binder $libs\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    egl_o = os.path.join(d, 'egl_stub.o')
    libegl = os.path.join(d, 'libEGL.so')
    lines.append(f"build {ninja_escape(egl_o)}: cc {ninja_escape(os.path.join(ROOT, 'compat', 'gralloc', 'egl_stub.c'))}")
    lines.append(f"build {ninja_escape(libegl)}: so {ninja_escape(egl_o)}\n  libs =")

    gui_objs = []
    for sub, flist in [
        ('frameworks-native/libs/ui', ['Fence.cpp', 'GraphicBuffer.cpp', 'GraphicBufferAllocator.cpp', 'GraphicBufferMapper.cpp', 'PixelFormat.cpp', 'Rect.cpp', 'Region.cpp', 'UiConfig.cpp']),
        ('frameworks-native/libs/gui', ['BitTube.cpp', 'BufferItemConsumer.cpp', 'BufferQueue.cpp', 'ConsumerBase.cpp', 'CpuConsumer.cpp', 'DisplayEventReceiver.cpp', 'GraphicBufferAlloc.cpp', 'GuiConfig.cpp', 'IConsumerListener.cpp', 'IDisplayEventConnection.cpp', 'IGraphicBufferAlloc.cpp', 'IGraphicBufferConsumer.cpp', 'IGraphicBufferProducer.cpp', 'ISensorEventConnection.cpp', 'ISensorServer.cpp', 'ISurfaceComposer.cpp', 'ISurfaceComposerClient.cpp', 'LayerState.cpp', 'Sensor.cpp', 'SensorEventQueue.cpp', 'SensorManager.cpp', 'Surface.cpp', 'SurfaceComposerClient.cpp', 'SurfaceControl.cpp']),
        ('frameworks-native/libs/input', ['Input.cpp', 'InputDevice.cpp', 'InputTransport.cpp', 'Keyboard.cpp', 'KeyCharacterMap.cpp', 'KeyLayoutMap.cpp', 'VelocityControl.cpp', 'VelocityTracker.cpp', 'VirtualKeyMap.cpp']),
        ('system-core/libutils', ['PropertyMap.cpp', 'Tokenizer.cpp']),
    ]:
        for fn in flist:
            o = os.path.join(d, sub.replace('/', '_') + '_' + fn + '.o')
            lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{SRC}/{sub}/{fn}')}")
            gui_objs.append(o)
    for fn, rule in [('gralloc.c', 'cc'), ('sync_stub.c', 'cc'), ('stack_stub.cpp', 'cxx')]:
        o = os.path.join(d, 'gr_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: {rule} {ninja_escape(os.path.join(ROOT, 'compat', 'gralloc', fn))}")
        gui_objs.append(o)
    libgui = os.path.join(d, 'libgui.so')
    lines.append(f"build {ninja_escape(libgui)}: so " + ' '.join(ninja_escape(x) for x in gui_objs) + f" | {ninja_escape(libegl)}\n  libs = -lEGL -lbinder -lcompat -lpthread")

    sql_objs = []
    for full, rule in [
        (f"{SRC}/sqlite/dist/sqlite3.c", 'cc'),
        (f"{SRC}/sqlite/android/sqlite3_android.cpp", 'cxx'),
        (f"{SRC}/sqlite/android/PhoneNumberUtils.cpp", 'cxx'),
        (f"{SRC}/sqlite/android/OldPhoneNumberUtils.cpp", 'cxx'),
    ]:
        o = os.path.join(d, 'sql_' + os.path.basename(full) + '.o')
        lines.append(f"build {ninja_escape(o)}: {rule} {ninja_escape(full)}\n  extra = {sql_f}")
        sql_objs.append(o)
    libsql = os.path.join(d, 'libsqlite.so')
    lines.append(f"build {ninja_escape(libsql)}: so " + ' '.join(ninja_escape(x) for x in sql_objs + [f"{OUT}/javacore/libicu.a"]) + "\n  libs = -lbinder -lcompat -lpthread -ldl -lm")

    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libegl, libgui, libsql], [RUN])


def build_camera():
    d = os.path.join(OUT, 'camera')
    os.makedirs(d, exist_ok=True)
    ff_inc = safe_inc_flags(['libavformat', 'libavcodec', 'libswscale', 'libavutil']).split()
    libwebcam = os.path.join(d, 'libwebcam.so')
    run_cmd([
        'g++', '-m32', '-fPIC', '-O2', '-msse2', '-std=gnu++11', '-shared', RPATH32_ARG,
        f'-I{HOST_INC}',
    ] + ff_inc + [
        os.path.join(ROOT, 'camera', 'webcam.cpp'),
        os.path.join(ROOT, 'camera', 'recorder.cpp'),
        os.path.join(ROOT, 'camera', 'video.cpp'),
        '-o', libwebcam, f'-L{LIB32_LINK}', '-lavformat', '-lavcodec', '-lswscale', '-lavutil', '-lpthread',
    ])
    libexif = os.path.join(d, 'libexif_jni.so')
    run_cmd([
        'g++', '-m32', '-fPIC', '-O2', '-shared', RPATH32_ARG,
        f"-I{SRC}/libnativehelper/include/nativehelper",
        os.path.join(ROOT, 'camera', 'exif_jni.cpp'),
        '-o', libexif,
    ])
    copy_files([libwebcam, libexif], [RUN, os.path.join(ROOT, 'image', 'system', 'lib')])
    run_cmd(['python3', '-I', os.path.join(ROOT, 'scripts', 'adapt_camera.py'),
             os.path.join(ROOT, 'image', 'system'), os.path.join(ROOT, 'downloads', 'stock-apps')])


def build_audio():
    d = os.path.join(OUT, 'audio')
    os.makedirs(d, exist_ok=True)
    ff_inc = safe_inc_flags(['libavformat', 'libavcodec', 'libswresample', 'libavutil'])
    plain = f"{BASE32} -O2 -msse2 -mfpmath=sse -I{HOST_INC} {ff_inc} -I{ROOT}/audio -I{SRC}/tremolo/Tremolo"
    android_f = (
        f"{BASE32} -O2 -std=gnu++98 -fpermissive -msse2 -mfpmath=sse "
        f"-D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN -DHAVE_ANDROID_OS -DNDEBUG "
        f"-I{COMPAT_INC} -I{ROOT}/audio -I{SRC}/system-core/include "
        f"-I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper "
        f"-include {COMPAT_INC}/android.h"
    )
    lines = [
        f"rule cc_plain\n  command = gcc {plain} -std=gnu99 -DONLY_C -c $in -o $out",
        f"rule cxx_plain\n  command = g++ {plain} -std=gnu++11 -DONLY_C -c $in -o $out",
        f"rule cxx_and\n  command = g++ {android_f} $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule so\n  command = g++ -m32 -shared -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{d} -L{OUT}/dalvik -L{OUT}/camera -L{LIB32_LINK} $libs\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    objs = []
    for name in ['bitwise', 'codebook', 'dsp', 'floor0', 'floor1', 'floor_lookup', 'framing', 'mapping0', 'mdct', 'misc', 'res012', 'treminfo', 'vorbisfile']:
        o = os.path.join(d, 'tr_' + name + '.o')
        lines.append(f"build {ninja_escape(o)}: cc_plain {ninja_escape(f'{SRC}/tremolo/Tremolo/{name}.c')}")
        objs.append(o)
    for fn, rule in [('tags.c', 'cc_plain'), ('engine.c', 'cc_plain'), ('decode.cpp', 'cxx_plain'), ('audio_jni.cpp', 'cxx_and')]:
        o = os.path.join(d, 'au_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: {rule} {ninja_escape(os.path.join(ROOT, 'audio', fn))}")
        objs.append(o)
    libca = os.path.join(d, 'libcompataudio.so')
    lines.append(f"build {ninja_escape(libca)}: so " + ' '.join(ninja_escape(x) for x in objs) + "\n  libs = -lwebcam -lnativehelper -lcompat -lavformat -lavcodec -lswresample -lavutil -lpthread -ldl -lrt -lm")

    for target, reg in [('libmedia_jni.so', 'compat_media_register'), ('libsoundpool.so', 'compat_pool_register')]:
        o = os.path.join(d, target + '.o')
        so_path = os.path.join(d, target)
        lines.append(f"build {ninja_escape(o)}: cxx_and {ninja_escape(os.path.join(ROOT, 'audio', 'library.cpp'))}\n  extra = -DREGISTER_FN={reg}")
        lines.append(f"build {ninja_escape(so_path)}: so {ninja_escape(o)} | {ninja_escape(libca)}\n  libs = -lcompataudio -lnativehelper -lcompat -lpthread")

    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libca, os.path.join(d, 'libmedia_jni.so'), os.path.join(d, 'libsoundpool.so')],
               [RUN, os.path.join(ROOT, 'image', 'system', 'lib')])


def build_gles():
    d = os.path.join(OUT, 'gles')
    egl_dir = os.path.join(d, 'EGL')
    os.makedirs(egl_dir, exist_ok=True)
    src_egl = f"{SRC}/sdk/emulator/opengl/host/libs/Translator/EGL"
    for fn in os.listdir(src_egl):
        if any(fn.endswith(e) for e in ('.cpp', '.h', '.in')) and 'Windows' not in fn and 'Mac' not in fn:
            shutil.copy2(os.path.join(src_egl, fn), os.path.join(egl_dir, fn))

    p = os.path.join(egl_dir, 'EglImp.cpp')
    txt = open(p, encoding='utf-8').read()
    txt = txt.replace('EMUGL_LIBNAME("GLES_CM_translator")', '"libGLES_CM_translator.so"')
    txt = txt.replace('EMUGL_LIBNAME("GLES_V2_translator")', '"libGLES_V2_translator.so"')
    open(p, 'w', encoding='utf-8').write(txt)

    x11p = os.path.join(egl_dir, 'EglX11Api.cpp')
    if os.path.exists(x11p):
        xt = open(x11p, encoding='utf-8').read()
        xt = xt.replace('if(a != Success) return false;', 'if(a != Success) return 0;')
        open(x11p, 'w', encoding='utf-8').write(xt)

    tr = f"{SRC}/sdk/emulator/opengl/host/libs/Translator"
    cxx_f = (
        f"{BASE32} -O2 -msse2 -std=gnu++11 -fpermissive -DHAVE_PTHREADS -DANDROID_SMP=1 -DWITH_GLES2 "
        f"-I{tr}/include -I{SRC}/sdk/emulator/opengl/shared -I{SRC}/system-core/include "
        f"-I{SRC}/frameworks-native/opengl/include -I{ROOT}/gles"
    )
    lines = [
        f"rule cxx\n  command = g++ {cxx_f} $extra -c $in -o $out",
        f"rule cc\n  command = gcc {BASE32} -O2 -std=gnu99 -DHAVE_PTHREADS -DANDROID_SMP=1 $extra -c $in -o $out",
        f"rule so\n  command = g++ -m32 -shared {RPATH32} -o $out @$out.rsp -L{LIB32_LINK} -lGL -lX11 -lpthread -ldl\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    common_objs = []
    for fn in ['GLDispatch.cpp', 'DummyGLfuncs.cpp', 'GLutils.cpp', 'GLEScontext.cpp', 'GLESvalidate.cpp', 'GLESpointer.cpp', 'GLESbuffer.cpp', 'RangeManip.cpp', 'TextureUtils.cpp', 'PaletteTexture.cpp', 'etc1.cpp', 'objectNameManager.cpp', 'FramebufferData.cpp']:
        o = os.path.join(d, 'gc_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{tr}/GLcommon/{fn}')}\n  extra = -I{tr}/GLcommon")
        common_objs.append(o)
    os_o = os.path.join(d, 'osDynLibrary.o')
    lines.append(f"build {ninja_escape(os_o)}: cxx {ninja_escape(f'{SRC}/sdk/emulator/opengl/shared/OpenglOsUtils/osDynLibrary.cpp')}")
    common_objs.append(os_o)
    for fn in ['threads.c', 'atomic.c']:
        o = os.path.join(d, 'cu_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(f'{SRC}/system-core/libcutils/{fn}')}\n  extra = -I{SRC}/system-core/include")
        common_objs.append(o)

    egl_objs = list(common_objs)
    for full in sorted(glob.glob(f"{egl_dir}/*.cpp")):
        o = os.path.join(d, 'egl_' + os.path.basename(full) + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}\n  extra = -I{egl_dir}")
        egl_objs.append(o)
    ep_o = os.path.join(d, 'egl_present.o')
    aw_o = os.path.join(d, 'android_window.o')
    lines.append(f"build {ninja_escape(ep_o)}: cxx {ninja_escape(os.path.join(ROOT, 'gles', 'egl_present.cpp'))}\n  extra = -I{SRC}/frameworks-native/include")
    lines.append(f"build {ninja_escape(aw_o)}: cc {ninja_escape(os.path.join(ROOT, 'gles', 'android_window.c'))}\n  extra = -I{SRC}/system-core/include -I{SRC}/frameworks-native/include -I{ROOT}/gles")
    egl_objs += [ep_o, aw_o]
    libegl = os.path.join(d, 'libEGL_translator.so')
    lines.append(f"build {ninja_escape(libegl)}: so " + ' '.join(ninja_escape(x) for x in egl_objs))

    cm_objs = list(common_objs)
    for fn in ['GLEScmImp.cpp', 'GLEScmUtils.cpp', 'GLEScmContext.cpp', 'GLEScmValidate.cpp']:
        o = os.path.join(d, 'cm_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{tr}/GLES_CM/{fn}')}\n  extra = -I{tr}/GLES_CM")
        cm_objs.append(o)
    libcm = os.path.join(d, 'libGLES_CM_translator.so')
    lines.append(f"build {ninja_escape(libcm)}: so " + ' '.join(ninja_escape(x) for x in cm_objs))

    v2_objs = list(common_objs)
    for fn in ['GLESv2Imp.cpp', 'GLESv2Context.cpp', 'GLESv2Validate.cpp', 'ShaderParser.cpp', 'ProgramData.cpp']:
        o = os.path.join(d, 'v2_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{tr}/GLES_V2/{fn}')}\n  extra = -I{tr}/GLES_V2")
        v2_objs.append(o)
    libv2 = os.path.join(d, 'libGLES_V2_translator.so')
    lines.append(f"build {ninja_escape(libv2)}: so " + ' '.join(ninja_escape(x) for x in v2_objs))

    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libegl, libcm, libv2], [RUN])


def build_android():
    d = os.path.join(OUT, 'android')
    os.makedirs(d, exist_ok=True)
    jni = f"{SRC}/frameworks-base/core/jni"

    keep_regs = {
        'com_google_android_gles_jni_EGLImpl', 'com_google_android_gles_jni_GLImpl',
        'android_opengl_jni_EGL14', 'android_opengl_jni_EGLExt', 'android_opengl_jni_GLES10',
        'android_opengl_jni_GLES10Ext', 'android_opengl_jni_GLES11', 'android_opengl_jni_GLES11Ext',
        'android_opengl_jni_GLES20', 'android_opengl_classes', 'com_android_internal_os_RuntimeInit',
        'android_os_SystemClock', 'android_util_Log', 'android_os_Process', 'android_os_SystemProperties',
        'android_os_Binder', 'android_os_Parcel', 'android_nio_utils', 'android_os_MessageQueue',
        'android_os_Trace', 'android_content_AssetManager', 'android_content_StringBlock',
        'android_content_XmlBlock', 'android_content_res_Configuration', 'android_text_AndroidCharacter',
        'android_text_AndroidBidi', 'android_graphics_Graphics', 'android_graphics_Bitmap',
        'android_graphics_BitmapFactory', 'android_graphics_BitmapRegionDecoder', 'android_graphics_Camera',
        'android_graphics_CreateJavaOutputStreamAdaptor', 'android_graphics_Canvas', 'android_graphics_ColorFilter',
        'android_graphics_DrawFilter', 'android_graphics_Interpolator', 'android_graphics_LayerRasterizer',
        'android_graphics_MaskFilter', 'android_graphics_Matrix', 'android_graphics_Movie',
        'android_graphics_NinePatch', 'android_graphics_Paint', 'android_graphics_Path',
        'android_graphics_PathMeasure', 'android_graphics_PathEffect', 'android_graphics_Picture',
        'android_graphics_PorterDuff', 'android_graphics_Rasterizer', 'android_graphics_Region',
        'android_graphics_Shader', 'android_graphics_Typeface', 'android_graphics_Xfermode',
        'android_graphics_YuvImage', 'android_net_LocalSocketImpl', 'android_os_Debug',
        'android_debug_JNITest', 'android_util_EventLog', 'android_util_FloatMath', 'android_view_InputDevice',
        'android_view_KeyCharacterMap', 'android_view_DisplayEventReceiver', 'android_view_Surface',
        'android_view_SurfaceControl', 'android_view_SurfaceSession', 'android_database_CursorWindow',
        'android_database_SQLiteConnection', 'android_database_SQLiteGlobal', 'android_database_SQLiteDebug',
        'android_os_FileObserver', 'android_net_TrafficStats', 'android_os_MemoryFile',
        'android_hardware_SensorManager', 'android_server_NetworkManagementSocketTagger',
        'android_server_Watchdog', 'android_ddm_DdmHandleNativeHeap', 'android_view_TextureView',
        'android_view_GraphicBuffer', 'android_view_InputChannel', 'android_view_InputEventReceiver',
        'android_view_InputEventSender', 'android_view_InputQueue', 'android_view_KeyEvent',
        'android_view_MotionEvent', 'android_view_PointerIcon', 'android_view_VelocityTracker',
        'android_content_res_ObbScanner', 'android_animation_PropertyValuesHolder',
        'com_android_internal_net_NetworkStatsFactory', 'com_android_internal_content_NativeLibraryHelper',
        'android_text_format_Time',
    }
    ar_lines = open(f"{jni}/AndroidRuntime.cpp", encoding='utf-8').read().splitlines()
    out_ar = []
    in_reg = False
    for line in ar_lines:
        if 'static const RegJNIRec gRegJNI[]' in line:
            out_ar.append('extern int register_compat_empty(JNIEnv* env);')
            out_ar.append(line)
            out_ar.append('    REG_JNI(register_compat_empty),')
            in_reg = True
            continue
        if in_reg:
            if line.strip().startswith('};'):
                in_reg = False
                out_ar.append(line)
                continue
            m = re.search(r'REG_JNI\(register_(\w+)\)', line)
            if m and m.group(1) in keep_regs:
                out_ar.append(line)
            continue
        out_ar.append(line)
    open(os.path.join(d, 'AndroidRuntime.cpp'), 'w', encoding='utf-8').write('\n'.join(out_ar) + '\n')

    def patch_file(src_path, dst_name, pairs):
        t = open(src_path, encoding='utf-8').read().replace('\r\n', '\n')
        for old, new in pairs:
            if old in t:
                t = t.replace(old, new)
        out_p = os.path.join(d, dst_name)
        open(out_p, 'w', encoding='utf-8').write(t)
        return out_p

    patch_file(f"{jni}/android/graphics/Bitmap.cpp", 'Bitmap.cpp', [
        ("SkBitmap::Config config, jboolean isMutable) {\n    if (NULL != jColors) {",
         "SkBitmap::Config config, jboolean isMutable) {\n    config = static_cast<SkBitmap::Config>(static_cast<int>(config) <= 1 ? 0 : static_cast<int>(config) - 1);\n    if (NULL != jColors) {"),
        ("SkBitmap::Config dstConfig, jboolean isMutable) {\n    SkBitmap            result;",
         "SkBitmap::Config dstConfig, jboolean isMutable) {\n    dstConfig = static_cast<SkBitmap::Config>(static_cast<int>(dstConfig) <= 1 ? 0 : static_cast<int>(dstConfig) - 1);\n    SkBitmap            result;"),
        ('return bitmap->config();',
         'return bitmap->config() == SkBitmap::kNo_Config ? 0 : static_cast<int>(bitmap->config()) + 1;'),
        ('static jboolean Bitmap_hasAlpha(',
         "static void Bitmap_setHasAlpha(JNIEnv* env, jobject, SkBitmap* bitmap, jboolean hasAlpha) {\n    bitmap->setAlphaType(hasAlpha ? kPremul_SkAlphaType : kOpaque_SkAlphaType);\n}\n\nstatic jboolean Bitmap_hasAlpha("),
        ('{   "nativeSetAlphaAndPremultiplied", "(IZZ)V", (void*)Bitmap_setAlphaAndPremultiplied},',
         '{   "nativeSetHasAlpha", "(IZ)V", (void*)Bitmap_setHasAlpha},'),
    ])
    patch_file(f"{jni}/android/graphics/Graphics.cpp", 'Graphics.cpp', [
        ('if (c < 0 || c >= SkBitmap::kConfigCount) {',
         "c = c <= 1 ? 0 : c - 1;\n    if (c < 0 || c >= SkBitmap::kConfigCount) {"),
    ])
    patch_file(f"{jni}/android_util_Binder.cpp", 'android_util_Binder.cpp', [
        ('static const JNINativeMethod gBinderMethods[] = {',
         'static void android_os_Binder_joinThreadPool(JNIEnv* env, jobject clazz)\n{\n    IPCThreadState::self()->joinThreadPool();\n}\n\nstatic const JNINativeMethod gBinderMethods[] = {\n    { "joinThreadPool", "()V", (void*)android_os_Binder_joinThreadPool },'),
    ])
    patch_file(f"{jni}/android_util_StringBlock.cpp", 'android_util_StringBlock.cpp', [
        ('#include <stdio.h>', '#include <stdio.h>\n#include <string.h>\n#include <cutils/properties.h>'),
        ('static jstring android_content_StringBlock_nativeGetString(',
         'static jstring stamped_string(JNIEnv* env, const char* text)\n{\n    char stock[PROPERTY_VALUE_MAX], number[PROPERTY_VALUE_MAX], stamped[128];\n    size_t length = strlen(text);\n    int stockLength = property_get("ro.androidport.stock", stock, "");\n    if (!stockLength || length <= (size_t) stockLength || length >= 32 || text[length - stockLength - 1] != \'-\' || strcmp(text + length - stockLength, stock) || !property_get("ro.build.display.id", number, ""))\n        return NULL;\n    snprintf(stamped, sizeof(stamped), "%.*s%s", (int) (length - stockLength), text, number);\n    return env->NewStringUTF(stamped);\n}\n\nstatic jstring android_content_StringBlock_nativeGetString('),
        ('    if (str8 != NULL) {\n        return env->NewStringUTF(str8);',
         '    if (str8 != NULL) {\n        jstring stamped8 = stamped_string(env, str8);\n        return stamped8 != NULL ? stamped8 : env->NewStringUTF(str8);'),
    ])
    patch_file(f"{jni}/com_android_internal_content_NativeLibraryHelper.cpp", 'com_android_internal_content_NativeLibraryHelper.cpp', [
        ('struct stat64* st)', 'struct stat* st)'),
        ('lstat64(filePath, st)', 'stat(filePath, st)'),
    ])
    patch_file(f"{jni}/com_google_android_gles_jni_EGLImpl.cpp", 'com_google_android_gles_jni_EGLImpl.cpp', [
        ('#include <EGL/egl_display.h>\n', ''),
        ('egl_display_t* eglDisplay = get_display_nowake(dpy);\n    return eglDisplay ? eglDisplay->getRefsCount() : 0;', 'return 0;'),
        ('sp<IGraphicBufferProducer> producer(SurfaceTexture_getProducer(_env, native_window));',
         'sp<IGraphicBufferProducer> producer;\n    if (producer == NULL)\n        goto not_valid_surface;'),
    ])
    patch_file(f"{jni}/android_opengl_EGL14.cpp", 'android_opengl_EGL14.cpp', [
        ('producer = android::SurfaceTexture_getProducer(_env, win);', ''),
    ])
    for fn in ['android_opengl_GLES10.cpp', 'android_opengl_GLES11.cpp', 'android_opengl_GLES20.cpp']:
        patch_file(f"{jni}/{fn}", fn, [
            ('void GET(GLenum, CTYPE*)>', 'void (GL_APIENTRY *GET)(GLenum, CTYPE*)>'),
        ])

    run_cmd([
        'python3', '-I', os.path.join(ROOT, 'scripts', 'service_table.py'),
        os.path.join(OUT, 'dexdump_bin'),
        os.path.join(ROOT, 'image', 'system', 'framework', 'framework.odex'),
        os.path.join(d, 'empty_table.h'),
        'android/os/SELinux', 'android/os/UEventObserver', 'android/view/GLES20Canvas',
        'android/view/GLES20DisplayList', 'android/view/HardwareRenderer',
        'android/emoji/EmojiFactory', 'android/media/ToneGenerator', 'android/media/AudioSystem',
    ])

    common = (
        f"{BASE32} -O2 -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_POSIX_FILEMAP "
        f"-DHAVE_LITTLE_ENDIAN -DNDEBUG -DANDROID_SMP=1 -D__STDC_LIMIT_MACROS "
        f"-I{COMPAT_INC} -I{SRC}/system-core/include -I{SRC}/frameworks-native/include "
        f"-I{SRC}/frameworks-base/include -I{jni} -I{SRC}/frameworks-base/native/include "
        f"-I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper "
        f"-I{SRC}/safe-iop/include -I{SRC}/zlib/src -I{SRC}/sqlite/dist -I{SRC}/sqlite/android "
        f"-I{SRC}/frameworks-native/opengl/include -I{SRC}/libhardware/include "
        f"-include {COMPAT_INC}/android.h"
    )
    graphics = (
        f"-msse2 -mfpmath=sse -DANDROID -DSK_BUILD_FOR_ANDROID -DSK_BUILD_FOR_ANDROID_FRAMEWORK "
        f"-DSK_RELEASE -D__BYTE_ORDER=1234 -D__BIG_ENDIAN=4321 -DU_STATIC_IMPLEMENTATION "
        f"-DUCHAR_TYPE=uint16_t -D_REENTRANT -include {OUT}/skia/SkUserConfig.h -I{COMPAT_INC}/graphics "
        + ' '.join(f"-I{SRC}/skia/{p}" for p in [
            'include/core', 'include/config', 'include/effects', 'include/images', 'include/lazy',
            'include/pathops', 'include/pipe', 'include/ports', 'include/utils', 'include/xml',
            'src/core', 'src/image', 'src/images',
        ]) +
        f" -I{SRC}/skia -I{SRC}/skia/include -I{jni}/android/graphics -I{SRC}/harfbuzz_ng/src "
        f"-I{SRC}/icu4c/common -I{SRC}/icu4c/i18n -I{SRC}/jpeg -I{SRC}/giflib -I{SRC}/freetype/include"
    )
    hb = f"-DHB_NO_MT -DHAVE_OT -DHAVE_ICU -DU_STATIC_IMPLEMENTATION -DUCHAR_TYPE=uint16_t -I{SRC}/harfbuzz_ng/src -I{SRC}/icu4c/common"
    clock_c = f"-DALL_STATE -DSTD_INSPIRED -DTM_GMTOFF=tm_gmtoff -DTM_ZONE=tm_zone -DNOID -I{COMPAT_INC}/clock -include {COMPAT_INC}/clock/clock_names.h"
    clock_cxx = f"-DHAVE_TM_GMTOFF -I{COMPAT_INC}/clock"
    gl_f = f"{graphics} -DHAVE_ANDROID_OS -DGL_GLEXT_PROTOTYPES -DEGL_EGLEXT_PROTOTYPES -include {ROOT}/gles/egl_native.h"

    lines = [
        f"rule cxx\n  command = g++ {common} -std=gnu++98 -fpermissive $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule cc\n  command = gcc {common} -std=gnu99 -Wno-error=implicit-function-declaration $extra -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule gl_raw\n  command = g++ {common} -std=gnu++98 -fpermissive {gl_f} -c $in -o $out",
        "rule gl_red\n  command = objcopy --redefine-syms=$map $in $out",
        f"rule plain\n  command = gcc -m32 -fPIC -w -O2 -c $in -o $out",
        f"rule glthunks\n  command = python3 -I {ROOT}/scripts/gles_thunks_linux.py --out {d} --redirect {REDIRECT} --es1 $es1 --es2 $es2 --esx $esx",
        f"rule so\n  command = g++ -m32 -shared -Wl,-Bsymbolic -Wl,--exclude-libs,libicu.a -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{d} -L{OUT}/dalvik -L{OUT}/binder -L{OUT}/skia -L{OUT}/gui -L{OUT}/audio -L{OUT}/camera -lcompataudio -lwebcam -lskia -lgui -lsqlite -lEGL -lbinder -lnativehelper -lcompat -lpthread -ldl -lm\n  rspfile = $out.rsp\n  rspfile_content = $in",
        f"rule bin\n  command = g++ -m32 {RPATH32} -o $out $in -L{d} -L{OUT}/dalvik -L{OUT}/binder -L{OUT}/gui -Wl,--wrap=main -landroid_runtime -lbinder -lcompat -lpthread -ldl",
    ]

    objs = []
    for fn in ['AndroidRuntime.cpp', 'android_util_Binder.cpp', 'Bitmap.cpp', 'Graphics.cpp', 'android_util_StringBlock.cpp']:
        o = os.path.join(d, 'p_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(os.path.join(d, fn))}\n  extra = {graphics}")
        objs.append(o)
    for fn in ['android_util_Log.cpp', 'android_os_Parcel.cpp', 'android_os_MessageQueue.cpp', 'android_nio_utils.cpp', 'android_os_SystemProperties.cpp', 'android_util_AssetManager.cpp', 'android_util_XmlBlock.cpp', 'android_content_res_Configuration.cpp', 'android_text_AndroidCharacter.cpp', 'android_text_AndroidBidi.cpp']:
        o = os.path.join(d, 'c_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{jni}/{fn}')}\n  extra = {graphics}")
        objs.append(o)
    for full, extra in [
        (f"{jni}/android_os_SystemClock.cpp", '-DHAVE_ANDROID_OS -DHAVE_POSIX_CLOCKS'),
        (f"{jni}/android_os_Trace.cpp", '-DHAVE_ANDROID_OS'),
        (f"{jni}/android_util_Process.cpp", '-DHAVE_ANDROID_OS -DHAVE_OOM_ADJ'),
        (os.path.join(ROOT, 'android', 'extras.cpp'), '-DHAVE_ANDROID_OS'),
        (f"{SRC}/libnativehelper/JniInvocation.cpp", ''),
    ]:
        o = os.path.join(d, 'x_' + os.path.basename(full) + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}\n  extra = {extra}")
        objs.append(o)
    for full in sorted(glob.glob(f"{jni}/android/graphics/*.cpp")):
        bn = os.path.basename(full)
        if bn in ('SurfaceTexture.cpp', 'Bitmap.cpp', 'Graphics.cpp'):
            continue
        o = os.path.join(d, 'gfx_' + bn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}\n  extra = {graphics}")
        objs.append(o)
    for fn in ['Asset.cpp', 'AssetDir.cpp', 'AssetManager.cpp', 'misc.cpp', 'ObbFile.cpp', 'ResourceTypes.cpp', 'StreamingZipInflater.cpp', 'ZipFileRO.cpp', 'ZipUtils.cpp', 'CursorWindow.cpp']:
        o = os.path.join(d, 'afw_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{SRC}/frameworks-base/libs/androidfw/{fn}')}")
        objs.append(o)
    hb_mk = open(f"{SRC}/harfbuzz_ng/Android.mk", encoding='utf-8', errors='ignore').read()
    for rel in sorted(set(re.findall(r'src/[\w-]+\.cc', hb_mk))):
        full = os.path.join(SRC, 'harfbuzz_ng', rel)
        if os.path.exists(full):
            o = os.path.join(d, 'hb_' + os.path.basename(rel) + '.o')
            lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}\n  extra = {hb}")
            objs.append(o)
    for fn in ['android_debug_JNITest.cpp', 'android_view_TextureView.cpp', 'android_view_GraphicBuffer.cpp', 'android_util_EventLog.cpp', 'android_util_FloatMath.cpp', 'android_view_InputDevice.cpp', 'android_view_KeyCharacterMap.cpp', 'android_view_DisplayEventReceiver.cpp', 'android_view_Surface.cpp', 'android_view_SurfaceControl.cpp', 'android_view_SurfaceSession.cpp', 'android_database_CursorWindow.cpp', 'android_database_SQLiteConnection.cpp', 'android_database_SQLiteGlobal.cpp', 'android_database_SQLiteDebug.cpp', 'android_util_FileObserver.cpp', 'android_net_TrafficStats.cpp', 'android_os_MemoryFile.cpp', 'android_hardware_SensorManager.cpp', 'android_server_NetworkManagementSocketTagger.cpp', 'android_server_Watchdog.cpp', 'android_ddm_DdmHandleNativeHeap.cpp', 'android_view_InputChannel.cpp', 'android_view_InputEventReceiver.cpp', 'android_view_InputEventSender.cpp', 'android_view_InputQueue.cpp', 'android_view_KeyEvent.cpp', 'android_view_MotionEvent.cpp', 'android_view_PointerIcon.cpp', 'android_view_VelocityTracker.cpp', 'android_content_res_ObbScanner.cpp', 'android_animation_PropertyValuesHolder.cpp', 'com_android_internal_net_NetworkStatsFactory.cpp', 'android_database_SQLiteCommon.cpp', 'android_net_LocalSocketImpl.cpp', 'android_os_Debug.cpp']:
        o = os.path.join(d, 'fw_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(f'{jni}/{fn}')}\n  extra = {graphics} -DHAVE_ANDROID_OS")
        objs.append(o)
    for full, extra in [
        (os.path.join(d, 'com_android_internal_content_NativeLibraryHelper.cpp'), f"{graphics} -DHAVE_ANDROID_OS"),
        (os.path.join(ROOT, 'android', 'stub_jni.cpp'), f"-I{d}"),
        (os.path.join(ROOT, 'camera', 'camera_jni.cpp'), f"{graphics} -DHAVE_ANDROID_OS"),
        (os.path.join(ROOT, 'camera', 'video_renderer.cpp'), f"{graphics} -DHAVE_ANDROID_OS"),
        (f"{jni}/Time.cpp", clock_cxx),
        (f"{jni}/android_text_format_Time.cpp", f"{graphics} {clock_cxx}"),
        (os.path.join(ROOT, 'gles', 'gles_support.cpp'), graphics),
        (f"{jni}/android/opengl/poly_clip.cpp", graphics),
        (f"{SRC}/sdk/emulator/opengl/host/libs/Translator/GLcommon/etc1.cpp", graphics),
    ]:
        o = os.path.join(d, 'ad_' + os.path.basename(full) + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}\n  extra = {extra}")
        objs.append(o)
    for fn in ['localtime.c', 'strftime.c', 'asctime.c']:
        o = os.path.join(d, 'tz_' + fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(f'{SRC}/bionic/libc/tzcode/{fn}')}\n  extra = {clock_c}")
        objs.append(o)

    es1_srcs = [f"{jni}/com_google_android_gles_jni_GLImpl.cpp", os.path.join(d, 'android_opengl_GLES10.cpp'), f"{jni}/android_opengl_GLES10Ext.cpp", os.path.join(d, 'android_opengl_GLES11.cpp'), f"{jni}/android_opengl_GLES11Ext.cpp"]
    es2_srcs = [os.path.join(d, 'android_opengl_GLES20.cpp')]
    esx_srcs = [os.path.join(d, 'com_google_android_gles_jni_EGLImpl.cpp'), os.path.join(d, 'android_opengl_EGL14.cpp'), f"{jni}/android_opengl_EGLExt.cpp", f"{jni}/android/opengl/util.cpp"]
    raw_groups = {}
    for gname, glist in [('es1', es1_srcs), ('es2', es2_srcs), ('esx', esx_srcs)]:
        raws = []
        for full in glist:
            r_o = os.path.join(d, f"gl_{gname}_{os.path.basename(full)}.raw.o")
            lines.append(f"build {ninja_escape(r_o)}: gl_raw {ninja_escape(full)}")
            raws.append(r_o)
        raw_groups[gname] = raws
    thunks_s = os.path.join(d, 'gles_thunks.S')
    map_es1 = os.path.join(d, 'names_es1.txt')
    map_es2 = os.path.join(d, 'names_es2.txt')
    map_esx = os.path.join(d, 'names_esx.txt')
    all_raws = raw_groups['es1'] + raw_groups['es2'] + raw_groups['esx']
    lines.append(
        f"build {ninja_escape(thunks_s)} {ninja_escape(map_es1)} {ninja_escape(map_es2)} {ninja_escape(map_esx)}: glthunks "
        + ' '.join(ninja_escape(x) for x in all_raws)
        + f"\n  es1 = {' '.join(raw_groups['es1'])}\n  es2 = {' '.join(raw_groups['es2'])}\n  esx = {' '.join(raw_groups['esx'])}"
    )
    for gname, mpath in [('es1', map_es1), ('es2', map_es2), ('esx', map_esx)]:
        for r_o in raw_groups[gname]:
            f_o = r_o.replace('.raw.o', '.o')
            lines.append(f"build {ninja_escape(f_o)}: gl_red {ninja_escape(r_o)} | {ninja_escape(mpath)}\n  map = {mpath}")
            objs.append(f_o)
    th_o = os.path.join(d, 'gles_thunks.o')
    gb_o = os.path.join(d, 'gles_bind.o')
    lines.append(f"build {ninja_escape(th_o)}: plain {ninja_escape(thunks_s)}")
    lines.append(f"build {ninja_escape(gb_o)}: plain {ninja_escape(os.path.join(ROOT, 'gles', 'gles_bind.c'))}")
    objs += [th_o, gb_o]

    libar = os.path.join(d, 'libandroid_runtime.so')
    lines.append(f"build {ninja_escape(libar)}: so " + ' '.join(ninja_escape(x) for x in objs + [f"{OUT}/javacore/libicu.a"]))

    am_o = os.path.join(d, 'app_main.o')
    ab_o = os.path.join(d, 'argument_block.o')
    ap_bin = os.path.join(d, 'app_process')
    lines.append(f"build {ninja_escape(am_o)}: cxx {ninja_escape(f'{SRC}/frameworks-base/cmds/app_process/app_main.cpp')}\n  extra = -DHAVE_ANDROID_OS")
    lines.append(f"build {ninja_escape(ab_o)}: cc {ninja_escape(os.path.join(ROOT, 'android', 'argument_block.c'))}")
    lines.append(f"build {ninja_escape(ap_bin)}: bin {ninja_escape(am_o)} {ninja_escape(ab_o)} | {ninja_escape(libar)}")

    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([libar, ap_bin], [RUN])


def build_services():
    d = os.path.join(OUT, 'services')
    os.makedirs(d, exist_ok=True)
    run_cmd(['python3', '-I', os.path.join(ROOT, 'scripts', 'service_table.py'),
             os.path.join(OUT, 'dexdump_bin'), os.path.join(ROOT, 'image', 'system', 'framework', 'services.odex'),
             os.path.join(d, 'table.h')])

    flags = (
        f"{BASE32} -O2 -std=gnu++98 -fpermissive -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS "
        f"-DHAVE_LITTLE_ENDIAN -DHAVE_ANDROID_OS -DNDEBUG -DANDROID_SMP=1 -D__STDC_LIMIT_MACROS "
        f"-I{COMPAT_INC} -I{d} -I{SRC}/system-core/include -I{SRC}/frameworks-native/include "
        f"-I{SRC}/libhardware/include -I{SRC}/frameworks-native/opengl/include "
        f"-I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper "
        f"-include {COMPAT_INC}/android.h"
    )
    in_flags = (
        f"{flags} -msse2 -mfpmath=sse -DANDROID -DSK_BUILD_FOR_ANDROID -DSK_BUILD_FOR_ANDROID_FRAMEWORK "
        f"-DSK_RELEASE -D__BYTE_ORDER=1234 -D__BIG_ENDIAN=4321 -DU_STATIC_IMPLEMENTATION "
        f"-DUCHAR_TYPE=uint16_t -D_POSIX_THREAD_SAFE_FUNCTIONS -include {OUT}/skia/SkUserConfig.h "
        f"-I{SRC}/frameworks-base/include -I{SRC}/frameworks-base/native/include -I{SRC}/frameworks-base/services "
        f"-I{SRC}/frameworks-base/services/input -I{SRC}/frameworks-base/services/jni "
        f"-I{SRC}/frameworks-base/core/jni -I{SRC}/frameworks-base/core/jni/android/graphics "
        f"-I{SRC}/skia/include -I{SRC}/icu4c/common "
        + ' '.join(f"-I{SRC}/skia/{p}" for p in ['include/core', 'include/config', 'include/effects', 'include/images', 'include/lazy', 'include/utils'])
    )

    built = []
    for sub, cls in [('drmframework_jni', 'android/drm/DrmManagerClient'), ('rs_jni', 'android/renderscript/RenderScript')]:
        sd = os.path.join(d, sub)
        os.makedirs(sd, exist_ok=True)
        run_cmd(['python3', '-I', os.path.join(ROOT, 'scripts', 'service_table.py'),
                 os.path.join(OUT, 'dexdump_bin'), os.path.join(ROOT, 'image', 'system', 'framework', 'framework.odex'),
                 os.path.join(sd, 'table.h'), cls])
        so_p = os.path.join(sd, f"lib{sub}.so")
        run_cmd(f"g++ -I{sd} {flags} -shared {RPATH32_SH} {ROOT}/android/stub_library.cpp -o {so_p} -L{OUT}/dalvik -lnativehelper -lcompat -lpthread")
        built.append(so_p)

    dc_raw = os.path.join(d, 'defcontainer.raw.o')
    dc_o = os.path.join(d, 'defcontainer.o')
    dc_so = os.path.join(d, 'libdefcontainer_jni.so')
    run_cmd(f"g++ {in_flags} -c {ROOT}/android/defcontainer_jni.cpp -o {dc_raw} && objcopy --redefine-syms={REDIRECT} {dc_raw} {dc_o}")
    run_cmd(f"g++ -m32 -shared {RPATH32_SH} {dc_o} -o {dc_so} -L{OUT}/dalvik -lnativehelper -lcompat -lpthread")
    built.append(dc_so)

    lines = [
        f"rule cxx\n  command = g++ {in_flags} -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule cc\n  command = gcc {BASE32} -O2 -std=gnu99 -c $in -o $out",
        f"rule so\n  command = g++ -m32 -shared -Wl,--allow-multiple-definition {RPATH32} -o $out @$out.rsp -L{OUT}/android -L{OUT}/gui -L{OUT}/skia -L{OUT}/binder -L{OUT}/dalvik -landroid_runtime -lskia -lgui -lbinder -lnativehelper -lcompat -lpthread\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    srv_objs = []
    for full in [
        os.path.join(ROOT, 'android', 'services.cpp'),
        os.path.join(ROOT, 'android', 'input.cpp'),
        os.path.join(ROOT, 'android', 'no_power.cpp'),
    ] + [f"{SRC}/frameworks-base/services/input/{fn}" for fn in ['InputApplication.cpp', 'InputDispatcher.cpp', 'InputListener.cpp', 'InputManager.cpp', 'InputReader.cpp', 'InputWindow.cpp', 'PointerController.cpp', 'SpriteController.cpp']] + [
        f"{SRC}/frameworks-base/services/jni/{fn}" for fn in ['com_android_server_power_PowerManagerService.cpp', 'com_android_server_input_InputManagerService.cpp', 'com_android_server_input_InputApplicationHandle.cpp', 'com_android_server_input_InputWindowHandle.cpp']
    ]:
        o = os.path.join(d, 's_' + os.path.basename(full) + '.o')
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}")
        srv_objs.append(o)
    wb_o = os.path.join(d, 'windows_bridge.o')
    lines.append(f"build {ninja_escape(wb_o)}: cc {ninja_escape(os.path.join(ROOT, 'android', 'windows_bridge.c'))}")
    srv_objs.append(wb_o)
    libas = os.path.join(d, 'libandroid_servers.so')
    lines.append(f"build {ninja_escape(libas)}: so " + ' '.join(ninja_escape(x) for x in srv_objs))
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    built.append(libas)

    copy_files(built, [RUN, os.path.join(ROOT, 'image', 'system', 'lib')])
    run_cmd(['python3', '-I', os.path.join(ROOT, 'scripts', 'adapt_system.py'), os.path.join(ROOT, 'image', 'system')])


def build_latinime():
    d = os.path.join(OUT, 'latinime')
    os.makedirs(d, exist_ok=True)
    flags = (
        f"{BASE32} -O2 -std=gnu++98 -fpermissive -msse2 -mfpmath=sse "
        f"-D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS -DHAVE_LITTLE_ENDIAN -DHAVE_ANDROID_OS "
        f"-DNDEBUG -D__STDC_LIMIT_MACROS -I{COMPAT_INC} -I{SRC}/LatinIME/native/jni "
        f"-I{SRC}/LatinIME/native/jni/src -I{SRC}/system-core/include "
        f"-I{SRC}/libnativehelper/include -I{SRC}/libnativehelper/include/nativehelper "
        f"-include {COMPAT_INC}/android.h"
    )
    lines = [
        f"rule cxx\n  command = g++ {flags} -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule so\n  command = g++ -m32 -shared {RPATH32} -o $out @$out.rsp -L{OUT}/dalvik -lnativehelper -lcompat -lpthread\n  rspfile = $out.rsp\n  rspfile_content = $in",
    ]
    objs = []
    srcs = sorted(glob.glob(f"{SRC}/LatinIME/native/jni/*.cpp"))
    for root_dir, _, files in os.walk(f"{SRC}/LatinIME/native/jni/src"):
        for fn in sorted(files):
            if fn.endswith('.cpp'):
                srcs.append(os.path.join(root_dir, fn))
    for i, full in enumerate(srcs):
        o = os.path.join(d, f"li_{i}_{os.path.basename(full)}.o")
        lines.append(f"build {ninja_escape(o)}: cxx {ninja_escape(full)}")
        objs.append(o)
    lib = os.path.join(d, 'libjni_latinime.so')
    lines.append(f"build {ninja_escape(lib)}: so " + ' '.join(ninja_escape(x) for x in objs))
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([lib], [RUN, os.path.join(ROOT, 'image', 'system', 'lib')])


def build_surface():
    d = os.path.join(OUT, 'surface')
    os.makedirs(d, exist_ok=True)
    run_cmd(['python3', '-I', os.path.join(ROOT, 'scripts', 'extract_boot_logo.py')], cwd=ROOT)
    cxx_f = (
        f"{BASE32} -O2 -std=gnu++98 -fpermissive -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS "
        f"-DHAVE_LITTLE_ENDIAN -DHAVE_ANDROID_OS -DNDEBUG -DANDROID_SMP=1 -D__STDC_LIMIT_MACROS "
        f"-I{COMPAT_INC} -I{ROOT}/surface -I{SRC}/system-core/include -I{SRC}/frameworks-native/include "
        f"-I{SRC}/libhardware/include -I{SRC}/frameworks-native/opengl/include -include {COMPAT_INC}/android.h"
    )
    sdl_inc = safe_inc_flags(['sdl2', 'libpng'])
    lines = [
        f"rule cc\n  command = gcc {BASE32} -O2 -std=gnu99 -I{HOST_INC} {sdl_inc} -I{SRC}/zlib/src -c $in -o $out",
        f"rule cxx\n  command = g++ {cxx_f} -c $in -o $out.raw && objcopy --redefine-syms={REDIRECT} $out.raw $out",
        f"rule bin\n  command = g++ -m32 {RPATH32} -o $out $in -L{OUT}/gui -L{OUT}/binder -L{OUT}/dalvik -L{LIB32_LINK} -lgui -lbinder -lcompat -lSDL2 -lpng -ljpeg -lz -lpthread -lm -ldl",
    ]
    objs = []
    for fn in ['window_thread.c', 'gpu.c', 'boot_logo.c', 'boot_animation.c', 'setup.c']:
        o = os.path.join(d, fn + '.o')
        lines.append(f"build {ninja_escape(o)}: cc {ninja_escape(os.path.join(ROOT, 'surface', fn))}")
        objs.append(o)
    sf_o = os.path.join(d, 'surfaced.o')
    lines.append(f"build {ninja_escape(sf_o)}: cxx {ninja_escape(os.path.join(ROOT, 'surface', 'surfaced.cpp'))}")
    objs.append(sf_o)
    out_bin = os.path.join(d, 'surfaced')
    lines.append(f"build {ninja_escape(out_bin)}: bin " + ' '.join(ninja_escape(x) for x in objs))
    write_ninja(os.path.join(d, 'build.ninja'), lines)
    run_ninja(d)
    copy_files([out_bin], [RUN])


def build_daemons():
    d = os.path.join(OUT, 'daemons')
    os.makedirs(d, exist_ok=True)
    f_base = f"{BASE32} -O2 -std=gnu99 -D_GNU_SOURCE -DHAVE_OFF64_T -DHAVE_PTHREADS"
    f_comp = f"-I{COMPAT_INC} -I{SRC}/system-core/include -include {COMPAT_INC}/compat.h"
    for name in ['installd', 'modemd']:
        raw = os.path.join(d, name + '.raw.o')
        o = os.path.join(d, name + '.o')
        b = os.path.join(d, name)
        run_cmd(f"gcc {f_base} {f_comp} -c {ROOT}/daemons/{name}.c -o {raw} && objcopy --redefine-syms={REDIRECT} {raw} {o}")
        run_cmd(f"g++ -m32 {RPATH32_SH} -o {b} {o} -L{OUT}/dalvik -lcompat -lpthread")
        copy_files([b], [RUN])
    z_raw = os.path.join(d, 'zygote.raw.o')
    z_o = os.path.join(d, 'zygote.o')
    sp_o = os.path.join(d, 'spawn_process.o')
    z_b = os.path.join(d, 'zygote')
    run_cmd(f"gcc {f_base} {f_comp} -c {ROOT}/daemons/zygote.c -o {z_raw} && objcopy --redefine-syms={REDIRECT} {z_raw} {z_o}")
    run_cmd(f"gcc {f_base} -c {ROOT}/daemons/spawn_process.c -o {sp_o}")
    run_cmd(f"g++ -m32 {RPATH32_SH} -o {z_b} {z_o} {sp_o} -L{OUT}/dalvik -lcompat -lpthread")
    copy_files([z_b], [RUN])


def build_host_tools():
    os.makedirs(BIN64, exist_ok=True)
    os.makedirs(os.path.join(OUT, 'settings'), exist_ok=True)
    run_cmd(['python3', '-I', os.path.join(ROOT, 'scripts', 'extract_icon_png.py'),
             os.path.join(ROOT, 'image', 'system', 'framework', 'framework-res.apk'),
             os.path.join(OUT, 'settings', 'android.png')])
    crypto_c = pkg_flags(['libcrypto'], '--cflags')
    crypto_l = pkg_flags(['libcrypto'], '--libs') or '-lcrypto'
    run_cmd(f"gcc -O2 -Wall -Wno-format-truncation -Wno-deprecated-declarations {ROOT}/adb/adbd.c {crypto_c} {crypto_l} -lpthread -o {BIN64}/adbd")
    run_cmd(['gcc', '-O2', '-Wall', '-Wno-format-truncation', os.path.join(ROOT, 'adb', 'shell.c'),
             '-o', os.path.join(BIN64, 'adbsh')])
    gtk_c = pkg_flags(['gtk+-3.0'], '--cflags')
    gtk_l = pkg_flags(['gtk+-3.0'], '--libs')
    run_cmd(f"gcc -O2 -Wall -Wno-format-truncation -Wno-unused-function {ROOT}/settings/settings.c {gtk_c} {gtk_l} -o {BIN64}/settings")
    run_cmd(['gcc', '-O2', '-Wall', '-Wno-format-truncation', '-Wno-stringop-truncation', os.path.join(ROOT, 'launcher', 'android_exe.c'),
             '-o', os.path.join(BIN64, 'Android')])


STEPS = [
    ('dexdump', build_dexdump),
    ('dalvik', build_dalvik),
    ('javacore', build_javacore),
    ('binder', build_binder),
    ('skia', build_skia),
    ('crypto', build_crypto),
    ('gui', build_gui),
    ('camera', build_camera),
    ('audio', build_audio),
    ('gles', build_gles),
    ('android', build_android),
    ('services', build_services),
    ('latinime', build_latinime),
    ('surface', build_surface),
    ('daemons', build_daemons),
    ('host_tools', build_host_tools),
]


def patch_aosp_headers():
    vec = f"{SRC}/system-core/include/utils/Vector.h"
    if os.path.exists(vec):
        s = open(vec, encoding='utf-8').read()
        old1 = 'VectorImpl::operator = (rhs);'
        new1 = 'const_cast<Vector<TYPE>*>(this)->VectorImpl::operator = (rhs);'
        if old1 in s and new1 not in s:
            s = s.replace(old1, new1)
            open(vec, 'w', encoding='utf-8').write(s)


def main():
    os.makedirs(RUN, exist_ok=True)
    os.makedirs(BIN64, exist_ok=True)
    selected = sys.argv[1:] if len(sys.argv) > 1 else [name for name, _ in STEPS]
    step_map = dict(STEPS)
    for name in selected:
        if name not in step_map:
            raise RuntimeError(f"Unknown build step: {name}")
    missing_libs = prepare_host_compat()
    check_toolchain(selected, missing_libs)
    patch_aosp_headers()
    for name in selected:
        print(f"=== Building {name} ===", flush=True)
        step_map[name]()
        print(f"=== Done {name} ===", flush=True)


if __name__ == '__main__':
    main()
