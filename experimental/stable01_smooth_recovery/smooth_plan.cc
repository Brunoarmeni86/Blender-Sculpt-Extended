#include "historical/d13_smooth_recovery.hh"
#include <iostream>
#include <string>
int main(int argc, char **argv)
{
  using namespace sculpt_physics::smooth_recovery_d13;
  if (argc != 4) return 2;
  try {
    const auto p = parse(argv[1]);
    if (p != Policy::Classic && p != Policy::Original) return 2;
    const auto result = plan(p, std::stod(argv[2]), std::stoull(argv[3]));
    if (result.executed <= 0) return 2;
    std::cout << result.kernel_mode << " " << result.requested << " " << result.executed << "\n";
  }
  catch (...) { return 2; }
}
