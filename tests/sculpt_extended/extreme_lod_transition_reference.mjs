// SPDX-License-Identifier: GPL-2.0-or-later
// Detached planar 2:1 index reference; no CCG, attribute or 3D quality guarantee.
function run() {
 const assert=(c,m)=>{if(!c)throw Error(m)};
 // Side mask N=1,E=2,S=4,W=8. Fine patch: collapse odd boundary slots
 // onto previous even slot; never move authoritative positions.
 function triangulate(n,mask) {
  const idx=(x,y)=>y*(n+1)+x, map=(x,y)=>{
   if(((y===0&&(mask&1))||(y===n&&(mask&4)))&&(x&1))x--;
   if(((x===n&&(mask&2))||(x===0&&(mask&8)))&&(y&1))y--;
   return idx(x,y);
  }, tris=[];
  for(let y=0;y<n;y++)for(let x=0;x<n;x++){
   const a=map(x,y),b=map(x+1,y),c=map(x+1,y+1),d=map(x,y+1);
   for(let t of [[a,b,c],[a,c,d]])if(new Set(t).size===3){
    let [p,q,r]=t.map(i=>[i%(n+1),Math.floor(i/(n+1))]);
    const area=(q[0]-p[0])*(r[1]-p[1])-(q[1]-p[1])*(r[0]-p[0]);
    if(area!==0)tris.push(t);
   }
  }return tris;
 }
 function verify(n,mask,tris){
  const pt=i=>[i%(n+1),Math.floor(i/(n+1))],idx=(x,y)=>y*(n+1)+x;
  const edges=new Map(),vertices=new Set(),faces=new Set();let area=0;
  const edge=(a,b)=>a<b?`${a}:${b}`:`${b}:${a}`;
  for(const t of tris){
   const key=t.slice().sort((a,b)=>a-b).join(":");assert(!faces.has(key),"duplicate face");faces.add(key);
   const [p,q,r]=t.map(pt),a=(q[0]-p[0])*(r[1]-p[1])-(q[1]-p[1])*(r[0]-p[0]);
   assert(a>0,"winding");area+=a;
   for(let k=0;k<3;k++){let a=t[k],b=t[(k+1)%3];vertices.add(a);let e=edge(a,b),v=edges.get(e)||[0,0];v[0]++;v[1]+=a<b?1:-1;edges.set(e,v);}
  }
  assert(area===2*n*n,"area");
  const expected=new Map();
  for(let s=0;s<4;s++){let step=mask&(1<<s)?2:1;
   let coord=(t)=>s===0?idx(t,0):s===1?idx(n,t):s===2?idx(n-t,n):idx(0,n-t);
   for(let t=0;t<n;t+=step){let a=coord(t),b=coord(t+step);expected.set(edge(a,b),a<b?1:-1);}
  }
  for(const [e,v] of edges){if(expected.has(e))assert(v[0]===1&&v[1]===expected.get(e),"boundary");else assert(v[0]===2&&v[1]===0,"interior incidence");}
  for(const e of expected.keys())assert(edges.has(e),"missing boundary");
  assert(vertices.size-edges.size+tris.length===1,"Euler disk");
  return [...expected.keys()].length;
 }
 let tested=0;for(let n of [2,4,8,16,32,64])for(let m=0;m<16;m++){verify(n,m,triangulate(n,m));tested++}
 // Compare actual boundary segments on opposing sides under all orientation combinations.
 function boundary(n,mask,s,reverse){let triangles=triangulate(n,mask),counts=new Map();
  const coord=i=>[i%(n+1),Math.floor(i/(n+1))];
  for(let t of triangles)for(let k=0;k<3;k++){let a=coord(t[k]),b=coord(t[(k+1)%3]);
   if(s===0&&a[1]===0&&b[1]===0||s===1&&a[0]===n&&b[0]===n||s===2&&a[1]===n&&b[1]===n||s===3&&a[0]===0&&b[0]===0){
    let c=s%2?a[1]:a[0],d=s%2?b[1]:b[0];if(reverse){c=n-c;d=n-d}let lo=Math.min(c,d)/n,hi=Math.max(c,d)/n;let key=lo+":"+hi;counts.set(key,(counts.get(key)||0)+1);}
  }return [...counts].filter(x=>x[1]===1).map(x=>x[0]).sort().join("|");
 }
 let seams=0;
 for(let n of [2,4,8,16,32])for(let s=0;s<4;s++)for(let t=0;t<4;t++)for(let r of [false,true])for(let m=0;m<16;m++)if(m&(1<<s)){
  assert(boundary(n,m,s,r)===boundary(n/2,0,t,false),"oriented seam");seams++;
 }
 return {status:"PASS",patchConfigurations:tested,orientedSeams:seams};
}
console.log(JSON.stringify(run()));
