import ctypes, ctypes.wintypes as w, os, time, struct, subprocess, sys
from PIL import Image
OUT=os.path.join(os.environ['LOCALAPPDATA'],'umlab','spikecap')
LOG=r'C:\Program Files (x86)\Steam\steamapps\common\Prototype\prototype_headless.log'
k=ctypes.WinDLL('kernel32', use_last_error=True)
k.OpenFileMappingW.restype=w.HANDLE; k.MapViewOfFile.restype=ctypes.c_void_p
def grab_frame(tag):
    h=k.OpenFileMappingW(0x0004, False, r'Local\ProtoGtaFrame')
    if not h: print('no mapping', ctypes.get_last_error()); return
    base=k.MapViewOfFile(h, 0x0004, 0, 0, 0)
    hdr=ctypes.string_at(base, 64)
    magic,ver,hb,slots=struct.unpack_from('<iiii',hdr,0); stride=struct.unpack_from('<q',hdr,16)[0]; latest=struct.unpack_from('<i',hdr,40)[0]
    d=ctypes.string_at(base+256+256*latest, 64)
    W,H=struct.unpack_from('<ii',d,24); flags=struct.unpack_from('<i',d,44)[0]
    data=ctypes.string_at(base+4096+latest*stride, W*H*4)
    img=Image.frombuffer('RGBA',(W,H),data,'raw','RGBA',0,1)
    if flags & 2: img=img.transpose(Image.FLIP_TOP_BOTTOM)
    img.convert('RGB').save(os.path.join(OUT,tag+'_colour.png'))
    img.split()[3].save(os.path.join(OUT,tag+'_alpha.png'))
    k.UnmapViewOfFile(ctypes.c_void_p(base)); k.CloseHandle(h)
    print(tag,'frame',W,H,'flags',flags)
def shots(tag):
    for exe,name in (('GTA5.exe','gta'),('prototypef.exe','proto')):
        subprocess.run(['um','win','shot','--exe',exe,os.path.join(OUT,f'{tag}_{name}.png'),'--scale','0.5'],capture_output=True)
pos=os.path.getsize(LOG); end=time.time()+240; caps=0; last=0
while time.time()<end and caps<3:
    time.sleep(0.2)
    sz=os.path.getsize(LOG)
    if sz<=pos: continue
    with open(LOG,'rb') as f:
        f.seek(pos); chunk=f.read(sz-pos)
    pos=sz
    if b'GroundSpikeSpawnCluster this=' in chunk and time.time()-last>6:
        t0=time.time(); last=t0; caps+=1
        for dt in (0.2,0.6,1.2,2.0,3.0,4.5):
            time.sleep(max(0.0, t0+dt-time.time()))
            grab_frame(f'seq{caps}_{int(dt*10):02d}')
        pos=os.path.getsize(LOG)
print('done', caps)
