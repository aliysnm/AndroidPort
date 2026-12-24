import argparse
import re
import subprocess

GROUPS = {'es1': 1, 'es2': 2, 'egl': 0}
PATTERN = re.compile(r'^(__imp__|_)((?:egl|gl)[A-Z][A-Za-z0-9_]*)(?:@(\d+))?$')


def undefined(path):
    text = subprocess.run(['nm', '--undefined-only', path], capture_output=True, text=True, check=True).stdout
    for line in text.splitlines():
        parts = line.split()
        if parts:
            match = PATTERN.match(parts[-1])
            if match:
                yield parts[-1], match.group(1), match.group(2), match.group(3)


def renamed(prefix, lead, name, size):
    return '%s%s_%s%s' % (lead, prefix, name, '@' + size if size else '')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', required=True)
    parser.add_argument('--redirect', required=True)
    parser.add_argument('--es1', nargs='*', default=[])
    parser.add_argument('--es2', nargs='*', default=[])
    parser.add_argument('--esx', nargs='*', default=[])
    args = parser.parse_args()

    needed = {'es1': {}, 'es2': {}, 'egl': {}, 'esx': {}}
    maps = {'es1': {}, 'es2': {}, 'esx': {}}
    for group in ('es1', 'es2', 'esx'):
        for path in getattr(args, group):
            for symbol, lead, name, size in undefined(path):
                target = 'egl' if name.startswith('egl') else group
                maps[group][symbol] = renamed(target, lead, name, size)
                needed[target][name] = size
                if target == 'esx':
                    needed['es1'][name] = size
                    needed['es2'][name] = size

    with open(args.redirect, encoding='utf-8') as handle:
        redirect = handle.read().rstrip('\n')
    for group, table in maps.items():
        lines = ['%s %s' % pair for pair in sorted(table.items())]
        with open('%s/names_%s.txt' % (args.out, group), 'w', newline='\n') as handle:
            handle.write(redirect + '\n' + '\n'.join(lines) + '\n')

    bounds = {}
    for group in GROUPS:
        for name in [n for n in needed[group] if n.endswith('Bounds')]:
            size = int(needed[group].pop(name))
            base = name[:-len('Bounds')]
            bounds[group, name] = (base, size)
            needed[group][base] = str(size - 4)

    code = []
    rows = []
    names = []
    sizes = set()
    for group, module in GROUPS.items():
        for name, size in sorted(needed[group].items()):
            label = '_%s_%s%s' % (group, name, '@' + size if size else '')
            slot = 'slot_%s_%s' % (group, name)
            length = int(size or 0)
            sizes.add(length)
            code += ['.text', '.globl %s' % label, '%s:' % label, '    jmp *%s' % slot,
                     'lazy_%s_%s:' % (group, name), '    call _compat_gles_load', '    jmp *%s' % slot,
                     '.data', '.globl __imp_%s' % label, '__imp_%s:' % label, '    .long %s' % label,
                     '%s:' % slot, '    .long lazy_%s_%s' % (group, name)]
            rows.append('    .long %s, name_%d, %d, missing_%d' % (slot, len(names), module, length))
            names.append(name)
    for (group, name), (base, size) in sorted(bounds.items()):
        label = '_%s_%s@%d' % (group, name, size)
        code += ['.text', '.globl %s' % label, '%s:' % label]
        code += ['    pushl %d(%%esp)' % (size - 4)] * (size // 4 - 1)
        code += ['    call _%s_%s@%d' % (group, base, size - 4), '    ret $%d' % size,
                 '.data', '.globl __imp_%s' % label, '__imp_%s:' % label, '    .long %s' % label]
    for name, size in sorted(needed['esx'].items()):
        suffix = '@' + size if size else ''
        label = '_esx_%s%s' % (name, suffix)
        code += ['.text', '.globl %s' % label, '%s:' % label, '    call _compat_gles_version', '    cmpl $2, %eax',
                 '    je _es2_%s%s' % (name, suffix), '    jmp _es1_%s%s' % (name, suffix),
                 '.data', '.globl __imp_%s' % label, '__imp_%s:' % label, '    .long %s' % label]
    for length in sorted(sizes):
        code += ['.text', 'missing_%d:' % length, '    xorl %eax, %eax', '    ret $%d' % length]
    code += ['.data', '.globl _compat_gles_table', '_compat_gles_table:'] + rows
    code += ['.globl _compat_gles_count', '_compat_gles_count:', '    .long %d' % len(rows)]
    for index, name in enumerate(names):
        code += ['name_%d:' % index, '    .asciz "%s"' % name]
    with open('%s/gles_thunks.S' % args.out, 'w', newline='\n') as handle:
        handle.write('\n'.join(code) + '\n')


main()
