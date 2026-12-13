// SPDX-License-Identifier: GPL-2.0-or-later
// Independent host model of ANG02 range admission and loose-position mapping.
// No Blender, GPU, allocator or backend execution.
const check = v => { if (!v) throw Error("ANG02 parity"); };
const UMAX = 0xffffffff, IMAX = 0x7fffffff;
function admitted(start,size,stride,format,vertexLen) {
  return size===0 || (start>=0&&size>0&&stride===format&&
    start+size<=vertexLen&&BigInt(start+size)*BigInt(stride)<=BigInt(UMAX));
}
function ranges(start,size,stride) {
  const max=Math.floor(65536/stride), result=[];
  for(let off=0;off<size;) {
    const n=Math.min(size-off,max);
    result.push([start+off,n,off]);off+=n;
  }
  return result;
}
let seed=20261213;
function rand(n){seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed%n;}
let oldCalls=0,newCalls=0,peakScratch=0,cases=0;
for(let t=0;t<1000;t++){
  const resolution=1+rand(65), edges=rand(128), verts=rand(128);
  const per=2*(resolution-1), edgeCount=edges*per, size=edgeCount+verts, start=1+rand(19);
  const cached=Uint32Array.from({length:edges*resolution},(_,i)=>(i+1)*3);
  const positions=Uint32Array.from({length:verts*3},(_,i)=>0x80000000+i);
  const ids=Array.from({length:verts},(_,i)=>i*3+2);
  const ref=new Uint32Array(start+size+7).fill(0xffffffff);
  const dst=ref.slice();
  let i=start;
  for(let e=0;e<edges;e++)for(let k=0;k<resolution-1;k++){
    ref[i++]=cached[e*resolution+k];ref[i++]=cached[e*resolution+k+1];oldCalls++;
  }
  for(const id of ids){ref[i++]=positions[id];oldCalls++;}
  check(admitted(start,size,12,12,dst.length));
  for(const [at,n,off] of ranges(start,size,12)){
    newCalls++;peakScratch=Math.max(peakScratch,n*12);
    check(n*12<=65536);
    for(let d=0;d<n;d++){
      const j=off+d;
      dst[at+d]=j<edgeCount?cached[Math.floor(j/per)*resolution+Math.floor((j%per+1)/2)]:positions[ids[j-edgeCount]];
    }
  }
  check(dst.every((v,k)=>v===ref[k]));
  for(const stride of [4,12]){
    const a=new Uint32Array(start+size+7).fill(99);
    for(const [at,n] of ranges(start,size,stride))a.fill(stride===4?1:0,at,at+n);
    check(a.every((v,k)=>v===(k>=start&&k<start+size?(stride===4?1:0):99)));
  }
  cases++;
}
for(const stride of [4,12]){
  const n=Math.floor(UMAX/stride);
  check(admitted(n-1,1,stride,stride,n+1));
  check(!admitted(n,1,stride,stride,n+1));
  check(!admitted(1,2,stride,stride,2));
  check(!admitted(1,2,stride,stride+1,3));
  check(!admitted(-1,1,stride,stride,3));
  check(!admitted(1,-1,stride,stride,3));
  check(ranges(0,0,stride).length===0);
}
check(peakScratch<=65536);
console.log({cases,oldCalls,newCalls,peakScratch,pass:true});
