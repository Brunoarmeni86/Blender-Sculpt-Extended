/* SPDX-License-Identifier: GPL-2.0-or-later */
#include "BKE_multires_master_write_observations.hh"
#include <thread>
#include <vector>
#include <cstdlib>
#include <cstdio>

using namespace blender::bke::multires_owner;
static void check(bool b) { if (!b) { std::abort(); } }

int main()
{
  check(master_generation_probe_enabled());
  MasterWriteObservations a, b;
  check(!a.grid_mask.read() && !a.base_mask.read() && !a.layout.read());
  a.before_grid_mask_write();
  const auto initial = a.grid_mask.read();
  check(initial && !a.base_mask.read() && !a.layout.read());
  a.before_grid_mask_write();
  check(a.grid_mask.read() > initial);
  b.before_grid_mask_write();
  check(b.grid_mask.read() > a.grid_mask.read());
  a.before_base_mask_write();
  check(a.base_mask.read() > b.grid_mask.read());
  const auto previous = a.grid_mask.read();
  a.before_layout_change();
  check(a.layout.read() > previous && a.grid_mask.read() > a.layout.read() &&
        a.base_mask.read() > a.grid_mask.read());
  const auto before = a.grid_mask.read();
  std::vector<std::thread> threads;
  for (int i=0; i<8; ++i) {
    threads.emplace_back([&] {
      for (int j=0; j<256; ++j) { a.before_grid_mask_write(); }
    });
  }
  for (auto &thread : threads) { thread.join(); }
  check(a.grid_mask.read() >= before+2048);
  check(b.base_mask.read()==0 && b.layout.read()==0);
  check(a.displacement.read() && a.layer_payload.read() > a.displacement.read());
  check(!b.displacement.read() && !b.layer_payload.read());
  const auto mask_before=a.grid_mask.read();
  const auto d_before=a.displacement.read(), l_before=a.layer_payload.read();
  a.before_displacement_write();
  check(a.displacement.read()>d_before && a.layer_payload.read()==l_before);
  a.before_layer_payload_write();
  check(a.layer_payload.read()>l_before && a.grid_mask.read()==mask_before);
  const auto layer_epoch=a.layer_payload.read();
  const auto color_epoch=a.colors.read(), face_epoch=a.face_sets.read(), vis_epoch=a.visibility.read();
  a.before_color_write();
  check(a.colors.read()>color_epoch && a.face_sets.read()==face_epoch && a.visibility.read()==vis_epoch);
  a.before_face_set_write();
  check(a.face_sets.read()>face_epoch && a.visibility.read()==vis_epoch);
  a.before_visibility_write();
  check(a.visibility.read()>vis_epoch && a.layer_payload.read()==layer_epoch);
  check(!b.colors.read() && !b.face_sets.read() && !b.visibility.read());
  /* A queued tag is not proof of consumption. Later observed writes, including
   * failed attempts, must invalidate the old committed ticket. */
  MaskPublicationTicket ticket;
  check(!ticket.publish(0,std::numeric_limits<uint64_t>::max()));
  check(!ticket.committed(std::numeric_limits<uint64_t>::max()));
  check(!ticket.note_queued(std::numeric_limits<uint64_t>::max(),
                            std::numeric_limits<uint64_t>::max()));
  check(!ticket.publish(0,0) && !ticket.publish(5,5) && !ticket.publish(8,7));
  check(ticket.publish(0,10));
  check(ticket.committed(10)==10 && ticket.candidate(10)==10);
  check(!ticket.note_queued(11,10));
  check(ticket.note_queued(10,10) && !ticket.note_queued(10,10));
  check(ticket.committed(10)==10 && !ticket.candidate(10));
  check(!ticket.committed(11) && !ticket.candidate(11));
  check(!ticket.publish(0,9) && !ticket.publish(0,10));
  check(ticket.publish(11,12) && ticket.candidate(12)==12);
  check(!ticket.note_queued(12,10) && ticket.note_queued(12,12));
  check(!ticket.committed(0) && !ticket.candidate(13));
  MaskPublicationTicket independent;
  check(!independent.committed(12) && !independent.note_queued(12,12));

  const uint64_t pre=a.grid_mask.read();
  a.before_grid_mask_write();
  const uint64_t post=a.grid_mask.read();
  check(a.mask_publication_ticket.publish(pre,post));
  check(a.mask_publication_ticket.candidate(post)==post);
  a.before_color_write();
  check(a.mask_publication_ticket.candidate(a.grid_mask.read())==post);
  a.before_layout_change();
  check(!a.mask_publication_ticket.candidate(a.grid_mask.read()));
  check(!b.mask_publication_ticket.committed(post));
  const auto tokens=a.observed_tokens();
  check(tokens[0]==a.layout.read() && tokens[1]==a.grid_mask.read() &&
        tokens[2]==a.base_mask.read() && tokens[3]==a.displacement.read() &&
        tokens[4]==a.layer_payload.read() && tokens[5]==a.colors.read() &&
        tokens[6]==a.face_sets.read() && tokens[7]==a.visibility.read());
  std::puts("T1539_MASTER_WRITE_OBSERVATIONS_PASS");
}
