// SPDX-License-Identifier: GPL-2.0-or-later
// Boolean reference only. Does not execute native depsgraph or measure performance.
let cases=0, readsBefore=0, readsAfter=0;
function evalNode(tag,visible,parents,optimized){
 let scheduled=false, pending=0, reads=0;
 const vis=()=>{reads++;return visible;};
 if(optimized ? (!tag||!vis()) : (!vis()||!tag))return {scheduled,pending,reads};
 for(const p of parents)if(p.operation&&!p.cyclic){reads++;if(p.visible&&p.tag)pending++;}
 return {scheduled,pending,reads};
}
for(let stage=0;stage<3;stage++)for(let cow=0;cow<2;cow++)for(let dynamic=0;dynamic<2;dynamic++)for(let affects=0;affects<2;affects++)for(let tag=0;tag<2;tag++)for(let i=0;i<256;i++){
 let visible=!!(cow||(stage===1?dynamic:affects));let parents=Array.from({length:2},(_,j)=>({operation:!!(i&(1<<(4*j))),cyclic:!!(i&(2<<(4*j))),visible:!!(i&(4<<(4*j))),tag:!!(i&(8<<(4*j)))}));
 let a=evalNode(!!tag,visible,parents,false),b=evalNode(!!tag,visible,parents,true);
 if(a.pending!==b.pending||a.scheduled!==b.scheduled||b.reads>a.reads)throw Error("parity");
 cases++;readsBefore+=a.reads;readsAfter+=b.reads;
}
console.log({cases,readsBefore,readsAfter,pass:true});
