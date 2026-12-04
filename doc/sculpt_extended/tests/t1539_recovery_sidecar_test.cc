/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_recovery_sidecar.hh"
#include <cstdlib>
#include <cstdio>
using namespace blender::bke::multires_journal;
static void check(bool b) { if (!b) std::abort(); }
int main(int argc,char **argv)
{
  check(argc==2);
  const auto path=std::filesystem::u8path(argv[1]);
  RegionRecoveryEvidence e;
  e.grid_count=3;e.level=1;e.area=4;e.grids={2,0};
  e.original.reset(new GridTriple[8]{});
  e.candidate.reset(new GridTriple[8]{});
  e.original[0][0]=-0.0f;
  e.candidate[7][2]=123.5f;
  RecoveryEvidenceIdentity id{1,2,3,4,5,6,7,8,9,10,3};
  check(write_recovery_sidecar(path,id,e));
  check(std::filesystem::file_size(path/"evidence.bser")==344);
  check(!write_recovery_sidecar(path,id,e));
  auto bad=path;bad += "-bad";
  e.grids={2,2};
  check(!write_recovery_sidecar(bad,id,e));
  check(!std::filesystem::exists(bad/"evidence.bser"));
  auto nonfinite=path;nonfinite += "-nan";
  e.grids={2,0};
  e.original[0][0]=std::numeric_limits<float>::quiet_NaN();
  check(!write_recovery_sidecar(nonfinite,id,e));
  check(!std::filesystem::exists(nonfinite/"evidence.bser"));
  std::puts("T1539_RECOVERY_SIDECAR_PASS");
}
