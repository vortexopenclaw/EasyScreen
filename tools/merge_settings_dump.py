import sys,re
rows={}
for f in sys.argv[2:]:
  with open(f,errors='replace') as fh:
   for l in fh:
     m=re.match(r'\[set\] 0 (\d{3}):([0-9a-f]+)$',l.strip())
     if m and len(m.group(2))==32: rows.setdefault(int(m.group(1)),set()).add(m.group(2))   # full 16-byte rows only
out=[]; bad=[]
for o in range(0,240,16):
  v=rows.get(o,set())
  if len(v)!=1: bad.append((o,v))
  out.append('%03d:%s'%(o,(v.pop() if len(v)==1 else '??')))
with open(sys.argv[1],'w') as fo: fo.write('\n'.join(out)+'\n'); print('\n'.join(out)); print('missing/conflict:',bad)
