#!/usr/bin/env python3
# Exact integer replica of the kernel's CFS logic (kernel/sched.h + proc.c),
# one CPU, tick-driven.  Used to measure what the ALGORITHM alone does,
# independent of QEMU / VirtualBox.
import sys
WT = [88761,71755,56483,46273,36291,29154,23254,18705,14949,11916,
      9548,7620,6100,4904,3906,3121,2501,1991,1586,1277,
      1024,820,655,526,423,335,272,215,172,137,
      110,87,70,56,45,36,29,23,18,15]
def w(n): return WT[max(-20,min(19,n))+20]
SCALE=1000
def vdelta(dt,wt): return dt*1024*SCALE//wt
def slice_(wt,total,period,gran):
    if total==0: return gran
    s=period*wt//total
    return gran if s<gran else s

def run(nices, T, period=12, gran=2, start_vr=0, inherit_nice_first_run=True):
    n=len(nices)
    vr=[start_vr]*n; wt=[1024]*n; started=[False]*n; ran=[0]*n
    cur=None; q=0
    def pick():
        best=None
        for i in range(n):
            if best is None or vr[i]<vr[best] or (vr[i]==vr[best] and i<best): best=i
        return best
    minv=0
    ticks_before=None
    # run until T ticks have elapsed
    cur=pick()
    if not started[cur]: started[cur]=True; wt[cur]=w(nices[cur])
    q=0
    for t in range(T):
        # timer tick lands on cur
        vr[cur]+=vdelta(1,wt[cur]); q+=1; ran[cur]+=1
        total=sum(wt); mv=min(vr)
        minv=max(minv,mv)
        sl=slice_(wt[cur],total,period,gran)
        if q>=sl:
            cur=pick(); q=0
            if not started[cur]: started[cur]=True; wt[cur]=w(nices[cur])
    return ran,vr

if __name__=="__main__":
    nices=[0,5,10]
    ws=[w(x) for x in nices]; tot=sum(ws)
    print("ideal share by weight: "+"  ".join("%.2f%%"%(100*x/tot) for x in ws))
    for gran in (2,1):
        print("\n--- CFS_PERIOD=12 CFS_MIN_GRAN=%d, nice 0/5/10 ---"%gran)
        print("window  ticks(n0,n5,n10)   share n0/n5/n10 (%)        n0/n5  n0/n10   (ideal 3.06, 9.31)")
        for T in (20,40,60,100,200,300,600,1000,3000):
            ran,vr=run(nices,T,12,gran)
            sh=[100*r/T for r in ran]
            print("%5d   %-18s %-26s %5.2f  %6.2f"%(T,tuple(ran),"/".join("%.1f"%s for s in sh),
                  ran[0]/max(1,ran[1]), ran[0]/max(1,ran[2])))
    print("\n--- equal nice 0/0/0 ---")
    for T in (20,100,300):
        print(T, run([0,0,0],T)[0])
    # worst error over many windows: how far from ideal does n10's share stray?
    for gran in (2,1):
        worst=0
        for T in range(20,1001):
            ran,_=run(nices,T,12,gran)
            e=abs(ran[2]/T-ws[2]/tot)*100
            worst=max(worst,e)
        print("gran=%d: max |share(n10)-ideal| for T in 20..1000 = %.2f percentage points"%(gran,worst))
