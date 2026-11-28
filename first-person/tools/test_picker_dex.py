"""Runs the picker bridge's actual Dalvik instructions (classes.dex as packaged,
after tools/patch_picker_dex.py) in a small Python VM with mocked Android APIs
and real file I/O: request -> picker -> copy -> progress/cancel -> status.
NOT ART or a device. Also checks register types of the new MapCopyTask code
the way the ART verifier does (long pairs, undefined registers, catch edges)
and that every other method kept its instructions.
Adapted from the v4.2 skill's scripts/v4.2/test_dex_bridge.py.
    python3 tools/test_picker_dex.py <patched classes.dex> [unpatched classes.dex]
The unpatched DEX defaults to /tmp/apk/x/classes.dex; without it the
"other methods unchanged" check is skipped.
"""
import sys, tempfile

from pathlib import Path
import struct,hashlib,zlib,os,shutil
R=Path(tempfile.mkdtemp(prefix='picker_dex_'))
WIDTH={i:1 for i in range(256)}
for i in [2,5,8,0x13,0x15,0x16,0x19,0x1a,0x1c,0x1f,0x20,0x22,0x23,0x29,*range(0x2d,0x3e),*range(0x44,0x6e),*range(0x90,0xb0),*range(0xd0,0xe3)]:WIDTH[i]=2
for i in [3,6,9,0x14,0x17,0x1b,0x24,0x25,0x26,0x2a,0x2b,0x2c,*range(0x6e,0x73),*range(0x74,0x79)]:WIDTH[i]=3
WIDTH[0x18]=5
def parse(b):
 u=lambda o:struct.unpack_from('<I',b,o)[0]
 def ul(o):
  n=s=0
  while True:
   v=b[o];o+=1;n|=(v&127)<<s;s+=7
   if v<128:return n,o
 def sl(o):
  n=s=0
  while True:
   v=b[o];o+=1;n|=(v&127)<<s;s+=7
   if v<128:return (n-(1<<s) if v&64 else n),o
 assert b[:8]==b'dex\n035\0';assert u(32)==len(b) and u(36)==112 and u(40)==0x12345678
 assert b[12:32]==hashlib.sha1(b[32:]).digest();assert u(8)==zlib.adler32(b[12:])&0xffffffff
 ss=[]
 for j in range(u(56)):
  p=u(u(60)+4*j);_,p=ul(p);ss.append(b[p:b.index(0,p)].decode())
 assert ss==sorted(ss,key=lambda s:s.encode('utf-16-be')) and len(set(ss))==len(ss)
 ts=[ss[u(u(68)+4*j)] for j in range(u(64))];ps=[]
 for j in range(u(72)):
  sy,rt,po=struct.unpack_from('<III',b,u(76)+12*j);args=tuple(ts[struct.unpack_from('<H',b,po+4+k*2)[0]] for k in range(u(po))) if po else ();ps.append((ts[rt],args))
  assert ss[sy]==''.join('L' if t[0] in 'L[' else t for t in (ts[rt],*args))
 fs=[];ms=[]
 for j in range(u(80)):
  cl,ty,n=struct.unpack_from('<HHI',b,u(84)+8*j);fs.append((ts[cl],ss[n],ts[ty]))
 for j in range(u(88)):
  cl,pr,n=struct.unpack_from('<HHI',b,u(92)+8*j);ms.append((ts[cl],ss[n],*ps[pr]))
 classes={};codes={};flags={}
 for j in range(u(96)):
  cl,fl,sup,it,src,ann,cd,sv=struct.unpack_from('<8I',b,u(100)+32*j);assert not ann and not sv
  ints=tuple(ts[struct.unpack_from('<H',b,it+4+k*2)[0]] for k in range(u(it))) if it else ();p=cd;counts=[];members=[]
  for _ in range(4):n,p=ul(p);counts.append(n)
  for count in counts[:2]:
   ix=0
   for _ in range(count):di,p=ul(p);ix+=di;af,p=ul(p);assert ix<len(fs);members.append((fs[ix],af))
  for count in counts[2:]:
   ix=0
   for _ in range(count):
    di,p=ul(p);ix+=di;af,p=ul(p);co,p=ul(p);members.append((ms[ix],af));flags[ms[ix]]=af
    if not co:continue
    assert co%4==0
    regs,ins,outs,nt,debug,nw=struct.unpack_from('<HHHHII',b,co);w=list(struct.unpack_from('<'+'H'*nw,b,co+16));tr=[]
    if nt:
     tp=co+16+2*nw+(2 if nw%2 else 0);hp=tp+8*nt
     for k in range(nt):
      st,n,ho=struct.unpack_from('<IHH',b,tp+8*k);q=hp+ho;nn,q=sl(q);handlers=[]
      for _ in range(abs(nn)):ty,q=ul(q);ad,q=ul(q);handlers.append((ts[ty],ad))
      if nn<=0:ad,q=ul(q);handlers.append((None,ad))
      tr.append((st,n,handlers))
     assert all(a[0]+a[1]<=c[0] for a,c in zip(tr,tr[1:])),'try blocks overlap'
    codes[ms[ix]]=(regs,ins,outs,w,tr)
  classes[ts[cl]]=(ts[sup],ints,fl,members)
 return {'strings':ss,'types':ts,'fields':fs,'methods':ms,'protos':ps,'classes':classes,'codes':codes,'flags':flags}
def symbolic(d,key):
 """Code with every id operand replaced by what it names (index-free)."""
 regs,ins,outs,w,tr=d['codes'][key];w=list(w);p=0
 while p<len(w):
  op=w[p]&255
  if op==0x1a:w[p+1]=d['strings'][w[p+1]]
  elif op in [0x1c,0x1f,0x20,0x22,0x23,0x24,0x25]:w[p+1]=d['types'][w[p+1]]
  elif 0x52<=op<=0x6d:w[p+1]=d['fields'][w[p+1]]
  elif 0x6e<=op<=0x72 or 0x74<=op<=0x78:w[p+1]=d['methods'][w[p+1]]
  assert w[p] not in (0x100,0x200,0x300) and op not in (0x1b,0x26,0x2b,0x2c)
  p+=WIDTH[op]
 assert p==len(w)
 return regs,ins,outs,w,tr
D=parse(Path(sys.argv[1]).read_bytes())
BR='Lcom/reteardown/xaview/MapPickerBridge;';PA='Lcom/reteardown/xaview/MapPickerActivity;';CP='Lcom/reteardown/xaview/MapCopyTask;'
RUN=(CP,'run','V',());PROGRESS=(CP,'progress','V',('Landroid/app/Activity;','I','J'))
MiB=1<<20

# --- Static register-type check of the new code (the rules ART's verifier enforces).
CAT1={'I','Z0'}
def merge(a,b):
 if a==b:return a
 if {a,b}==CAT1:return 'I'
 if 'Z0' in (a,b) and isinstance(a if b=='Z0' else b,tuple) and (a if b=='Z0' else b)[0]=='R':return a if b=='Z0' else b
 if isinstance(a,tuple) and isinstance(b,tuple) and a[0]=='R' and b[0]=='R':return ('R','Ljava/lang/Object;')
 return 'U'
def verify(key,static):
 nr,ni,no,w,tr=D['codes'][key];owner,name,ret,params=key
 entry=['U']*nr;r=nr-ni
 if not static:entry[r]=('R',owner);r+=1
 for t in params:
  if t in 'JD':entry[r]='J';entry[r+1]='J2';r+=2
  else:entry[r]=('R',t) if t[0] in 'L[' else 'I';r+=1
 assert r==nr,('ins size',key)
 handlers={ha for _,_,hs in tr for _,ha in hs}
 states={0:(entry,None)};work=[0];maxout=0
 def ref(t,why):assert isinstance(t,tuple) and t[0]=='R',(key,why,t)
 def cat1(t,why):assert t in CAT1,(key,why,t)
 def pair(regs,a,why):assert regs[a]=='J' and regs[a+1]=='J2',(key,why,regs[a:a+2])
 while work:
  pc=work.pop();regs,pending=states[pc];regs=list(regs);v=w[pc];op=v&255;a=v>>8;A4=a&15;B4=a>>4;nxt=pc+WIDTH[op];succ=[nxt];throws=False;res=None
  def put(x,t):
   if regs[x]=='J2':regs[x-1]='U'
   if regs[x]=='J' and x+1<nr:regs[x+1]='U'
   regs[x]=t
  def putw(x):put(x,'J');put(x+1,'J2')
  if op in (0xa,0xb,0xc):
   assert pending is not None,(key,pc,'move-result without invoke')
   if op==0xa:assert pending in 'IZBSC';put(a,'I')
   elif op==0xb:assert pending=='J';putw(a)
   else:assert pending[0] in 'L[';put(a,('R',pending))
  elif op==0x1:cat1(regs[B4],'move');put(A4,regs[B4])
  elif op==0x7:ref(regs[B4],'move-object') if regs[B4]!='Z0' else None;put(A4,regs[B4])
  elif op==0xd:assert pc in handlers,(key,pc,'move-exception outside handler');put(a,('R','Ljava/lang/Exception;'))
  elif op==0xe:assert ret=='V';succ=[]
  elif op==0x12:put(A4,'Z0' if not B4 else 'I')
  elif op in (0x13,0x14):lit=w[pc+1]|((w[pc+2]<<16) if op==0x14 else 0);put(a,'Z0' if not lit else 'I')
  elif op in (0x16,0x17):putw(a)
  elif op==0x1a:put(a,('R','Ljava/lang/String;'));throws=True
  elif op==0x22:put(a,('N',D['types'][w[pc+1]],pc));throws=True
  elif op==0x23:cat1(regs[B4],'array size');put(A4,('R',D['types'][w[pc+1]]));throws=True
  elif op==0x27:ref(regs[a],'throw');succ=[];throws=True
  elif op==0x29:succ=[(pc+w[pc+1]-(65536 if w[pc+1]&32768 else 0))]
  elif op==0x31:bb,cc=w[pc+1]&255,w[pc+1]>>8;pair(regs,bb,'cmp-long');pair(regs,cc,'cmp-long');put(a,'I')
  elif 0x32<=op<=0x37:cat1(regs[A4],'if');cat1(regs[B4],'if');succ.append(pc+w[pc+1]-(65536 if w[pc+1]&32768 else 0))
  elif 0x38<=op<=0x3d:
   if op in (0x38,0x39) and regs[a]!='Z0' and isinstance(regs[a],tuple):ref(regs[a],'ifz')
   else:cat1(regs[a],'ifz')
   succ.append(pc+w[pc+1]-(65536 if w[pc+1]&32768 else 0))
  elif op==0x54:ref(regs[B4],'iget');put(A4,('R',D['fields'][w[pc+1]][2]));throws=True
  elif op in (0x6e,0x6f,0x70,0x71,0x72):
   m=D['methods'][w[pc+1]];n=v>>12;rw=w[pc+2];rr=[rw&15,(rw>>4)&15,(rw>>8)&15,(rw>>12)&15,(v>>8)&15][:n];maxout=max(maxout,n);i=0
   if op!=0x71:
    t=regs[rr[0]]
    if m[1]=='<init>':
     assert isinstance(t,tuple) and t[0]=='N',(key,pc,'<init> on',t);regs=[('R',t[1]) if x==t else x for x in regs]
    else:ref(t,'receiver')
    i=1
   for t in m[3]:
    if t in 'JD':assert regs[rr[i]]=='J' and regs[rr[i+1]]=='J2' and rr[i+1]==rr[i]+1,(key,pc,'wide arg');i+=2
    elif t[0] in 'L[':assert regs[rr[i]]=='Z0' or (isinstance(regs[rr[i]],tuple) and regs[rr[i]][0]=='R'),(key,pc,'ref arg',regs[rr[i]]);i+=1
    else:cat1(regs[rr[i]],'int arg');i+=1
   assert i==n,(key,pc,'arg count');res=m[2] if m[2]!='V' else None;throws=True
  elif op==0xb0:cat1(regs[A4],'add-int');cat1(regs[B4],'add-int');put(A4,'I')
  elif op==0xbb:pair(regs,A4,'add-long');pair(regs,B4,'add-long');putw(A4)
  elif op==0xc4:pair(regs,A4,'shr-long');cat1(regs[B4],'shift');putw(A4)
  else:raise AssertionError(('verify: unhandled opcode',hex(op),key,pc))
  edges=[(s,regs,res) for s in succ]
  if throws:
   pre=states[pc][0]
   for st,n,hs in tr:
    if st<=pc<st+n:edges+=[(ha,list(pre),None) for _,ha in hs]
  for s,rg,rs in edges:
   assert 0<=s<len(w),(key,'branch out of code',pc,s)
   if s not in states:states[s]=(list(rg),rs);work.append(s);continue
   old,ors=states[s];new=[merge(x,y) for x,y in zip(old,rg)];nrs=ors if ors==rs else None
   if new!=old or nrs!=ors:states[s]=(new,nrs);work.append(s)
 assert maxout<=no,(key,'outs',maxout,no)
 code_pcs=set();p=0
 while p<len(w):code_pcs.add(p);p+=WIDTH[w[p]&255]
 assert set(states)<=code_pcs and code_pcs<=set(states),(key,'unreachable or mid-instruction',sorted(code_pcs^set(states)))
 for st,n,hs in tr:assert st in code_pcs and (st+n in code_pcs or st+n==len(w))
 return len(states)
for k,static in [(RUN,False),(PROGRESS,True)]:
 assert k in D['codes'],k;verify(k,static)
assert D['flags'][PROGRESS]==0x0a and D['flags'][RUN]==0x01
assert D['codes'][RUN][:2]==(16,1) and D['codes'][PROGRESS][:2]==(8,4)
# The v4.2 ".bin"-only name check and 32 MiB cap are gone from run().
run_sym=symbolic(D,RUN)[3]
assert ('Ljava/lang/String;','endsWith','Z',('Ljava/lang/String;',)) not in run_sym and '.bin' not in run_sym
assert 33554432 not in [x|(y<<16) for x,y in zip(run_sym,run_sym[1:]) if isinstance(x,int) and isinstance(y,int)]
# Every other method and class member is unchanged apart from re-indexing.
orig=Path(sys.argv[2] if len(sys.argv)>2 else '/tmp/apk/x/classes.dex')
if orig.exists():
 O=parse(orig.read_bytes())
 assert set(O['codes'])|{PROGRESS}==set(D['codes'])
 for k in O['codes']:
  if k!=RUN:assert symbolic(O,k)==symbolic(D,k),('changed',k)
 for name,(sup,ints,fl,members) in O['classes'].items():
  extra=[(PROGRESS,0x0a)] if name==CP else []
  got=D['classes'][name];assert got[:3]==(sup,ints,fl) and sorted(map(repr,got[3]))==sorted(map(repr,members+extra)),('class changed',name)
 assert set(O['classes'])==set(D['classes'])
else:print('note: %s not found, skipped the unchanged-methods check' % orig)

# --- Dalvik VM.
class Obj:
 def __init__(self,t):self.t=t;self.f={}
 def __repr__(self):return self.t+str(self.f)
class Thrown(Exception):
 def __init__(self,obj):self.obj=obj
HI=('wide-high',)
def s32(n):n&=0xffffffff;return n-(1<<32) if n&0x80000000 else n
def s64(n):n&=(1<<64)-1;return n-(1<<64) if n&(1<<63) else n
def collapse(method,vals,static):
 out=[];i=0
 if not static:out.append(vals[0]);i=1
 for t in method[3]:
  out.append(vals[i])
  if t in 'JD':assert vals[i+1] is HI,(method,vals);i+=2
  else:i+=1
 assert i==len(vals),(method,vals);return out
class VM:
 def __init__(self):self.events=[];self.sdk=33;self.queue=[];self.free=8<<30;self.progress=[];self.cancel_at=None;self.pfds=[]
 def key(self,owner,name):return next(m for m in D['codes'] if m[0]==owner and m[1]==name)
 def call(self,key,args):
  if key not in D['codes']:return self.external(key,args)
  nr,ni,no,w,tr=D['codes'][key];regs=[0]*nr;ex=list(args[:len(args)-len(key[3])])
  for t,x in zip(key[3],args[len(args)-len(key[3]):]):ex+=[x,HI] if t in 'JD' else [x]
  assert len(ex)==ni,(key,args,ni);regs[nr-ni:]=ex;pc=0;result=None;error=None;steps=0
  def sign(n,bits):return n-(1<<bits) if n&(1<<(bits-1)) else n
  while pc<len(w):
   steps+=1;assert steps<2000000,('loop',key,pc)
   st=pc;v=w[pc];op=v&255;a=v>>8;pc+=1
   try:
    if op==0:pass
    elif op in [1,7]:regs[a&15]=regs[a>>4]
    elif op in [0xa,0xc]:regs[a]=result
    elif op==0xb:regs[a]=result;regs[a+1]=HI
    elif op==0xd:regs[a]=error
    elif op==0xe:return None
    elif op in [0xf,0x11]:return regs[a]
    elif op==0x12:regs[a&15]=sign(a>>4,4)
    elif op==0x13:regs[a]=sign(w[pc],16);pc+=1
    elif op==0x14:regs[a]=sign(w[pc]|(w[pc+1]<<16),32);pc+=2
    elif op==0x16:regs[a]=sign(w[pc],16);regs[a+1]=HI;pc+=1
    elif op==0x17:regs[a]=sign(w[pc]|(w[pc+1]<<16),32);regs[a+1]=HI;pc+=2
    elif op==0x1a:regs[a]=D['strings'][w[pc]];pc+=1
    elif op==0x1c:regs[a]=D['types'][w[pc]];pc+=1
    elif op==0x22:regs[a]=Obj(D['types'][w[pc]]);pc+=1
    elif op==0x23:regs[a&15]=bytearray(regs[a>>4]);pc+=1
    elif op==0x27:raise Thrown(regs[a])
    elif op==0x29:pc=st+sign(w[pc],16)
    elif op==0x31:
     x,y=regs[w[pc]&255],regs[w[pc]>>8];assert regs[(w[pc]&255)+1] is HI and regs[(w[pc]>>8)+1] is HI;regs[a]=(x>y)-(x<y);pc+=1
    elif 0x32<=op<=0x37:
     aa,bb=regs[a&15],regs[a>>4];delta=sign(w[pc],16);pc+=1
     take={0x32:lambda:aa==bb,0x33:lambda:aa!=bb,0x34:lambda:aa<bb,0x35:lambda:aa>=bb,0x36:lambda:aa>bb,0x37:lambda:aa<=bb}[op]()
     if take:pc=st+delta
    elif 0x38<=op<=0x3d:
     x=regs[a];delta=sign(w[pc],16);pc+=1;take={0x38:lambda:not x,0x39:lambda:bool(x),0x3a:lambda:x<0,0x3b:lambda:x>=0,0x3c:lambda:x>0,0x3d:lambda:x<=0}[op]()
     if take:pc=st+delta
    elif op==0x54:f=D['fields'][w[pc]];pc+=1;regs[a&15]=regs[a>>4].f.get(f,0)
    elif op==0x5b:f=D['fields'][w[pc]];pc+=1;regs[a>>4].f[f]=regs[a&15]
    elif op in [0x60,0x62]:f=D['fields'][w[pc]];pc+=1;regs[a]=self.sdk if f[1]=='SDK_INT' else 'US'
    elif op in range(0x6e,0x73):
     method=D['methods'][w[pc]];rs=w[pc+1];pc+=2;nn=v>>12;rr=[rs&15,(rs>>4)&15,(rs>>8)&15,(rs>>12)&15,(v>>8)&15][:nn]
     result=self.call(method,collapse(method,[regs[i] for i in rr],op==0x71))
    elif op in range(0x74,0x79):
     method=D['methods'][w[pc]];first=w[pc+1];pc+=2;result=self.call(method,collapse(method,regs[first:first+(v>>8)],op==0x77))
    elif op==0xb0:regs[a&15]=s32(regs[a&15]+regs[a>>4])
    elif op==0xbb:assert regs[(a&15)+1] is HI and regs[(a>>4)+1] is HI;regs[a&15]=s64(regs[a&15]+regs[a>>4])
    elif op==0xc4:assert regs[(a&15)+1] is HI;regs[a&15]=regs[a&15]>>(regs[a>>4]&63)
    else:raise AssertionError(('Unhandled opcode',hex(op),key,st))
   except (Thrown,OSError,ValueError) as exc:
    handlers=next((ha for start,n,ha in tr if start<=st<start+n),None)
    if not handlers:raise
    if isinstance(exc,Thrown):error=exc.obj
    else:error=Obj('Ljava/io/FileNotFoundException;');error.f['message']=str(exc)
    pc=handlers[0][1]
  raise AssertionError(('fell off',key))
 def external(self,key,args):
  owner,name,ret,params=key;o=args[0] if args else None;xs=args[1:]
  if name=='<init>':
   if owner=='Ljava/io/File;':
    parent=xs[0].f['path'] if isinstance(xs[0],Obj) else str(xs[0]);o.f['path']=str(Path(parent)/xs[1])
   elif owner=='Ljava/io/FileOutputStream;':o.f['fh']=open(xs[0].f['path'],'wb')
   elif owner=='Landroid/content/Intent;':
    if len(xs)==2:o.f['target']=xs[1]
    elif xs:o.f['action']=xs[0]
   elif owner=='Ljava/lang/Thread;':o.f['runnable']=xs[0]
   elif owner=='Ljava/io/IOException;':o.f['message']=xs[0]
   return None
  if name=='getFilesDir':f=Obj('Ljava/io/File;');f.f['path']=o.f['root'];return f
  if name=='isFinishing':return bool(o.f.get('finished'))
  if name=='getContentResolver':return o.f.get('resolver',o)
  if name=='exists':return Path(o.f['path']).exists()
  if name=='mkdirs':Path(o.f['path']).mkdir(parents=True,exist_ok=True);return True
  if name=='delete':
   try:Path(o.f['path']).unlink();return True
   except FileNotFoundError:return False
  if name=='renameTo':
   if o.f['path'].endswith('map_picker.progress.tmp'):
    self.progress.append(Path(o.f['path']).read_text())
    if self.cancel_at==len(self.progress):Path(o.f['path']).with_name('map_picker.cancel').write_text('')
   os.replace(o.f['path'],xs[0].f['path']);return True
  if name=='concat':return o+xs[0]
  if name=='valueOf':assert isinstance(o,int);return str(o)
  if name=='getBytes':return o.encode(xs[0])
  if name=='toLowerCase':return o.lower()
  if name=='endsWith':return o.endswith(xs[0])
  if name=='toString':  # Throwable.toString(): "<class name>: <message>"
   cls=o.t[1:-1].replace('/','.');msg=o.f.get('message');return cls+': '+msg if msg is not None else cls
  if name=='write':
   data=xs[0] if len(xs)==1 else xs[0][xs[1]:xs[1]+xs[2]];o.f['fh'].write(data);return None
  if name=='close':
   if o and o.f.get('fh'):o.f['fh'].close()
   if o:o.f['closed']=True
   return None
  if name=='startActivity':self.events.append(('launch',xs[0].f['target']));return None
  if name=='postDelayed':self.queue.append((xs[0],xs[1]));return True
  if name in ['setText','setContentView']:o.f[name]=xs[0];return None
  if name in ['onCreate','onActivityResult']:return None
  if name in ['setType','addCategory','addFlags']:o.f[name]=xs[0];return o
  if name=='startActivityForResult':self.events.append(('picker',xs[0].f.copy(),xs[1]));return None
  if name=='getData':return o.f.get('uri',0)
  if name=='start':self.call(self.key(o.f['runnable'].t,'run'),[o.f['runnable']]);return None
  if name=='runOnUiThread':return self.call(self.key(xs[0].t,'run'),[xs[0]])
  if name=='finish':o.f['finished']=True;return None
  if name=='query':
   if o.f.get('queryerror'):raise OSError('Provider has no metadata')
   cur=Obj('Landroid/database/Cursor;');cur.f['name']=xs[0].f.get('name','Imported map.bin');return cur
  if name=='moveToFirst':return True
  if name=='getColumnIndex':return 0
  if name=='getString':return o.f['name']
  if name=='openFileDescriptor':
   uri=xs[0];assert xs[1]=='r'
   if uri.f.get('fd')=='throw':raise OSError('Provider has no file descriptor')
   if uri.f.get('fd')=='null':return 0
   p=Obj('Landroid/os/ParcelFileDescriptor;');self.pfds.append(p)
   p.f['size']=uri.f['stat'] if 'stat' in uri.f else uri.f['virtual'] if 'virtual' in uri.f else os.path.getsize(uri.f['path']);return p
  if name=='getStatSize':return o.f['size']
  if name=='getUsableSpace':assert o.f['path']==str(root);return self.free
  if name=='openInputStream':
   if xs[0].f.get('unreadable'):raise OSError('Document read denied by provider')
   f=Obj('Ljava/io/InputStream;')
   if 'virtual' in xs[0].f:f.f['left']=xs[0].f['virtual']
   else:f.f['fh']=open(xs[0].f['path'],'rb')
   return f
  if name=='read':
   if 'left' in o.f:
    n=min(len(xs[0]),o.f['left']);o.f['left']-=n;xs[0][:n]=bytes(n);return n if n else -1
   data=o.f['fh'].read(len(xs[0]));xs[0][:len(data)]=data;return len(data) if data else -1
  raise AssertionError(('Missing mock',key,args))
vm=VM();root=R/'dex-test-files';shutil.rmtree(root,ignore_errors=True);root.mkdir();activity=Obj('Landroid/app/Activity;');activity.f['root']=str(root)
vm.call(vm.key(BR,'install'),[activity]);assert (root/'map_picker.available').exists();assert (root/'user_maps').is_dir();assert vm.queue
(root/'map_picker.request').write_text('pick');bridge=vm.queue[-1][0];vm.call(vm.key(BR,'run'),[bridge]);assert vm.events[-1]==('launch',PA);assert not (root/'map_picker.request').exists()
def picker():
 p=Obj(PA);p.f['root']=str(root);vm.call(vm.key(PA,'<init>'),[p]);vm.call(vm.key(PA,'onCreate'),[p,0]);assert vm.events[-1][0]=='picker';assert vm.events[-1][1]['action']=='android.intent.action.OPEN_DOCUMENT';return p
p=picker();vm.call(vm.key(PA,'onActivityResult'),[p,19792,0,0]);assert (root/'map_picker.status').read_text()=='cancelled' and p.f['finished']
def select(path,name,unreadable=False,**uri_fields):
 vm.progress=[];vm.pfds=[]
 p=picker();uri=Obj('Landroid/net/Uri;');uri.f.update(path=str(path),name=name,unreadable=unreadable,**uri_fields);intent=Obj('Landroid/content/Intent;');intent.f['uri']=uri;vm.call(vm.key(PA,'onActivityResult'),[p,19792,-1,intent]);assert p.f.get('finished')
 assert all(f.f.get('closed') for f in vm.pfds),'ParcelFileDescriptor left open'
 return (root/'map_picker.status').read_text()
def clean():
 for n in ['map_picker_input.bin','map_picker_input.tmp','map_picker.progress','map_picker.cancel']:(root/n).unlink(missing_ok=True)
def left():return sorted(n for n in ['map_picker_input.bin','map_picker_input.tmp','map_picker.cancel'] if (root/n).exists())
IOE='error\njava.io.IOException: '
source=R/'village.bin';source.write_bytes(bytes(range(256))*64);assert select(source,'Test Village.bin')=='ready\nTest Village.bin';assert (root/'map_picker_input.bin').read_bytes()==source.read_bytes()
assert vm.progress==['0 16384\n','16384 16384\n'] and (root/'map_picker.progress').read_text()=='16384 16384\n'
mod=R/'snow.tdmod';mod.write_bytes(b'PK\x03\x04'+bytes(5000))
assert select(mod,'russian-town-winter.tdmod')=='ready\nrussian-town-winter.tdmod';assert (root/'map_picker_input.bin').read_bytes()==mod.read_bytes()
assert select(mod,'russian-town-winter (1).tdmod.zip')=='ready\nrussian-town-winter (1).tdmod.zip'
assert select(source,'wrong.zip')=='ready\nwrong.zip'  # the game, not the bridge, decides what a file is
assert select(source,'unreadable.bin',True).startswith('error\n')
tiny=root/'tiny.bin';tiny.write_bytes(b'x');assert select(tiny,'tiny.bin')==IOE+'The selected file is empty or too small.';tiny.unlink()
# A 3 MiB Workshop ZIP: progress before the first chunk, every MiB, at the end.
big=R/'map.zip';big.write_bytes(os.urandom(3*MiB));clean()
assert select(big,'Map.zip')=='ready\nMap.zip' and (root/'map_picker_input.bin').read_bytes()==big.read_bytes()
T=3*MiB;assert vm.progress==['0 %d\n'%T,'%d %d\n'%(MiB,T),'%d %d\n'%(2*MiB,T),'%d %d\n'%(T,T),'%d %d\n'%(T,T)],vm.progress
assert left()==['map_picker_input.bin'] and not (root/'map_picker.progress.tmp').exists()
# Unknown size: stat -1, no descriptor, or openFileDescriptor throwing; the copy still runs.
for fields in [{'stat':-1},{'stat':0},{'fd':'null'},{'fd':'throw'}]:
 clean();assert select(big,'Map.zip',**fields)=='ready\nMap.zip',fields
 assert (root/'map_picker_input.bin').read_bytes()==big.read_bytes()
 assert vm.progress==['0 -1\n','%d -1\n'%MiB,'%d -1\n'%(2*MiB),'%d -1\n'%T,'%d -1\n'%T],(fields,vm.progress)
# A stale cancel request from an earlier copy does not cancel the next one.
clean();(root/'map_picker.cancel').write_text('');assert select(big,'Map.zip')=='ready\nMap.zip' and left()==['map_picker_input.bin']
# Cancel midway (Lua writes map_picker.cancel after the 1 MiB progress line).
clean();vm.cancel_at=2;assert select(big,'Map.zip')==IOE+'Cancelled';vm.cancel_at=None
assert left()==[] and vm.progress==['0 %d\n'%T,'%d %d\n'%(MiB,T)]
# Over 512 MiB: refused before copying when the size is known, stopped at 512 MiB when not.
clean();assert select(big,'Huge.zip',stat=512*MiB+1)==IOE+'The file is larger than 512 MB.' and left()==[] and vm.progress==[]
clean();assert select(big,'Exact.zip',stat=512*MiB)=='ready\nExact.zip'  # stat only gates; the real stream is 3 MiB
clean();assert select(big,'Huge.zip',virtual=512*MiB+1,fd='null')==IOE+'The file is larger than 512 MB.' and left()==[]
assert len(vm.progress)==513 and vm.progress[-1]=='%d -1\n'%(512*MiB)
# Not enough free space: size + 64 MiB (rounded up to whole MB), or 64 MiB when unknown.
clean();vm.free=64*MiB+T;assert select(big,'Map.zip')=='ready\nMap.zip'
clean();vm.free=64*MiB+T-1;assert select(big,'Map.zip')==IOE+'Not enough free space: the file needs 67 MB, 66 MB are free.' and left()==[] and vm.progress==[]
odd=R/'odd.zip';odd.write_bytes(bytes(T+1));clean();vm.free=50*MiB+MiB//2
assert select(odd,'Odd.zip')==IOE+'Not enough free space: the file needs 68 MB, 50 MB are free.'
clean();vm.free=10*MiB+5;assert select(big,'Map.zip',fd='throw')==IOE+'Not enough free space: 10 MB are free.' and left()==[]
clean();vm.free=64*MiB;assert select(big,'Map.zip',fd='throw')=='ready\nMap.zip'
vm.free=8<<30
# Leave a successful Android-side staging handoff for the Lua UI tests.
assert select(source,'Test Village.bin')=='ready\nTest Village.bin'
# Metadata optional: fallback label still copies correctly.
vm.events=[];vm.sdk=18;p=Obj(PA);p.f['root']=str(root);vm.call(vm.key(PA,'<init>'),[p]);vm.call(vm.key(PA,'onCreate'),[p,0]);assert vm.events[-1][1]['action']=='android.intent.action.GET_CONTENT'
shutil.rmtree(R,ignore_errors=True)
print('picker bridge (patched DEX) checks passed')
