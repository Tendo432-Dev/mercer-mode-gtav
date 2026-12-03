import ctypes, ctypes.wintypes as w, os, sys, time, subprocess, collections
k=ctypes.WinDLL('kernel32'); p=ctypes.WinDLL('psapi'); dbg=ctypes.WinDLL(r'C:\Windows\System32\dbghelp.dll')
REPO=sys.argv[1]; SECS=float(sys.argv[2])
out=subprocess.run(['tasklist','/FI','IMAGENAME eq prototypef.exe','/FO','CSV','/NH'],capture_output=True,text=True).stdout
PID=int(out.split('","')[1])
ph=k.OpenProcess(0x0410|0x0008, False, PID)
mods=(ctypes.c_void_p*1024)(); need=w.DWORD(); p.EnumProcessModulesEx(ph, mods, ctypes.sizeof(mods), ctypes.byref(need), 3); ml=[]
for m in mods[:need.value//8]:
    if not m: continue
    name=ctypes.create_unicode_buffer(260); p.GetModuleBaseNameW(ph, ctypes.c_void_p(m), name, 260)
    class MI(ctypes.Structure): _fields_=[('base',ctypes.c_void_p),('size',w.DWORD),('entry',ctypes.c_void_p)]
    mi=MI(); p.GetModuleInformation(ph, ctypes.c_void_p(m), ctypes.byref(mi), ctypes.sizeof(mi)); ml.append((mi.base or 0, mi.size, name.value.lower()))
def modof(a):
    for b,s,n in ml:
        if b<=a<b+s: return n,b
    return None,0
gbase=[b for b,s,n in ml if n=='prototype_headless.dll'][0]
dbg.SymSetOptions(0x2|0x10)
hp=ctypes.c_void_p(0x4321)
dbg.SymInitializeW.argtypes=[ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_bool]; dbg.SymInitializeW(hp, os.path.join(REPO,'dist'), False)
dbg.SymLoadModuleExW.restype=ctypes.c_uint64
dbg.SymLoadModuleExW.argtypes=[ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_uint64, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32]
dll=os.path.join(REPO,'dist','prototype_headless.dll'); dbg.SymLoadModuleExW(hp, None, dll, None, gbase, os.path.getsize(dll), None, 0)
class SI(ctypes.Structure):
    _fields_=[('SizeOfStruct',w.ULONG),('TypeIndex',w.ULONG),('Reserved',ctypes.c_uint64*2),('Index',w.ULONG),('Size',w.ULONG),('ModBase',ctypes.c_uint64),('Flags',w.ULONG),('Value',ctypes.c_uint64),('Address',ctypes.c_uint64),('Register',w.ULONG),('Scope',w.ULONG),('Tag',w.ULONG),('NameLen',w.ULONG),('MaxNameLen',w.ULONG),('Name',ctypes.c_char*512)]
dbg.SymFromAddr.argtypes=[ctypes.c_void_p, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(SI)]
cache={}
def sym(a):
    if a in cache: return cache[a]
    s=SI(); s.SizeOfStruct=88; s.MaxNameLen=500; d=ctypes.c_uint64()
    r=s.Name.decode(errors='replace').replace("bridge::hook::`anonymous namespace'::","") if dbg.SymFromAddr(hp, a, ctypes.byref(d), ctypes.byref(s)) else hex(a-gbase)
    cache[a]=r; return r
# the game thread: the one whose stacks show our xinput/world-matrix hooks most; pick top CPU thread among those running our DLL frames
class TE(ctypes.Structure): _fields_=[('dwSize',w.DWORD),('cntUsage',w.DWORD),('th32ThreadID',w.DWORD),('th32OwnerProcessID',w.DWORD),('tpBasePri',ctypes.c_long),('tpDeltaPri',ctypes.c_long),('dwFlags',w.DWORD)]
snap=k.CreateToolhelp32Snapshot(4,0); te=TE(); te.dwSize=ctypes.sizeof(TE); tids=[]
if k.Thread32First(snap, ctypes.byref(te)):
    while True:
        if te.th32OwnerProcessID==PID: tids.append(te.th32ThreadID)
        if not k.Thread32Next(snap, ctypes.byref(te)): break
class WC(ctypes.Structure):
    _fields_=[('ContextFlags',w.DWORD),('Dr',w.DWORD*6),('FloatSave',ctypes.c_byte*112),('SegGs',w.DWORD),('SegFs',w.DWORD),('SegEs',w.DWORD),('SegDs',w.DWORD),('Edi',w.DWORD),('Esi',w.DWORD),('Ebx',w.DWORD),('Edx',w.DWORD),('Ecx',w.DWORD),('Eax',w.DWORD),('Ebp',w.DWORD),('Eip',w.DWORD),('SegCs',w.DWORD),('EFlags',w.DWORD),('Esp',w.DWORD),('SegSs',w.DWORD),('Ext',ctypes.c_byte*512)]
def grab(h):
    k.Wow64SuspendThread(h); c=WC(); c.ContextFlags=0x10007; k.Wow64GetThreadContext(h, ctypes.byref(c))
    st=(w.DWORD*1024)(); rd=ctypes.c_size_t(); k.ReadProcessMemory(ph, ctypes.c_void_p(c.Esp), st, ctypes.sizeof(st), ctypes.byref(rd)); k.ResumeThread(h)
    return c.Eip, list(st[:rd.value//4])
handles={t:k.OpenThread(0x0002|0x0008|0x0040, False, t) for t in tids}
# find game thread: sample each thread a few times, pick one most often with prototype_headless on stack
score=collections.Counter()
for _ in range(15):
    for t,h in handles.items():
        if not h: continue
        e,st=grab(h)
        if any(gbase<=x<gbase+0x200000 for x in st[:400]): score[t]+=1
    time.sleep(0.01)
game=int(sys.argv[3],16) if len(sys.argv)>3 else score.most_common(1)[0][0]; h=handles[game]
print('pid',PID,'game thread',hex(game))
incl=collections.Counter(); leaf=collections.Counter(); n=0; inOurs=0
t0=time.time()
while time.time()-t0<SECS:
    e,st=grab(h); n+=1
    mn,mb=modof(e)
    if mn=='prototype_headless.dll': leaf['ours:'+sym(e)]+=1
    elif mn=='prototypeenginef.dll': leaf['engine:%x'%((e-mb+0x10000000)&~0xFF)]+=1
    else: leaf[str(mn)]+=1
    names=set()
    for x in st:
        if gbase<=x<gbase+0x200000: names.add(sym(x))
    if names: inOurs+=1
    for nm in names: incl[nm]+=1
    time.sleep(0.002)
print('samples',n,'with our code on the stack',inOurs, '(%.0f%%)'%(100*inOurs/n))
print('--- inclusive (our functions on the stack):')
for nm,c in incl.most_common(22): print('%5.1f%%  %s'%(100*c/n, nm[:110]))
print('--- leaf:')
for nm,c in leaf.most_common(14): print('%5.1f%%  %s'%(100*c/n, nm[:110]))
# --- ntdll leaf names + direct caller
import pefile
nt=pefile.PE(r'C:\Windows\SysWOW64\ntdll.dll', fast_load=True); nt.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXPORT']])
exps=sorted((e.address, (e.name or b'?').decode()) for e in nt.DIRECTORY_ENTRY_EXPORT.symbols)
ntb=[b for b,s,n in ml if n=='ntdll.dll']
import bisect
def ntname(a):
    if not ntb: return '?'
    r=a-ntb[0]; i=bisect.bisect_right([x[0] for x in exps], r)-1
    return exps[i][1] if i>=0 else '?'
names=collections.Counter(); t0=time.time(); m=0
while time.time()-t0<5:
    e,st=grab(h); m+=1
    mn,mb=modof(e)
    if mn!='ntdll.dll': continue
    caller='?'
    for x in st[:64]:
        cm,cb=modof(x)
        if cm in ('prototype_headless.dll','prototypeenginef.dll','d3d9.dll','kernelbase.dll','kernel32.dll'):
            caller=(sym(x) if cm=='prototype_headless.dll' else cm+'+%x'%(x-cb)); 
            if cm in ('prototype_headless.dll','prototypeenginef.dll','d3d9.dll'): break
    names[ntname(e)+' <- '+caller[:70]]+=1
    time.sleep(0.002)
print('--- ntdll leaves (%d samples):'%m)
for nm,c in names.most_common(12): print('%5.1f%%  %s'%(100*c/m, nm))
