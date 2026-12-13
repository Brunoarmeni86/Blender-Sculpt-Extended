// SPDX-License-Identifier: GPL-2.0-or-later
// Detached EXTREME E05/E06 policy reference, not a Blender runtime or GPU allocator.
function run() {
  const assert = (c,m) => {if(!c) throw Error(m)};
  const MAX=(1n<<64n)-1n;
  // Admission-only reference. All accounting includes already resident bytes.
  // Caller must supply a coherent snapshot and complete required working set.
  function plan({budget,resident,temporary,epoch,requests}) {
    const uint=x=>typeof x==="bigint"&&x>=0n&&x<=MAX;
    const refusal=reason=>({ok:false,reason,admit:[]});
    if(![budget,resident,temporary,epoch].every(uint)) return refusal("invalid");
    if(resident>budget||temporary>budget-resident) return refusal("budget");
    let left=budget-resident-temporary;
    const seen=new Set(), admit=[], omitted=[];
    // Exact work first; view requests may use prevalidated lower-detail candidates.
    const ordered=[...requests].sort((a,b)=>Number(b.exact)-Number(a.exact));
    for(const r of ordered){
      if(!uint(r.id)||!uint(r.epoch)||r.epoch!==epoch||typeof r.exact!=="boolean"||
        !Array.isArray(r.costs)||r.costs.length===0||!r.costs.every(uint)||
        (r.exact&&r.costs.length!==1)||seen.has(r.id)) return refusal("invalid-or-stale");
      seen.add(r.id);
      // Cost list ordered by caller-certified quality, not generated geometry.
      const level=r.costs.findIndex(n=>n<=left);
      if(level<0){if(r.exact)return refusal("exact-budget");omitted.push(r.id);continue;}
      left-=r.costs[level];admit.push({id:r.id,choice:level,bytes:r.costs[level]});
    }
    return {ok:true,admit,omitted,remaining:left};
  }
  let tests=0;
  const check=(c,m)=>{assert(c,m);tests++};
  const e=7n, hi=2n**53n+99n, exact={id:hi,epoch:e,exact:true,costs:[40n]}, view={id:hi+1n,epoch:e,exact:false,costs:[50n,20n,5n]};
  const base={budget:100n,resident:25n,temporary:10n,epoch:e,requests:[view,exact]};
  let p=plan(base);
  check(p.ok&&p.admit[0].id===hi&&p.admit[1].choice===1&&p.remaining===5n,"exact prioritized; graphical quality reduced");
  check(!plan({...base,budget:70n}).ok,"refuse exact if it cannot fit");
  check(plan({...base,budget:75n}).omitted[0]===hi+1n,"optional draw request omitted");
  check(!plan({...base,requests:[exact,{...view,epoch:6n}]}).ok,"stale revision refused");
  check(!plan({...base,requests:[exact,{...view,id:hi}]}).ok,"duplicate id refused");
  check(!plan({...base,requests:[{...exact,costs:[40n,1n]}]}).ok,"no exact degradation");
  check(!plan({...base,temporary:MAX}).ok,"temporary overlap charged");
  check(!plan({...base,budget:MAX+1n}).ok,"64-bit overflow rejected");
  check(plan({...base,budget:MAX,resident:MAX-1n,temporary:1n,requests:[]}).remaining===0n,"uint64 limit");
  check(!plan({...base,requests:[{...exact,id:-1n}]}).ok,"invalid id");
  check(!plan({...base,requests:[{...exact,costs:[-1n]}]}).ok,"negative byte count");
  check(plan({...base,requests:[]}).remaining===65n,"empty work set");
  // Deterministic generated cases, independent sum and exact invariants.
  let seed=123456789;
  const rand=()=>{seed=(Math.imul(seed,1664525)+1013904223)>>>0;return seed};
  for(let k=0;k<2000;k++){
    const budget=BigInt(rand()%1000),resident=BigInt(rand()%1000),temporary=BigInt(rand()%1000);
    const requests=Array.from({length:8},(_,i)=>({id:hi+BigInt(i),epoch:e,exact:i<2,costs:i<2?[BigInt(rand()%100)]:[BigInt(rand()%100),0n]}));
    const q=plan({budget,resident,temporary,epoch:e,requests});
    const exactSum=requests[0].costs[0]+requests[1].costs[0];
    const feasible=resident+temporary+exactSum<=budget;
    assert(q.ok===feasible,"independent admission oracle");
    if(q.ok){
      const sum=q.admit.reduce((s,x)=>s+x.bytes,0n);
      assert(sum+resident+temporary+q.remaining===budget,"byte accounting");
      assert(q.admit.filter(x=>x.id===hi||x.id===hi+1n).every(x=>x.choice===0),"exact unchanged");
    } else assert(q.admit.length===0,"atomic refusal");
  }
  return {tests,generated:2000,status:"PASS"};
}
console.log(JSON.stringify(run()));
