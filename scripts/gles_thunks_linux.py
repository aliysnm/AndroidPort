import argparse
import re
import subprocess

GROUPS = {'es1': 1, 'es2': 2, 'egl': 0}
PATTERN = re.compile(r'^((?:egl|gl)[A-Z][A-Za-z0-9_]*)$')


def undefined(path):
    text = subprocess.run(['nm', '--undefined-only', path], capture_output=True, text=True, check=True).stdout
    for line in text.splitlines():
        parts = line.split()
        if parts:
            match = PATTERN.match(parts[-1])
            if match:
                yield match.group(1)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--out', required=True)
    parser.add_argument('--redirect', required=True)
    parser.add_argument('--es1', nargs='*', default=[])
    parser.add_argument('--es2', nargs='*', default=[])
    parser.add_argument('--esx', nargs='*', default=[])
    args = parser.parse_args()

    needed = {'es1': set(), 'es2': set(), 'egl': set(), 'esx': set()}
    maps = {'es1': {}, 'es2': {}, 'esx': {}}
    for group in ('es1', 'es2', 'esx'):
        for path in getattr(args, group):
            for name in undefined(path):
                target = 'egl' if name.startswith('egl') else group
                maps[group][name] = '%s_%s' % (target, name)
                needed[target].add(name)
                if target == 'esx':
                    needed['es1'].add(name)
                    needed['es2'].add(name)

    with open(args.redirect, encoding='utf-8') as handle:
        redirect = handle.read().rstrip('\n')
    for group, table in maps.items():
        lines = ['%s %s' % pair for pair in sorted(table.items())]
        with open('%s/names_%s.txt' % (args.out, group), 'w', newline='\n') as handle:
            handle.write(redirect + '\n' + '\n'.join(lines) + '\n')

    bounds = {}
    for group in GROUPS:
        for name in [n for n in list(needed[group]) if n.endswith('Bounds')]:
            needed[group].remove(name)
            base = name[:-len('Bounds')]
            bounds[group, name] = base
            needed[group].add(base)

    code = [
        '.text',
        '.Lpc_eax:',
        '    movl (%esp), %eax',
        '    ret',
        '.Lpc_ebx:',
        '    movl (%esp), %ebx',
        '    ret',
        'missing_fn:',
        '    xorl %eax, %eax',
        '    ret'
    ]
    rows = []
    names = []
    for group, module in GROUPS.items():
        for name in sorted(needed[group]):
            label = '%s_%s' % (group, name)
            slot = 'slot_%s_%s' % (group, name)
            lazy = 'lazy_%s_%s' % (group, name)
            code += [
                '.text',
                '.globl %s' % label,
                '.type %s, @function' % label,
                '%s:' % label,
                '    call .Lpc_eax',
                '    addl $_GLOBAL_OFFSET_TABLE_, %eax',
                '    movl %s@GOTOFF(%%eax), %%eax' % slot,
                '    jmp *%eax',
                '%s:' % lazy,
                '    pushl %ebx',
                '    call .Lpc_ebx',
                '    addl $_GLOBAL_OFFSET_TABLE_, %ebx',
                '    call compat_gles_load@PLT',
                '    movl %s@GOTOFF(%%ebx), %%eax' % slot,
                '    popl %ebx',
                '    jmp *%eax',
                '.data',
                '%s:' % slot,
                '    .long %s' % lazy
            ]
            rows.append('    .long %s, name_%d, %d, missing_fn' % (slot, len(names), module))
            names.append(name)
    for (group, name), base in sorted(bounds.items()):
        label = '%s_%s' % (group, name)
        target = '%s_%s' % (group, base)
        code += [
            '.text',
            '.globl %s' % label,
            '.type %s, @function' % label,
            '%s:' % label,
            '    jmp %s' % target
        ]
    for name in sorted(needed['esx']):
        label = 'esx_%s' % name
        code += [
            '.text',
            '.globl %s' % label,
            '.type %s, @function' % label,
            '%s:' % label,
            '    pushl %ebx',
            '    call .Lpc_ebx',
            '    addl $_GLOBAL_OFFSET_TABLE_, %ebx',
            '    call compat_gles_version@PLT',
            '    popl %ebx',
            '    cmpl $2, %eax',
            '    je es2_%s' % name,
            '    jmp es1_%s' % name
        ]
    code += [
        '.data',
        '.globl compat_gles_table',
        'compat_gles_table:'
    ] + rows
    code += [
        '.globl compat_gles_count',
        'compat_gles_count:',
        '    .long %d' % len(rows)
    ]
    for index, name in enumerate(names):
        code += ['name_%d:' % index, '    .asciz "%s"' % name]
    code += ['.section .note.GNU-stack,"",@progbits']
    with open('%s/gles_thunks.S' % args.out, 'w', newline='\n') as handle:
        handle.write('\n'.join(code) + '\n')


main()
