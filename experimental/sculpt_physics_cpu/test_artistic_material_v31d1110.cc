#include "artistic_relief_v31d1110.hh"
#include "artistic_build_v31d1114.hh"
#include "artistic_swept_v31d1111.hh"
#include "artistic_csr_smooth_v31d1112.hh"
#include "artistic_domain_v31d1115.hh"
#include <cstdlib>
#include <limits>
using namespace sculpt_physics::artistic_v31d1110;
static void check(bool b){if(!b)std::abort();}
int main(){
 StrokeDomain domain(7,3);
 const auto domain_material=profile(Material::FirmClay);
 domain.refresh(7,{{10,0.},{20,.2}});
 domain.accept(7,domain_material,1.,{{10,.1}});
 const double retained=domain.compaction(10);
 check(retained>0.);
 domain.refresh(7,{{30,.4},{20,0.}});
 check(!domain.active(10)&&domain.active(30)&&domain.compaction(20)==.2);
 domain.refresh(7,{{10,0.},{30,0.}});
 check(domain.compaction(10)==retained&&domain.compaction(30)==.4);
 bool domain_rejected=false;
 try{domain.accept(7,domain_material,1.,{{10,.1},{20,.1}});}
 catch(const std::invalid_argument&){domain_rejected=true;}
 check(domain_rejected&&domain.compaction(10)==retained);
 domain_rejected=false;
 try{domain.refresh(8,{{10,0.}});}catch(const std::invalid_argument&){domain_rejected=true;}
 check(domain_rejected&&domain.active(30));
 domain_rejected=false;
 try{domain.refresh(7,{{40,0.}});}catch(const std::invalid_argument&){domain_rejected=true;}
 check(domain_rejected&&domain.history_size()==3&&domain.active(10));
 domain_rejected=false;
 try{domain.refresh(7,{{10,0.},{10,0.}});}catch(const std::invalid_argument&){domain_rejected=true;}
 check(domain_rejected&&domain.active(30));

 for(int m=0;m<9;++m){
  const auto p=profile(static_cast<Material>(m));
  const auto full=mean_material_response(p,0.,1.,.3,.7);
  for(int n:{1,8,32,128,256}){
   Response sum{};
   for(int k=0;k<n;++k){
    auto r=mean_material_response(p,double(k)/n,double(k+1)/n,.3,.7);
    sum.deposit+=r.deposit/n;sum.transport+=r.transport/n;
    sum.drag+=r.drag/n;sum.sink+=r.sink/n;
    sum.elastic_sink+=r.elastic_sink/n;sum.plastic_sink+=r.plastic_sink/n;
   }
   check(std::abs(sum.deposit-full.deposit)<1e-12&&
         std::abs(sum.transport-full.transport)<1e-12&&
         std::abs(sum.drag-full.drag)<1e-12&&std::abs(sum.sink-full.sink)<1e-12&&
         std::abs(sum.elastic_sink-full.elastic_sink)<1e-12&&
         std::abs(sum.plastic_sink-full.plastic_sink)<1e-12);
  }
  check(mean_material_response(p,1.,0.,.3,.7).sink==full.sink);
  check(mean_material_response(p,.5,.5,.3,.7).sink==evaluate(p,.5,.3,.7).sink);
  check(mean_material_response(p,0.,p.yield,.3,.7).plastic_sink==0.);
 }

 for(int m=0;m<9;++m)for(int a=0;a<8;++a){
  const auto mat=static_cast<Material>(m);
  const auto act=static_cast<Action>(a);
  const Intent in{.2,.1,.7,.3,.6};
  const auto p=profile(mat);
  const auto r=evaluate(mat,in.pressure,in.compaction,in.grain_alignment);
  const double d=in.dose_length;
  Target expected{};
  switch(act){
   case Action::Build: expected.normal_deposit=in.native_deposit*p.deposit/(1.+p.hardening*in.compaction);expected.transport=d*r.transport;break;
   case Action::Push: expected.tangent_drag=d*r.transport;expected.transport=d*r.transport;break;
   case Action::Smear: expected.tangent_drag=d*r.drag;expected.transport=.25*d*r.transport;break;
   case Action::Gather: expected.radial_gather=d*r.drag;expected.transport=d*r.transport;break;
   case Action::Press: expected.axial_sink=d*r.sink;expected.recoverable_sink=d*r.elastic_sink;expected.transport=d*r.transport;break;
   case Action::Compress: expected.axial_sink=d*r.sink;expected.recoverable_sink=d*r.elastic_sink;expected.transport=.5*d*r.transport;break;
   case Action::Compact: expected.axial_sink=1.5*d*r.sink;expected.recoverable_sink=1.5*d*r.elastic_sink;expected.transport=.1*d*r.transport;break;
   case Action::Melt: expected.relaxation=d*r.transport;break;
  }
  const auto got=target(act,mat,in);
  check(got.normal_deposit==expected.normal_deposit&&got.axial_sink==expected.axial_sink&&
        got.recoverable_sink==expected.recoverable_sink&&got.tangent_drag==expected.tangent_drag&&
        got.radial_gather==expected.radial_gather&&got.transport==expected.transport&&got.relaxation==expected.relaxation);
 }
 ToolProfile mixed=tool_profile(Action::Press);
 mixed.drag_adhesion=.5;
 mixed.gather=.3;
 const Intent mix_input{0.,.1,1.,0.,1.};
 auto mix=target(mixed,profile(Material::SoftClay),mix_input);
 check(mix.axial_sink>0&&mix.tangent_drag>0&&mix.radial_gather>0);
 mixed.sink=-1.;
 bool invalid_tool=false;
 try{target(mixed,profile(Material::SoftClay),mix_input);}
 catch(const std::invalid_argument&){invalid_tool=true;}
 check(invalid_tool);

 for(int m=0;m<9;++m){
  const auto material=static_cast<Material>(m);
  const auto p=profile(material);
  for(double drive:{0.,.1,.5,1.})for(double state:{0.,.5,1.})for(double grain:{0.,1.}){
   const auto a=evaluate(material,drive,state,grain);
   const auto b=evaluate(p,drive,state,grain);
   check(a.deposit==b.deposit&&a.transport==b.transport&&a.drag==b.drag&&
         a.sink==b.sink&&a.elastic_sink==b.elastic_sink&&a.plastic_sink==b.plastic_sink);
   check(compaction_after_write(material,state,.1,1.)==
         compaction_after_write(p,state,.1,1.));
  }
 }
 auto custom=profile(Material::SoftClay);
 custom.flow=0.;
 check(evaluate(custom,1.,0.,1.).transport==0.);
 custom.yield=1.;
 bool invalid_profile=false;
 try{evaluate(custom,1.,0.,1.);}catch(const std::invalid_argument&){invalid_profile=true;}
 check(invalid_profile);
 custom.yield=.1;
 custom.flow=std::numeric_limits<double>::quiet_NaN();
 invalid_profile=false;
 try{compaction_after_write(custom,0.,.1,1.);}catch(const std::invalid_argument&){invalid_profile=true;}
 check(invalid_profile);

 auto soft=evaluate(Material::SoftClay,1,0,1);
 auto firm=evaluate(Material::FirmClay,1,0,1);
 auto mud=evaluate(Material::Mud,1,0,1);
 auto wax=evaluate(Material::Wax,1,0,1);
 auto foam=evaluate(Material::Foam,1,0,1);
 auto flesh=evaluate(Material::Flesh,1,0,1);
 check(soft.deposit==firm.deposit && soft.transport>firm.transport);
 check(mud.transport>wax.transport);
 check(foam.elastic_sink>flesh.elastic_sink && flesh.elastic_sink>wax.elastic_sink);
 check(evaluate(Material::Putty,1,0,1).drag>soft.drag);
 check(evaluate(Material::Wood,1,0,1).drag>evaluate(Material::Wood,1,0,0).drag);
 check(evaluate(Material::FirmClay,1,1,1).plastic_sink<firm.plastic_sink);
 for(int i=0;i<9;++i){
  auto z=evaluate(static_cast<Material>(i),0,0,1);
  check(z.deposit==0 && z.transport==0 && z.drag==0 && z.sink==0);
 }
 Intent i{.2,.1,.5,0,1};
 auto build=target(Action::Build,Material::FirmClay,i);
 check(build.normal_deposit==i.native_deposit);
 auto push=target(Action::Push,Material::Mud,i);
 auto smear=target(Action::Smear,Material::Mud,i);
 check(push.transport>smear.transport);
 auto press=target(Action::Press,Material::Foam,i);
 auto compact=target(Action::Compact,Material::Foam,i);
 check(compact.axial_sink>press.axial_sink && compact.transport<press.transport);
 check(target(Action::Gather,Material::Putty,i).radial_gather>0);
 check(target(Action::Melt,Material::Mud,i).relaxation>0);
 for(int n: {1,2,8,64,256}){
  double moving=0,time=0;
  for(int j=0;j<n;++j){
   auto d=integrate({1./n,2./n,.2+.6*j/n,.2+.6*(j+1)/n,.1});
   moving+=d.moving;time+=d.stationary;
  }
  check(std::abs(moving-.5)<1e-12 && std::abs(time-1.)<1e-12);
 }
 auto stationary=integrate({0,1,.5,.5,.1});
 check(stationary.moving==0 && stationary.stationary==.5);
 auto patch=h::make_patch({{0,0,0},{1,0,0},{0,1,0}},{{0,1,2}},{1,1,0});
 for(int a=0;a<8;++a)for(int m=0;m<9;++m){
  auto u=geometry_target(patch,static_cast<Action>(a),static_cast<Material>(m),
    {.01,.01,0},{0,0,0},{1,0,1},{.3,.3,0},.01,1);
  check(u.size()==3 && h::norm(u[2])==0);
  for(auto v:u)check(std::isfinite(h::norm(v)));
 }
 auto u=geometry_target(patch,Action::Build,Material::FirmClay,
    {.01,.01,0},{0,0,0},{1,0,1},{.3,.3,0},.01,1);
 check(u[0].z>0);
 auto flux=pair_transport(patch,{1,0,0},4,.1);
 check(flux[0]<0 && flux[1]>0 && flux[2]==0);
 double balance=0;
 for(std::size_t k=0;k<flux.size();++k)balance+=flux[k]*patch.area[k];
 check(std::abs(balance)<1e-12);
 auto uniform=pair_transport(patch,{1,1,0},4,.1);
 for(auto x:uniform)check(x==0);
 // Dense planar grid: exercise cached transport across a connected patch,
 // partial falloff and a fully pinned boundary. Compare to exact stencil.
 std::vector<sculpt_physics::Vec3> grid_p;
 std::vector<h::Tri> grid_t;
 std::vector<double> grid_w,grid_drive;
 constexpr std::size_t side=24;
 for(std::size_t y=0;y<side;++y)for(std::size_t x=0;x<side;++x){
  grid_p.push_back({double(x)/double(side-1),double(y)/double(side-1),0});
  grid_w.push_back(x==0?0.:.25+.75*double(y)/double(side-1));
  grid_drive.push_back(double(x)/double(side-1));
  if(x+1<side&&y+1<side){
   auto k=y*side+x;
   grid_t.push_back({k,k+1,k+side});
   grid_t.push_back({k+1,k+side+1,k+side});
  }
 }
 auto grid=h::make_patch(grid_p,grid_t,grid_w);
 h::GeodesicCache cache;
 auto expected=pair_transport(grid,grid_drive,.25,.1);
 auto cached=pair_transport(grid,grid_drive,.25,.1,&cache);
 check(!cache.pairs.empty());
 auto replay=pair_transport(grid,grid_drive,.25,.1,&cache);
 double net=0.;
 for(std::size_t k=0;k<cached.size();++k){
  check(std::abs(cached[k]-expected[k])<1e-10);
  check(std::abs(replay[k]-cached[k])<1e-10);
  if(grid_w[k]==0)check(cached[k]==0.);
  net+=cached[k]*grid.area[k];
 }
 check(std::abs(net)<1e-12);
 h::GeodesicCache empty_cache;
 auto uniform_grid=pair_transport(grid,std::vector<double>(grid_p.size(),.5),.25,.1,&empty_cache);
 check(empty_cache.pairs.empty());
 for(auto x:uniform_grid)check(x==0.);
 // Brush-scale relief tests on a triangulated disk footprint.
 std::vector<sculpt_physics::Vec3> relief_p;
 std::vector<h::Tri> relief_t;
 std::vector<double> relief_w;
 constexpr std::size_t dim=33;
 for(std::size_t y=0;y<dim;++y)for(std::size_t x=0;x<dim;++x){
  const double a=2.*double(x)/double(dim-1)-1.;
  const double b=2.*double(y)/double(dim-1)-1.;
  relief_p.push_back({a,b,0});
  relief_w.push_back(std::max(0.,1.-a*a-b*b));
  if(x+1<dim&&y+1<dim){
   const auto k=y*dim+x;
   relief_t.push_back({k,k+1,k+dim});
   relief_t.push_back({k+1,k+dim+1,k+dim});
  }
 }
 auto flat=h::make_patch(relief_p,relief_t,relief_w);
 auto push_relief=relief_target(flat,Action::Push,Material::Mud,
    {0,0,0},{1,0,0},{0,0,1},1.,.04,1.);
 auto gather_relief=relief_target(flat,Action::Gather,Material::Mud,
    {0,0,0},{1,0,0},{0,0,1},1.,.04,1.);
 double push_moment=0.,gather_center=0.,push_net=0.,gather_net=0.;
 for(std::size_t k=0;k<relief_p.size();++k){
  const double area=flat.area[k];
  push_moment+=relief_p[k].x*push_relief[k].z*area;
  gather_center+=gather_relief[k].z*area*(1.-h::norm(relief_p[k]));
  push_net+=push_relief[k].z*area;gather_net+=gather_relief[k].z*area;
  if(relief_w[k]==0)check(h::norm(push_relief[k])==0&&h::norm(gather_relief[k])==0);
 }
 check(push_moment>0.&&gather_center>0.);
 check(std::abs(push_net)<1e-10&&std::abs(gather_net)<1e-10);
 for(auto& q:relief_p)q.z=.08*std::exp(-20.*(q.x*q.x+q.y*q.y));
 auto bump=h::make_patch(relief_p,relief_t,relief_w);
 auto melt=relief_target(bump,Action::Melt,Material::Mud,
    {0,0,0},{1,0,0},{0,0,1},1.,.04,1.);
 const auto mid=dim*(dim/2)+dim/2;
 check(h::dot(melt[mid],bump.normal[mid])<0.);
 auto smear_relief=relief_target(bump,Action::Smear,Material::Putty,
    {0,0,0},{1,0,0},{0,0,1},1.,.04,1.);
 double smear_peak=0.;
 for(std::size_t k=0;k<smear_relief.size();++k){
  smear_peak=std::max(smear_peak,h::norm(smear_relief[k]));
  if(relief_w[k]==0)check(h::norm(smear_relief[k])==0.);
 }
 check(smear_peak>0.);
 std::vector<sculpt_physics::Vec3> deposit_relief(flat.p.size());
 for(std::size_t k=0;k<flat.p.size();++k)
  deposit_relief[k]={0,0,.01*std::pow(relief_w[k],8)};
 auto soft_spread=spread_deposit(flat,deposit_relief,Material::SoftClay,1.,.04,1.);
 auto firm_spread=spread_deposit(flat,deposit_relief,Material::FirmClay,1.,.04,1.);
 check(soft_spread[mid].z<firm_spread[mid].z);
 // Fast acceptance must retain the actual directional relief response
 // and keep pinned vertices fixed, not merely return finite numbers.
 auto quick=relief_target(flat,Action::Push,Material::Mud,
    {0,0,0},{1,0,0},{0,0,1},1.,.04,1.,true);
 double quick_moment=0.,quick_net=0.;
 for(std::size_t k=0;k<quick.size();++k){
  quick_moment+=flat.p[k].x*quick[k].z*flat.area[k];
  quick_net+=quick[k].z*flat.area[k];
  if(flat.weight[k]==0)check(h::norm(quick[k])==0.);
 }
 check(quick_moment>0.&&std::abs(quick_net)<1e-10);
 std::vector<double> state_flat(flat.p.size(),0.);
 auto press_shallow=pressure_target(flat,Action::Press,Material::FirmClay,
    {0,0,0},{0,0,1},1.,.04,1.,.01,state_flat,nullptr,true);
 for(auto x:press_shallow)check(h::norm(x)==0.);
 auto press_deep=pressure_target(flat,Action::Press,Material::FirmClay,
    {0,0,0},{0,0,1},1.,.04,1.,-.08,state_flat,nullptr,true);
 auto compress=pressure_target(flat,Action::Compress,Material::FirmClay,
    {0,0,0},{0,0,1},1.,.04,1.,-.08,state_flat,nullptr,true);
 auto compacted=pressure_target(flat,Action::Compact,Material::FirmClay,
    {0,0,0},{0,0,1},1.,.04,1.,-.08,state_flat,nullptr,true);
 check(press_deep[mid].z<0.&&compress[mid].z<0.&&compacted[mid].z<0.);
 check(std::abs(press_deep[mid].z-compress[mid].z)>1e-6);
 check(std::abs(compacted[mid].z-compress[mid].z)>1e-6);
 for(std::size_t k=0;k<flat.p.size();++k)if(flat.weight[k]==0)
  check(h::norm(press_deep[k])+h::norm(compress[k])+h::norm(compacted[k])==0.);
 // D11.13: actual accepted inward dose accumulates independently of
 // dab partition. Recovery fraction reduces permanent compaction.
 const double clay_state=compaction_after_write(Material::FirmClay,0.,.1,1.);
 const double foam_state=compaction_after_write(Material::Foam,0.,.1,1.);
 check(clay_state>foam_state&&foam_state>0.);
 double split_state=0.;
 for(int k=0;k<10;++k)split_state=compaction_after_write(Material::FirmClay,split_state,.01,1.);
 check(std::abs(split_state-clay_state)<1e-12);
 check(compaction_after_write(Material::FirmClay,clay_state,0.,1.)==clay_state);
 check(compaction_after_write(Material::FirmClay,clay_state,-.2,1.)==clay_state);
 check(evaluate(Material::FirmClay,1.,clay_state,1.).plastic_sink<
       evaluate(Material::FirmClay,1.,0.,1.).plastic_sink);
 // Previously compacted surface is harder to scrape and transport.
 std::vector<double> hardened(flat.p.size(),.9);
 auto fresh_scrape=scrape_plane(flat,capture_plane({0,0,-.08},{0,0,1}),
    Material::FirmClay,std::vector<double>(flat.p.size(),.02),1.,1.,nullptr,true);
 auto hard_scrape=scrape_plane(flat,capture_plane({0,0,-.08},{0,0,1}),
    Material::FirmClay,std::vector<double>(flat.p.size(),.02),1.,1.,&hardened,true);
 check(h::norm(hard_scrape[mid])<h::norm(fresh_scrape[mid]));
 // A failed GPU call may corrupt output buffers. CPU fallback must replace
 // them completely and yield the exact same reference result.
 struct BadBackend final : PressureLocalBackend {
  bool evaluate_local(const h::Patch&,Action,Material,sculpt_physics::Vec3,
    sculpt_physics::Vec3,double,double,double,double,const std::vector<double>&,
    std::vector<sculpt_physics::Vec3>& motion,std::vector<double>& drive) override {
   motion.assign(1,{0,0,std::numeric_limits<double>::quiet_NaN()});
   drive.assign(1,1.);
   return true;
  }
 } bad;
 bool used=true;
 auto fallback=pressure_target(flat,Action::Compact,Material::FirmClay,
    {0,0,0},{0,0,1},1.,.04,1.,-.08,state_flat,nullptr,true,&bad,&used);
 check(!used&&fallback.size()==compacted.size());
 for(std::size_t k=0;k<fallback.size();++k)check(h::norm(fallback[k]-compacted[k])==0.);
 // Exchange dispatch must preserve the original V30 coarse and fine
 // proposals for every relief action; this mock runs CPU, not CUDA.
 struct ReferenceExchange final : sculpt_physics::PairedFluxBackend {
  int calls=0;
  bool exchange(const std::vector<sculpt_physics::PairedFluxLink>& links,
      const std::vector<double>& donor,const std::vector<double>& receiver,
      std::vector<double>& change,double& moved) override {
   ++calls;sculpt_physics::paired_flux_reference(links,donor,receiver,change,moved);
   return true;
  }
 } exchange;
 for(auto action:{Action::Push,Action::Smear,Action::Gather,Action::Melt}){
  bool dispatched=false;
  auto cpu=relief_target(bump,action,Material::Mud,{0,0,0},{1,0,0},{0,0,1},
      1.,.04,1.,true);
  auto other=relief_target(bump,action,Material::Mud,{0,0,0},{1,0,0},{0,0,1},
      1.,.04,1.,true,nullptr,&exchange,&dispatched);
  check(dispatched&&cpu.size()==other.size());
  for(std::size_t k=0;k<cpu.size();++k)check(h::norm(cpu[k]-other[k])<1e-10);
 }
 check(exchange.calls>=4);
 struct BrokenExchange final : sculpt_physics::PairedFluxBackend {
  bool exchange(const std::vector<sculpt_physics::PairedFluxLink>&,
      const std::vector<double>& donor,const std::vector<double>&,
      std::vector<double>& change,double& moved) override {
   change.assign(donor.size(),1.);moved=0.;return true;
  }
 } broken_exchange;
 std::vector<double> change;
 double moved=0.;
 bool used_exchange=sculpt_physics::paired_flux_dispatch(&broken_exchange,
    {{0,1,.6},{0,2,.4}}, {.5,.3,.2,0.},{.3,.3,.3,0.},change,moved);
 check(!used_exchange&&std::abs(change[0]+.5)<1e-12&&change[3]==0.);
 check(std::abs(change[0]+change[1]+change[2])<1e-12);
 // Build shapes must differ after normalizing amplitude, not merely
 // because of the material's deposit coefficient. Use a uniform native
 // weighted footprint and a distinct pinned interior vertex.
 auto build_patch=flat;
 build_patch.weight[mid+2]=0.;
 std::vector<sculpt_physics::Vec3> native_build(build_patch.p.size());
 for(std::size_t k=0;k<native_build.size();++k)
  native_build[k]={0,0,.005*build_patch.weight[k]};
 const std::vector<double> fresh(build_patch.p.size(),0.);
 auto shape=[&](Material m,sculpt_physics::Vec3 dir){
  return build_profile_target(build_patch,native_build,m,{0,0,0},{0,0,1},
      dir,1.,fresh,true);
 };
 auto soft_build=shape(Material::SoftClay,{1,0,0});
 auto firm_build=shape(Material::FirmClay,{1,0,0});
 auto mud_build=shape(Material::Mud,{1,0,0});
 auto wax_build=shape(Material::Wax,{1,0,0});
 auto putty_build=shape(Material::Putty,{1,0,0});
 const auto shoulder=mid+8*dim;
 check(soft_build[mid].z>0.&&firm_build[mid].z>0.&&mud_build[mid].z>0.&&wax_build[mid].z>0.&&putty_build[mid].z>0.);
 auto ratio=[&](const auto& motion){return motion[shoulder].z/motion[mid].z;};
 check(ratio(mud_build)>ratio(soft_build)+.15);
 check(ratio(soft_build)>ratio(firm_build)+.2);
 check(ratio(wax_build)<ratio(soft_build)-.2);
 check(ratio(putty_build)<ratio(soft_build)-.2);
 auto wax_rotated=shape(Material::Wax,{0,1,0});
 check(wax_rotated[shoulder].z>wax_build[shoulder].z);
 for(int material=0;material<9;++material){
  auto q=shape(static_cast<Material>(material),{1,0,0});
  for(std::size_t k=0;k<q.size();++k){
   check(std::isfinite(h::norm(q[k])));
   if(build_patch.weight[k]==0)check(h::norm(q[k])==0.);
   check(q[k].z>=0.);
  }
 }
 auto transported=geometry_target(patch,Action::Press,Material::Mud,
    {0,0,0},{0,.8,0},{0,0,1},{.3,.3,0},.01,1,4);
 check(h::norm(transported[2])==0);
 for(auto v:transported)check(std::isfinite(h::norm(v)));
 auto sweep=swept_exposure(patch,{0,1},{0,0,0},{1,0,0},.2,2,1,1,1,
    {1,1,1},{1,1,0});
 check(sweep.moving[0]>0 && sweep.moving[1]>0 && sweep.moving[2]==0);
 auto dwell=swept_exposure(patch,{0},{0,0,0},{0,0,0},.2,2,2,.5,.5,
    {1,1,1},{1,1,0});
 check(dwell.moving[0]==0 && std::abs(dwell.time[0]-1)<1e-12);
 auto blocked=swept_exposure(patch,{0,1},{0,0,0},{1,0,0},.2,2,1,1,1,
    {1,0,1},{1,1,0});
 check(blocked.moving[1]==0);
 // Stationary contact isolates the nonlinear pressure integration from
 // spatial sampling. A low-to-high ramp crosses FirmClay's yield.
 const std::vector<double> zeros(patch.p.size(),0.);
 auto swept_press=[&](double p0,double p1,const std::vector<double>& visible){
  return swept_geometry_target(patch,Action::Press,Material::FirmClay,zeros,zeros,
   {0},{0,0,0},{0,0,0},{0,0,1},.2,2.,1.,p0,p1,.01,visible,{1,1,0});
 };
 auto ramp=swept_press(0.,.2,{1,1,1});
 auto mean=swept_press(.1,.1,{1,1,1});
 auto reversed=swept_press(.2,0.,{1,1,1});
 auto blocked_press=swept_press(0.,.2,{0,0,0});
 check(h::norm(ramp[0])>h::norm(mean[0]));
 for(std::size_t k=0;k<ramp.size();++k){
  check(h::norm(ramp[k]-reversed[k])<1e-12);
  check(h::norm(blocked_press[k])==0.);
 }
 check(h::norm(ramp[2])==0.);
 auto plane=capture_plane({0,0,-.1},{0,0,1});
 auto scrape=scrape_plane(patch,plane,Material::Mud,{.1,.1,.1},1,1);
 check(scrape[0].z<0 && h::norm(scrape[2])==0);
 auto above=capture_plane({0,0,.1},{0,0,1});
 auto no_cut=scrape_plane(patch,above,Material::Mud,{.1,.1,.1},1,1);
 for(auto v:no_cut)check(h::norm(v)==0);
 check(sculptgl_falloff(0)==1 && sculptgl_falloff(1)==0);
 check(std::abs(sculptgl_falloff(.5)-.6875)<1e-12);
 for(int a=0;a<6;++a)for(int m=0;m<9;++m){
  auto v=surface_target(patch,static_cast<SurfaceAction>(a),static_cast<Material>(m),
    capture_plane({0,0,0},{0,0,1}),{.3,.3,0},{1,0,0},{.1,.1,.1},1,1);
  check(v.size()==3 && h::norm(v[2])==0);
  for(auto x:v)check(std::isfinite(h::norm(x)));
 }
 auto clay=surface_target(patch,SurfaceAction::Clay,Material::FirmClay,
    capture_plane({0,0,0},{0,0,1}),{0,0,0},{1,0,0},{.1,.1,0},1,1);
 check(clay[0].z>0 && clay[0].z<=.1);
 auto work=pack_workset(patch,{.1,.1,0});
 check(work.offsets.size()==4 && work.offsets.back()==6);
 auto csr=csr_smooth(work,Material::Mud,1,1,true);
 auto ref=surface_target(patch,SurfaceAction::SmoothTangent,Material::Mud,
    capture_plane({0,0,0},{0,0,1}),{0,0,0},{1,0,0},{.1,.1,0},1,1);
 auto safe=h::optimize(patch,csr);
 for(std::size_t k=0;k<safe.size();++k)check(h::norm(safe[k]-ref[k])<1e-7);
 check(h::norm(csr[2])==0);
 bool rejected=false;
 try{evaluate(Material::Mud,std::numeric_limits<double>::quiet_NaN(),0,1);}
 catch(const std::invalid_argument&){rejected=true;}
 check(rejected);
}
