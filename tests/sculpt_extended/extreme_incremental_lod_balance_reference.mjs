// SPDX-License-Identifier: GPL-2.0-or-later
// Detached E05/WAT01 graph-balance reference; not CCG seam topology or native runtime.
function run() {
 const assert=(v,m)=>{if(!v)throw Error(m)};
 // Higher level = finer. Graph supplied by verified topology, not spatial proximity.
 const full=(adj,req)=>{let r=req.slice();for(let s=0;s<req.length;s++){let changed=false;for(let i=0;i<r.length;i++){let x=r[i];for(let j of adj[i])x=Math.max(x,r[j]-1);if(x!==r[i]){r[i]=x;changed=true}}if(!changed)break}return r};
 // Independent oracle: max of request[j] - graph distance, BFS from every source.
 const oracle=(adj,req)=>{let r=req.slice();for(let s=0;s<req.length;s++){let d=Array(req.length).fill(-1),q=[s];d[s]=0;for(let k=0;k<q.length;k++){let i=q[k];r[i]=Math.max(r[i],req[s]-d[i]);if(d[i]>=req[s])continue;for(let j of adj[i])if(d[j]<0){d[j]=d[i]+1;q.push(j)}}}return r};
 function incremental(adj,oldReq,oldLevels,edits,maxLevel) {
  // Detached model: arrays copied for atomic refusal; production must use sparse staged overlay.
  const req=oldReq.slice(), levels=oldLevels.slice(), queue=[], queued=new Set(), touched=new Set(), unique=new Set();
  const push=i=>{if(!queued.has(i)){queued.add(i);queue.push(i)}};
  for(let [i,l] of edits){if(!Number.isInteger(i)||i<0||i>=req.length||!Number.isInteger(l)||l<0||l>maxLevel||unique.has(i))return null;unique.add(i);if(req[i]!==l){req[i]=l;push(i)}}
  let processed=0;
  for(let k=0;k<queue.length;k++){let i=queue[k];queued.delete(i);processed++;let l=req[i];for(let j of adj[i])l=Math.max(l,levels[j]-1);if(l!==levels[i]){levels[i]=l;touched.add(i);for(let j of adj[i])push(j)}}
  return {req,levels,processed,touched:touched.size};
 }
 let seed=932876;const rng=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed};
 let cases=0,steps=0;
 for(let k=0;k<400;k++){
  const n=10+rng()%70, adj=Array.from({length:n},()=>[]);const edge=(i,j)=>{if(i!==j&&!adj[i].includes(j)){adj[i].push(j);adj[j].push(i)}};
  for(let i=1;i<n;i++)if(rng()%5)edge(i-1,i);
  for(let j=0;j<n;j++)edge(rng()%n,rng()%n);
  let req=Array.from({length:n},()=>rng()%7), levels=oracle(adj,req);
  assert(full(adj,req).every((x,i)=>x===levels[i]),"initial oracle");
  for(let t=0;t<20;t++){
   const edits=[[rng()%n,rng()%7]];let other=rng()%n;if(other!==edits[0][0])edits.push([other,rng()%7]);
   let p=incremental(adj,req,levels,edits,6);assert(p,"admit");const ref=oracle(adj,p.req);
   assert(ref.every((x,i)=>x===p.levels[i]),"incremental parity");
   assert(p.levels.every((x,i)=>x>=p.req[i]&&adj[i].every(j=>Math.abs(x-p.levels[j])<=1)),"balance");
   req=p.req;levels=p.levels;steps++;
  }cases++;
 }
 const side=128,n=side*side,adj=Array.from({length:n},(_,i)=>[i%side?i-1:-1,i%side<side-1?i+1:-1,i>=side?i-side:-1,i<n-side?i+side:-1].filter(j=>j>=0)),zero=Array(n).fill(0),center=64*side+64;
 const up=incremental(adj,zero,zero,[[center,6]],6);
 const down=incremental(adj,up.req,up.levels,[[center,0]],6);
 assert(up.levels.every((x,i)=>x===Math.max(0,6-Math.abs(i%side-64)-Math.abs(Math.floor(i/side)-64))),"grid analytic oracle");
 assert(down.levels.every(x=>x===0),"demotion");
 assert(incremental(adj,zero,zero,[[center,7]],6)===null,"bad level");
 assert(incremental(adj,zero,zero,[[center,1],[center,2]],6)===null,"duplicate");
 return {status:"PASS",cases,steps,gridRegions:n,promote:{touched:up.touched,queuePops:up.processed},demote:{touched:down.touched,queuePops:down.processed}};
}
console.log(JSON.stringify(run()));
