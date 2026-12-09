import json, subprocess, sys, glob, os, re
cands = glob.glob('./**/compile_commands.json', recursive=False) + glob.glob('./*/compile_commands.json') + glob.glob('../*/compile_commands.json') + glob.glob('../../*/compile_commands.json') + glob.glob('/workspace/lanes/*/build*/compile_commands.json')
print('cands', cands, 'cwd', os.getcwd())
f = cands[0]
d = json.load(open(f))
for fname, cls in (('mclib/mech3d_render.cpp', 'Mech3DAppearance'), ('mclib/gvactor_render.cpp', 'GVAppearance')):
    e = [x for x in d if x['file'].replace('\\', '/').endswith(fname)][0]
    cmd = e['command']
    cmd = re.sub(r' -o \S+', ' ', cmd)
    cmd = re.sub(r' -c ', ' -fsyntax-only -Xclang -fdump-record-layouts-complete ', cmd, count=1)
    out = subprocess.run(cmd, shell=True, cwd=e['directory'], capture_output=True, text=True).stdout
    blocks = out.split('*** Dumping AST Record Layout')
    for b in blocks:
        first = b.split('\n', 3)
        if len(first) > 2 and re.search(r'\b(class|struct) ' + cls + r'\b', first[2]):
            print('=====', cls)
            print(b)
            break
