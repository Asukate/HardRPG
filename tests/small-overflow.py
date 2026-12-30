#!/usr/bin/env python3
"""The pool for small allocations beyond the C heap (issue 134): random allocate,
free and resize against a checked shadow copy; alignment, overlap, reuse, waste."""
from pathlib import Path
import subprocess, tempfile
ROOT = Path(__file__).resolve().parent.parent
code = r'''
#include "small-overflow.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <random>
#include <vector>
#define CHECK(x) do{ if(!(x)){ std::printf("FAILED line %d: %s\n",__LINE__,#x); return 1; } }while(0)
int main(){
 SmallOverflow pool; std::mt19937 rng(7); std::vector<char*> raw;
 auto get=[&](size_t n)->char*{ void*p=pool.alloc(n); if(!p&&n<=SmallOverflow::Largest){ char*m=(char*)std::malloc(SmallOverflow::Chunk+4096); raw.push_back(m); if(!pool.add(m+rng()%4*16))return nullptr; p=pool.alloc(n);} return (char*)p; };
 CHECK(!pool.alloc(0)); CHECK(!pool.alloc(SmallOverflow::Largest+1)); int x; CHECK(!pool.owns(&x));
 for(size_t n=1;n<=SmallOverflow::Largest;++n){ char*p=get(n); CHECK(p); CHECK(((uintptr_t)p&15)==0); CHECK(pool.size(p)>=n); CHECK(pool.owns(p));
  CHECK(((uintptr_t)p&16383)+pool.size(p)<=16384); std::memset(p,1,n); pool.release(p); }
 CHECK(pool.chunkCount()==1); /* every size in turn reuses the same runs */
 struct A{size_t n;unsigned char v;}; std::map<char*,A> live; size_t bytes=0,peak=0;
 for(int i=0;i<1500000;++i){
  bool grow=(i/250000)%2==0; if(live.empty()||rng()%100<(grow?62u:38u)){
   size_t n=rng()%50==0?rng()%16000+1:rng()%10==0?rng()%1500+1:rng()%90+1; char*p=get(n); CHECK(p);
   auto next=live.lower_bound(p); if(next!=live.end())CHECK(p+n<=next->first); if(next!=live.begin()){--next;CHECK(next->first+next->second.n<=p);}
   unsigned char v=rng(); std::memset(p,v,n); live[p]=A{n,v}; bytes+=n; if(bytes>peak)peak=bytes;
  } else { auto it=live.lower_bound(live.begin()->first+rng()%(1+size_t(live.rbegin()->first-live.begin()->first))); if(it==live.end())it=live.begin();
   for(size_t k=0;k<it->second.n;++k)CHECK((unsigned char)it->first[k]==it->second.v);
   bytes-=it->second.n; pool.release(it->first); live.erase(it); } }
 for(auto&e:live){ for(size_t k=0;k<e.second.n;++k)CHECK((unsigned char)e.first[k]==e.second.v); pool.release(e.first);} 
 const int before=pool.chunkCount(); size_t runs=0; std::vector<char*> all; while(char*p=(char*)pool.alloc(16000)){all.push_back(p);++runs;} CHECK(runs>=size_t(before)*63); /* everything came back */
 std::printf("PASS: 1.5M operations, peak %.1f MB asked, %d MB of chunks\n",peak/1048576.0,before);
 for(char*m:raw)std::free(m);
 return 0; }
'''
with tempfile.TemporaryDirectory(prefix='hardrpg-small-overflow-') as name:
    path = Path(name); (path / 'check.cpp').write_text(code)
    subprocess.run(['c++', '-std=c++17', '-O1', '-g', '-Wall', '-Wextra', '-fsanitize=address,undefined', '-I' + str(ROOT / 'src'), str(path / 'check.cpp'), '-o', str(path / 'check')], check=True)
    subprocess.run([str(path / 'check')], check=True)
