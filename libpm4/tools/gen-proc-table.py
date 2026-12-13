#!/usr/bin/env python3
"""Makes gx2gl/generated/gx2gl_proc_table.inc from gx2gl/include/gl/gl.h, as gx2gl's CMakeLists.txt does.
Run it again after updating gx2gl; the output is committed so the build needs no Python."""
import os, re
here = os.path.dirname(os.path.abspath(__file__))
src = os.path.join(here, '..', 'gx2gl', 'include', 'gl', 'gl.h')
out = os.path.join(here, '..', 'gx2gl', 'generated', 'gx2gl_proc_table.inc')
syms = []
for line in open(src):
    line = line.strip()
    if not line.endswith(');') or 'typedef' in line or '(*' in line:
        continue
    m = re.search(r'(gl[A-Za-z0-9_]+)[ \t]*\(', line)
    if m and m.group(1) not in syms:
        syms.append(m.group(1))
assert len(syms) >= 300, len(syms)
os.makedirs(os.path.dirname(out), exist_ok=True)
with open(out, 'w') as f:
    f.write('\nstatic const GX2GLProcEntry kGX2GLCoreProcTable[] = {\n')
    for s in syms:
        f.write('    {"%s", reinterpret_cast<GX2GL_Proc>(%s)},\n' % (s, s))
    f.write('};\n\n')
    f.write('static const size_t kGX2GLCoreProcCount =\n')
    f.write('    sizeof(kGX2GLCoreProcTable) / sizeof(kGX2GLCoreProcTable[0]);\n')
print(len(syms), 'entry points')
