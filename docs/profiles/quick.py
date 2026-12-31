import json,time,numpy as np,subprocess
from scipy.io import wavfile
lo=[20,60,200,500,2000,4000,8000]; hi=[60,200,500,2000,4000,8000,16000]; cen=np.sqrt(np.array(lo)*hi)
def rd(f):
    p=subprocess.run(['ffmpeg','-v','error','-i',f,'-ar','44100','-ac','2','-f','f32le','-'],capture_output=True).stdout
    return np.frombuffer(p,np.float32).reshape(-1,2).astype(float)
def shares(x):
    F=(abs(np.fft.rfft(x,axis=0))**2).sum(1); f=np.fft.rfftfreq(len(x),1/44100); p=np.array([F[(f>=a)&(f<b)].sum() for a,b in zip(lo,[60,200,500,2000,4000,8000,20000])]); return 10*np.log10(p/p.sum())
def body(x):
    f=np.fft.rfftfreq(len(x),1/44100); m=np.fft.rfft(x.sum(1)/2); s=np.fft.rfft((x[:,0]-x[:,1])/2); k=(f>=200)&(f<2000); return 10*np.log10((abs(s[k])**2).sum()/(abs(m[k])**2).sum())
P={n:json.load(open(n+'.json')) for n in('bright','deep','warm')}
base=rd('deep.wav')
for n in('bright','warm'):
    t=time.time(); g=np.zeros(7); x=base; f=np.fft.rfftfreq(len(base),1/44100); X=np.fft.rfft(base,axis=0)
    for _ in range(4):
        g=np.clip(g+0.8*(np.array(P[n]['share'])-shares(x)),-5,5)
        G=10**(np.interp(np.log2(np.maximum(f,1)),np.log2(cen),g)/20)
        x=np.fft.irfft(X*G[:,None],len(base),axis=0)
    w=np.clip(P[n]['body']-body(x),-4,3); m=x.mean(1); s=(x[:,0]-x[:,1])/2
    # sides move above 200 Hz only
    S=np.fft.rfft(s); S*=10**(w*np.clip((np.log2(np.maximum(f,1))-7)/1,0,1)/20); s=np.fft.irfft(S,len(m)); x=np.stack([m+s,m-s],1)
    print(n,'%.1f s'%(time.time()-t),'eq',np.round(g,1),'sides %.1f'%w)
    full=rd(n+'.wav'); print('   off the full mix by',np.round(shares(x)-shares(full),1),'| untouched deep was off by',np.round(shares(base)-shares(full),1))
    x/=max(1,abs(x).max()/0.9); wavfile.write(n+'_quick.wav',44100,x.astype(np.float32))
