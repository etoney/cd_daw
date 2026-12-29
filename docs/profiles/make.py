import json,math
R={}
for l in open('refs.jsonl'):
    if l[0]=='{': r=json.loads(l); R[r['name'][3:]]=r
del R['Classical Gas']
K=['lufs','plr','lra','punch','side','body','top']
def mean(ns):
    n=len(ns); o={k:sum(R[a][k] for a in ns)/n for k in K}
    for k in('share','thirds'): o[k]=[sum(R[a][k][i] for a in ns)/n for i in range(len(R[ns[0]][k]))]
    return o
allm=mean(list(R))
def norm(v):
    s=10*math.log10(sum(10**(x/10) for x in v)); return [x-s for x in v]
def push(m,f):
    o=dict(m)
    for k in('share','thirds'):
        lo=[min(R[a][k][i] for a in R) for i in range(len(m[k]))]; hi=[max(R[a][k][i] for a in R) for i in range(len(m[k]))]
        o[k]=[min(h,max(l,a+(x-a)*f)) for x,a,l,h in zip(m[k],allm[k],lo,hi)]
        t=10*math.log10(sum(10**(x/10) for x in m[k])); o[k]=[x+t for x in norm(o[k])]
    return o
bright=push(mean(['Left Behind',"I'm the One",'Down With The Sickness','Still Of The Night']),1.4); bright.update(punch=7.2,body=-5,top=-2.6,side=-5.6)
deep=push(mean(['Numb','Metalingus','The Diary Of Jane','When Will This End','Going Under']),1.4)
warm=push(mean(['Hold My Hand']),1.0); 
for i,d in enumerate([-1.5,0,0,0.5,0,0,-1.0]): warm['share'][i]+=d
warm.update(punch=7.5,plr=11,body=-7.5,top=-7.5,side=-8)
for n,p in(('bright',bright),('deep',deep),('warm',warm)):
    json.dump(p,open(n+'.json','w')); print(n,' '.join('%5.1f'%x for x in p['share']),'|',' '.join('%s %.1f'%(k,p[k]) for k in K))
