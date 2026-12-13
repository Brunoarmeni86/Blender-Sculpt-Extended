// SPDX-License-Identifier: GPL-2.0-or-later
// Detached regular periodic quad refinement reference; not OpenSubdiv limit evaluation.
function run() {
 const assert=(x,m)=>{if(!x)throw Error(m)};
 // Periodic regular quad lattice, scalar channel; apply separately to x/y/z.
 const mod=(a,n)=>(a%n+n)%n;
 function refineReference(src,w,h) {
  const at=(x,y)=>src[mod(y,h)*w+mod(x,w)], f=new Float64Array(w*h),out=new Float64Array(4*w*h);
  const F=(x,y)=>f[mod(y,h)*w+mod(x,w)];
  const put=(x,y,v)=>out[y*2*w+x]=v;
  for(let y=0;y<h;y++)for(let x=0;x<w;x++)f[y*w+x]=(at(x,y)+at(x+1,y)+at(x+1,y+1)+at(x,y+1))/4;
  for(let y=0;y<h;y++)for(let x=0;x<w;x++){
   const p=at(x,y);
   const favg=(F(x,y)+F(x-1,y)+F(x-1,y-1)+F(x,y-1))/4;
   const ravg=((p+at(x-1,y))/2+(p+at(x+1,y))/2+(p+at(x,y-1))/2+(p+at(x,y+1))/2)/4;
   put(2*x,2*y,(favg+2*ravg+p)/4);
   put(2*x+1,2*y,(p+at(x+1,y)+F(x,y)+F(x,y-1))/4);
   put(2*x,2*y+1,(p+at(x,y+1)+F(x,y)+F(x-1,y))/4);
   put(2*x+1,2*y+1,F(x,y));
  }return out;
 }
 // Separable cubic refinement mask: even 1/8,6/8,1/8; odd 1/2,1/2.
 // Output-pull; rows independent, then columns independent.
 function refineRegular(src,w,h,ArrayType=Float64Array) {
  const tmp=new ArrayType(2*w*h),out=new ArrayType(4*w*h);
  const at=(x,y)=>src[y*w+mod(x,w)];
  for(let y=0;y<h;y++)for(let x=0;x<w;x++){
   tmp[y*2*w+2*x]=(at(x-1,y)+6*at(x,y)+at(x+1,y))/8;
   tmp[y*2*w+2*x+1]=(at(x,y)+at(x+1,y))/2;
  }
  for(let y=0;y<h;y++)for(let x=0;x<2*w;x++){
   let a=tmp[mod(y-1,h)*2*w+x],b=tmp[y*2*w+x],c=tmp[mod(y+1,h)*2*w+x];
   out[(2*y)*2*w+x]=(a+6*b+c)/8;
   out[(2*y+1)*2*w+x]=(b+c)/2;
  }return out;
 }
 let seed=2983741;const rng=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed};
 let max64=0,max32=0,cases=0,samples=0;
 for(let k=0;k<256;k++){
  let w=4+rng()%17,h=4+rng()%17,src=Float32Array.from({length:w*h},()=>((rng()/4294967296)-.5)*2);
  let ref=Float64Array.from(src),fast=Float64Array.from(src),fast32=src;
  for(let l=0;l<3;l++){
   ref=refineReference(ref,w,h);fast=refineRegular(fast,w,h);fast32=refineRegular(fast32,w,h,Float32Array);
   for(let i=0;i<ref.length;i++){max64=Math.max(max64,Math.abs(ref[i]-fast[i]));max32=Math.max(max32,Math.abs(ref[i]-fast32[i]));}
   samples+=ref.length;w*=2;h*=2;
  }cases++;
 }
 assert(max64<1e-14,"float64 parity");assert(max32<2e-7,"float32 numerical bound");
 const one=new Float32Array(16).fill(7.5);assert(refineRegular(one,4,4,Float32Array).every(x=>x===7.5),"constant exactness");
 const src=new Float64Array(16);src[0]=1;const dst=refineRegular(src,4,4);
 assert(dst.reduce((s,x)=>s+x,0)===4,"constant-preserving periodic mask sum");
 return {status:"PASS",cases,refinementSteps:cases*3,scalarComparisons:samples,max64,max32};
}
console.log(JSON.stringify(run()));
