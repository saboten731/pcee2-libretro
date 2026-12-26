#!/usr/bin/env python3
"""Exercise the actual compact-frame emitter with a model register/stack backend.

Run with Python 3 and a host C++ compiler (CXX or c++). This does not execute
AArch64 machine code; it verifies the source emitter operations under a
maximally clobbering mock C call and the exact fallback gate.
"""
import os
import pathlib
import subprocess
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[2]

def extraction(path, marker):
    text = (ROOT / path).read_text(encoding="utf-8")
    start = text.index(marker)
    body = text.index("{", start)
    depth = 1
    end = body + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]

query = extraction("pcsx2/arm64/aVU_IR.h", "bool hasLiveVFRegisters() const")
emitter = extraction("pcsx2/arm64/aVU_Lower.inl", "static __fi void mVU_XGKICK_DELAY(mV)")
# Test the actual fallback implementation, not a hand-written imitation.
backup = extraction("pcsx2/arm64/aVU_Misc.inl", "__fi void mVUbackupRegs(")
restore = extraction("pcsx2/arm64/aVU_Misc.inl", "__fi void mVUrestoreRegs(")
# Their unused toMemory=false branch references three additional members; mock them.
cpp = r"""
#include <array>
#include <atomic>
namespace ArmVUTrial { inline std::atomic_bool xgkick_compact{false}; }
#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <utility>
#define __fi inline
struct Reg { int i; bool vec=false; Reg Q() const { return *this; } int GetCode() const { return i; } };
namespace a64 { constexpr Reg sp{-1}; struct MemOperand { Reg base; int off=0; }; }
constexpr Reg RWARG1{0};
constexpr Reg RSCRATCHADDR{17};
constexpr Reg mVU_xmmPQ{24,true};
Reg armXRegister(int i){return {i,false};}
Reg armQRegister(int i){return {i,true};}
struct microMapXMM {int VFreg=-1; bool isNeeded=false;};
struct Alloc {
 std::array<microMapXMM,24> xmmMap{};
 void flushAll(){}
 void flushCallerSavedRegisters(){ for(auto& v:xmmMap)if(!v.isNeeded)v={}; }
 QUERY
};
struct microVU { Alloc* regAlloc; uint32_t VIxgkick=0x31; uint64_t vecBackup[32][2]{}; };
#define mV microVU& mVU
constexpr int kBakGprSave=16,kBakVecSave=25,kBakGprBytes=kBakGprSave*8,kBakFrame=kBakGprBytes+kBakVecSave*16;
struct MockAsm {
 std::array<uint64_t,16> gp{};
 std::array<std::array<uint64_t,2>,25> vf{};
 std::array<unsigned char,1024> bytes{};
 int depth=0, peak=0, calls=0;
 int size(Reg r){return r.vec?16:8;}
 void* ptr(Reg r){return r.vec? static_cast<void*>(vf.at(r.i).data()):static_cast<void*>(&gp.at(r.i));}
 void Sub(Reg,Reg,int n){assert(n%16==0 && depth==0); depth=n; peak=n;}
 void Add(Reg,Reg,int n){assert(depth==n);depth=0;}
 void Str(Reg r,a64::MemOperand m){assert(m.base.i==-1 && m.off>=0 && m.off+size(r)<=depth);memcpy(bytes.data()+m.off,ptr(r),size(r));}
 void Ldr(Reg r,a64::MemOperand m){assert(m.base.i==-1 && m.off>=0 && m.off+size(r)<=depth);memcpy(ptr(r),bytes.data()+m.off,size(r));}
 void Stp(Reg r,Reg s,a64::MemOperand m){Str(r,m);Str(s,{m.base,m.off+size(r)});}
 void Ldp(Reg r,Reg s,a64::MemOperand m){Ldr(r,m);Ldr(s,{m.base,m.off+size(r)});}
};
MockAsm* armAsm;
void armMoveAddressToReg(Reg,void*){assert(false);}
void mvuLdr32(Reg r,uint32_t* p){armAsm->gp[r.i]=*p;}
void mVU_XGKICK_(uint32_t a){assert(a==0x31);}
void armEmitCall(const void* ptr){
 assert(ptr==reinterpret_cast<const void*>(&mVU_XGKICK_));
 assert(armAsm->depth%16==0);mVU_XGKICK_(armAsm->gp[0]);armAsm->calls++;
 for(auto& g:armAsm->gp)g=0xdeadbeef;
 for(auto& v:armAsm->vf)v={0xdeadcafe,0xdeadcafe};
}
BACKUP
RESTORE
EMITTER
int main(){
 // Check that the gate rejects a retained mapped VF and an unmapped needed temp,
 // at both end-points of the VF pool. No-map/no-needed and every unneeded
 // cached VF (cleared by existing flush) should qualify for compact.
 for (int enabled=0;enabled<2;enabled++) for (int idx=0;idx<24;idx++) for(int kind=0;kind<4;kind++){
  ArmVUTrial::xgkick_compact.store(enabled != 0);
  Alloc a;
  a.xmmMap[idx]={kind==1||kind==3?7:-1,kind==2||kind==3};
  assert(a.hasLiveVFRegisters()==(kind!=0));
  MockAsm m;armAsm=&m;microVU u{&a};
  for(int i=0;i<16;i++)m.gp[i]=1000+i;
  for(int i=0;i<25;i++)m.vf[i]={uint64_t(2000+i),uint64_t(3000+i)};
  auto gp=m.gp;auto vf=m.vf;
  mVU_XGKICK_DELAY(u);
  bool full=!enabled||kind==2||kind==3;
  assert(m.depth==0 && m.peak==(full?528:144) && m.calls==1);
  assert(m.gp==gp && m.vf[24]==vf[24]);
  if(full)assert(m.vf==vf);
 }
 std::cout<<"PASS: 192 gate/emitter cases (OFF/ON), exact fallback 528B, compact 144B, all x0-15, full q24, stack aligned\\n";
}
"""
for marker, value in {"QUERY":query,"BACKUP":backup,"RESTORE":restore,"EMITTER":emitter}.items():
    cpp = cpp.replace(marker,value)
with tempfile.TemporaryDirectory() as d:
    path = pathlib.Path(d)
    (path/"test.cpp").write_text(cpp,encoding="utf-8")
    exe = path/("test.exe" if os.name=="nt" else "test")
    subprocess.run([os.environ.get("CXX","c++"),"-std=c++20","-O2",str(path/"test.cpp"),"-o",str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
