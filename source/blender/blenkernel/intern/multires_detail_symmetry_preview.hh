/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Included inside multires_layers: transactional, topology-preserving detail transfer. */

static bool build_topological_mirror_map(const Mesh &mesh,
                                         const float3 &origin,
                                         const float3 &normal,
                                         const float tolerance,
                                         Array<int> &vertex_map,
                                         Array<int> &corner_map,
                                         std::string &error)
{
  const Span<float3> positions = mesh.vert_positions();
  const OffsetIndices faces = mesh.faces();
  const Span<int> verts = mesh.corner_verts();
  const auto fail = [&](const char *message) { error = message; return false; };
  const auto reflect = [&](const float3 &p) {
    return p - 2.0f * normal * math::dot(p - origin, normal);
  };

  /* Do not feed overflowed reflected coordinates into the KD tree. Finite
   * inputs alone do not guarantee finite float reflection. */
  for (const float3 &p : positions) {
    const float3 mirrored = reflect(p);
    for (int axis = 0; axis < 3; axis++) {
      if (!std::isfinite(p[axis]) || !std::isfinite(mirrored[axis])) {
        return fail("Non-finite mirrored cage coordinate");
      }
    }
  }

  /* Geometry supplies only trustworthy seeds. Connectivity propagates each seed over the
   * component, so an intentionally sculpted side does not need to remain geometrically equal. */
  KDTree<float3> *tree = kdtree_new<float3>(positions.size());
  for (const int i : positions.index_range()) {
    kdtree_insert(tree, i, positions[i]);
  }
  kdtree_balance(tree);
  Array<int> nearest(positions.size(), -1);
  Array<int> relaxed_nearest(positions.size(), -1);
  for (const int i : positions.index_range()) {
    KDTreeNearest<float3> hits[2];
    const int count = kdtree_find_nearest_n(tree, reflect(positions[i]), hits, 2);
    if (count && (count < 2 || hits[1].dist - hits[0].dist >= 1.0e-7f))
    {
      relaxed_nearest[i] = hits[0].index;
      if (hits[0].dist <= tolerance) {
        nearest[i] = hits[0].index;
      }
    }
  }
  kdtree_free(tree);
  for (Array<int> *candidates : {&nearest, &relaxed_nearest}) {
    for (const int i : candidates->index_range()) {
      if ((*candidates)[i] >= 0 && (*candidates)[(*candidates)[i]] != i) {
        (*candidates)[i] = -1;
      }
    }
  }

  std::map<std::vector<int>, int> face_lookup;
  std::map<std::pair<int, int>, std::vector<int>> edge_faces;
  for (const int f : faces.index_range()) {
    std::vector<int> key;
    for (const int c : faces[f]) {
      key.push_back(verts[c]);
      const int next = faces[f][(c - faces[f].start() + 1) % faces[f].size()];
      edge_faces[std::minmax(verts[c], verts[next])].push_back(f);
    }
    std::sort(key.begin(), key.end());
    if (!face_lookup.emplace(key, f).second) {
      return fail("Duplicate cage faces are ambiguous");
    }
  }
  for (const auto &item : edge_faces) {
    if (item.second.size() > 2) {
      return fail("Non-manifold cage edges are ambiguous");
    }
  }

  vertex_map.fill(-1);
  corner_map.fill(-1);
  Array<int> face_map(faces.size(), -1);
  std::vector<std::pair<int, int>> queue;
  size_t queue_index = 0;

  const auto assign_vertex = [&](const int a, const int b) {
    if ((vertex_map[a] >= 0 && vertex_map[a] != b) ||
        (vertex_map[b] >= 0 && vertex_map[b] != a))
    {
      return false;
    }
    vertex_map[a] = b;
    vertex_map[b] = a;
    return true;
  };
  const auto assign_face = [&](const int source_face,
                               const int target_face,
                               const int source_start,
                               const int target_start) {
    const IndexRange source = faces[source_face];
    const IndexRange target = faces[target_face];
    if (source.size() != target.size() ||
        (face_map[source_face] >= 0 && face_map[source_face] != target_face) ||
        (face_map[target_face] >= 0 && face_map[target_face] != source_face))
    {
      return false;
    }
    face_map[source_face] = target_face;
    face_map[target_face] = source_face;
    for (const int step : IndexRange(source.size())) {
      const int sc = source[(source_start + step) % source.size()];
      const int tc = target[(target_start + target.size() - step) % target.size()];
      if (!assign_vertex(verts[sc], verts[tc]) ||
          (corner_map[sc] >= 0 && corner_map[sc] != tc) ||
          (corner_map[tc] >= 0 && corner_map[tc] != sc))
      {
        return false;
      }
      corner_map[sc] = tc;
      corner_map[tc] = sc;
    }
    queue.emplace_back(source_face, target_face);
    return true;
  };

  const auto propagate = [&]() {
    while (queue_index < queue.size()) {
      const auto [source_face, target_face] = queue[queue_index++];
      const IndexRange source = faces[source_face];
      for (const int j : IndexRange(source.size())) {
        const int c = source[j];
        const int next = source[(j + 1) % source.size()];
        const int a = verts[c], b = verts[next];
        const std::vector<int> &source_adjacent = edge_faces.at(std::minmax(a, b));
        const std::vector<int> &target_adjacent = edge_faces.at(
            std::minmax(vertex_map[a], vertex_map[b]));
        if (source_adjacent.size() != target_adjacent.size()) {
          return false;
        }
        if (source_adjacent.size() == 1) {
          continue;
        }
        const int source_other = source_adjacent[0] == source_face ? source_adjacent[1] :
                                                                      source_adjacent[0];
        const int target_other = target_adjacent[0] == target_face ? target_adjacent[1] :
                                                                      target_adjacent[0];
        if (face_map[source_other] >= 0) {
          if (face_map[source_other] != target_other) {
            return false;
          }
          continue;
        }
        const IndexRange source_next = faces[source_other];
        const IndexRange target_next = faces[target_other];
        int source_start = -1, target_start = -1;
        for (const int k : IndexRange(source_next.size())) {
          if (verts[source_next[k]] == b &&
              verts[source_next[(k + 1) % source_next.size()]] == a)
          {
            source_start = k;
            break;
          }
        }
        for (const int k : IndexRange(target_next.size())) {
          if (verts[target_next[k]] == vertex_map[b] &&
              verts[target_next[(k + target_next.size() - 1) % target_next.size()]] ==
                  vertex_map[a])
          {
            target_start = k;
            break;
          }
        }
        if (source_start < 0 || target_start < 0 ||
            !assign_face(source_other, target_other, source_start, target_start))
        {
          return false;
        }
      }
    }
    return true;
  };

  const auto seed_components = [&](const Span<int> candidates) {
    bool progress = true;
    while (progress) {
      progress = false;
      for (const int f : faces.index_range()) {
        if (face_map[f] >= 0) {
          continue;
        }
        const IndexRange source = faces[f];
        std::vector<int> key;
        bool complete = true;
        for (const int c : source) {
          const int target_vertex = candidates[verts[c]];
          if (target_vertex < 0) {
            complete = false;
            break;
          }
          key.push_back(target_vertex);
        }
        if (!complete) {
          continue;
        }
        std::sort(key.begin(), key.end());
        const auto found = face_lookup.find(key);
        if (found == face_lookup.end()) {
          continue;
        }
        const IndexRange target = faces[found->second];
        int target_start = -1;
        for (const int k : IndexRange(target.size())) {
          if (verts[target[k]] == candidates[verts[source[0]]] &&
              verts[target[(k + target.size() - 1) % target.size()]] ==
                  candidates[verts[source[1]]])
          {
            target_start = k;
            break;
          }
        }
        if (target_start < 0 || !assign_face(f, found->second, 0, target_start) ||
            !propagate())
        {
          return false;
        }
        progress = true;
      }
    }
    return true;
  };
  /* Prefer strict geometric seeds. If a whole component was sculpted away from its mirror,
   * retry with reciprocal nearest candidates at any distance. Connectivity remains the final
   * authority and must still validate every face, edge, corner and vertex before publication. */
  if (!seed_components(nearest) || !seed_components(relaxed_nearest)) {
    return fail("Cage topology has an ambiguous mirror correspondence");
  }

  /* Loose vertices cannot be propagated through faces; accept only strict reciprocal seeds. */
  for (const int i : vertex_map.index_range()) {
    if (vertex_map[i] < 0 && nearest[i] >= 0 && vertex_map[nearest[i]] < 0) {
      if (!assign_vertex(i, nearest[i])) {
        return fail("Ambiguous loose vertex mirror correspondence");
      }
    }
  }
  for (const int f : face_map.index_range()) {
    if (face_map[f] < 0) {
      return fail("Cage topology cannot be seeded from the selected symmetry plane");
    }
  }
  for (const int i : vertex_map.index_range()) {
    if (vertex_map[i] < 0 || vertex_map[vertex_map[i]] != i) {
      return fail("Cage vertices have no reciprocal topological mirror correspondence");
    }
  }
  for (const int c : corner_map.index_range()) {
    if (corner_map[c] < 0 || corner_map[corner_map[c]] != c) {
      return fail("Non-reciprocal corner mapping");
    }
  }
  return true;
}

/* D3: this owner may leave the numeric solver only after the full detached
 * oracle passes. Unchanged directory pages and hidden bitmaps are borrowed.
 * The sparse page ledger, Axis and Low arrays are the only owned payloads.
 * This is a synchronous diagnostic handoff, NOT a writer lease. */
/* Reuse the master writer observations as revocation witnesses. Equal
 * tokens (including unobserved zero) are not a content or lifetime proof. */
struct SymmetrySourceWitness {
  const void *runtime=nullptr;
  std::array<multires_owner::WriteObservation,6> writes{};
  bool captured=false;

  bool capture(const Mesh &mesh)
  {
    if (!mesh.runtime) return false;
    runtime=mesh.runtime;
    writes=mesh.runtime->multires_master_writes.correction_observations();
    captured=std::all_of(writes.begin(),writes.end(),[](const auto &w) {
      return w.usable_private();
    });
    return captured;
  }
  bool matches(const Mesh &mesh) const
  {
    if (!captured || !mesh.runtime || mesh.runtime!=runtime) return false;
    const auto now=mesh.runtime->multires_master_writes.correction_observations();
    return std::equal(writes.begin(),writes.end(),now.begin(),[](const auto &a,const auto &b) {
      return b.usable_private() && a==b;
    });
  }
};

struct SymmetryPreparedCandidate {
  struct Page {
    int grid;
    int corner_id;
    const float (*original)[3];
    float (*replacement)[3];
  };
  struct HighOwner {
    MDisps *directory=nullptr;
    std::vector<Page> pages;
    MultiresLayerAxisStage *axis=nullptr;
    int axis_count=-1;
    ~HighOwner() {
      for (auto &page : pages) MEM_SAFE_DELETE(page.replacement);
      MEM_SAFE_DELETE(axis);
      MEM_SAFE_DELETE(directory);
    }
  } high;
  struct TermOwner {
    MultiresLayerResidualStage *data=nullptr;
    ~TermOwner() { MEM_SAFE_DELETE(data); }
  } terms;
  const Object *source_object=nullptr;
  const Mesh *source_mesh=nullptr;
  const MultiresModifierData *source_modifier=nullptr;
  const MultiresSculptLayer *source_layer=nullptr;
  const MDisps *source_directory=nullptr;
  const MultiresLayerAxisStage *source_axis=nullptr;
  const MultiresLayerResidualStage *source_low=nullptr;
  const int *source_corner_ids=nullptr;
  int uid=0, level=0, grids=0, axis_count=0, low_count=0, next_low_count=0;
  size_t changed_samples=0;
  size_t isolated_other_layers=0;
  SymmetrySourceWitness source_witness;

  SymmetryPreparedCandidate() = default;
  SymmetryPreparedCandidate(const SymmetryPreparedCandidate &) = delete;
  SymmetryPreparedCandidate &operator=(const SymmetryPreparedCandidate &) = delete;

  /* Pointer/descriptor checks across the synchronous handoff only. This
   * cannot establish freshness across Undo, depsgraph evaluation or a writer. */
  bool binding_matches(const Object &object, const Mesh &mesh,
                       const MultiresModifierData &mmd) const
  {
    if (!source_witness.matches(mesh) ||
        &object!=source_object || &mesh!=source_mesh || &mmd!=source_modifier ||
        object.data!=&mesh.id || mmd.sculpt_corner_ids!=source_corner_ids ||
        mmd.sculpt_corner_ids_num!=grids || mesh.corners_num!=grids ||
        mmd.totlvl!=level || active(mmd)!=source_layer || !source_layer ||
        source_layer->sculpt_uid!=uid || source_layer->level!=level ||
        source_layer->grids_num!=grids || source_layer->disps!=source_directory ||
        source_layer->axis_stage!=source_axis || source_layer->axis_stage_num!=axis_count ||
        source_layer->residual_stage!=source_low ||
        source_layer->residual_stage_num!=low_count || !high.directory ||
        !source_directory || !source_corner_ids || high.axis_count<0 ||
        next_low_count<0 || (high.axis_count>0 && !high.axis) ||
        (next_low_count>0 && !terms.data) || !changed_samples)
      return false;
    for (const Page &page : high.pages) {
      if (page.grid<0 || page.grid>=grids ||
          source_corner_ids[page.grid]!=page.corner_id ||
          source_directory[page.grid].disps!=page.original ||
          high.directory[page.grid].disps!=page.replacement ||
          !page.replacement || page.original==page.replacement)
        return false;
    }
    return true;
  }
};

static bool symmetry_mask_storage_valid(const GridPaintMask *masks, int grids);

/* D7D2/D7D3A: bounded Low-only reachability trial for a closed native
 * boundary footprint. Reuse Separate's coupled raw-reader solver. High
 * and Axis remain fixed; do not treat large Low as production detail.
 * All candidate terms and evaluators are detached. */
static bool symmetry_boundary_numeric_probe(
    const Mesh &mesh,
    const MultiresModifierData &mmd,
    const MultiresSculptLayer &selected,
    const Array<int> &corner_map,
    const float3 &origin,
    const float3 &normal,
    float source_sign,
    bool respect_mask,
    const SubdivCCG &full,
    const multires_canonical_seam::Plan &replay,
    const std::unordered_set<uint64_t> &slots,
    const std::vector<uint64_t> &raw)
{
  namespace response=multires_corrections::symmetry;
  namespace solve=multires_corrections::separate;
  using Slot=uint64_t;
  using Position=multires_canonical_seam::Position;
  const int side=full.grid_size,area=full.grid_area;
  const Slot extent=uint64_t(full.positions.size());
  if (!full.subdiv || raw.empty() || raw.size()>4096 || slots.empty() ||
      !selected.disps || !residual_stage_valid(selected) ||
      !axis_stage_valid(selected) || side<3 || area!=side*side)
    return false;
  const auto faces=mesh.faces();
  const auto grid_faces=mesh.corner_to_face_map();
  const auto *base=static_cast<const MDisps *>(
      CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
  const auto *masks=respect_mask ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK)) : nullptr;
  if (!base || MEM_allocN_len(base)<size_t(mesh.corners_num)*sizeof(MDisps) ||
      !symmetry_mask_storage_valid(masks,mesh.corners_num)) return false;
  if (respect_mask) {
    const auto point=mesh.attributes().lookup_or_default<float>(
        ".sculpt_mask",AttrDomain::Point,0.0f).varray;
    for (int v=0;v<mesh.verts_num;++v)
      if (!std::isfinite(point[v]) || point[v]!=0.0f) return false;
  }
  const auto hidden_faces=mesh.attributes().lookup_or_default<bool>(
      ".hide_poly",AttrDomain::Face,false).varray;
  const auto f3=[](const float3 &v) { return response::F3{v.x,v.y,v.z}; };
  const auto coord=[&](subdiv::Subdiv &eval,Slot slot,int &ptex,float &u,float &v) {
    if (slot>=extent) return false;
    const int g=int(slot/area),f=grid_faces[g],sample=int(slot%area);
    const auto offsets=subdiv::face_ptex_offset_get(&eval);
    if (!faces.index_range().contains(f) || faces[f].size()!=4 ||
        !faces[f].contains(g) || offsets.size()!=faces.size()+1 ||
        offsets[f]<0 || offsets[f+1]-offsets[f]!=1) return false;
    ptex=offsets[f];
    const float inv=1.0f/float(side-1);
    subdiv::rotate_grid_to_quad(g-faces[f].start(),float(sample%side)*inv,
                                float(sample/side)*inv,&u,&v);
    return true;
  };
  const auto read=[&](subdiv::Subdiv &eval,Slot slot,response::RawPoint &point) {
    int ptex;
    float u,v;
    if (!coord(eval,slot,ptex,u,v)) return false;
    float3 limit,du,dv,displacement;
    subdiv::eval_limit_point_and_derivatives(&eval,ptex,u,v,limit,du,dv);
    subdiv::eval_displacement(&eval,ptex,u,v,du,dv,displacement);
    point={f3(limit),f3(displacement),f3(subdiv::eval_final_point(&eval,ptex,u,v)),{}};
    response::D3 sum{};
    return subdiv::eval_bound_multires_residual_rc2(&eval,ptex,u,v,point.low) &&
           response::raw_sum(point,sum);
  };
  const char *high_mode=std::getenv("BLENDER_MULTIRES_SYMMETRY_BOUNDARY_HIGH");
  const bool high_trial=high_mode && std::strcmp(high_mode,"1")==0;
  SymmetryPreparedCandidate staged;
  auto &high=staged.high;
  bool use_high=false;
  /* Each lane owns its temporary descriptor stack until its evaluator or
   * CCG is destroyed. No evaluator is retargeted while readers exist. */
  const auto lane=[&](bool mute,MultiresLayerResidualStage *terms,int count,
                      const auto &visit,const MultiresSculptLayer *only_other=nullptr) {
    MultiresModifierData shadow=dna::shallow_copy(mmd);
    Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
    int index=0,matched=0,isolated=0;
    if (only_other && (!mute || only_other==&selected)) return false;
    for (const auto &entry : mmd.sculpt_layers) {
      auto &dst=stack[index++];
      dst=entry;
      if (&entry==only_other) ++isolated;
      if (&entry!=&selected) {
        if (only_other && &entry!=only_other) {
          dst.strength=0.0f;
          dst.axis_stage=nullptr;
          dst.axis_stage_num=0;
          dst.residual_stage=nullptr;
          dst.residual_stage_num=0;
        }
        continue;
      }
      ++matched;
      if (use_high) {
        dst.disps=high.directory;
        dst.axis_stage=high.axis;
        dst.axis_stage_num=high.axis_count;
      }
      if (mute) {
        dst.strength=0.0f;
        dst.axis_stage=nullptr;
        dst.axis_stage_num=0;
        dst.residual_stage=nullptr;
        dst.residual_stage_num=0;
      }
      else if (count>=0) {
        dst.residual_stage=terms;
        dst.residual_stage_num=count;
      }
    }
    if (matched!=1 || index!=stack.size() || (only_other && isolated!=1)) return false;
    for (int j=0;j<stack.size();++j) {
      stack[j].prev=j?&stack[j-1]:nullptr;
      stack[j].next=j+1<stack.size()?&stack[j+1]:nullptr;
    }
    shadow.sculpt_layers.first=&stack.first();
    shadow.sculpt_layers.last=&stack.last();
    subdiv::Settings settings;
    BKE_multires_subdiv_settings_init(&settings,&shadow);
    std::unique_ptr<subdiv::Subdiv,decltype(&subdiv::free)> eval(
        subdiv::new_from_mesh(&settings,&mesh),subdiv::free);
    if (!eval) return false;
    subdiv::displacement_attach_from_multires(eval.get(),&mesh,&shadow,float4x4::identity());
    if (!subdiv::displacement_bind_staged_corrections(*eval,mesh,shadow) ||
        !subdiv::eval_begin_from_mesh(eval.get(),&mesh,subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
      return false;
    return visit(eval);
  };
  struct Row {
    response::RawPoint full{},muted{};
    response::D3 baseline{},marginal{};
    response::F3 target{};
    std::array<Slot,4> readers{};
    int count=0;
    double signed_side=0;
    float mask=0;
    bool hidden=false,protect=false,changed=false;
  };
  std::map<Slot,Row> rows;
  response::D3 unit{double(normal.x),double(normal.y),double(normal.z)};
  const double length=std::sqrt(unit[0]*unit[0]+unit[1]*unit[1]+unit[2]*unit[2]);
  if (!std::isfinite(length) || length<=0) return false;
  for (auto &v : unit) v/=length;
  for (Slot slot : raw) {
    if (slot>=extent || !slots.count(slot)) return false;
    auto &row=rows[slot];
    const int g=int(slot/area),sample=int(slot%area);
    int ptex;
    float u,v;
    if (!read(*full.subdiv,slot,row.full) || !coord(*full.subdiv,slot,ptex,u,v) ||
        !subdiv::displacement_raw_read_slots_rc2(
            *full.subdiv,selected.disps,ptex,u,v,row.readers,row.count) ||
        row.count<0 || row.count>4) return false;
    for (int k=0;k<row.count;++k)
      if (!slots.count(row.readers[k]) ||
          std::find(row.readers.begin(),row.readers.begin()+k,row.readers[k])!=
              row.readers.begin()+k) return false;
    const auto &grid=base[g];
    if (!grid.disps || grid.level!=mmd.totlvl || grid.totdisp!=area ||
        (grid.hidden && MEM_allocN_len(grid.hidden)<BLI_BITMAP_SIZE(area))) return false;
    row.hidden=hidden_faces[grid_faces[g]] ||
               (grid.hidden && BLI_BITMAP_TEST_BOOL(grid.hidden,sample));
    if (masks && masks[g].data) {
      if (masks[g].level!=mmd.totlvl || !std::isfinite(masks[g].data[sample])) return false;
      row.mask=std::clamp(masks[g].data[sample],0.0f,1.0f);
    }
    const float3 limit(row.full.limit[0],row.full.limit[1],row.full.limit[2]);
    row.signed_side=double(math::dot(limit-origin,normal))*source_sign;
    if (!std::isfinite(row.signed_side)) return false;
    row.protect=row.signed_side>=-1e-7 || row.hidden || row.mask==1.0f;
  }
  if (!lane(true,nullptr,-1,[&](auto &eval) {
        for (auto &[slot,row] : rows)
          if (!read(*eval,slot,row.muted) ||
              !response::native_marginal(row.full,row.muted,row.baseline,row.marginal))
            return false;
        return true;
      })) return false;

  std::map<int,std::set<Slot>> writers_by_face;
  size_t changed=0,protected_count=0;
  for (auto &[slot,row] : rows) {
    const int g=int(slot/area),other=corner_map[g];
    const Slot sample=slot%area;
    if (other<0 || other>=mesh.corners_num || corner_map[other]!=g) return false;
    const Slot mirrored=Slot(other)*area+(sample%side)*side+sample/side;
    const auto it=rows.find(mirrored);
    if (it==rows.end()) return false;
    row.target=row.full.final;
    if (!row.protect) {
      if (it->second.signed_side<-1e-7 || it->second.hidden ||
          !response::mirror_response_target(row.baseline,it->second.marginal,row.marginal,
                                           row.full.final,unit,row.mask,false,row.target))
        return false;
    }
    row.changed=!response::exact(row.target,row.full.final);
    changed+=row.changed;
    protected_count+=row.protect;
    if (!row.changed) continue;
    for (int k=0;k<row.count;++k) {
      const Slot writer=row.readers[k];
      const auto w=rows.find(writer);
      if (w==rows.end() || w->second.protect ||
          grid_faces[int(writer/area)]!=grid_faces[g]) continue;
      writers_by_face[grid_faces[g]].insert(writer);
    }
  }
  if (!changed || changed>128 || writers_by_face.empty()) return false;
  /* Independent expected stitched target, with exact protection of every
   * canonical output outside the raw writable destination. */
  std::map<Slot,Position> stitched;
  if (!replay.replay([&](Slot slot,Position &p) {
        const auto it=rows.find(slot);
        if (it==rows.end()) return false;
        p=it->second.target;
        return true;
      },[&](const auto &values) {
        for (Slot slot : slots) {
          const auto it=rows.find(slot);
          if (it==rows.end()) return false;
          const auto &p=values.at(slot);
          if (it->second.protect &&
              !response::exact(p,f3(full.positions[int64_t(slot)]))) return false;
          stitched.emplace(slot,p);
        }
        return true;
      })) return false;

  using Key=multires_layer_residual::ResidualKey;
  std::map<Key,MultiresLayerResidualStage> records;
  for (int j=0;j<selected.residual_stage_num;++j) {
    const auto &term=selected.residual_stage[j];
    if (!records.emplace(Key{term.corner_id,uint32_t(term.sample)},term).second) return false;
  }
  struct FaceSystem {
    std::vector<Slot> writers,readers;
    std::vector<std::vector<double>> matrix;
    std::vector<float> delta;
  };
  std::vector<FaceSystem> systems;
  size_t writer_total=0,equations=0,shared_rows=0;
  std::set<Slot> covered_changed;
  for (const auto &[face,writer_set] : writers_by_face) {
    const std::vector<Slot> writers(writer_set.begin(),writer_set.end());
    writer_total+=writers.size();
    if (writer_total>128 || writers.empty() || writers.size()>128) return false;
    std::vector<std::vector<double>> matrix;
    std::vector<Slot> reader_slots;
    std::vector<double> rhs;
    std::vector<bool> visited(writers.size(),false);
    /* Enumerate every raw sample of the affected PTex face. Reject any
     * consumer outside the independently closed footprint. Unchanged
     * readers enter the same system with zero right-hand side. */
    for (int g : faces[face]) {
      for (int sample=0;sample<area;++sample) {
        const Slot slot=Slot(g)*area+sample;
        int ptex,count=0;
        float u,v;
        std::array<Slot,4> readers{};
        if (!coord(*full.subdiv,slot,ptex,u,v) ||
            !subdiv::displacement_raw_read_slots_rc2(
                *full.subdiv,selected.disps,ptex,u,v,readers,count) ||
            count<0 || count>4) return false;
        std::vector<size_t> used;
        for (int k=0;k<count;++k) {
          const auto w=std::lower_bound(writers.begin(),writers.end(),readers[k]);
          if (w==writers.end() || *w!=readers[k]) continue;
          const size_t j=size_t(w-writers.begin());
          if (std::find(used.begin(),used.end(),j)!=used.end()) return false;
          used.push_back(j);
          visited[j]=true;
        }
        if (used.empty()) continue;
        const auto it=rows.find(slot);
        if (it==rows.end() || matrix.size()>=384) return false;
        const Row &row=it->second;
        reader_slots.push_back(slot);
        if (row.changed) covered_changed.insert(slot);
        shared_rows+=count>1;
        response::D3 baseline{};
        if (!response::raw_sum(row.full,baseline)) return false;
        const size_t first=matrix.size();
        matrix.resize(first+3,std::vector<double>(writers.size()*3,0.0));
        for (int a=0;a<3;++a)
          rhs.push_back(row.changed ? double(row.target[a])-baseline[a] : 0.0);
        for (size_t j : used) {
          for (int a=0;a<3;++a) {
            float3 column;
            if (!subdiv::displacement_raw_layer_response_stable01(
                    *full.subdiv,selected.disps,ptex,u,v,
                    int(writers[j]/area),int(writers[j]%area),a,column))
              return false;
            for (int k=0;k<3;++k) matrix[first+k][j*3+a]=double(column[k]);
          }
        }
      }
    }
    if (std::find(visited.begin(),visited.end(),false)!=visited.end()) return false;
    std::vector<float> delta;
    if (!solve::propose_coupled_low(matrix,rhs,delta)) return false;
    equations+=matrix.size();
    if (high_trial) {
      systems.push_back({writers,std::move(reader_slots),std::move(matrix),std::move(delta)});
      continue;
    }
    for (size_t j=0;j<writers.size();++j) {
      const int g=int(writers[j]/area),sample=int(writers[j]%area);
      if (!selected.disps[g].disps) return false;
      const Key key{mmd.sculpt_corner_ids[g],uint32_t(sample)};
      MultiresLayerResidualStage term{};
      const auto previous=records.find(key);
      if (previous!=records.end()) term=previous->second;
      term.corner_id=key.first;
      term.sample=sample;
      std::memcpy(term.high,selected.disps[g].disps[sample],sizeof(term.high));
      for (int a=0;a<3;++a) {
        term.low[a]=float(double(term.low[a])+double(delta[j*3+a]));
        if (!std::isfinite(term.low[a])) return false;
      }
      if (term.low[0]==0.0f && term.low[1]==0.0f && term.low[2]==0.0f) records.erase(key);
      else records[key]=term;
    }
  }
  if (covered_changed.size()!=changed || !shared_rows || records.size()>512) return false;
  size_t high_writers=0;
  double max_low_delta=0.0,max_high_delta=0.0;
  if (high_trial) {
    constexpr size_t budget=32ULL*1024*1024;
    const size_t directory_bytes=size_t(mesh.corners_num)*sizeof(MDisps);
    const size_t page_bytes=size_t(area)*sizeof(float[3]);
    if (directory_bytes>budget || page_bytes>budget-directory_bytes) return false;
    high.pages.reserve(writer_total);
    high.directory=MEM_new_array<MDisps>(mesh.corners_num,"symmetry seam candidate directory");
    if (!high.directory) return false;
    std::copy_n(selected.disps,mesh.corners_num,high.directory);
    std::map<int,int> grid_by_id;
    for (int g=0;g<mesh.corners_num;++g)
      if (!grid_by_id.emplace(mmd.sculpt_corner_ids[g],g).second) return false;

    /* First spend the coupled proposal on High, not on permanent Low.
     * The matrix is only a linearization of native float32 composition. */
    for (const auto &system : systems) {
      for (size_t j=0;j<system.writers.size();++j) {
        const int g=int(system.writers[j]/area),sample=int(system.writers[j]%area);
        const auto &old=selected.disps[g];
        auto &dst=high.directory[g];
        if (!old.disps || old.level!=mmd.totlvl || old.totdisp!=area ||
            MEM_allocN_len(old.disps)<page_bytes) return false;
        float proposal[3];
        for (int k=0;k<3;++k) {
          proposal[k]=float(double(old.disps[sample][k])+double(system.delta[j*3+k]));
          if (!std::isfinite(proposal[k])) return false;
          max_high_delta=std::max(max_high_delta,
              std::abs(double(proposal[k])-double(old.disps[sample][k])));
        }
        if (std::memcmp(proposal,old.disps[sample],sizeof(proposal))==0) continue;
        if (dst.disps==old.disps) {
          if (high.pages.size()>=(budget-directory_bytes)/page_bytes) return false;
          auto *page=MEM_new_array<float[3]>(area,"symmetry seam candidate High");
          if (!page) return false;
          high.pages.push_back({g,mmd.sculpt_corner_ids[g],old.disps,page});
          std::memcpy(page,old.disps,page_bytes);
          dst.disps=page;
        }
        std::memcpy(dst.disps[sample],proposal,sizeof(proposal));
        ++high_writers;
      }
    }
    if (!high_writers) return false;
    /* Axis is retained, not optimized. Rebind its expected High and
     * every pre-existing Low to the actual proposed High bits. */
    high.axis_count=selected.axis_stage_num;
    if (high.axis_count) {
      high.axis=MEM_new_array<MultiresLayerAxisStage>(high.axis_count,"symmetry seam candidate Axis");
      if (!high.axis) return false;
      std::copy_n(selected.axis_stage,high.axis_count,high.axis);
    }
    const auto rebind=[&](auto &term) {
      const auto it=grid_by_id.find(term.corner_id);
      if (it==grid_by_id.end() || term.sample<0 || term.sample>=area) return false;
      const auto &old=selected.disps[it->second],&next=high.directory[it->second];
      if (!old.disps || !next.disps ||
          std::memcmp(term.high,old.disps[term.sample],sizeof(term.high))!=0) return false;
      std::memcpy(term.high,next.disps[term.sample],sizeof(term.high));
      return true;
    };
    for (int j=0;j<high.axis_count;++j) if (!rebind(high.axis[j])) return false;
    /* The native correction binder calls MEM_allocN_len() on this
     * descriptor. A std::vector data pointer is not an admissible owner. */
    auto &rebound=staged.terms;
    if (!records.empty()) {
      rebound.data=MEM_new_array<MultiresLayerResidualStage>(
          records.size(),"symmetry seam rebound Low");
      if (!rebound.data) return false;
    }
    size_t rebound_index=0;
    for (auto &[key,term] : records) {
      if (!rebind(term)) return false;
      rebound.data[rebound_index++]=term;
    }
    /* Re-evaluate the real proposed High/Axis/retained Low before
     * computing residual demand. No old evaluator sees these writes. */
    use_high=true;
    if (!lane(false,rebound.data,int(records.size()),[&](auto &eval) {
          for (auto &system : systems) {
            std::vector<double> rhs;
            rhs.reserve(system.readers.size()*3);
            bool already_exact=true;
            for (Slot slot : system.readers) {
              response::RawPoint actual{};
              response::D3 sum{},original{};
              const Row &row=rows.at(slot);
              if (!read(*eval,slot,actual) || !response::raw_sum(actual,sum) ||
                  !response::raw_sum(row.full,original)) return false;
              already_exact &= response::exact(actual.final,row.target);
              for (int k=0;k<3;++k) {
                /* Preserve the unrounded contribution of fixed readers.
                 * Do not turn a rounded equality into a lost correction. */
                rhs.push_back(row.changed ? double(row.target[k])-sum[k] : original[k]-sum[k]);
              }
            }
            if (already_exact && std::all_of(rhs.begin(),rhs.end(),[](double v){return v==0.0;})) {
              system.delta.assign(system.writers.size()*3,0.0f);
            }
            else if (!solve::propose_coupled_low(system.matrix,rhs,system.delta)) return false;
          }
          return true;
        })) return false;
    MEM_SAFE_DELETE(rebound.data); /* The borrowed evaluator is gone. */
    /* Only now add the residual increment to the rebound original Low.
     * Refuse a trial whose new Low exceeds the actual High step. This
     * is a diagnostic bound, not a production ULP policy. */
    for (const auto &system : systems) {
      for (size_t j=0;j<system.writers.size();++j) {
        const int g=int(system.writers[j]/area),sample=int(system.writers[j]%area);
        const Key key{mmd.sculpt_corner_ids[g],uint32_t(sample)};
        MultiresLayerResidualStage term{};
        const auto previous=records.find(key);
        if (previous!=records.end()) term=previous->second;
        term.corner_id=key.first;
        term.sample=sample;
        std::memcpy(term.high,high.directory[g].disps[sample],sizeof(term.high));
        for (int k=0;k<3;++k) {
          const float old=term.low[k];
          term.low[k]=float(double(old)+double(system.delta[j*3+k]));
          if (!std::isfinite(term.low[k])) return false;
          max_low_delta=std::max(max_low_delta,std::abs(double(term.low[k])-double(old)));
        }
        if (term.low[0]==0.0f && term.low[1]==0.0f && term.low[2]==0.0f) records.erase(key);
        else records[key]=term;
      }
    }
    if (max_low_delta>max_high_delta || records.size()>512) return false;
  }
  struct Terms {
    MultiresLayerResidualStage *data=nullptr;
    ~Terms() { MEM_SAFE_DELETE(data); }
  } candidate;
  if (!records.empty()) {
    candidate.data=MEM_new_array<MultiresLayerResidualStage>(records.size(),"symmetry seam Low trial");
    if (!candidate.data) return false;
    size_t j=0;
    for (const auto &[key,term] : records) candidate.data[j++]=term;
  }
  /* Fresh native reconstruction, not the solver's predicted response.
   * Check every raw reader and every stitched CCG sample, including
   * outside the closure; no original descriptor or allocation is edited. */
  size_t changed_stitched=0;
  if (!lane(false,candidate.data,int(records.size()),[&](auto &eval) {
        for (const auto &[slot,row] : rows) {
          response::RawPoint actual{};
          if (!read(*eval,slot,actual) || !response::exact(actual.final,row.target))
            return false;
        }
        const SubdivToCCGSettings settings{2*side-1,true,false};
        auto ccg=BKE_subdiv_to_ccg(*eval.release(),settings,mesh,nullptr,false);
        if (!ccg || ccg->positions.size()!=full.positions.size()) return false;
        for (Slot slot=0;slot<extent;++slot) {
          const auto it=stitched.find(slot);
          const auto original=f3(full.positions[int64_t(slot)]);
          const auto expected=it==stitched.end()?original:it->second;
          if (!response::exact(f3(ccg->positions[int64_t(slot)]),expected)) return false;
          changed_stitched+=!response::exact(expected,original);
        }
        return changed_stitched>0;
      })) return false;
  /* Independently reconstruct each retained layer and the combined
   * other-only lane. Never infer isolation from the active result. */
  size_t isolated=0;
  if (high_trial) {
    const auto capture_positions=[&](const MultiresSculptLayer *other,Array<float3> &out) {
      return lane(true,nullptr,-1,[&](auto &eval) {
        const SubdivToCCGSettings settings{2*side-1,true,false};
        auto ccg=BKE_subdiv_to_ccg(*eval.release(),settings,mesh,nullptr,false);
        if (!ccg || ccg->positions.size()!=full.positions.size()) return false;
        out=std::move(ccg->positions);
        return true;
      },other);
    };
    const auto compare=[&](const MultiresSculptLayer *other) {
      Array<float3> before,after;
      use_high=false;
      if (!capture_positions(other,before)) return false;
      use_high=true;
      if (!capture_positions(other,after) || before.size()!=after.size()) return false;
      for (int64_t j=0;j<before.size();++j)
        if (!response::exact(f3(before[j]),f3(after[j]))) return false;
      return true;
    };
    if (!compare(nullptr)) return false;
    for (const auto &other : mmd.sculpt_layers) {
      if (&other==&selected) continue;
      if (!compare(&other)) return false;
      ++isolated;
    }
    std::printf("[BSE_SYMMETRY_BOUNDARY_HIGH] result=HIGH_FIRST_EXACT "
                "writers=%llu pages=%llu axis=%d isolated=%llu max_high_delta=%.17g "
                "max_low_delta=%.17g master_stores=0 authority=0\n",
                static_cast<unsigned long long>(high_writers),
                static_cast<unsigned long long>(high.pages.size()),high.axis_count,
                static_cast<unsigned long long>(isolated),max_high_delta,max_low_delta);
    std::fflush(stdout);
  }
  std::printf("[BSE_SYMMETRY_BOUNDARY_NUMERIC] result=LOW_TRIAL_EXACT "
              "changed_raw=%llu changed_ccg=%llu writers=%llu equations=%llu shared=%llu "
              "protected=%llu terms=%llu master_stores=0 authority=0\n",
              static_cast<unsigned long long>(changed),
              static_cast<unsigned long long>(changed_stitched),
              static_cast<unsigned long long>(writer_total),
              static_cast<unsigned long long>(equations),
              static_cast<unsigned long long>(shared_rows),
              static_cast<unsigned long long>(protected_count),
              static_cast<unsigned long long>(records.size()));
  std::fflush(stdout);
  return true;
}

/* D7D1: conservative native boundary closure, not a seam solver.
 * Use the existing six ordered CCG stitch stages. Expand reciprocal and
 * raw-face perimeter dependencies to a fixed point; replay the untouched
 * baseline from the actual native evaluator before reporting the plan.
 * This intentionally remains bounded and refuses all boundary writes. */
static bool symmetry_boundary_closure_probe(
    const Mesh &mesh,
    const MultiresModifierData &mmd,
    const MultiresSculptLayer &selected,
    const Array<int> &corner_map,
    const std::map<int,int> &resolved,
    const multires_layer_residual::SymmetrySupportPlan &support,
    const float3 &origin,const float3 &normal,float source_sign,bool respect_mask)
{
  using namespace multires_canonical_seam;
  const int side=subdiv::grid_size_from_level(mmd.totlvl),area=side*side;
  const Slot extent=uint64_t(mesh.corners_num)*area;
  constexpr size_t budget=4096;
  if (!support.boundary_keys || !extent || extent>131072 ||
      corner_map.size()!=mesh.corners_num) return false;
  subdiv::Settings settings;
  BKE_multires_subdiv_settings_init(&settings,&mmd);
  std::unique_ptr<subdiv::Subdiv,decltype(&subdiv::free)> evaluator(
      subdiv::new_from_mesh(&settings,&mesh),subdiv::free);
  if (!evaluator) return false;
  subdiv::displacement_attach_from_multires(evaluator.get(),&mesh,&mmd,float4x4::identity());
  if (!subdiv::displacement_bind_staged_corrections(*evaluator,mesh,mmd) ||
      !subdiv::eval_begin_from_mesh(evaluator.get(),&mesh,subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
    return false;
  const SubdivToCCGSettings ccg_settings{2*side-1,true,false};
  auto full=BKE_subdiv_to_ccg(*evaluator.release(),ccg_settings,mesh,nullptr,false);
  if (!full || !full->subdiv || full->grids_num!=mesh.corners_num ||
      full->grid_size!=side || full->grid_area!=area ||
      uint64_t(full->positions.size())!=extent) return false;
  const auto faces=mesh.faces();
  const auto grid_faces=mesh.corner_to_face_map();
  const auto offsets=subdiv::face_ptex_offset_get(full->subdiv);
  if (grid_faces.size()!=mesh.corners_num || offsets.size()!=faces.size()+1) return false;
  const auto boundary=[&](Slot slot) {
    const auto x=(slot%area)%side,y=(slot%area)/side;
    return x==0 || y==0 || x==uint64_t(side-1) || y==uint64_t(side-1);
  };
  const auto lookup=[&](int stage,Slot slot,Group &group) {
    Vector<uint64_t> members;
    bool pair=false;
    if (!BKE_subdiv_ccg_canonical_seam_group_perf06(*full,stage,slot,members,pair))
      return false;
    group.kind=pair?Kind::Pair:Kind::Accumulate;
    group.slots.assign(members.begin(),members.end());
    return true;
  };
  std::unordered_set<Slot> slots;
  for (const auto &key : support.keys) {
    const auto it=resolved.find(key.first);
    if (it==resolved.end() || key.second>=uint32_t(area)) return false;
    const Slot slot=Slot(it->second)*area+key.second;
    if (slot>=extent) return false;
    if (boundary(slot)) slots.insert(slot);
  }
  if (slots.size()!=support.boundary_keys) return false;
  const size_t seed_count=slots.size();
  bool converged=false;
  unsigned rounds=0;
  std::vector<Slot> raw;
  for (;rounds<8;++rounds) {
    auto next=slots;
    for (Slot slot : slots) {
      const int g=int(slot/area),f=grid_faces[g];
      const int other=corner_map[g];
      if (!faces.index_range().contains(f) || faces[f].size()!=4 ||
          !faces[f].contains(g) || other<0 || other>=mesh.corners_num ||
          corner_map[other]!=g) return false;
      const Slot sample=slot%area;
      next.insert(Slot(other)*area+(sample%side)*side+sample/side);
      /* A raw inner-boundary reader may visit another corner of this
       * face. Include every perimeter site, not a guessed single slot. */
      for (int face_grid : faces[f]) {
        for (int x=0;x<side;++x) {
          next.insert(Slot(face_grid)*area+x);
          next.insert(Slot(face_grid)*area+(side-1)*side+x);
        }
        for (int y=1;y<side-1;++y) {
          next.insert(Slot(face_grid)*area+y*side);
          next.insert(Slot(face_grid)*area+y*side+side-1);
        }
        if (next.size()>budget) return false;
      }
    }
    if (next.size()>budget || !Plan::forward_closure(extent,next,lookup) ||
        next.size()>budget) return false;
    Plan reverse(extent);
    for (Slot slot : next) if (!reverse.target(slot)) return false;
    for (int stage=5;stage>=0;--stage)
      if (!reverse.reverse_stage_local(stage,lookup)) return false;
    if (!reverse.raw_members(raw) || raw.size()>budget) return false;
    next.insert(raw.begin(),raw.end());
    if (next.size()>budget) return false;
    if (next==slots) {
      converged=true;
      ++rounds;
      break;
    }
    slots.swap(next);
  }
  if (!converged || slots.empty()) return false;
  Plan replay(extent);
  for (Slot slot : slots) if (!replay.target(slot)) return false;
  for (int stage=5;stage>=0;--stage)
    if (!replay.reverse_stage_local(stage,lookup)) return false;
  if (!replay.raw_members(raw) || raw.size()>budget) return false;
  size_t raw_visits=0;
  const auto query=[&](Slot slot,Position &point) {
    const int g=int(slot/area),f=grid_faces[g],sample=int(slot%area);
    if (!faces.index_range().contains(f) || faces[f].size()!=4 ||
        !faces[f].contains(g) || offsets[f]<0 || offsets[f+1]-offsets[f]!=1)
      return false;
    const int ptex=offsets[f];
    const float inv=1.0f/float(side-1);
    float u,v;
    subdiv::rotate_grid_to_quad(g-faces[f].start(),
                              float(sample%side)*inv,float(sample/side)*inv,&u,&v);
    std::array<uint64_t,4> readers{};
    int count=0;
    if (!subdiv::displacement_raw_read_slots_rc2(
            *full->subdiv,selected.disps,ptex,u,v,readers,count) ||
        count<0 || count>int(readers.size())) return false;
    for (int k=0;k<count;++k)
      if (!slots.count(readers[k])) return false;
    raw_visits+=size_t(count);
    const auto value=subdiv::eval_final_point(full->subdiv,ptex,u,v);
    point={value.x,value.y,value.z};
    return true;
  };
  if (!replay.replay(query,[&](const auto &values) {
        for (Slot slot : slots) {
          const auto &p=values.at(slot);
          const auto &q=full->positions[int64_t(slot)];
          for (int a=0;a<3;++a)
            if (!std::isfinite(q[a]) || std::memcmp(&p[a],&q[a],sizeof(float))!=0)
              return false;
        }
        return true;
      })) return false;
  const char *numeric=std::getenv("BLENDER_MULTIRES_SYMMETRY_BOUNDARY_NUMERIC");
  if (numeric && std::strcmp(numeric,"1")==0 &&
      !symmetry_boundary_numeric_probe(mesh,mmd,selected,corner_map,origin,normal,
                                       source_sign,respect_mask,*full,replay,slots,raw))
    return false;
  full.reset();
  std::printf("[BSE_SYMMETRY_BOUNDARY_CLOSURE] result=BASELINE_EXACT seeds=%llu "
              "closure=%llu raw=%llu visits=%llu rounds=%u master_stores=0 authority=0\n",
              static_cast<unsigned long long>(seed_count),
              static_cast<unsigned long long>(slots.size()),
              static_cast<unsigned long long>(raw.size()),
              static_cast<unsigned long long>(raw_visits),rounds);
  std::fflush(stdout);
  return true;
}

static bool symmetry_correction_prepare(const Object &object,
                                   const Mesh &mesh,
                                   const MultiresModifierData &mmd,
                                   const float3 &origin,
                                   const float3 &normal,
                                   const float tolerance,
                                   const float source_sign,
                                   const bool respect_mask,
                                   const bool base_surface,
                                   std::string &error,
                                   std::unique_ptr<SymmetryPreparedCandidate> &out)
{
  out.reset();
  /* All solver lanes and direct PTEX response reads are synchronous here.
   * End the reservation before the separate original-store rehearsal. */
  const auto fixture_read_batch = subdiv::displacement_multires_fixture_batch_read();
  std::unique_ptr<SymmetryPreparedCandidate> prepared;
  namespace storage = multires_layer_residual;
  const auto fail = [&](const char *message) { error = message; return false; };
  const auto finite = [](const float3 &v) {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
  };
  bool modifier_member=false;
  int multires_count=0;
  for (const ModifierData &md:object.modifiers) {
    if (md.type!=eModifierType_Multires) continue;
    ++multires_count;
    modifier_member |= reinterpret_cast<const MultiresModifierData *>(&md)==&mmd;
  }
  if (!BLI_thread_is_main() || !modifier_member || multires_count!=1 ||
      DEG_is_evaluated_id(&object.id) || DEG_is_evaluated_id(&mesh.id) ||
      object.data != &mesh.id || mesh.key || mesh.id.lib || object.id.lib ||
      mesh.id.override_library || object.id.override_library ||
      mesh.id.us > 1 || mmd.totlvl < 1 || mmd.totlvl > 13 ||
      mmd.sculpt_layers.count() > 16 || mesh.corners_num <= 0 ||
      !finite(origin) || !finite(normal) ||
      std::abs(math::length(normal) - 1.0f) > 1e-4f ||
      !std::isfinite(tolerance) || tolerance <= 0.0f ||
      (source_sign!=1.0f && source_sign!=-1.0f))
    return fail("Correction symmetry preflight: incompatible owner or plane");
  const auto inventory = inspect_storage(mmd, mesh, true);
  if (inventory.binding != multires_owner::Binding::Matched || inventory.rejected ||
      !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num != mesh.corners_num)
    return fail("Correction symmetry preflight: invalid persistent storage");
  const auto *selected = active(mmd);
  if (!base_surface && (!selected || !(selected->flag & MULTIRES_SCULPT_LAYER_VISIBLE) ||
                       !std::isfinite(selected->strength) || std::abs(selected->strength)<1e-8f))
    return fail("Correction symmetry preflight: no eligible active layer");
  SymmetrySourceWitness source_witness;
  if (!source_witness.capture(mesh))
    return fail("Correction symmetry preflight: exhausted source observation");
  try {
    std::vector<int> uids;
    for (const auto &layer : mmd.sculpt_layers) uids.push_back(layer.sculpt_uid);
    if (!storage::inspect_ids(uids, mmd.sculpt_layer_uid_high_water).valid)
      return fail("Correction symmetry preflight: invalid layer identity");
    const auto positions = mesh.vert_positions();
    for (const auto &p : positions)
      if (!finite(p)) return fail("Correction symmetry preflight: invalid cage");
    Array<int> vertex_map(mesh.verts_num, -1), corner_map(mesh.corners_num, -1);
    if (!build_topological_mirror_map(mesh, origin, normal, tolerance,
                                      vertex_map, corner_map, error)) return false;
    /* Resolve only the bounded persistent keys. No dense HR sample array or
     * second surface, and no new dense corner-ID hash table. */
    std::vector<int> wanted;
    size_t axes = 0, lows = 0, axis_owners = 0;
    for (const auto &layer : mmd.sculpt_layers) {
      if (!correction_stage_present(layer)) continue;
      if (!axis_stage_valid(layer) || !residual_stage_valid(layer) ||
          layer.sculpt_uid <= 0 || layer.level != mmd.totlvl ||
          !layer.disps || layer.grids_num != mesh.corners_num ||
          !std::isfinite(layer.strength))
        return fail("Correction symmetry preflight: invalid layer descriptor");
      axes += size_t(layer.axis_stage_num);
      lows += size_t(layer.residual_stage_num);
      axis_owners += axis_stage_present(layer);
      if (axis_owners > 1 || lows > 512)
        return fail("Correction symmetry preflight: correction budget exceeded");
      for (int j=0; j<layer.axis_stage_num; ++j) wanted.push_back(layer.axis_stage[j].corner_id);
      for (int j=0; j<layer.residual_stage_num; ++j) wanted.push_back(layer.residual_stage[j].corner_id);
    }
    if (wanted.empty()) return fail("Correction symmetry preflight: no correction records");
    std::sort(wanted.begin(), wanted.end());
    wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
    std::map<int,int> resolved;
    for (int g=0; g<mesh.corners_num; ++g) {
      const int id=mmd.sculpt_corner_ids[g];
      if (!std::binary_search(wanted.begin(),wanted.end(),id)) continue;
      const int other=corner_map[g];
      if (other<0 || other>=mesh.corners_num || corner_map[other]!=g)
        return fail("Correction symmetry preflight: invalid mirror corner");
      for (const int index : {g,other}) {
        const int key=mmd.sculpt_corner_ids[index];
        const auto inserted=resolved.emplace(key,index);
        if (!inserted.second && inserted.first->second!=index)
          return fail("Correction symmetry preflight: ambiguous corner identity");
      }
    }
    const auto mirror = [&](const int key) {
      const auto it=resolved.find(key);
      return it==resolved.end() ? 0 : mmd.sculpt_corner_ids[corner_map[it->second]];
    };
    const auto bits = [](const float *value) {
      storage::Bits result{};
      std::memcpy(result.data(),value,sizeof(float)*3);
      return result;
    };
    size_t affected=0, retained=0, owners=0;
    std::vector<storage::ResidualKey> raw_keys;
    const int side=subdiv::grid_size_from_level(mmd.totlvl), area=side*side;
    for (const auto &layer : mmd.sculpt_layers) {
      if (!correction_stage_present(layer)) continue;
      storage::CorrectionState prior;
      for (int j=0; j<layer.axis_stage_num; ++j) {
        const auto &row=layer.axis_stage[j];
        uint32_t z;
        std::memcpy(&z,&row.tangent_z,sizeof(z));
        prior.axis.push_back({layer.sculpt_uid,row.corner_id,layer.level,uint32_t(row.sample),bits(row.high),z});
      }
      for (int j=0; j<layer.residual_stage_num; ++j) {
        const auto &row=layer.residual_stage[j];
        prior.low.push_back({layer.sculpt_uid,row.corner_id,layer.level,uint32_t(row.sample),bits(row.high),bits(row.low)});
      }
      const auto resolve = [&](const auto &row) {
        const auto it=resolved.find(row.corner_id);
        if (it==resolved.end() || row.sample>=uint32_t(area)) return false;
        const auto &grid=layer.disps[it->second];
        return grid.disps && grid.level==layer.level && grid.totdisp==area &&
               MEM_allocN_len(grid.disps)>=size_t(area)*sizeof(float[3]) &&
               bits(grid.disps[row.sample])==row.expected_high;
      };
      storage::SymmetryCorrectionPlan plan;
      if (!storage::plan_symmetry_corrections(prior,layer.sculpt_uid,layer.level,mirror,resolve,plan))
        return fail("Correction symmetry preflight: stale High or mirror binding");
      ++owners;
      raw_keys.insert(raw_keys.end(),plan.keys.begin(),plan.keys.end());
      if (base_surface || &layer==selected) affected+=plan.keys.size();
      else retained+=prior.axis.size()+prior.low.size();
    }
    /* A second opt-in enables the bounded native numeric witness. No CCG
     * is created, no descriptors are exchanged, and the fresh evaluator
     * borrows immutable master data only within this synchronous call. */
    const char *response_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_RESPONSE");
    if (response_probe && std::strcmp(response_probe,"1")==0) {
      if (mmd.totlvl<2 || mmd.totlvl>9 ||
          int64_t(mesh.corners_num)*area>1048576 ||
          mmd.sculpt_displacement_enabled || mmd.sculpt_shrinkwrap_enabled ||
          CustomData_external_test(const_cast<CustomData *>(&mesh.corner_data),CD_MDISPS))
        return fail("Correction symmetry response: unsupported native evaluator scope");
      for (const auto &entry : mmd.sculpt_layers) {
        if (entry.base_deltas || entry.base_verts_num)
          return fail("Correction symmetry response: L0 offsets unsupported");
      }
      /* Optional full active-High support census: scan only materialized
       * pages, union nonzero samples with the correction footprint and
       * their reciprocal partners. This is still a bounded interior
       * diagnostic; unsupported boundary support refuses the entire trial.
       * No truncation or assumption that correction keys cover all High. */
      const char *support_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_SUPPORT");
      if (support_probe && std::strcmp(support_probe,"1")==0) {
        if (base_surface || !selected || !selected->disps ||
            selected->grids_num!=mesh.corners_num ||
            int64_t(mesh.corners_num)*area>131072)
          return fail("Correction symmetry support: unsupported active lattice");
        std::set<storage::ResidualKey> seeds(raw_keys.begin(),raw_keys.end());
        size_t materialized=0,nonzero=0,high_only=0;
        for (int g=0;g<mesh.corners_num;++g) {
          const auto &page=selected->disps[g];
          if (!page.disps) continue; /* Implicit zero is not omitted if mirrored. */
          if (page.level!=mmd.totlvl || page.totdisp!=area ||
              MEM_allocN_len(page.disps)<size_t(area)*sizeof(float[3]))
            return fail("Correction symmetry support: invalid High page");
          ++materialized;
          const int other=corner_map[g];
          if (other<0 || other>=mesh.corners_num || corner_map[other]!=g)
            return fail("Correction symmetry support: invalid reciprocal grid");
          for (int i=0;i<area;++i) {
            const float3 value(page.disps[i]);
            if (!finite(value))
              return fail("Correction symmetry support: nonfinite High");
            if (value.x==0.0f && value.y==0.0f && value.z==0.0f) continue;
            ++nonzero;
            const storage::ResidualKey key{mmd.sculpt_corner_ids[g],uint32_t(i)};
            high_only+=seeds.insert(key).second;
            if (seeds.size()>512)
              return fail("Correction symmetry support: seed budget exceeded");
            for (const int index : {g,other}) {
              const int id=mmd.sculpt_corner_ids[index];
              const auto inserted=resolved.emplace(id,index);
              if (id<=0 || (!inserted.second && inserted.first->second!=index))
                return fail("Correction symmetry support: ambiguous High identity");
            }
          }
        }
        storage::SymmetrySupportPlan support;
        const std::vector<storage::ResidualKey> source_keys(seeds.begin(),seeds.end());
        if (!storage::plan_symmetry_support(source_keys,mmd.totlvl,512,mirror,support))
          return fail("Correction symmetry support: reciprocal budget or binding refused");
        std::printf("[BSE_SYMMETRY_SUPPORT] result=PLANNED materialized=%llu "
                    "nonzero_high=%llu additional_high=%llu keys=%llu boundary=%llu "
                    "master_stores=0 authority=0\n",
                    static_cast<unsigned long long>(materialized),
                    static_cast<unsigned long long>(nonzero),
                    static_cast<unsigned long long>(high_only),
                    static_cast<unsigned long long>(support.keys.size()),
                    static_cast<unsigned long long>(support.boundary_keys));
        std::fflush(stdout);
        if (support.boundary_keys) {
          const char *boundary_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_BOUNDARY_CLOSURE");
          if (boundary_probe && std::strcmp(boundary_probe,"1")==0 &&
              !symmetry_boundary_closure_probe(mesh,mmd,*selected,corner_map,resolved,support,
                                               origin,normal,source_sign,respect_mask))
            return fail("Correction symmetry support: native boundary closure refused");
          return fail("Correction symmetry support: shared boundary solver required");
        }
        raw_keys.swap(support.keys);
      }
      std::sort(raw_keys.begin(),raw_keys.end());
      raw_keys.erase(std::unique(raw_keys.begin(),raw_keys.end()),raw_keys.end());
      if (raw_keys.empty() || raw_keys.size()>512)
        return fail("Correction symmetry response: sample budget exceeded");
      subdiv::Settings settings;
      BKE_multires_subdiv_settings_init(&settings,&mmd);
      std::unique_ptr<subdiv::Subdiv,decltype(&subdiv::free)> evaluator(
          subdiv::new_from_mesh(&settings,&mesh),subdiv::free);
      if (!evaluator) return fail("Correction symmetry response: evaluator creation failed");
      subdiv::displacement_attach_from_multires(evaluator.get(),&mesh,&mmd,float4x4::identity());
      if (!subdiv::displacement_bind_staged_corrections(*evaluator,mesh,mmd) ||
          !subdiv::eval_begin_from_mesh(evaluator.get(),&mesh,subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
        return fail("Correction symmetry response: native correction binding failed");
      const auto faces=mesh.faces();
      const auto grid_faces=mesh.corner_to_face_map();
      const auto offsets=subdiv::face_ptex_offset_get(evaluator.get());
      if (grid_faces.size()!=mesh.corners_num || offsets.size()!=faces.size()+1)
        return fail("Correction symmetry response: invalid PTEX layout");
      struct RawWitness {
        storage::ResidualKey key;
        int ptex;
        float u,v;
        float3 limit,high_axis,final;
        std::array<double,3> low;
        std::array<std::array<float,3>,3> columns{};
        bool single_writer=false;
      };
      std::vector<RawWitness> samples;
      samples.reserve(raw_keys.size());
      size_t low_active=0, reader_visits=0, response_columns=0;
      const bool read_active=!base_surface && selected && selected->disps && is_effective(*selected);
      const char *sparse_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_SPARSE");
      const bool sparse_trial=sparse_probe && std::strcmp(sparse_probe,"1")==0;
      for (const auto &key : raw_keys) {
        const auto found=resolved.find(key.first);
        if (found==resolved.end() || key.second>=uint32_t(area))
          return fail("Correction symmetry response: unresolved sample");
        const int g=found->second,f=grid_faces[g];
        if (!faces.index_range().contains(f) || faces[f].size()!=4 ||
            !faces[f].contains(g) || offsets[f]<0 || offsets[f+1]-offsets[f]!=1)
          return fail("Correction symmetry response: nonquad or invalid PTEX face");
        const float inv=1.0f/float(side-1);
        RawWitness sample{};
        sample.key=key;
        sample.ptex=offsets[f];
        subdiv::rotate_grid_to_quad(g-faces[f].start(),
                                    float(key.second%side)*inv,
                                    float(key.second/side)*inv,&sample.u,&sample.v);
        float3 du,dv;
        subdiv::eval_limit_point_and_derivatives(evaluator.get(),sample.ptex,sample.u,sample.v,
                                                 sample.limit,du,dv);
        subdiv::eval_displacement(evaluator.get(),sample.ptex,sample.u,sample.v,du,dv,
                                  sample.high_axis);
        if (!subdiv::eval_bound_multires_residual_rc2(evaluator.get(),sample.ptex,sample.u,
                                                      sample.v,sample.low))
          return fail("Correction symmetry response: Low query failed");
        sample.final=subdiv::eval_final_point(evaluator.get(),sample.ptex,sample.u,sample.v);
        if (!finite(sample.limit) || !finite(sample.high_axis) || !finite(sample.final))
          return fail("Correction symmetry response: nonfinite native point");
        float3 rebuilt=sample.limit+sample.high_axis;
        bool nonzero=false;
        for (int a=0;a<3;++a) {
          if (!std::isfinite(sample.low[a]))
            return fail("Correction symmetry response: nonfinite Low");
          if (sample.low[a]!=0.0) {
            nonzero=true;
            rebuilt[a]=float((double(sample.limit[a])+double(sample.high_axis[a]))+sample.low[a]);
          }
          if (!std::isfinite(rebuilt[a]) ||
              std::memcmp(&rebuilt[a],&sample.final[a],sizeof(float))!=0)
            return fail("Correction symmetry response: raw reconstruction mismatch");
        }
        low_active+=nonzero;
        if (read_active) {
          std::array<uint64_t,4> readers{};
          int count=0;
          if (!subdiv::displacement_raw_read_slots_rc2(*evaluator,selected->disps,sample.ptex,
                                                       sample.u,sample.v,readers,count) ||
              count<0 || count>int(readers.size()))
            return fail("Correction symmetry response: raw reader census failed");
          reader_visits+=size_t(count);
          sample.single_writer=count==1 && readers[0]==uint64_t(g)*area+key.second;
          if (sparse_trial && count==0 && !selected->disps[g].disps &&
              key.second%side>0 && key.second%side<uint32_t(side-1) &&
              key.second/side>0 && key.second/side<uint32_t(side-1)) {
            const auto &page=selected->disps[g];
            if (page.level!=mmd.totlvl || page.totdisp!=area)
              return fail("Correction symmetry response: invalid implicit descriptor");
            /* This is a hypothetical column, not an observed read slot.
             * The full native candidate oracle must confirm it later. */
            sample.single_writer=true;
            for (int a=0;a<3;++a) {
              float3 response;
              if (!subdiv::displacement_raw_layer_response_stable01(
                      *evaluator,selected->disps,sample.ptex,sample.u,sample.v,
                      g,int(key.second),a,response,true) ||
                  !finite(response) || math::length_squared(response)==0.0f)
                return fail("Correction symmetry response: implicit writer unavailable");
              sample.columns[a]={response.x,response.y,response.z};
              ++response_columns;
            }
          }
          for (int j=0;j<count;++j) {
            if (readers[j]>=uint64_t(mesh.corners_num)*area ||
                std::find(readers.begin(),readers.begin()+j,readers[j])!=readers.begin()+j)
              return fail("Correction symmetry response: invalid raw reader");
            for (int a=0;a<3;++a) {
              float3 response;
              if (!subdiv::displacement_raw_layer_response_stable01(
                      *evaluator,selected->disps,sample.ptex,sample.u,sample.v,
                      int(readers[j]/area),int(readers[j]%area),a,response) || !finite(response))
                return fail("Correction symmetry response: native response unavailable");
              if (sample.single_writer) sample.columns[a]={response.x,response.y,response.z};
              ++response_columns;
            }
          }
        }
        samples.push_back(sample);
      }
      /* Capture other-only and active-without-Axis/Low lanes from independent
       * bindings. Retire the previous evaluator before building the next;
       * never mute an owner borrowed by an existing evaluator. */
      const char *isolate=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_ISOLATE");
      if (isolate && std::strcmp(isolate,"1")==0) {
        if (base_surface || !read_active || selected->sculpt_uid<=0)
          return fail("Correction symmetry isolation: requires effective active detail");
        evaluator.reset();
        struct LaneSample {
          float3 limit, displacement, final;
          std::array<double,3> low;
        };
        const auto capture = [&](bool mute, bool clear_axis, bool clear_low,
                                 std::vector<LaneSample> &out,
                                 MultiresLayerResidualStage *replacement=nullptr,
                                 int replacement_count=-1,
                                 MDisps *high_directory=nullptr,
                                 MultiresLayerAxisStage *axis_replacement=nullptr,
                                 int axis_count=-1,
                                 Array<float3> *whole=nullptr,
                                 const MultiresSculptLayer *only_other=nullptr) {
          MultiresModifierData shadow=dna::shallow_copy(mmd);
          Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
          int index=0, matched=0, isolated=0;
          if (only_other && (!mute || !clear_axis || !clear_low || only_other==selected))
            return false;
          for (const auto &entry : mmd.sculpt_layers) {
            auto &dst=stack[index++];
            dst=entry;
            if (only_other && &entry==only_other) ++isolated;
            if (only_other && &entry!=only_other && &entry!=selected) {
              dst.strength=0.0f;
              dst.axis_stage=nullptr;
              dst.axis_stage_num=0;
              dst.residual_stage=nullptr;
              dst.residual_stage_num=0;
            }
            if (&entry!=selected) continue;
            ++matched;
            if (mute) dst.strength=0.0f;
            if (high_directory) dst.disps=high_directory;
            if (mute || clear_axis) {
              dst.axis_stage=nullptr;
              dst.axis_stage_num=0;
            }
            else if (axis_count>=0) {
              dst.axis_stage=axis_replacement;
              dst.axis_stage_num=axis_count;
            }
            if (mute || clear_low) {
              dst.residual_stage=nullptr;
              dst.residual_stage_num=0;
            }
            else if (replacement_count>=0) {
              dst.residual_stage=replacement;
              dst.residual_stage_num=replacement_count;
            }
          }
          if (matched!=1 || index!=stack.size() || (only_other && isolated!=1)) return false;
          for (int j=0;j<stack.size();++j) {
            stack[j].prev=j?&stack[j-1]:nullptr;
            stack[j].next=j+1<stack.size()?&stack[j+1]:nullptr;
          }
          shadow.sculpt_layers.first=&stack.first();
          shadow.sculpt_layers.last=&stack.last();
          /* Declaration order ensures borrowed stack lives until reader death. */
          subdiv::Settings lane_settings;
          BKE_multires_subdiv_settings_init(&lane_settings,&shadow);
          std::unique_ptr<subdiv::Subdiv,decltype(&subdiv::free)> lane(
              subdiv::new_from_mesh(&lane_settings,&mesh),subdiv::free);
          if (!lane) return false;
          subdiv::displacement_attach_from_multires(lane.get(),&mesh,&shadow,float4x4::identity());
          if (!subdiv::displacement_bind_staged_corrections(*lane,mesh,shadow) ||
              !subdiv::eval_begin_from_mesh(lane.get(),&mesh,subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
            return false;
          const auto lane_offsets=subdiv::face_ptex_offset_get(lane.get());
          /* Recheck the mapping from the fresh reader, not the freed baseline. */
          if (lane_offsets.size()!=faces.size()+1) return false;
          std::vector<LaneSample> result;
          result.reserve(samples.size());
          for (const auto &sample : samples) {
            const int g=resolved.at(sample.key.first), f=grid_faces[g];
            if (lane_offsets[f]!=sample.ptex || lane_offsets[f+1]-lane_offsets[f]!=1)
              return false;
            LaneSample item{};
            float3 du,dv;
            subdiv::eval_limit_point_and_derivatives(lane.get(),sample.ptex,sample.u,sample.v,
                                                      item.limit,du,dv);
            subdiv::eval_displacement(lane.get(),sample.ptex,sample.u,sample.v,du,dv,item.displacement);
            if (!subdiv::eval_bound_multires_residual_rc2(lane.get(),sample.ptex,sample.u,
                                                          sample.v,item.low)) return false;
            item.final=subdiv::eval_final_point(lane.get(),sample.ptex,sample.u,sample.v);
            if (!finite(item.limit) || !finite(item.displacement) || !finite(item.final))
              return false;
            float3 rebuilt=item.limit+item.displacement;
            for (int a=0;a<3;++a) {
              if (!std::isfinite(item.low[a]) ||
                  std::memcmp(&item.limit[a],&sample.limit[a],sizeof(float))!=0) return false;
              if (item.low[a]!=0.0)
                rebuilt[a]=float((double(item.limit[a])+double(item.displacement[a]))+item.low[a]);
              if (std::memcmp(&rebuilt[a],&item.final[a],sizeof(float))!=0) return false;
            }
            result.push_back(item);
          }
          if (whole) {
            /* The bounded full oracle uses the same native CCG construction
             * as STABLE01 references. Keep the shadow alive until CCG
             * destruction; only position values leave this scope. */
            if (int64_t(mesh.corners_num)*area>131072) return false;
            const SubdivToCCGSettings ccg_settings{2*side-1,true,false};
            auto full=BKE_subdiv_to_ccg(*lane.release(),ccg_settings,mesh,nullptr,false);
            if (!full || full->level!=mmd.totlvl || full->grid_size!=side ||
                full->grid_area!=area || full->grids_num!=mesh.corners_num ||
                full->positions.size()!=int64_t(mesh.corners_num)*area) return false;
            *whole=std::move(full->positions);
            full.reset();
          }
          out.swap(result);
          return true;
        };
        std::vector<LaneSample> others, high_only, no_low;
        if (!capture(true,true,true,others) ||
            !capture(false,true,true,high_only) ||
            !capture(false,false,true,no_low))
          return fail("Correction symmetry isolation: detached native lane refused");
        size_t active_effect=0,axis_effect=0,low_effect=0,other_low=0;
        for (size_t j=0;j<samples.size();++j) {
          bool active_changed=false,axis_changed=false,low_changed=false,other_nonzero=false;
          for (int a=0;a<3;++a) {
            /* Compare evaluated lanes, not a purported linear tangent delta.
             * Other Low is independently evaluated in original stack order. */
            active_changed |= std::memcmp(&samples[j].final[a],&others[j].final[a],sizeof(float))!=0;
            axis_changed |= std::memcmp(&no_low[j].final[a],&high_only[j].final[a],sizeof(float))!=0;
            low_changed |= std::memcmp(&samples[j].final[a],&no_low[j].final[a],sizeof(float))!=0;
            other_nonzero |= others[j].low[a]!=0.0;
            if (high_only[j].low[a]!=others[j].low[a] || no_low[j].low[a]!=others[j].low[a])
              return fail("Correction symmetry isolation: other Low response changed");
          }
          active_effect+=active_changed;
          axis_effect+=axis_changed;
          low_effect+=low_changed;
          other_low+=other_nonzero;
        }
        const char *target_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_TARGET");
        if (target_probe && std::strcmp(target_probe,"1")==0) {
          namespace response=multires_corrections::symmetry;
          const auto f3=[](const float3 &v) -> response::F3 { return {v.x,v.y,v.z}; };
          const auto *native=static_cast<const MDisps *>(
              CustomData_get_layer(&mesh.corner_data,CD_MDISPS));
          const auto *masks=respect_mask ? static_cast<const GridPaintMask *>(
              CustomData_get_layer(&mesh.corner_data,CD_GRID_PAINT_MASK)) : nullptr;
          if (!native || MEM_allocN_len(native)<size_t(mesh.corners_num)*sizeof(MDisps))
            return fail("Correction symmetry target: invalid base directory");
          if (!symmetry_mask_storage_valid(masks, mesh.corners_num))
            return fail("Correction symmetry target: invalid mask storage");
          if (respect_mask) {
            /* Point-mask projection has not been certified in this pilot. */
            const auto point=mesh.attributes().lookup_or_default<float>(
                ".sculpt_mask",AttrDomain::Point,0.0f).varray;
            for (const int v:positions.index_range())
              if (!std::isfinite(point[v]) || point[v]!=0.0f)
                return fail("Correction symmetry target: point mask requires native projection");
          }
          const auto hidden_faces=mesh.attributes().lookup_or_default<bool>(
              ".hide_poly",AttrDomain::Face,false).varray;
          response::D3 unit{double(normal.x),double(normal.y),double(normal.z)};
          const double length=std::sqrt(unit[0]*unit[0]+unit[1]*unit[1]+unit[2]*unit[2]);
          for (double &x:unit) x/=length;
          std::vector<response::D3> baseline(samples.size()),marginal(samples.size());
          std::vector<double> signed_side(samples.size());
          std::vector<float> sample_mask(samples.size(),0.0f);
          std::vector<unsigned char> hidden(samples.size(),0);
          for (size_t j=0;j<samples.size();++j) {
            const auto &p=samples[j];
            const auto &o=others[j];
            if (!response::native_marginal(
                    {f3(p.limit),f3(p.high_axis),f3(p.final),p.low},
                    {f3(o.limit),f3(o.displacement),f3(o.final),o.low},
                    baseline[j],marginal[j]))
              return fail("Correction symmetry target: nonrepresentable native marginal");
            const int g=resolved.at(p.key.first), i=int(p.key.second);
            if (i%side==0 || i%side==side-1 || i/side==0 || i/side==side-1)
              return fail("Correction symmetry target: seam closure not yet admitted");
            const auto &grid=native[g];
            if (!grid.disps || grid.level!=mmd.totlvl || grid.totdisp!=area ||
                (grid.hidden && MEM_allocN_len(grid.hidden)<BLI_BITMAP_SIZE(area)))
              return fail("Correction symmetry target: invalid base/visibility lattice");
            hidden[j]=hidden_faces[grid_faces[g]] ||
                      (grid.hidden && BLI_BITMAP_TEST_BOOL(grid.hidden,i));
            if (masks && masks[g].data) {
              if (masks[g].level!=mmd.totlvl ||
                  MEM_allocN_len(masks[g].data)<size_t(area)*sizeof(float))
                return fail("Correction symmetry target: mask resampling not yet admitted");
              const float value=masks[g].data[i];
              if (!std::isfinite(value))
                return fail("Correction symmetry target: nonfinite mask");
              sample_mask[j]=std::clamp(value,0.0f,1.0f);
            }
            signed_side[j]=double(math::dot(p.limit-origin,normal))*source_sign;
            if (!std::isfinite(signed_side[j]))
              return fail("Correction symmetry target: nonfinite plane distance");
          }
          size_t changed=0,protected_count=0,source_count=0;
          std::vector<response::Witness> targets;
          targets.reserve(samples.size());
          for (size_t j=0;j<samples.size();++j) {
            const auto &p=samples[j];
            const int mirrored=mirror(p.key.first);
            const uint32_t transpose=(p.key.second%side)*side+p.key.second/side;
            const storage::ResidualKey opposite{mirrored,transpose};
            const auto it=std::lower_bound(raw_keys.begin(),raw_keys.end(),opposite);
            if (it==raw_keys.end() || *it!=opposite)
              return fail("Correction symmetry target: missing reciprocal sample");
            const size_t k=size_t(it-raw_keys.begin());
            const bool source=signed_side[j]>=-1e-7;
            const bool protect=source || hidden[j] || sample_mask[j]==1.0f;
            response::F3 desired=f3(p.final);
            if (!protect) {
              if (signed_side[k]<-1e-7 || hidden[k])
                return fail("Correction symmetry target: invalid source side");
              if (!response::mirror_response_target(baseline[j],marginal[k],marginal[j],
                       f3(p.final),unit,sample_mask[j],false,desired))
                return fail("Correction symmetry target: conditional reflection refused");
            }
            if (protect && !response::exact(desired,f3(p.final)))
              return fail("Correction symmetry target: protected sample changed");
            changed+=!response::exact(desired,f3(p.final));
            protected_count+=protect;
            source_count+=source;
            targets.push_back({desired,f3(others[j].final),protect});
          }
          if (targets.size()!=samples.size())
            return fail("Correction symmetry target: incomplete candidate");
          const char *solve_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_SOLVE_LOW");
          if (solve_probe && std::strcmp(solve_probe,"1")==0) {
            /* Bounded Low-only reachability trial. High and Axis remain
             * unchanged; a large solution is not a production residual. */
            if (!changed || changed>128 || !selected->disps ||
                !residual_stage_valid(*selected))
              return fail("Correction symmetry Low trial: no nonvacuous bounded target");
            std::vector<storage::Record> prior,candidate;
            for (int j=0;j<selected->residual_stage_num;++j) {
              const auto &r=selected->residual_stage[j];
              prior.push_back({selected->sculpt_uid,r.corner_id,selected->level,
                               uint32_t(r.sample),bits(r.high),bits(r.low)});
            }
            const auto resolve_high=[&](const storage::Record &row) {
              const auto it=resolved.find(row.corner_id);
              if (it==resolved.end() || row.sample>=uint32_t(area)) return false;
              const auto &grid=selected->disps[it->second];
              return grid.disps && grid.level==selected->level && grid.totdisp==area &&
                     MEM_allocN_len(grid.disps)>=size_t(area)*sizeof(float[3]) &&
                     bits(grid.disps[row.sample])==row.expected_high;
            };
            const char *high_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_SOLVE_HIGH");
            const bool high_trial=high_probe && std::strcmp(high_probe,"1")==0;
            auto staged=std::make_unique<SymmetryPreparedCandidate>();
            auto &high=staged->high;
            auto &terms=staged->terms;
            std::vector<LaneSample> candidate_plain;
            if (high_trial) {
              constexpr size_t budget=32ULL*1024*1024;
              const size_t directory_bytes=size_t(mesh.corners_num)*sizeof(MDisps);
              const size_t page_bytes=size_t(area)*sizeof(float[3]);
              if (directory_bytes>budget || page_bytes>budget-directory_bytes ||
                  !axis_stage_valid(*selected))
                return fail("Correction symmetry High trial: budget or Axis invalid");
              high.pages.reserve(changed);
              high.directory=MEM_new_array<MDisps>(mesh.corners_num,"symmetry candidate directory");
              if (!high.directory) return fail("Correction symmetry High trial: allocation failed");
              std::copy_n(selected->disps,mesh.corners_num,high.directory);
              std::vector<storage::ResidualKey> high_keys;
              for (size_t j=0;j<samples.size();++j) {
                const auto &p=samples[j];
                if (response::exact(targets[j].target,f3(p.final))) continue;
                if (targets[j].protected_sample || !p.single_writer)
                  return fail("Correction symmetry High trial: shared or protected writer");
                const int g=resolved.at(p.key.first);
                const auto &old=selected->disps[g];
                auto &dst=high.directory[g];
                if ((!old.disps && !sparse_trial) || old.level!=selected->level ||
                    old.totdisp!=area || (old.disps && MEM_allocN_len(old.disps)<page_bytes))
                  return fail("Correction symmetry High trial: missing or invalid High page");
                const float3 old_value=old.disps ? float3(old.disps[p.key.second]) : float3(0.0f);
                response::F3 proposal{};
                if (!response::propose_interior_high(
                        {f3(p.limit),f3(p.high_axis),f3(p.final),p.low},targets[j].target,
                        f3(old_value),p.columns,proposal))
                  return fail("Correction symmetry High trial: solver refused");
                const auto old_components=f3(old_value);
                /* An implicit destination can need Low even if rounded
                 * High is zero. Materialize its private page in that case. */
                if (old.disps && bits(proposal.data())==bits(old_components.data())) continue;
                if (dst.disps==old.disps) {
                  if (high.pages.size()>=(budget-directory_bytes)/page_bytes)
                    return fail("Correction symmetry High trial: page budget exceeded");
                  auto *page=MEM_new_array<float[3]>(area,"symmetry candidate High page");
                  if (!page) return fail("Correction symmetry High trial: allocation failed");
                  high.pages.push_back({g,p.key.first,old.disps,page});
                  if (old.disps) std::memcpy(page,old.disps,page_bytes);
                  else std::memset(page,0,page_bytes);
                  dst.disps=page;
                }
                std::memcpy(dst.disps[p.key.second],proposal.data(),sizeof(float)*3);
                high_keys.push_back(p.key);
              }
              /* Rebind unchanged Axis values explicitly to the proposed High
               * bits. This is a fixed-Axis trial, not an Axis optimizer. */
              std::vector<storage::AxisRecord> axis_prior,axis_candidate;
              std::vector<storage::AxisEdit> axis_edits;
              for (int j=0;j<selected->axis_stage_num;++j) {
                const auto &row=selected->axis_stage[j];
                uint32_t z;
                std::memcpy(&z,&row.tangent_z,sizeof(z));
                storage::AxisRecord record{selected->sculpt_uid,row.corner_id,selected->level,
                                          uint32_t(row.sample),bits(row.high),z};
                axis_prior.push_back(record);
                if (std::binary_search(high_keys.begin(),high_keys.end(),storage::axis_key(record))) {
                  auto next=record;
                  next.expected_high=bits(high.directory[resolved.at(row.corner_id)].disps[row.sample]);
                  axis_edits.push_back({record,next});
                }
              }
              const auto axis_resolve=[&](const storage::AxisRecord &row,const MDisps *directory) {
                const auto it=resolved.find(row.corner_id);
                if (it==resolved.end() || row.sample>=uint32_t(area)) return false;
                const auto &grid=directory[it->second];
                return grid.disps && grid.level==selected->level && grid.totdisp==area &&
                       MEM_allocN_len(grid.disps)>=page_bytes &&
                       bits(grid.disps[row.sample])==row.expected_high;
              };
              if (!storage::reconcile_axis_records(axis_prior,high_keys,axis_edits,
                     selected->sculpt_uid,selected->level,uint32_t(area),
                     [&](const auto &row){return axis_resolve(row,selected->disps);},
                     [&](const auto &row){return axis_resolve(row,high.directory);},axis_candidate))
                return fail("Correction symmetry High trial: Axis binding refused");
              high.axis_count=int(axis_candidate.size());
              if (high.axis_count) {
                high.axis=MEM_new_array<MultiresLayerAxisStage>(high.axis_count,"symmetry candidate Axis");
                if (!high.axis) return fail("Correction symmetry High trial: Axis allocation failed");
                for (int j=0;j<high.axis_count;++j) {
                  const auto &row=axis_candidate[j];
                  auto &dst=high.axis[j];
                  dst.corner_id=row.corner_id;
                  dst.sample=int(row.sample);
                  std::memcpy(dst.high,row.expected_high.data(),sizeof(dst.high));
                  std::memcpy(&dst.tangent_z,&row.tangent_z,sizeof(float));
                }
              }
              if (!capture(false,false,true,candidate_plain,nullptr,-1,
                           high.directory,high.axis,high.axis_count) ||
                  candidate_plain.size()!=samples.size())
                return fail("Correction symmetry High trial: candidate evaluation failed");
            }
            const auto resolve_candidate_high=[&](const storage::Record &row) {
              if (!high_trial) return resolve_high(row);
              const auto it=resolved.find(row.corner_id);
              if (it==resolved.end() || row.sample>=uint32_t(area)) return false;
              const auto &grid=high.directory[it->second];
              return grid.disps && grid.level==selected->level && grid.totdisp==area &&
                     MEM_allocN_len(grid.disps)>=size_t(area)*sizeof(float[3]) &&
                     bits(grid.disps[row.sample])==row.expected_high;
            };
            std::vector<storage::ResidualKey> edited;
            std::vector<storage::ResidualEdit> edits;
            for (size_t j=0;j<samples.size();++j) {
              const auto &p=samples[j];
              if (response::exact(targets[j].target,f3(p.final))) continue;
              if (targets[j].protected_sample || !p.single_writer)
                return fail("Correction symmetry Low trial: shared or protected writer");
              const int g=resolved.at(p.key.first);
              const auto &grid=selected->disps[g];
              const auto &plain=high_trial ? candidate_plain[j] : no_low[j];
              const auto &candidate_grid=high_trial ? high.directory[g] : grid;
              if (!candidate_grid.disps || candidate_grid.level!=selected->level ||
                  candidate_grid.totdisp!=area ||
                  MEM_allocN_len(candidate_grid.disps)<size_t(area)*sizeof(float[3]) ||
                  (!grid.disps && (!sparse_trial || !high_trial)))
                return fail("Correction symmetry Low trial: missing High page");
              response::F3 low{};
              if (!response::propose_interior_low(
                      {f3(plain.limit),f3(plain.displacement),f3(plain.final),plain.low},
                      targets[j].target,p.columns,low))
                return fail("Correction symmetry Low trial: solver refused");
              storage::ResidualEdit edit;
              const auto previous=std::lower_bound(prior.begin(),prior.end(),p.key,
                  [](const auto &row,const auto &key){return storage::record_key(row)<key;});
              if (previous!=prior.end() && storage::record_key(*previous)==p.key)
                edit.expected=*previous;
              if (low[0]!=0.0f || low[1]!=0.0f || low[2]!=0.0f) {
                edit.proposed=storage::Record{selected->sculpt_uid,p.key.first,selected->level,
                    p.key.second,bits(candidate_grid.disps[p.key.second]),bits(low.data())};
              }
              if (!edit.expected && !edit.proposed) {
                if (high_trial) continue; /* High alone may reach the target. */
                return fail("Correction symmetry Low trial: no correction proposal");
              }
              edited.push_back(p.key);
              edits.push_back(edit);
            }
            if (!storage::reconcile_records(prior,edited,edits,selected->sculpt_uid,
                    selected->level,uint32_t(area),resolve_high,resolve_candidate_high,candidate))
              return fail("Correction symmetry Low trial: stale High or record budget");
            if (!candidate.empty()) {
              terms.data=MEM_new_array<MultiresLayerResidualStage>(candidate.size(),
                                                                 "symmetry Low trial");
              if (!terms.data) return fail("Correction symmetry Low trial: allocation failed");
              for (size_t j=0;j<candidate.size();++j) {
                const auto &r=candidate[j];
                auto &dst=terms.data[j];
                dst.corner_id=r.corner_id;
                dst.sample=int(r.sample);
                std::memcpy(dst.high,r.expected_high.data(),sizeof(dst.high));
                std::memcpy(dst.low,r.low.data(),sizeof(dst.low));
              }
            }
            std::vector<LaneSample> verified,verified_others;
            if (!capture(false,false,false,verified,terms.data,int(candidate.size()),
                         high.directory,high.axis,high.axis_count) ||
                !capture(true,true,true,verified_others,terms.data,int(candidate.size()),
                         high.directory,high.axis,high.axis_count) ||
                verified.size()!=targets.size() || verified_others.size()!=targets.size())
              return fail("Correction symmetry Low trial: independent reconstruction refused");
            for (size_t j=0;j<targets.size();++j) {
              if (!response::exact(f3(verified[j].final),targets[j].target) ||
                  !response::exact(f3(verified_others[j].final),targets[j].other_only))
                return fail("Correction symmetry Low trial: target or other-only mismatch");
            }
            const char *whole_probe=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_WHOLE");
            if (whole_probe && std::strcmp(whole_probe,"1")==0) {
              if (int64_t(mesh.corners_num)*area>131072)
                return fail("Correction symmetry whole trial: lattice budget exceeded");
              Array<float3> before,after;
              std::vector<LaneSample> scratch;
              if (!capture(false,false,false,scratch,nullptr,-1,nullptr,nullptr,-1,&before) ||
                  !capture(false,false,false,scratch,terms.data,int(candidate.size()),
                           high.directory,high.axis,high.axis_count,&after))
                return fail("Correction symmetry whole trial: full reference refused");
              std::map<int64_t,size_t> slots;
              for (size_t j=0;j<samples.size();++j) {
                const int64_t slot=int64_t(resolved.at(samples[j].key.first))*area+
                                   samples[j].key.second;
                if (slot<0 || slot>=before.size() || !slots.emplace(slot,j).second ||
                    !response::exact(f3(before[slot]),f3(samples[j].final)))
                  return fail("Correction symmetry whole trial: baseline raw/CCG mismatch");
              }
              size_t changed_whole=0,outside=0;
              for (int64_t slot=0;slot<before.size();++slot) {
                const auto it=slots.find(slot);
                const auto expected=it==slots.end()?f3(before[slot]):targets[it->second].target;
                if (!response::exact(f3(after[slot]),expected))
                  return fail("Correction symmetry whole trial: target or outside mismatch");
                changed_whole+=!response::exact(f3(before[slot]),f3(after[slot]));
                outside+=it==slots.end();
              }
              const auto total=before.size();
              before=Array<float3>();after=Array<float3>();
              if (!capture(true,true,true,scratch,nullptr,-1,nullptr,nullptr,-1,&before) ||
                  !capture(true,true,true,scratch,terms.data,int(candidate.size()),
                           high.directory,high.axis,high.axis_count,&after))
                return fail("Correction symmetry whole trial: other-only reference refused");
              for (int64_t slot=0;slot<before.size();++slot)
                if (!response::exact(f3(before[slot]),f3(after[slot])))
                  return fail("Correction symmetry whole trial: other-only surface mismatch");
              if (changed_whole!=changed)
                return fail("Correction symmetry whole trial: unexpected change count");
              if (high_trial) {
                /* The composed other-only lane can conceal cancellation
                 * between layers. Independently evaluate each retained layer
                 * with its original strength/visibility and correction terms.
                 * This is a bounded diagnostic, not a production dense pass. */
                before=Array<float3>();after=Array<float3>();
                for (const auto &other : mmd.sculpt_layers) {
                  if (&other==selected) continue;
                  if (!capture(true,true,true,scratch,nullptr,-1,nullptr,nullptr,-1,
                               &before,&other) ||
                      !capture(true,true,true,scratch,terms.data,int(candidate.size()),
                               high.directory,high.axis,high.axis_count,&after,&other) ||
                      before.size()!=after.size())
                    return fail("Correction symmetry whole trial: isolated other layer refused");
                  for (int64_t slot=0;slot<before.size();++slot)
                    if (!response::exact(f3(before[slot]),f3(after[slot])))
                      return fail("Correction symmetry whole trial: isolated other layer mismatch");
                  ++staged->isolated_other_layers;
                  before=Array<float3>();after=Array<float3>();
                }
                staged->source_witness=source_witness;
                staged->source_object=&object;
                staged->source_mesh=&mesh;
                staged->source_modifier=&mmd;
                staged->source_layer=selected;
                staged->source_directory=selected->disps;
                staged->source_axis=selected->axis_stage;
                staged->source_low=selected->residual_stage;
                staged->source_corner_ids=mmd.sculpt_corner_ids;
                staged->uid=selected->sculpt_uid;
                staged->level=selected->level;
                staged->grids=mesh.corners_num;
                staged->axis_count=selected->axis_stage_num;
                staged->low_count=selected->residual_stage_num;
                staged->next_low_count=int(candidate.size());
                staged->changed_samples=changed_whole;
                if (!staged->binding_matches(object,mesh,mmd))
                  return fail("Correction symmetry whole trial: handoff binding mismatch");
              }
              std::printf("[BSE_SYMMETRY_CORRECTION_WHOLE] result=FOOTPRINT_EXACT "
                          "samples=%lld changed=%llu outside=%llu other_exact=%lld "
                          "master_stores=0 authority=0\n",
                          static_cast<long long>(total),
                          static_cast<unsigned long long>(changed_whole),
                          static_cast<unsigned long long>(outside),
                          static_cast<long long>(total));
              std::fflush(stdout);
            }
            if (high_trial) {
              std::printf("[BSE_SYMMETRY_CORRECTION_HIGH_TRIAL] result=SPARSE_EXACT "
                          "pages=%llu axis=%d low=%llu master_stores=0 authority=0\n",
                          static_cast<unsigned long long>(high.pages.size()),high.axis_count,
                          static_cast<unsigned long long>(candidate.size()));
              std::fflush(stdout);
            }
            std::printf("[BSE_SYMMETRY_CORRECTION_LOW_TRIAL] result=SPARSE_EXACT "
                        "samples=%llu edits=%llu prior=%llu candidate=%llu "
                        "master_stores=0 authority=0\n",
                        static_cast<unsigned long long>(targets.size()),
                        static_cast<unsigned long long>(edits.size()),
                        static_cast<unsigned long long>(prior.size()),
                        static_cast<unsigned long long>(candidate.size()));
            std::fflush(stdout);
            /* Only whole-oracle verified High/Axis/Low can leave this scope.
             * All detached native readers have already been destroyed. */
            if (staged->changed_samples) prepared=std::move(staged);
          }
          std::printf("[BSE_SYMMETRY_CORRECTION_TARGET] result=PLANNED samples=%llu "
                      "changed=%llu protected=%llu source=%llu master_stores=0 authority=0\n",
                      static_cast<unsigned long long>(targets.size()),
                      static_cast<unsigned long long>(changed),
                      static_cast<unsigned long long>(protected_count),
                      static_cast<unsigned long long>(source_count));
          std::fflush(stdout);
        }
        std::printf("[BSE_SYMMETRY_CORRECTION_ISOLATION] result=LANES_EXACT samples=%llu "
                    "active_effect=%llu axis_effect=%llu low_effect=%llu other_low=%llu "
                    "master_stores=0 authority=0\n",
                    static_cast<unsigned long long>(samples.size()),
                    static_cast<unsigned long long>(active_effect),
                    static_cast<unsigned long long>(axis_effect),
                    static_cast<unsigned long long>(low_effect),
                    static_cast<unsigned long long>(other_low));
        std::fflush(stdout);
      }
      std::printf("[BSE_SYMMETRY_CORRECTION_RESPONSE] result=RAW_EXACT samples=%llu "
                  "low_active=%llu reader_visits=%llu response_columns=%llu active_census=%d "
                  "master_stores=0 authority=0\n",
                  static_cast<unsigned long long>(samples.size()),
                  static_cast<unsigned long long>(low_active),
                  static_cast<unsigned long long>(reader_visits),
                  static_cast<unsigned long long>(response_columns),int(read_active));
      std::fflush(stdout);
    }
    std::printf("[BSE_SYMMETRY_CORRECTION_PREFLIGHT] result=PLANNED owners=%llu "
                "axis=%llu low=%llu candidate_keys=%llu retained_records=%llu "
                "base=%d master_stores=0 authority=0\n",
                static_cast<unsigned long long>(owners),static_cast<unsigned long long>(axes),
                static_cast<unsigned long long>(lows),static_cast<unsigned long long>(affected),
                static_cast<unsigned long long>(retained),int(base_surface));
    std::fflush(stdout);
    out=std::move(prepared);
    return true;
  }
  catch (...) {
    return fail("Correction symmetry preflight: detached planning failed");
  }
}

/* D6/D7: exercise the same owning sparse exchange as STABLE01, but on a
 * private descriptor directory. Only affected old pages and correction
 * arrays are duplicated. Original pages never enter an owning exchange.
 * The detached candidate is consumed; no original slot is written. */
/* The candidate directory borrows untouched pages and hidden bits.
 * Audit its exact ownership partition, not as a second independent master.
 * Candidate allocations originate in the preparation owners; the census
 * is admission evidence, not an allocator/deallocator or reader lease. */
static bool symmetry_exchange_ownership_valid(const SymmetryPreparedCandidate &candidate,
                                              const Mesh &mesh,
                                              const MultiresModifierData &mmd)
{
  using multires_layer_residual::SeparateOwnedPages;
  SeparateOwnedPages census;
  if (!corrected_identity_storage_valid(mmd,mesh) ||
      !separate_source_ownership_valid(mesh,mmd,&census) ||
      candidate.grids<=0 || candidate.grids!=mesh.corners_num ||
      candidate.level<1 || candidate.level>13 ||
      !candidate.high.directory || !candidate.source_directory ||
      !census.add(candidate.high.directory) ||
      !census.add(candidate.high.axis) || !census.add(candidate.terms.data) ||
      bool(candidate.high.axis)!=bool(candidate.high.axis_count) ||
      bool(candidate.terms.data)!=bool(candidate.next_low_count) ||
      candidate.high.axis_count<0 || candidate.next_low_count<0 ||
      MEM_allocN_len(candidate.high.directory)<size_t(candidate.grids)*sizeof(MDisps))
    return false;
  const int side=subdiv::grid_size_from_level(candidate.level);
  const size_t page_bytes=size_t(side)*side*sizeof(float[3]);
  if ((candidate.high.axis &&
       MEM_allocN_len(candidate.high.axis)<size_t(candidate.high.axis_count)*sizeof(MultiresLayerAxisStage)) ||
      (candidate.terms.data &&
       MEM_allocN_len(candidate.terms.data)<size_t(candidate.next_low_count)*sizeof(MultiresLayerResidualStage)))
    return false;
  std::map<int,const SymmetryPreparedCandidate::Page *> replacements;
  for (const auto &page : candidate.high.pages) {
    if (page.grid<0 || page.grid>=candidate.grids || !page.replacement ||
        !replacements.emplace(page.grid,&page).second ||
        !census.add(page.replacement) || MEM_allocN_len(page.replacement)<page_bytes)
      return false;
  }
  for (int g=0;g<candidate.grids;++g) {
    const auto &old=candidate.source_directory[g];
    const auto &next=candidate.high.directory[g];
    if (old.level!=next.level || old.totdisp!=next.totdisp || old.hidden!=next.hidden)
      return false;
    const auto it=replacements.find(g);
    if (it==replacements.end()) {
      if (next.disps!=old.disps) return false;
    }
    else if (old.disps!=it->second->original ||
             next.disps!=it->second->replacement ||
             candidate.source_corner_ids[g]!=it->second->corner_id)
      return false;
  }
  return true;
}

/* Existing T1539 reservation must belong to the CURRENT session. The
 * shared gate state can outlive a session, but cannot protect its replacement.
 * Native caller still owns actual object lifetime. */
static bool symmetry_original_boundary_current(
    const Object &object, const multires_journal::UnboundNativeBoundary *boundary)
{
  const auto *ss=object.runtime ? object.runtime->sculpt_session : nullptr;
  return boundary && ss && boundary->owns_unbound(ss->multires_mutation_probe);
}

static bool symmetry_private_exchange_rehearsal(SymmetryPreparedCandidate &candidate,
                                                const Object &object,
                                                const Mesh &mesh,
                                                const MultiresModifierData &mmd,
                                                MultiresSculptLayer *live=nullptr,
                                                const SubdivCCG *live_ccg=nullptr,
                                                const SymmetryPublicationProbe *publish=nullptr,
                                                const multires_journal::UnboundNativeBoundary *boundary=nullptr)
{
  /* NATIVE05: the original fixture compares the independently rebuilt
   * surface at the same post-PBVH stage as the Sculpt view. NATIVE04
   * proved this stage on all 24 bounded corrected phases. Private-only
   * rehearsal remains raw; TRACE remains the explicit negative control.
   * No production admission is added and no live CCG is modified. */
  const char *stage_env=std::getenv("BSE_SYM01_N03_SURFACE_STAGE");
  const bool raw_control=live && stage_env && std::strcmp(stage_env,"TRACE")==0;
  const bool post_full=live && !raw_control;
  const bool trace=post_full || raw_control;
  if (live && stage_env && std::strcmp(stage_env,"TRACE")!=0 &&
      std::strcmp(stage_env,"POST_FULL")!=0) return false;
  const auto refuse=[&](const char *reason) {
    if (trace) {
      std::fprintf(stderr,"[BSE_SYM01_N03_REFUSAL] stage=%s authority=0\n",reason);
      std::fflush(stderr);
    }
    return false;
  };
  if (live && !symmetry_original_boundary_current(object,boundary)) return refuse("boundary");
  if (!candidate.binding_matches(object,mesh,mmd) ||
      !symmetry_exchange_ownership_valid(candidate,mesh,mmd)) return refuse("binding_or_ownership");
  using multires_transaction::NativeLayerExchange;
  using Grid = NativeLayerExchange::Grid;
  using PageSwap = NativeLayerExchange::PageSwap;
  using AxisSwap = NativeLayerExchange::AxisSwap;
  using LowSwap = NativeLayerExchange::LowSwap;
  const MultiresSculptLayer original=*candidate.source_layer;
  if (bool(live)!=bool(live_ccg) ||
      (live && (live!=candidate.source_layer || !live_ccg->subdiv))) return false;
  /* This census is a diagnostic revocation witness, not a read lease. */
  subdiv::MultiresReaderObservation observed;
  const auto disjoint=[&]() {
    if (!live) return true;
    if (!symmetry_original_boundary_current(object,boundary)) return false;
    subdiv::MultiresReaderObservation now;
    if (!subdiv::displacement_observe_multires_readers_rc2(
            *live_ccg->subdiv,mesh,mmd,*live,now,true) ||
        !now.registered || !now.complete || !now.generation || now.bindings!=1 ||
        !now.matching.empty() || now.same_mesh || now.same_modifier || now.self_matches)
      return false;
    if (observed.generation && observed.generation!=now.generation) return false;
    observed=std::move(now);
    return true;
  };
  if (!disjoint()) return false;
  const int side=subdiv::grid_size_from_level(candidate.level), area=side*side;
  if (int64_t(candidate.grids)*area>131072 ||
      bool(original.axis_stage)!=bool(original.axis_stage_num) ||
      bool(original.residual_stage)!=bool(original.residual_stage_num) ||
      bool(candidate.high.axis)!=bool(candidate.high.axis_count) ||
      bool(candidate.terms.data)!=bool(candidate.next_low_count)) return false;

  struct PrivateSlots {
    /* Native storage validation reads the guarded allocation extent. */
    MDisps *directory=nullptr;
    std::vector<int> owned;
    MultiresSculptLayer layer{};
    ~PrivateSlots() {
      for (int g : owned) MEM_SAFE_DELETE(directory[g].disps);
      MEM_SAFE_DELETE(layer.axis_stage);
      MEM_SAFE_DELETE(layer.residual_stage);
      MEM_SAFE_DELETE(directory);
    }
  } slots;
  struct Surface {
    Array<float3> positions, normals;
  };
  /* Fixed-size witnesses: each of the four successful captures must have
   * a distinct CCG and registered evaluator, retired before returning.
   * This observes destruction under the diagnostic boundary, not a lease. */
  std::array<uint64_t,8> capture_generations{};
  size_t retired_captures=0;
  const auto trace_surface=[&](const char *stage,const char *channel,
                               const Array<float3> &actual,const Array<float3> &reference) {
    if (actual.size()!=reference.size()) {
      std::fprintf(stderr,"[BSE_SYM01_N03_SURFACE] capture=%llu stage=%s channel=%s extent=0 authority=0\n",
                   static_cast<unsigned long long>(retired_captures),stage,channel);
      std::fflush(stderr);
      return false;
    }
    uint64_t changed=0,nonfinite=0;
    int64_t first=-1;
    int component=-1;
    for (int64_t j=0;j<actual.size();++j) {
      for (int k=0;k<3;++k) {
        const float &x=actual[j][k],&y=reference[j][k];
        const bool finite=std::isfinite(x) && std::isfinite(y);
        nonfinite+=!finite;
        if (!finite || std::memcmp(&x,&y,sizeof(float))!=0) {
          ++changed;
          if (first<0) {first=j;component=k;}
        }
      }
    }
    std::fprintf(stderr,"[BSE_SYM01_N03_SURFACE] capture=%llu stage=%s channel=%s samples=%lld component_diff=%llu nonfinite=%llu first_grid=%lld first_sample=%lld component=%d authority=0\n",
                 static_cast<unsigned long long>(retired_captures),stage,channel,
                 static_cast<long long>(actual.size()),static_cast<unsigned long long>(changed),
                 static_cast<unsigned long long>(nonfinite),
                 static_cast<long long>(first<0?-1:first/area),
                 static_cast<long long>(first<0?-1:first%area),component);
    std::fflush(stderr);
    return changed==0;
  };
  const auto capture=[&](const MultiresSculptLayer &replacement,Surface &surface) {
    /* On ORIGINAL_RESTORE this is called only after the store boundary
     * has reversed the master. Never create an evaluator under that lock. */
    const auto fixture_read_batch = subdiv::displacement_multires_fixture_batch_read();
    MultiresModifierData shadow=dna::shallow_copy(mmd);
    Array<MultiresSculptLayer> stack(mmd.sculpt_layers.count());
    int index=0, matched=0;
    const MultiresSculptLayer *bound_layer=nullptr;
    for (const auto &entry : mmd.sculpt_layers) {
      auto &dst=stack[index++];
      dst=&entry==candidate.source_layer ? replacement : entry;
      if (&entry==candidate.source_layer) {
        ++matched;
        bound_layer=&dst;
      }
    }
    if (matched!=1 || index!=stack.size() || !bound_layer) return false;
    for (int j=0;j<stack.size();++j) {
      stack[j].prev=j?&stack[j-1]:nullptr;
      stack[j].next=j+1<stack.size()?&stack[j+1]:nullptr;
    }
    shadow.sculpt_layers.first=&stack.first();
    shadow.sculpt_layers.last=&stack.last();
    subdiv::Settings settings;
    BKE_multires_subdiv_settings_init(&settings,&shadow);
    std::unique_ptr<subdiv::Subdiv,decltype(&subdiv::free)> lane(
        subdiv::new_from_mesh(&settings,&mesh),subdiv::free);
    if (!lane) return false;
    subdiv::displacement_attach_from_multires(lane.get(),&mesh,&shadow,float4x4::identity());
    if (!subdiv::displacement_bind_staged_corrections(*lane,mesh,shadow) ||
        !subdiv::eval_begin_from_mesh(lane.get(),&mesh,subdiv::SUBDIV_EVALUATOR_TYPE_CPU))
      return false;
    const SubdivToCCGSettings ccg_settings{2*side-1,true,false};
    auto full=BKE_subdiv_to_ccg(*lane.release(),ccg_settings,mesh,nullptr,false);
    if (!full || full->grids_num!=candidate.grids || full->grid_size!=side ||
        full->positions.size()!=int64_t(candidate.grids)*area ||
        full->normals.size()!=full->positions.size()) return false;
    if (!full->subdiv || retired_captures>=capture_generations.size()/2) return false;
    const auto ccg_state=full->sculpt_lifetime_witness.observe().lock();
    subdiv::MultiresReaderObservation reader;
    if (!ccg_state || !ccg_state->generation ||
        !ccg_state->alive.load(std::memory_order_acquire) ||
        !subdiv::displacement_observe_multires_readers_rc2(
            *full->subdiv,mesh,shadow,*bound_layer,reader) ||
        !reader.registered || !reader.complete || !reader.generation ||
        !reader.self_matches || !reader.same_mesh || !reader.same_modifier ||
        reader.generation==ccg_state->generation)
      return false;
    const auto end=capture_generations.begin()+2*retired_captures;
    if (std::find(capture_generations.begin(),end,reader.generation)!=end ||
        std::find(capture_generations.begin(),end,ccg_state->generation)!=end)
      return false;
    if (trace) {
      /* Tree::from_grids initially tags every node positions-changed;
       * sculpt_update_object consumes the normal queue. Reproduce the
       * full-face pass only on this private CCG, without Mask averaging.
       * Keep an independent raw witness; never use the live view as scratch.
       * Apply the same stage to all captures, including installed/reverse.
       * The matched stage refuses any coordinate restitch difference,
       * so it cannot hide a change outside the raw solver footprint. */
      Surface raw;
      raw.positions=full->positions;
      raw.normals=full->normals;
      if (retired_captures==0) {
        trace_surface("PRE_LIVE","positions",live_ccg->positions,raw.positions);
        trace_surface("PRE_LIVE","normals",live_ccg->normals,raw.normals);
      }
      BKE_subdiv_ccg_update_normals(*full,full->faces.index_range(),nullptr,false);
      const bool positions_exact=trace_surface("PRE_POST","positions",full->positions,raw.positions);
      trace_surface("PRE_POST","normals",full->normals,raw.normals);
      if (retired_captures==0) {
        trace_surface("POST_LIVE","positions",live_ccg->positions,full->positions);
        trace_surface("POST_LIVE","normals",live_ccg->normals,full->normals);
      }
      if (post_full && !positions_exact) return refuse("stage_changed_raw_positions");
      if (!post_full) {
        full->positions=std::move(raw.positions);
        full->normals=std::move(raw.normals);
      }
    }
    surface.positions=std::move(full->positions);
    surface.normals=std::move(full->normals);
    full.reset(); /* Retire all private readers before a descriptor exchange. */
    bool registered=true,complete=false;
    if (ccg_state->alive.load(std::memory_order_acquire) ||
        !subdiv::displacement_reader_generation_rc2(reader.generation,registered,complete) ||
        registered || !complete)
      return refuse("capture_retirement");
    capture_generations[2*retired_captures]=reader.generation;
    capture_generations[2*retired_captures+1]=ccg_state->generation;
    ++retired_captures;
    return true;
  };
  const auto exact=[](const Array<float3> &a,const Array<float3> &b) {
    if (a.size()!=b.size()) return false;
    for (int64_t j=0;j<a.size();++j)
      for (int k=0;k<3;++k)
        if (!std::isfinite(a[j][k]) || !std::isfinite(b[j][k]) ||
            std::memcmp(&a[j][k],&b[j][k],sizeof(float))!=0) return false;
    return true;
  };
  const auto equal_surface=[&](const Surface &a,const Surface &b) {
    return exact(a.positions,b.positions) && exact(a.normals,b.normals);
  };

  /* All source and proposal evaluators die before the private stores. */
  Surface baseline,expected;
  MultiresSculptLayer proposed=original;
  proposed.disps=candidate.high.directory;
  proposed.axis_stage=candidate.high.axis;
  proposed.axis_stage_num=candidate.high.axis_count;
  proposed.residual_stage=candidate.terms.data;
  proposed.residual_stage_num=candidate.next_low_count;
  if (!capture(original,baseline)) return refuse("capture_original");
  if (!capture(proposed,expected)) return refuse("capture_proposed");
  const auto live_surface_unchanged=[&]() {
    return !live || (exact(live_ccg->positions,baseline.positions) &&
                     exact(live_ccg->normals,baseline.normals));
  };
  if (!live_surface_unchanged()) return refuse("live_surface_exact");
  if (trace) {
    std::fprintf(stderr,"[BSE_SYM01_N03_ADMISSION] stage=%s surface_exact=1 authority=0\n",
                 post_full?"POST_FULL":"RAW");
    std::fflush(stderr);
  }

  /* A shallow DNA copy only preserves addresses. Comparing a restored
   * original page to that same address cannot detect a byte mutation.
   * Keep independent, bounded pre-store witnesses of every exchanged
   * payload (including null identity), before any ownership adoption. */
  constexpr size_t snapshot_budget=32ULL*1024*1024;
  size_t snapshot_bytes=0;
  struct PageWitness {
    int grid;
    std::vector<unsigned char> bytes;
  };
  std::vector<PageWitness> snapshots;
  snapshots.reserve(candidate.high.pages.size());
  std::vector<unsigned char> axis_bytes,low_bytes;
  const auto snapshot=[&](const void *ptr,size_t bytes,std::vector<unsigned char> &out) {
    if (!ptr) return bytes==0;
    if (!bytes || bytes>snapshot_budget-snapshot_bytes || MEM_allocN_len(ptr)<bytes)
      return false;
    out.resize(bytes);
    std::memcpy(out.data(),ptr,bytes);
    snapshot_bytes+=bytes;
    return true;
  };
  const size_t page_bytes=size_t(area)*sizeof(Grid);
  for (const auto &page : candidate.high.pages) {
    if (page.grid<0 || page.grid>=candidate.grids ||
        !page.replacement || MEM_allocN_len(page.replacement)<page_bytes)
      return false;
    snapshots.push_back({page.grid,{}});
    if (!snapshot(page.original,page.original?page_bytes:0,snapshots.back().bytes))
      return false;
  }
  if (!snapshot(original.axis_stage,size_t(original.axis_stage_num)*sizeof(MultiresLayerAxisStage),axis_bytes) ||
      !snapshot(original.residual_stage,size_t(original.residual_stage_num)*sizeof(MultiresLayerResidualStage),low_bytes))
    return false;
  const auto bytes_match=[](const void *ptr,const std::vector<unsigned char> &bytes) {
    if (bytes.empty()) return ptr==nullptr;
    return ptr && MEM_allocN_len(ptr)>=bytes.size() &&
           std::memcmp(ptr,bytes.data(),bytes.size())==0;
  };

  if (!live) {
    slots.directory=MEM_new_array<MDisps>(candidate.grids,"symmetry private directory");
    if (!slots.directory) return false;
    std::copy_n(original.disps,candidate.grids,slots.directory);
    slots.owned.reserve(candidate.high.pages.size());
    slots.layer=original;
    slots.layer.disps=slots.directory;
    slots.layer.axis_stage=nullptr;
    slots.layer.residual_stage=nullptr;
    for (const auto &page : candidate.high.pages) {
      if (!page.replacement ||
          (page.original && MEM_allocN_len(page.original)<size_t(area)*sizeof(Grid)))
        return false;
      if (page.original) {
        auto *copy=MEM_new_array<Grid>(area,"symmetry private original page");
        if (!copy) return false;
        std::memcpy(copy,page.original,size_t(area)*sizeof(Grid));
        slots.directory[page.grid].disps=copy;
      }
      /* Track the null slot as well: after a forward exchange the private
       * directory owns the newly installed allocation. */
      slots.owned.push_back(page.grid);
    }
    if (original.axis_stage_num) {
      slots.layer.axis_stage=MEM_new_array<MultiresLayerAxisStage>(
          original.axis_stage_num,"symmetry private original Axis");
      if (!slots.layer.axis_stage) return false;
      std::memcpy(slots.layer.axis_stage,axis_bytes.data(),axis_bytes.size());
    }
    if (original.residual_stage_num) {
      slots.layer.residual_stage=MEM_new_array<MultiresLayerResidualStage>(
          original.residual_stage_num,"symmetry private original Low");
      if (!slots.layer.residual_stage) return false;
      std::memcpy(slots.layer.residual_stage,low_bytes.data(),low_bytes.size());
    }
  }
  /* All real original slots remain installed until admission and sealing.
   * In original rehearsal, the exchange owns the old allocations only
   * during the reversible interval; they are never destroyed there. */
  MultiresSculptLayer &target=live ? *live : slots.layer;
  NativeLayerExchange exchange;
  auto &pages = exchange.pages;
  auto &axis = exchange.axis;
  auto &low = exchange.low;
  if (!exchange.reserve(candidate.high.pages.size(),
                        target.axis_stage || candidate.high.axis,
                        target.residual_stage || candidate.terms.data))
  {
    return false;
  }
  for (auto &page : candidate.high.pages) {
    if (!page.replacement || page.grid<0 || page.grid>=candidate.grids) return false;
    PageSwap::Pointer next(page.replacement);
    page.replacement=nullptr;
    if (!pages.add(uint64_t(page.corner_id),target.disps[page.grid].disps,next)) return false;
  }
  AxisSwap::Pointer next_axis(candidate.high.axis);
  candidate.high.axis=nullptr;
  LowSwap::Pointer next_low(candidate.terms.data);
  candidate.terms.data=nullptr;
  const bool use_axis=target.axis_stage || next_axis;
  const bool use_low=target.residual_stage || next_low;
  if ((pages.size() && !pages.seal()) ||
      (use_axis && (!axis.add(target.axis_stage,next_axis) || !axis.seal())) ||
      (use_low && (!low.add(target.residual_stage,next_low) || !low.seal())))
    return false;
  int axis_count=proposed.axis_stage_num,low_count=proposed.residual_stage_num;
  bool axis_forward=false,low_forward=false;
  const auto ready=[&]() noexcept {
    const int expected_axis_count=axis_forward?proposed.axis_stage_num:original.axis_stage_num;
    const int expected_low_count=low_forward?proposed.residual_stage_num:original.residual_stage_num;
    return exchange.ready_for(target, expected_axis_count, expected_low_count) &&
           axis_count==(axis_forward?original.axis_stage_num:proposed.axis_stage_num) &&
           low_count==(low_forward?original.residual_stage_num:proposed.residual_stage_num);
  };
  const auto step=[&](int stage) noexcept {
    if (stage==1 && pages.size()) pages.exchange_unchecked();
    if (stage==2) {
      if (use_axis) axis.exchange_unchecked();
      std::swap(target.axis_stage_num,axis_count);
      axis_forward=!axis_forward;
    }
    if (stage==3) {
      if (use_low) low.exchange_unchecked();
      std::swap(target.residual_stage_num,low_count);
      low_forward=!low_forward;
    }
  };
  const auto restored=[&]() {
    if (!ready() || target.axis_stage_num!=original.axis_stage_num ||
        target.residual_stage_num!=original.residual_stage_num) return false;
    if (live && (target.axis_stage!=original.axis_stage ||
                 target.residual_stage!=original.residual_stage ||
                 target.disps!=original.disps)) return false;
    for (size_t j=0;j<candidate.high.pages.size();++j) {
      const auto &page=candidate.high.pages[j];
      if (snapshots[j].grid!=page.grid) return false;
      if (live && target.disps[page.grid].disps!=page.original) return false;
      if (bool(target.disps[page.grid].disps)!=bool(page.original)) return false;
      if (!bytes_match(target.disps[page.grid].disps,snapshots[j].bytes) ||
          !bytes_match(page.original,snapshots[j].bytes)) return false;
    }
    return bytes_match(target.axis_stage,axis_bytes) &&
           bytes_match(target.residual_stage,low_bytes) &&
           bytes_match(original.axis_stage,axis_bytes) &&
           bytes_match(original.residual_stage,low_bytes);
  };
  if (!restored() || !candidate.source_witness.matches(mesh) || !disjoint()) return refuse("restore_or_readers");
  /* Observe all eight channels independently of the payload byte witness.
   * Exhaustion is not an unobserved zero. No epoch is a publication ticket. */
  const auto observe_channels=[&]() {
    const auto &w=mesh.runtime->multires_master_writes;
    return std::array<multires_owner::WriteObservation,8>{
        w.layout.snapshot(),w.grid_mask.snapshot(),w.base_mask.snapshot(),
        w.displacement.snapshot(),w.layer_payload.snapshot(),w.colors.snapshot(),
        w.face_sets.snapshot(),w.visibility.snapshot()};
  };
  const auto prior_channels=observe_channels();
  const auto usable=[](const auto &channels) {
    return std::all_of(channels.begin(),channels.end(),[](const auto &w) {
      return w.usable_private();
    });
  };
  if (!multires_owner::master_generation_probe_enabled() || !usable(prior_channels))
    return refuse("channel_epoch_admission");
  if (publish) {
    if (!live || !restored() || !disjoint() || observe_channels()!=prior_channels) return refuse("publication_admission");
    /* A surface match cannot prove the identity of High/Axis/Low terms.
     * Snapshot the full active proposed layer, including unchanged and
     * implicit pages, before ANY original store. Share the existing bounded
     * diagnostic budget with the old-payload snapshots. No new master. */
    struct ProposedGridWitness {
      int corner_id, level, samples;
      std::vector<unsigned char> bytes;
    };
    std::vector<ProposedGridWitness> proposed_pages;
    std::vector<unsigned char> proposed_axis, proposed_low;
    proposed_pages.reserve(candidate.grids);
    if (!axis_stage_valid(proposed) || !residual_stage_valid(proposed) ||
        MEM_allocN_len(proposed.disps)<size_t(candidate.grids)*sizeof(MDisps)) return false;
    for (int g=0;g<candidate.grids;++g) {
      const auto &grid=proposed.disps[g];
      if (grid.totdisp<0 || (grid.disps &&
          (grid.level!=candidate.level || grid.totdisp!=area))) return false;
      proposed_pages.push_back({mmd.sculpt_corner_ids[g],grid.level,grid.totdisp,{}});
      if (!snapshot(grid.disps,grid.disps?page_bytes:0,proposed_pages.back().bytes))
        return false;
    }
    if (!snapshot(proposed.axis_stage,
                  size_t(proposed.axis_stage_num)*sizeof(MultiresLayerAxisStage),proposed_axis) ||
        !snapshot(proposed.residual_stage,
                  size_t(proposed.residual_stage_num)*sizeof(MultiresLayerResidualStage),proposed_low))
      return false;
    const auto payload_matches=[&](const MultiresSculptLayer &installed) {
      if (installed.sculpt_uid!=candidate.uid || installed.level!=candidate.level ||
          installed.grids_num!=candidate.grids || !installed.disps ||
          !mmd.sculpt_corner_ids || mmd.sculpt_corner_ids_num!=candidate.grids ||
          MEM_allocN_len(mmd.sculpt_corner_ids)<size_t(candidate.grids)*sizeof(int) ||
          MEM_allocN_len(installed.disps)<size_t(candidate.grids)*sizeof(MDisps) ||
          installed.axis_stage_num!=proposed.axis_stage_num ||
          installed.residual_stage_num!=proposed.residual_stage_num ||
          !axis_stage_valid(installed) || !residual_stage_valid(installed)) return false;
      for (int g=0;g<candidate.grids;++g) {
        const auto &grid=installed.disps[g];
        const auto &wanted=proposed_pages[g];
        if (mmd.sculpt_corner_ids[g]!=wanted.corner_id || grid.level!=wanted.level ||
            grid.totdisp!=wanted.samples || !bytes_match(grid.disps,wanted.bytes)) return false;
      }
      return bytes_match(installed.axis_stage,proposed_axis) &&
             bytes_match(installed.residual_stage,proposed_low);
    };
    /* Positive control on the complete proposal and negative control on the
     * actual original. An equal or vacuous witness cannot certify a commit. */
    if (!payload_matches(proposed) || payload_matches(*live)) return refuse("publication_payload_controls");
    const SymmetryPublicationPayloadWitness payload_witness(payload_matches);
    exchange.old_axis_count = original.axis_stage_num;
    exchange.old_low_count = original.residual_stage_num;
    exchange.next_axis_count = proposed.axis_stage_num;
    exchange.next_low_count = proposed.residual_stage_num;
    std::printf("[BSE_SYMMETRY_PUBLICATION_PREPARED] master_stores=0 authority=0\n");
    std::fflush(stdout);
    /* Publication starts from the original owner without executing any of
     * the reversible diagnostic stores below. The callback may retire the
     * view. Do not inspect borrowed CCG or master slots after it returns. */
    return (*publish)(exchange, baseline.positions, baseline.normals,
                      expected.positions, expected.normals, payload_witness);
  }
  /* Revoke observations before any real writable acquisition. Cache
   * invalidation is deliberately conservative; no rollback of epochs. */
  if (live) {
    mesh.runtime->multires_master_writes.before_layer_payload_write();
    payload_index_invalidate(live);
    weight_hot_delta_cache_invalidate(live);
  }
  const auto admitted_channels=observe_channels();
  if (!usable(admitted_channels)) return false;
  for (size_t j=0;j<prior_channels.size();++j) {
    if (live && j==4) {
      if (admitted_channels[j].token<=prior_channels[j].token) return false;
    }
    else if (!(admitted_channels[j]==prior_channels[j])) return false;
  }
  /* If original ownership cannot be proven restored, follow STABLE01's
   * disposable rehearsal policy: do not unwind unknown owners or save. */
  const auto restore_verified=[&]() {
    if (restored()) return true;
    if (live) {
      std::fprintf(stderr,"[BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL] authority=0\n");
      std::fflush(stderr);
      std::abort();
    }
    return false;
  };
  /* Original stores must participate in the same R03 exclusion as
   * ORIGINAL_PUBLISH. No graph evaluation, binding or task dispatch is
   * permitted inside this short, no-fail callback. Private slots need no
   * original-master store reservation. */
  const auto under_store_boundary = [&](auto run) {
    if (!live) return run();
    if (!symmetry_original_boundary_current(object,boundary)) return false;
    /* T1539 owns the outer reservation; census exclusion is a reader veto. */
    auto checked_run=[&]() noexcept {
      return symmetry_original_boundary_current(object,boundary) && run();
    };
    using Run = decltype(checked_run);
    return subdiv::displacement_store_disjoint_fixture_stack(
        mesh, mmd, *live, observed.generation,
        [](void *data) noexcept { return (*static_cast<Run *>(data))(); }, &checked_run);
  };
  using multires_transaction::RehearsalResult;
  using multires_transaction::rehearse_steps;
  const auto fatal_rehearsal=[]() noexcept {
    std::fprintf(stderr,"[BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL] authority=0\n");
    std::fflush(stderr);
    std::abort();
  };
  const auto admitted_restore=[&](RehearsalResult result) {
    if (result==RehearsalResult::Fatal) {
      /* A failed binding check means the helper deliberately did not
       * touch an unknown slot. Never destroy ambiguous alternate owners. */
      std::fprintf(stderr,"[BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL] authority=0\n");
      std::fflush(stderr);
      std::abort();
    }
    return result!=RehearsalResult::Refused && restore_verified();
  };
  /* Real exception unwinding at each simulated group boundary; no
   * evaluator may read an intermediate state. */
  for (int stop=1;stop<=3;++stop) {
    /* Each fault attempt is a separate admission against the restored
     * owner. Observe readers and channel tokens before exchanging the
     * slots, never while a prefix of stores is installed. */
    if (!disjoint() || observe_channels()!=admitted_channels) return false;
    RehearsalResult result=RehearsalResult::Refused;
    if (!under_store_boundary([&]() noexcept {
          if (observe_channels()!=admitted_channels) return false;
          result=rehearse_steps(stop,ready,step,[]() -> bool { throw 1; });
          if (result==RehearsalResult::Fatal) fatal_rehearsal();
          return result!=RehearsalResult::Refused;
        }) || !admitted_restore(result) || result!=RehearsalResult::RolledBack)
      return false;
  }
  if (!disjoint() || observe_channels()!=admitted_channels) return false;
  /* Record the actual installed descriptor in guarded temporary storage,
   * without creating an evaluator while original slots are exchanged.
   * After reversal the exchange owns its replacement pages; unchanged
   * pages remain borrowed under the caller's existing diagnostic gate.
   * The independent numeric oracle runs only after the master is restored.
   * This is a descriptor copy, not a second dense geometry owner. */
  const auto free_directory=[](MDisps *p) { MEM_SAFE_DELETE(p); };
  std::unique_ptr<MDisps,decltype(free_directory)> installed_directory(
      live ? MEM_new_array<MDisps>(candidate.grids,"symmetry installed witness") : nullptr,
      free_directory);
  if (live && !installed_directory) return false;
  MultiresSculptLayer installed_descriptor{};
  const auto capture_installed_descriptor=[&]() {
    if (!ready() || target.disps!=original.disps ||
        target.axis_stage!=proposed.axis_stage || target.residual_stage!=proposed.residual_stage ||
        target.axis_stage_num!=proposed.axis_stage_num ||
        target.residual_stage_num!=proposed.residual_stage_num ||
        !axis_stage_valid(target) || !residual_stage_valid(target)) return false;
    for (int g=0;g<candidate.grids;++g) {
      const auto &actual=target.disps[g], &wanted=proposed.disps[g];
      if (actual.disps!=wanted.disps || actual.hidden!=wanted.hidden ||
          actual.totdisp!=wanted.totdisp || actual.level!=wanted.level) return false;
    }
    installed_descriptor=target;
    std::copy_n(target.disps,candidate.grids,installed_directory.get());
    installed_descriptor.disps=installed_directory.get();
    return true;
  };
  if (!disjoint() || observe_channels()!=admitted_channels) return false;
  Surface actual;
  RehearsalResult result=RehearsalResult::Refused;
  if (!under_store_boundary([&]() noexcept {
        if (observe_channels()!=admitted_channels) return false;
        result=rehearse_steps(3,ready,step,[&]() {
          if (live) return capture_installed_descriptor();
          return axis_stage_valid(target) && residual_stage_valid(target) &&
                 capture(target,actual) && equal_surface(actual,expected);
        });
        if (result==RehearsalResult::Fatal) fatal_rehearsal();
        return result!=RehearsalResult::Refused;
      }) || !admitted_restore(result)) return false;
  const bool forward=result==RehearsalResult::Verified &&
      (!live || (capture(installed_descriptor,actual) && equal_surface(actual,expected)));
  if (live && forward) {
    std::printf("[BSE_SYMMETRY_ORIGINAL_FORWARD] result=DETACHED_INSTALLED_DESCRIPTOR master_restored=1 authority=0\n");
    std::fflush(stdout);
  }
  Surface reverse;
  if (live) {
    payload_index_invalidate(live);
    weight_hot_delta_cache_invalidate(live);
  }
  if (!forward || !capture(target,reverse) || !equal_surface(reverse,baseline) ||
      (!live && !candidate.source_witness.matches(mesh)) ||
      !live_surface_unchanged() || !disjoint()) return false;
  if (!restore_verified() || retired_captures!=4 ||
      observe_channels()!=admitted_channels) return false;

  /* D7E preparation: replay ChannelPlan on private slots or on the
   * already admitted disposable ORIGINAL_RESTORE owner. These local
   * revisions are not PBVH notifications, a commit or a Blender Undo
   * step. Pre-seal both directions before installing any payload. */
  {
    using namespace multires_changes;
    Revisions local_revisions;
    constexpr uint64_t local_epoch=1;
    constexpr auto writes=bit(Channel::Positions);
    const auto charge=[&](multires_transaction::ChannelPlan &plan) {
      return plan.reserve(Channel::Positions,pages.size(),page_bytes) &&
          plan.reserve(Channel::Positions,pages.size(),page_bytes) &&
          plan.reserve(Channel::Positions,size_t(proposed.axis_stage_num),sizeof(MultiresLayerAxisStage)) &&
          plan.reserve(Channel::Positions,size_t(proposed.residual_stage_num),sizeof(MultiresLayerResidualStage)) &&
          plan.reserve(Channel::Positions,size_t(original.axis_stage_num),sizeof(MultiresLayerAxisStage)) &&
          plan.reserve(Channel::Positions,size_t(original.residual_stage_num),sizeof(MultiresLayerResidualStage)) &&
          plan.prepared(Channel::Positions,ready());
    };
    const auto proposed_installed=[&]() {
      if (!ready() || target.axis_stage!=proposed.axis_stage ||
          target.residual_stage!=proposed.residual_stage ||
          target.axis_stage_num!=proposed.axis_stage_num ||
          target.residual_stage_num!=proposed.residual_stage_num) return false;
      for (const auto &page:candidate.high.pages)
        if (target.disps[page.grid].disps!=proposed.disps[page.grid].disps) return false;
      return axis_stage_valid(target) && residual_stage_valid(target);
    };
    /* Stale dependency after seal must fail before any callback/store. */
    multires_transaction::ChannelPlan stale(snapshot_budget,local_epoch,local_revisions,writes,all_channels);
    if (!charge(stale) || !stale.seal(local_epoch,local_revisions,restored())) return false;
    Revisions wrong=local_revisions;
    if (!wrong.notify(bit(Channel::Masks))) return false;
    bool called=false;
    if (stale.publish(local_epoch,wrong,[&]() noexcept {called=true;}) ||
        called || !restored()) return false;
    const auto fatal_plan=[]() {
      std::fprintf(stderr,"[BSE_SYMMETRY_ORIGINAL_RESTORE_FATAL] authority=0\n");
      std::fflush(stderr);
      std::abort();
    };
    for (int pair=0;pair<3;++pair) {
      /* Refresh admission while the original is intact. Do not query
       * the reader census or call a graph/cache consumer mid-exchange. */
      if (!restored() || !disjoint() || observe_channels()!=admitted_channels)
        return false;
      Revisions forward_revision=local_revisions;
      if (!forward_revision.notify(writes)) return false;
      Revisions restored_revision=forward_revision;
      if (!restored_revision.notify(writes)) return false;
      multires_transaction::ChannelPlan install(snapshot_budget,local_epoch,local_revisions,writes,all_channels);
      multires_transaction::ChannelPlan reverse_plan(snapshot_budget,local_epoch,forward_revision,writes,all_channels);
      if (!charge(install) || !charge(reverse_plan) ||
          !install.seal(local_epoch,local_revisions,restored()) ||
          !reverse_plan.seal(local_epoch,forward_revision,restored()))
        return false;
      using multires_transaction::PairedExchangeResult;
      bool fault_exercised = false;
      PairedExchangeResult result=PairedExchangeResult::Refused;
      if (!under_store_boundary([&]() noexcept {
        if (observe_channels()!=admitted_channels) return false;
        result = multires_transaction::verify_and_restore(
          install,
          reverse_plan,
          local_epoch,
          local_revisions,
          ready,
          [&]() noexcept {
            for (int j = 1; j <= 3; ++j) step(j);
          },
          [&]() {
            if (!proposed_installed() || !live_surface_unchanged()) return false;
            if (pair == 0) return true;
            /* Both injected failures start from independently checked
             * installed slots. Keep this verifier free of allocations. */
            fault_exercised = true;
            if (pair == 1) return false;
            throw std::bad_alloc();
          },
          [&]() noexcept {
            for (int j = 3; j >= 1; --j) step(j);
          });
        if (result == PairedExchangeResult::Unsafe) fatal_plan();
        return result!=PairedExchangeResult::Refused;
      })) return false;
      if (result == PairedExchangeResult::Unsafe) fatal_plan();
      if (result == PairedExchangeResult::Refused) return false;
      const auto expected_result = pair == 0 ? PairedExchangeResult::VerifiedAndRestored :
                                               PairedExchangeResult::FailedAndRestored;
      if (!restore_verified()) return false;
      if (local_revisions.exhausted || local_revisions.channel!=restored_revision.channel ||
          result != expected_result || fault_exercised != (pair != 0) || !disjoint() ||
          observe_channels()!=admitted_channels)
        return false;
    }
    for (size_t j=0;j<channel_count;++j)
      if (local_revisions.channel[j]!=(j==size_t(Channel::Positions)?6u:0u)) return false;
    if (!restored() || (!live && !candidate.source_witness.matches(mesh)) ||
        observe_channels()!=admitted_channels) return false;
    if (live) {
      payload_index_invalidate(live);
      weight_hot_delta_cache_invalidate(live);
      std::printf("[BSE_SYMMETRY_ORIGINAL_PLAN] result=RESTORED exchanges=6 "
                  "position_revisions=6 protected=5 stale_refused=1 verify_false=1 alloc_exception=1 "
                  "master_stores=1 live_commit=0 authority=0\n");
    }
    else {
      std::printf("[BSE_SYMMETRY_PRIVATE_PLAN] result=RESTORED exchanges=6 "
                  "position_revisions=6 protected=5 stale_refused=1 verify_false=1 alloc_exception=1 "
                  "master_stores=0 authority=0\n");
    }
  }
  std::printf("[BSE_SYMMETRY_CHANNEL_EPOCHS] result=UNCHANGED protected=7 "
              "layer_revoked=%d original=%d authority=0\n",int(live!=nullptr),int(live!=nullptr));
  std::printf("[BSE_SYMMETRY_CAPTURE_LIFETIME] result=RETIRED captures=4 "
              "distinct=8 readers=4 ccg=4 authority=0\n");
  std::printf("[BSE_SYMMETRY_RESTORE_BYTES] result=EXACT bytes=%llu pages=%llu "
              "axis=%d low=%d original=%d authority=0\n",
              static_cast<unsigned long long>(snapshot_bytes),
              static_cast<unsigned long long>(snapshots.size()),
              original.axis_stage_num,original.residual_stage_num,int(live!=nullptr));
  std::fflush(stdout);
  exchange.release_binding();
  size_t implicit_pages=0;
  for (const auto &page : candidate.high.pages) implicit_pages+=page.original==nullptr;
  if (implicit_pages) {
    std::printf("[BSE_SYMMETRY_SPARSE_EXCHANGE] result=RESTORED implicit=%llu "
                "null_restored=1 master_stores=%d authority=0\n",
                static_cast<unsigned long long>(implicit_pages),int(live!=nullptr));
    std::fflush(stdout);
  }
  if (live) {
    std::printf("[BSE_SYMMETRY_ORIGINAL_EXCHANGE] result=RESTORED faults=3 "
                "pages=%llu forward_exact=1 reverse_exact=1 normals_exact=1 "
                "original_slots_restored=1 master_stores=1 live_commit=0 authority=0\n",
                static_cast<unsigned long long>(pages.size()));
  }
  else {
    std::printf("[BSE_SYMMETRY_PRIVATE_EXCHANGE] result=RESTORED faults=3 "
                "pages=%llu forward_exact=1 reverse_exact=1 normals_exact=1 "
                "master_stores=0 authority=0\n",static_cast<unsigned long long>(pages.size()));
  }
  std::fflush(stdout);
  return true;
}

bool symmetry_correction_preflight(const Object &object,
                                   const Mesh &mesh,
                                   const MultiresModifierData &mmd,
                                   const float3 &origin,
                                   const float3 &normal,
                                   const float tolerance,
                                   const float source_sign,
                                   const bool respect_mask,
                                   const bool base_surface,
                                   std::string &error)
{
  std::unique_ptr<SymmetryPreparedCandidate> candidate;
  if (!symmetry_correction_prepare(object,mesh,mmd,origin,normal,tolerance,
                                    source_sign,respect_mask,base_surface,error,candidate))
    return false;
  if (candidate) {
    if (!candidate->binding_matches(object,mesh,mmd)) {
      error="Correction symmetry handoff: source binding changed";
      return false;
    }
    std::printf("[BSE_SYMMETRY_CORRECTION_HANDOFF] result=DETACHED_READY "
                "uid=%d level=%d pages=%llu axis=%d low=%d samples=%llu "
                "isolated_others=%llu master_stores=0 authority=0\n",
                candidate->uid,candidate->level,
                static_cast<unsigned long long>(candidate->high.pages.size()),
                candidate->high.axis_count,candidate->next_low_count,
                static_cast<unsigned long long>(candidate->changed_samples),
                static_cast<unsigned long long>(candidate->isolated_other_layers));
    std::fflush(stdout);
  }
  const char *rehearse=std::getenv("BLENDER_MULTIRES_SYMMETRY_CORRECTION_EXCHANGE");
  if (rehearse && std::strcmp(rehearse,"1")==0) {
    try {
      if (!candidate || !symmetry_private_exchange_rehearsal(*candidate,object,mesh,mmd)) {
        error="Correction symmetry private exchange refused";
        return false;
      }
    }
    catch (...) {
      error="Correction symmetry private exchange failed";
      return false;
    }
  }
  /* The candidate is never installed on the original master. */
  return true;
}

/* Called only by the disposable background adapter with a held diagnostic
 * boundary. No permanent publication and no graph or Undo operations. */
bool symmetry_correction_original_rehearsal(Object &object,
                                            Mesh &mesh,
                                            MultiresModifierData &mmd,
                                            const SubdivCCG &ccg,
                                            const float3 &origin,
                                            const float3 &normal,
                                            float tolerance,
                                            float source_sign,
                                            bool respect_mask,
                                            std::string &error,
                                            const multires_journal::UnboundNativeBoundary &boundary,
                                            const SymmetryPublicationProbe *publish)
{
  if (!symmetry_original_boundary_current(object,&boundary)) {
    error="Correction symmetry original boundary refused";
    return false;
  }
  try {
    std::unique_ptr<SymmetryPreparedCandidate> candidate;
    if (!symmetry_correction_prepare(object,mesh,mmd,origin,normal,tolerance,
                                      source_sign,respect_mask,false,error,candidate))
      return false;
    auto *layer=active(mmd);
    if (!candidate || !layer ||
        !symmetry_private_exchange_rehearsal(*candidate,object,mesh,mmd,layer,&ccg,publish,&boundary)) {
      error="Correction symmetry original rehearsal refused";
      return false;
    }
    return true;
  }
  catch (...) {
    error="Correction symmetry original rehearsal failed";
    return false;
  }
}

/* SYM01D: Both legacy routes read the original mask directory. A valid
 * level alone is not proof of an allocated lattice. Validate every
 * descriptor before any interpolation or fully-masked grid scan. */
static bool symmetry_mask_storage_valid(const GridPaintMask *masks, const int grids)
{
  if (!masks) return true;
  if (grids < 0 || MEM_allocN_len(masks) < size_t(grids) * sizeof(GridPaintMask)) {
    return false;
  }
  for (int g = 0; g < grids; g++) {
    const GridPaintMask &mask = masks[g];
    if (!mask.data) continue; /* Sparse implicit zero. */
    if (mask.level < 1 || mask.level > 13) return false;
    const int side = subdiv::grid_size_from_level(mask.level);
    if (MEM_allocN_len(mask.data) < size_t(side) * size_t(side) * sizeof(float)) {
      return false;
    }
  }
  return true;
}

/* Legacy High transfers still retire old allocations after swapping pointers.
 * Reject aliases among all original Multires payload owners, not only the
 * pages changed by this operation. Unlike Separate/corrected publication,
 * older unbound files may be admitted; a present but stale binding is not.
 * This local inventory does not establish reader quiescence. */
static bool symmetry_legacy_ownership_valid(const Mesh &mesh,
                                             const MultiresModifierData &mmd)
try
{
  if (mesh.id.override_library ||
      CustomData_external_test(&mesh.corner_data, CD_MDISPS)) return false;
  multires_layer_residual::SeparateOwnedPages census;
  return separate_collect_owned_pages(mesh, mmd, census, true);
}
catch (...) {
  return false;
}

/* The descriptor check above proves bounds, not numeric validity. A NaN
 * in a sample outside the edited region must not silently become protection
 * or be skipped by an early fully-masked/occupancy test. Explicit ignore
 * mask continues to bypass numeric interpretation, not owner validation. */
static bool symmetry_legacy_mask_values_valid(const GridPaintMask *masks, const int grids)
{
  if (!masks) return true;
  for (int g = 0; g < grids; ++g) {
    const auto &mask = masks[g];
    if (!mask.data) continue;
    const int side = subdiv::grid_size_from_level(mask.level);
    for (int sample = 0; sample < side * side; ++sample) {
      if (!std::isfinite(mask.data[sample])) return false;
    }
  }
  return true;
}

/* A NaN determinant bypasses a plain absolute-value threshold. */
static bool symmetry_tangent_frame_valid(const float3x3 &basis)
{
  const float determinant = math::determinant(basis);
  return std::isfinite(determinant) && std::abs(determinant) >= 1e-10f;
}

LegacySymmetryRetiredPages::~LegacySymmetryRetiredPages()
{
  for (auto *page : pages_) {
    MEM_delete(page);
  }
}

bool LegacySymmetryRetiredPages::reserve(const size_t count)
{
  if (!pages_.empty() || count > pages_.max_size()) return false;
  try {
    pages_.reserve(count);
    return true;
  }
  catch (...) {
    return false;
  }
}

void LegacySymmetryRetiredPages::adopt(float (*&page)[3]) noexcept
{
  if (page) {
    BLI_assert(pages_.size() < pages_.capacity());
    pages_.push_back(page);
    page = nullptr;
  }
}

bool symmetry_legacy_detail_available(const Mesh &mesh, const MultiresModifierData &mmd)
{
  const MultiresSculptLayer *layer = active(mmd);
  return layer && layer->disps && layer->level >= 1 && layer->level <= 13 &&
         layer->level == mmd.totlvl && layer->grids_num == mesh.corners_num &&
         (layer->flag & MULTIRES_SCULPT_LAYER_VISIBLE) && std::isfinite(layer->strength) &&
         std::abs(layer->strength) >= 1e-8f;
}

bool symmetrize_active_detail(Object &object,
                             const float3 &origin,
                             const float3 &normal,
                             const float source_sign,
                             const float tolerance,
                             const bool respect_mask,
                             std::string &error,
                             LegacySymmetryRetiredPages &retired)
{
  const bool trace = []() {
    const char *value = BLI_getenv("BLENDER_LAYER_RESP_TRACE");
    return value != nullptr && value[0] != '\0' && value[0] != '0';
  }();
  const double total_start = trace ? BLI_time_now_seconds() : 0.0;
  double topology_ms = 0.0;
  double occupancy_ms = 0.0;
  double evaluator_ms = 0.0;
  double solve_ms = 0.0;
  double publish_ms = 0.0;
  const auto finite = [](const float3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
  Mesh *mesh = BKE_mesh_from_object(&object);
  auto *mmd = reinterpret_cast<MultiresModifierData *>(BKE_modifiers_findby_type(&object, eModifierType_Multires));
  auto fail = [&](const char *message) { error = message; return false; };
  if (!mesh || !mmd || mesh->key || mesh->id.us > 1 || mesh->id.lib || object.id.lib ||
      !symmetry_legacy_detail_available(*mesh, *mmd))
  {
    return fail("Select a visible, non-zero-strength Multires detail layer; no shared mesh or shape keys");
  }
  MultiresSculptLayer *layer = active(*mmd);
  /* The legacy tangent transfer cannot rebind the Axis/Low corrections.
   * Refuse the entire stack, including malformed nonempty descriptors, before
   * reading payloads or constructing evaluators. Never silently drop Low. */
  if (correction_stage_present(*mmd)) {
    return fail("Multires symmetry requires an Axis/Low-aware transfer; corrected layers unchanged");
  }
  if (!std::isfinite(tolerance) || tolerance <= 0 ||
      (source_sign != 1.0f && source_sign != -1.0f) ||
      !finite(origin) || !finite(normal) ||
      std::abs(math::length(normal) - 1.0f) > 1e-4f)
  {
    return fail("Invalid symmetry plane or correspondence distance");
  }
  if (!compatible(*mmd, *mesh)) {
    return fail("Incompatible Multires layer stack");
  }
  if (object.id.override_library || !symmetry_legacy_ownership_valid(*mesh, *mmd)) {
    return fail("Multires symmetry: invalid or aliased original payload ownership");
  }
  const int side = subdiv::grid_size_from_level(layer->level), area = side * side;
  if (MEM_allocN_len(layer->disps) < size_t(layer->grids_num) * sizeof(MDisps)) {
    return fail("Truncated active layer directory");
  }
  for (const MDisps &grid : Span(layer->disps, layer->grids_num)) {
    if (grid.disps && (grid.level != layer->level || grid.totdisp != area ||
                       MEM_allocN_len(grid.disps) < size_t(area) * sizeof(float[3]))) {
      return fail("Incompatible layer grid metadata");
    }
  }
  /* Older files can contain allocated zero grids. Pointer presence alone therefore makes a
   * localized layer look dense and causes hundreds of millions of unnecessary limit-surface
   * evaluations. Build an exact transient occupancy map first; scanning floats is far cheaper
   * than evaluating frames and does not approximate or discard any detail. */
  const double occupancy_start = trace ? BLI_time_now_seconds() : 0.0;
  Array<bool> occupied_grid(layer->grids_num, false);
  threading::parallel_for(IndexRange(layer->grids_num), 256, [&](const IndexRange range) {
    for (const int g : range) {
      const MDisps &grid = layer->disps[g];
      if (!grid.disps) {
        continue;
      }
      for (const int i : IndexRange(area)) {
        const float3 value(grid.disps[i]);
        if (value.x != 0.0f || value.y != 0.0f || value.z != 0.0f) {
          occupied_grid[g] = true;
          break;
        }
      }
    }
  });
  int occupied_grids = 0;
  for (const bool occupied : occupied_grid) {
    occupied_grids += int(occupied);
  }
  if (trace) {
    occupancy_ms = (BLI_time_now_seconds() - occupancy_start) * 1000.0;
  }
  if (occupied_grids == 0) {
    return fail("Active layer has no detail to symmetrize");
  }
  const auto reflect = [&](const float3 &p) {
    return p - 2.0f * normal * math::dot(p - origin, normal);
  };
  const auto reflect_vector = [&](const float3 &v) {
    return v - 2.0f * normal * math::dot(v, normal);
  };
  const Span<float3> positions = mesh->vert_positions();
  for (const float3 &p : positions) { if (!finite(p)) return fail("Non-finite cage coordinate"); }
  Array<int> vertex_map(positions.size(), -1);
  const OffsetIndices faces = mesh->faces();
  const Span<int> verts = mesh->corner_verts();
  Array<int> corner_map(mesh->corners_num, -1);
  const double topology_start = trace ? BLI_time_now_seconds() : 0.0;
  if (!build_topological_mirror_map(
          *mesh, origin, normal, tolerance, vertex_map, corner_map, error)) return false;
  if (trace) {
    topology_ms = (BLI_time_now_seconds() - topology_start) * 1000.0;
  }
  const GridPaintMask *masks = respect_mask ? static_cast<const GridPaintMask *>(
      CustomData_get_layer(&mesh->corner_data, CD_GRID_PAINT_MASK)) : nullptr;
  if (!symmetry_mask_storage_valid(masks, mesh->corners_num)) {
    return fail("Invalid Multires mask storage");
  }
  if (!symmetry_legacy_mask_values_valid(masks, mesh->corners_num)) {
    return fail("Non-finite Multires grid mask; no changes applied");
  }
  if (respect_mask) {
    const VArray<float> point_masks = mesh->attributes().lookup_or_default<float>(
        ".sculpt_mask", AttrDomain::Point, 0.0f).varray;
    for (const int i : positions.index_range()) {
      if (!std::isfinite(point_masks[i]) || (!masks && point_masks[i] > 0))
        return fail("Commit a valid current point mask before detail transfer");
    }
  }
  auto mask_at = [&](int grid, float u, float v) {
    if (!masks || !masks[grid].data) return 0.0f;
    const GridPaintMask &mask = masks[grid];
    if (mask.level < 1 || mask.level > 13) return 1.0f;
    const int n = subdiv::grid_size_from_level(mask.level);
    const float x = u * (n - 1), y = v * (n - 1);
    const int x0 = int(x), y0 = int(y), x1 = std::min(x0 + 1, n - 1), y1 = std::min(y0 + 1, n - 1);
    const float a = math::interpolate(mask.data[y0*n+x0], mask.data[y0*n+x1], x-x0);
    const float b = math::interpolate(mask.data[y1*n+x0], mask.data[y1*n+x1], x-x0);
    const float value = math::interpolate(a, b, y-y0);
    return std::isfinite(value) ? std::clamp(value, 0.0f, 1.0f) : 1.0f;
  };
  /* Only the coarse CCG is materialized; limit derivatives remain queryable at any UV. */
  const double evaluator_start = trace ? BLI_time_now_seconds() : 0.0;
  Mesh *cage = BKE_mesh_copy_for_eval(*mesh);
  struct CageOwner { Mesh *value; ~CageOwner() { BKE_id_free(nullptr, value); } } cage_owner{cage};
  if (!base_deltas_apply(*mmd, cage->vert_positions_for_write())) return fail("Incompatible L0 layer offsets");
  cage->tag_positions_changed();
  subdiv::Settings settings;
  BKE_multires_subdiv_settings_init(&settings, mmd);
  subdiv::Subdiv *subdiv = subdiv::new_from_mesh(&settings, cage);
  if (!subdiv) return fail("Cannot create limit-surface evaluator");
  if (!subdiv::eval_begin_from_mesh(subdiv, cage, subdiv::SUBDIV_EVALUATOR_TYPE_CPU)) {
    subdiv::free(subdiv);
    return fail("Cannot initialize limit-surface evaluator");
  }
  SubdivToCCGSettings ccg_settings{};
  ccg_settings.resolution = 3;
  std::unique_ptr<SubdivCCG> ccg = BKE_subdiv_to_ccg(*subdiv, ccg_settings, *cage, nullptr);
  if (!ccg) return fail("Cannot create coarse surface evaluator");
  MultiresReshapeContext context{};
  if (!multires_reshape_context_create_from_ccg_evaluation(&context, ccg.get(), cage, layer->level)) {
    multires_reshape_context_free(&context);
    return fail("Cannot initialize grid correspondence evaluator");
  }
  if (trace) {
    evaluator_ms = (BLI_time_now_seconds() - evaluator_start) * 1000.0;
  }
  struct ContextOwner { MultiresReshapeContext *value; ~ContextOwner() { multires_reshape_context_free(value); } } context_owner{&context};
  struct Payload {
    float (*data)[3] = nullptr;
    ~Payload() { if (data) MEM_delete(data); }
  };
  std::unique_ptr<Payload[]> staged(new Payload[layer->grids_num]);
  Array<int> changed_per_grid(layer->grids_num, 0);
  Array<int> failure_per_grid(layer->grids_num, 0);
  Array<bool> fully_masked_grid(layer->grids_num, false);
  if (respect_mask && masks) {
    threading::parallel_for(IndexRange(layer->grids_num), 256, [&](const IndexRange range) {
      for (const int g : range) {
        if (!masks[g].data || masks[g].level < 1 || masks[g].level > 13) {
          continue;
        }
        const int mask_side = subdiv::grid_size_from_level(masks[g].level);
        bool fully_masked = true;
        for (int i = 0; i < mask_side * mask_side && fully_masked; i++) {
          fully_masked = masks[g].data[i] >= 1.0f;
        }
        fully_masked_grid[g] = fully_masked;
      }
    });
  }
  int reciprocal_pairs = 0;
  int active_pairs = 0;
  int self_grids = 0;
  for (const int g : IndexRange(layer->grids_num)) {
    const int source_grid = corner_map[g];
    if (source_grid < g) {
      continue;
    }
    reciprocal_pairs++;
    self_grids += int(source_grid == g);
    if ((occupied_grid[g] || occupied_grid[source_grid]) &&
        !(fully_masked_grid[g] && fully_masked_grid[source_grid]))
    {
      active_pairs++;
    }
  }
  const float inv = 1.0f / (side - 1);
  const double solve_start = trace ? BLI_time_now_seconds() : 0.0;
  threading::parallel_for(IndexRange(layer->grids_num), 1, [&](const IndexRange range) {
    for (const int g : range) {
      const int source_grid = corner_map[g];
      /* A reciprocal pair is owned by its lowest grid index. This avoids evaluating the target
       * side again after it was already evaluated as the source of its mirror partner. */
      if (source_grid < g) {
        continue;
      }
      const MDisps &a = layer->disps[g];
      const MDisps &b = layer->disps[source_grid];
      if ((!occupied_grid[g] && !occupied_grid[source_grid]) ||
          (fully_masked_grid[g] && fully_masked_grid[source_grid]))
      {
        continue;
      }

      const auto apply_destination = [&](const int destination_grid,
                                         const int destination_index,
                                         const float u,
                                         const float v,
                                         const float3x3 &target_basis,
                                         const MDisps &destination,
                                         const int source_index,
                                         const float3x3 &source_basis,
                                         const MDisps &source) {
        if (fully_masked_grid[destination_grid]) {
          return;
        }
        const float weight = 1.0f - mask_at(destination_grid, u, v);
        if (weight == 0.0f) {
          return;
        }
        if (!symmetry_tangent_frame_valid(target_basis)) {
          failure_per_grid[destination_grid] = 1;
          return;
        }
        float3 desired(0.0f);
        if (source.disps) {
          if (!symmetry_tangent_frame_valid(source_basis)) {
            failure_per_grid[destination_grid] = 2;
            return;
          }
          desired = math::invert(target_basis) *
                    reflect_vector(source_basis * float3(source.disps[source_index]));
        }
        const float3 old = destination.disps ? float3(destination.disps[destination_index]) :
                                               float3(0.0f);
        const float3 value = weight == 1.0f ? desired : math::interpolate(old, desired, weight);
        if (!finite(old) || !finite(desired) || !finite(value)) {
          failure_per_grid[destination_grid] = 3;
          return;
        }
        if (value == old) {
          return;
        }
        if (!staged[destination_grid].data) {
          staged[destination_grid].data = MEM_new_array_zeroed<float[3]>(
              area, "staged mirrored layer");
          if (destination.disps) {
            std::memcpy(staged[destination_grid].data,
                        destination.disps,
                        size_t(area) * sizeof(float3));
          }
        }
        copy_v3_v3(staged[destination_grid].data[destination_index], value);
        changed_per_grid[destination_grid]++;
      };

      /* A grid on the symmetry plane can map to itself. Keep the original one-direction walk
       * for that uncommon case to avoid visiting transposed samples twice. */
      if (source_grid == g) {
        for (int y = 0; y < side && failure_per_grid[g] == 0; y++) {
          for (int x = 0; x < side; x++) {
            const float u = x * inv, v = y * inv;
            float3 p, source_p;
            float3x3 target_basis, source_basis;
            const GridCoord target_coord{g, u, v};
            const GridCoord source_coord{g, v, u};
            multires_reshape_evaluate_base_mesh_limit_at_grid(
                &context, &target_coord, p, target_basis);
            if (!finite(p) || !std::isfinite(math::dot(p - origin, normal))) {
              failure_per_grid[g] = 3;
              break;
            }
            if (math::dot(p - origin, normal) * source_sign >= -1e-7f) {
              continue;
            }
            multires_reshape_evaluate_base_mesh_limit_at_grid(
                &context, &source_coord, source_p, source_basis);
            apply_destination(g,
                              y * side + x,
                              u,
                              v,
                              target_basis,
                              a,
                              x * side + y,
                              source_basis,
                              a);
          }
        }
        continue;
      }

      for (int y = 0;
           y < side && failure_per_grid[g] == 0 && failure_per_grid[source_grid] == 0;
           y++)
      {
        for (int x = 0; x < side; x++) {
          const float u = x * inv, v = y * inv;
          const int a_index = y * side + x;
          const int b_index = x * side + y;
          float3 a_position, b_position;
          float3x3 a_basis, b_basis;
          const GridCoord a_coord{g, u, v};
          const GridCoord b_coord{source_grid, v, u};
          multires_reshape_evaluate_base_mesh_limit_at_grid(
              &context, &a_coord, a_position, a_basis);
          multires_reshape_evaluate_base_mesh_limit_at_grid(
              &context, &b_coord, b_position, b_basis);
          if (!finite(a_position) || !finite(b_position) ||
              !std::isfinite(math::dot(a_position - origin, normal)) ||
              !std::isfinite(math::dot(b_position - origin, normal))) {
            failure_per_grid[g] = 3;
            break;
          }
          if (math::dot(a_position - origin, normal) * source_sign < -1e-7f) {
            apply_destination(
                g, a_index, u, v, a_basis, a, b_index, b_basis, b);
          }
          if (math::dot(b_position - origin, normal) * source_sign < -1e-7f) {
            apply_destination(source_grid,
                              b_index,
                              v,
                              u,
                              b_basis,
                              b,
                              a_index,
                              a_basis,
                              a);
          }
        }
      }
    }
  });
  if (trace) {
    solve_ms = (BLI_time_now_seconds() - solve_start) * 1000.0;
  }
  const double publish_start = trace ? BLI_time_now_seconds() : 0.0;
  int64_t changed = 0;
  size_t retired_count = 0;
  for (const int g : IndexRange(layer->grids_num)) {
    if (failure_per_grid[g] == 1) return fail("Degenerate destination surface frame");
    if (failure_per_grid[g] == 2) return fail("Degenerate source surface frame");
    if (failure_per_grid[g] == 3) return fail("Non-finite layer displacement; nothing transferred");
    changed += changed_per_grid[g];
    if (staged[g].data && layer->disps[g].disps) {
      ++retired_count;
    }
  }
  if (!changed) return fail("No unmasked destination detail to change");
  if (!retired.reserve(retired_count)) return fail("Cannot reserve old layer page escrow");
  /* Candidate preparation is complete. Record the original payload writer
   * before exchanging the staged pages; this is an observation, not a lease. */
  mesh->runtime->multires_master_writes.before_layer_payload_write();
  weight_hot_delta_cache_invalidate(layer);
  payload_index_invalidate(layer);
  for (const int g : IndexRange(layer->grids_num)) {
    if (!staged[g].data) continue;
    std::swap(staged[g].data, layer->disps[g].disps);
    retired.adopt(staged[g].data);
    layer->disps[g].level = layer->level;
    layer->disps[g].totdisp = area;
  }
  if (trace) {
    publish_ms = (BLI_time_now_seconds() - publish_start) * 1000.0;
    const int64_t pair_samples = int64_t(active_pairs) * int64_t(area);
    std::printf(
        "[SYMMETRY_DETAIL_PROFILE] grids=%d occupied=%d pairs=%d active_pairs=%d self=%d area=%d "
        "pair_samples=%lld changed=%lld occupancy=%.3fms topology=%.3fms evaluator=%.3fms solve=%.3fms "
        "publish=%.3fms total=%.3fms\n",
        layer->grids_num,
        occupied_grids,
        reciprocal_pairs,
        active_pairs,
        self_grids,
        area,
        static_cast<long long>(pair_samples),
        static_cast<long long>(changed),
        occupancy_ms,
        topology_ms,
        evaluator_ms,
        solve_ms,
        publish_ms,
        (BLI_time_now_seconds() - total_start) * 1000.0);
    std::fflush(stdout);
  }
  return true;
}

/* Base transfer stages cage, native surface and tangent rebasing of retained detail. */
bool symmetrize_multires_base(Object &object,
                             const float3 &origin,
                             const float3 &normal,
                             const float source_sign,
                             const float tolerance,
                             const bool respect_mask,
                             std::string &error,
                             LegacySymmetryRetiredPages &retired)
{
  auto fail = [&](const char *message) { error = message; return false; };
  const auto finite = [](const float3 &v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); };
  Mesh *mesh = BKE_mesh_from_object(&object);
  auto *mmd = reinterpret_cast<MultiresModifierData *>(BKE_modifiers_findby_type(&object, eModifierType_Multires));
  if (!mesh || !mmd || mesh->key || mesh->id.us > 1 || mesh->id.lib || object.id.lib || mmd->totlvl < 1 || mmd->totlvl > 13 ||
      mmd->sculpt_displacement_enabled || mmd->sculpt_shrinkwrap_enabled) {
    return fail("Base preview requires subdivided Multires without shared data, shape keys or live displacement/shrinkwrap");
  }
  if (correction_stage_present(*mmd)) {
    return fail("Multires base symmetry requires an Axis/Low-aware rebase; corrected layers unchanged");
  }
  if (!finite(origin) || !finite(normal) || std::abs(math::length(normal)-1.0f)>1e-4f ||
      (source_sign != 1.0f && source_sign != -1.0f) ||
      !std::isfinite(tolerance) || tolerance <= 0) return fail("Invalid symmetry plane");
  if (!compatible(*mmd, *mesh)) return fail("Incompatible Multires layer stack");
  if (object.id.override_library || !symmetry_legacy_ownership_valid(*mesh, *mmd)) {
    return fail("Multires symmetry: invalid or aliased original payload ownership");
  }
  const int level=mmd->totlvl, side=subdiv::grid_size_from_level(level), area=side*side;
  const MDisps *native=static_cast<const MDisps *>(CustomData_get_layer(&mesh->corner_data,CD_MDISPS));
  if (!native) return fail("Native Multires grids are missing");
  std::vector<MDisps *> payloads;
  payloads.push_back(const_cast<MDisps *>(native)); /* Read only until publication. */
  for (MultiresSculptLayer &layer : mmd->sculpt_layers) {
    if (layer.base_deltas) {
      if (layer.base_verts_num != mesh->verts_num ||
          MEM_allocN_len(layer.base_deltas)<size_t(mesh->verts_num)*sizeof(float[3]))
        return fail("Incompatible L0 layer vertex count");
      for (int i=0;i<layer.base_verts_num;i++) {
        if (float3(layer.base_deltas[i]) != float3(0.0f)) {
          return fail("Base preview: non-zero L0 layer offsets require a separate rebase; no changes applied");
        }
      }
    }
    if (!layer.disps) continue;
    if (layer.level != level || layer.grids_num != mesh->corners_num) return fail("Incompatible retained layer grids");
    payloads.push_back(layer.disps);
  }
  for (const MDisps *payload : payloads) {
    if (MEM_allocN_len(payload)<size_t(mesh->corners_num)*sizeof(MDisps))
      return fail("Truncated base/layer directory");
    for (int g=0;g<mesh->corners_num;g++) {
      if (payload[g].disps && (payload[g].level!=level || payload[g].totdisp!=area ||
          MEM_allocN_len(payload[g].disps)<size_t(area)*sizeof(float[3]))) return fail("Incompatible base/layer grid metadata");
    }
  }
  const auto reflect = [&](const float3 &p) { return p-2.0f*normal*math::dot(p-origin,normal); };
  const Span<float3> positions=mesh->vert_positions();
  for (const float3 &p : positions) { if (!finite(p)) return fail("Non-finite cage coordinate"); }
  Array<int> vertex_map(positions.size(), -1);
  const OffsetIndices faces = mesh->faces();
  const Span<int> verts = mesh->corner_verts();
  Array<int> corner_map(mesh->corners_num, -1);
  if (!build_topological_mirror_map(
          *mesh, origin, normal, tolerance, vertex_map, corner_map, error)) return false;

  const GridPaintMask *masks=respect_mask ? static_cast<const GridPaintMask *>(CustomData_get_layer(&mesh->corner_data,CD_GRID_PAINT_MASK)) : nullptr;
  if (!symmetry_mask_storage_valid(masks, mesh->corners_num)) {
    return fail("Invalid Multires mask storage");
  }
  if (!symmetry_legacy_mask_values_valid(masks, mesh->corners_num)) {
    return fail("Non-finite Multires grid mask; no changes applied");
  }
  const VArray<float> point_masks=mesh->attributes().lookup_or_default<float>(".sculpt_mask",AttrDomain::Point,0.0f).varray;
  const auto mask_at = [&](int g,float u,float v) {
    if (!masks || !masks[g].data) return 0.0f;
    if (masks[g].level<1 || masks[g].level>13) return 1.0f;
    const int n=subdiv::grid_size_from_level(masks[g].level);
    const float x=u*(n-1), y=v*(n-1);const int x0=int(x),y0=int(y),x1=std::min(x0+1,n-1),y1=std::min(y0+1,n-1);
    const float value=math::interpolate(math::interpolate(masks[g].data[y0*n+x0],masks[g].data[y0*n+x1],x-x0),math::interpolate(masks[g].data[y1*n+x0],masks[g].data[y1*n+x1],x-x0),y-y0);
    return std::isfinite(value) ? std::clamp(value,0.0f,1.0f):1.0f;
  };
  Array<float> vertex_mask(mesh->verts_num,0.0f);
  if (respect_mask) {
    for (const int i:positions.index_range()) {
      if (!std::isfinite(point_masks[i])) return fail("Non-finite point mask");
      vertex_mask[i]=std::clamp(point_masks[i],0.0f,1.0f);
    }
    for (const int c:verts.index_range()) vertex_mask[verts[c]]=std::max(vertex_mask[verts[c]],mask_at(c,1,1));
  }
  if (respect_mask && !masks) {
    for (const int i:positions.index_range()) {
      if (point_masks[i]>0) return fail("Commit the point mask before transferring the Multires base");
    }
  }
  bool fully_masked=respect_mask;
  if (respect_mask) {
    for (const int i:positions.index_range()) fully_masked &= vertex_mask[i]>=1.0f;
    if (masks) {
      for (int g=0;g<mesh->corners_num && fully_masked;g++) {
        if (!masks[g].data || masks[g].level<1 || masks[g].level>13) { fully_masked=false;break; }
        const int n=subdiv::grid_size_from_level(masks[g].level);
        for(int i=0;i<n*n;i++) fully_masked &= masks[g].data[i]>=1.0f;
      }
    }
    else fully_masked=false;
  }
  if(fully_masked)return fail("Destination base is fully masked; nothing changed");
  Array<float3> new_positions(positions);
  for (const int i:positions.index_range()) {
    const float side_distance = math::dot(positions[i]-origin,normal);
    if (!std::isfinite(side_distance)) return fail("Non-finite cage plane distance");
    if (side_distance*source_sign < -1e-7f && vertex_mask[i] < 1.0f) {
      const float3 mirrored = reflect(positions[vertex_map[i]]);
      new_positions[i] = vertex_mask[i] == 0.0f ?
                             mirrored :
                             math::interpolate(positions[i],mirrored,1.0f-vertex_mask[i]);
      if (!finite(new_positions[i])) return fail("Non-finite cage coordinate");
    }
  }
  bool cage_changed=false;for(const int i:positions.index_range())cage_changed|=positions[i]!=new_positions[i];
  struct Evaluator {
    Mesh *cage=nullptr;
    std::unique_ptr<SubdivCCG> ccg;
    MultiresReshapeContext context{};
    bool initialized=false;
    ~Evaluator() {
      if (initialized) multires_reshape_context_free(&context);
      ccg.reset();if(cage)BKE_id_free(nullptr,cage);
    }
    bool init(Mesh &mesh,MultiresModifierData &mmd,const Span<float3> positions) {
      cage=BKE_mesh_copy_for_eval(mesh);
      cage->vert_positions_for_write().copy_from(positions);cage->tag_positions_changed();
      subdiv::Settings settings;BKE_multires_subdiv_settings_init(&settings,&mmd);
      subdiv::Subdiv *subdiv=subdiv::new_from_mesh(&settings,cage);
      if(!subdiv)return false;
      if(!subdiv::eval_begin_from_mesh(subdiv,cage,subdiv::SUBDIV_EVALUATOR_TYPE_CPU)){subdiv::free(subdiv);return false;}
      SubdivToCCGSettings ccg_settings{};ccg_settings.resolution=3;
      ccg=BKE_subdiv_to_ccg(*subdiv,ccg_settings,*cage,nullptr);
      if(!ccg)return false;
      initialized=true;
      return multires_reshape_context_create_from_ccg_evaluation(&context,ccg.get(),cage,mmd.totlvl);
    }
    void eval(int grid,float u,float v,float3 &p,float3x3 &basis) {
      const GridCoord coord{grid,u,v};multires_reshape_evaluate_base_mesh_limit_at_grid(&context,&coord,p,basis);
    }
  } old_eval,new_eval;
  if(!old_eval.init(*mesh,*mmd,positions) || !new_eval.init(*mesh,*mmd,new_positions))return fail("Cannot initialize base surface evaluators");
  struct Payload { float(*data)[3]=nullptr;~Payload(){if(data)MEM_delete(data);} };
  const int grids=mesh->corners_num;
  if (grids <= 0 ||
      payloads.size() > std::numeric_limits<size_t>::max() / sizeof(Payload) / size_t(grids))
  {
    return fail("Base symmetry staging dimensions exceed addressable storage");
  }
  const size_t stage_count = payloads.size() * size_t(grids);
  if (stage_count > uint64_t(std::numeric_limits<int64_t>::max()) / uint64_t(area)) {
    return fail("Base symmetry sample count exceeds the supported range");
  }
  std::unique_ptr<Payload[]> staged;
  try {
    staged = std::make_unique<Payload[]>(stage_count);
  }
  catch (const std::bad_alloc &) {
    return fail("Cannot allocate base symmetry staging directory");
  }
  Array<int64_t> changed_per_grid(grids,0);
  Array<int> failure_per_grid(grids,0);
  const float inv=1.0f/(side-1);
  threading::parallel_for(IndexRange(grids),1,[&](const IndexRange range){
   for(const int g:range) {
    /* A protected grid can be skipped only with an unchanged cage. If the
     * cage moved, its old world-space base and retained layer contributions
     * must be re-expressed in the new tangent frame even at mask=1. */
    if(!cage_changed && respect_mask && masks && masks[g].data && masks[g].level>=1 && masks[g].level<=13) {
      const int mask_side=subdiv::grid_size_from_level(masks[g].level);bool fully_masked=true;
      for(int i=0;i<mask_side*mask_side && fully_masked;i++)fully_masked=masks[g].data[i]>=1.0f;
      if(fully_masked)continue;
    }
    for(int y=0;y<side && failure_per_grid[g]==0;y++)for(int x=0;x<side;x++) {
      const float u=x*inv,v=y*inv;const int i=y*side+x;
      float3 old_p,new_p;float3x3 old_t,new_t;
      old_eval.eval(g,u,v,old_p,old_t);new_eval.eval(g,u,v,new_p,new_t);
      if (!finite(old_p) || !finite(new_p) ||
          !std::isfinite(math::dot(old_p-origin,normal))) {
        failure_per_grid[g]=2;break;
      }
      if (!symmetry_tangent_frame_valid(old_t) || !symmetry_tangent_frame_valid(new_t)) {
        failure_per_grid[g]=1;break;
      }
      const float3x3 inverse=math::invert(new_t);
      for (size_t k = 0; k < payloads.size(); ++k) {
        const MDisps &grid=payloads[k][g];
        const float3 old_value=grid.disps?float3(grid.disps[i]):float3(0.0f);
        if(k>0 && (!grid.disps || !cage_changed))continue;
        const float weight = k == 0 ? 1.0f - mask_at(g,u,v) : 0.0f;
        const bool destination = math::dot(old_p-origin,normal)*source_sign < -1e-7f;
        if(k==0 && !cage_changed && (!destination || weight==0.0f))continue;
        if (!finite(old_value)) {failure_per_grid[g]=2;break;}
        float3 value;
        if(k==0) {
          const float3 old_surface=old_p+old_t*old_value;
          float3 desired=old_surface;
          /* At mask=1 the old surface is the target exactly. Do not query
           * or interpolate a reflected source that cannot contribute. */
          if (!finite(old_surface)) {failure_per_grid[g]=2;break;}
          if(destination && weight > 0.0f) {
            const int source_grid=corner_map[g];float3 sp;float3x3 st;
            old_eval.eval(source_grid,v,u,sp,st);
            const MDisps &source=native[source_grid];
            const float3 source_value=source.disps?float3(source.disps[x*side+y]):float3(0.0f);
            if (!finite(sp) || !finite(source_value) || !symmetry_tangent_frame_valid(st)) {
              failure_per_grid[g]=2;break;
            }
            const float3 mirrored = reflect(sp+st*source_value);
            if (!finite(mirrored)) {failure_per_grid[g]=2;break;}
            desired = weight == 1.0f ? mirrored : math::interpolate(old_surface,mirrored,weight);
          }
          value=inverse*(desired-new_p);
        }
        else value=inverse*(old_t*old_value);
        if(!finite(value)){failure_per_grid[g]=2;break;}
        if(value==old_value)continue;
        Payload &stage = staged[k * size_t(grids) + size_t(g)];
        if(!stage.data){stage.data=MEM_new_array_zeroed<float[3]>(area,"staged symmetrized base");if(grid.disps)std::memcpy(stage.data,grid.disps,size_t(area)*sizeof(float3));}
        copy_v3_v3(stage.data[i],value);changed_per_grid[g]++;
      }
    }
   }
  });
  int64_t changed=0;for(int g=0;g<grids;g++){
    if(failure_per_grid[g]==1)return fail("Invalid old or new cage tangent frame");
    if(failure_per_grid[g]==2)return fail("Non-finite rebased displacement; no base changes applied");
    changed+=changed_per_grid[g];
  }

  if(!changed && !cage_changed)return fail("No unmasked base changes");
  size_t retired_count = 0;
  for (size_t k = 0; k < payloads.size(); ++k) {
    for (int g = 0; g < grids; ++g) {
      if (staged[k * size_t(grids) + size_t(g)].data) ++retired_count;
    }
  }
  if (!retired.reserve(retired_count)) return fail("Cannot reserve old base page escrow");
  /* All expensive work and validation have finished. This legacy publication
   * remains separate from the corrected-layer transaction. Observe each
   * participating original writer before acquiring writable displacement. */
  mesh->runtime->multires_master_writes.before_displacement_write();
  MDisps *native_write=static_cast<MDisps *>(CustomData_get_layer_for_write(&mesh->corner_data,CD_MDISPS,grids));
  if(!native_write)return fail("Cannot acquire writable native grids");
  payloads[0]=native_write;
  if (payloads.size()>1) mesh->runtime->multires_master_writes.before_layer_payload_write();
  for (size_t k = 0; k < payloads.size(); ++k) for (int g = 0; g < grids; ++g) {
    Payload &stage = staged[k * size_t(grids) + size_t(g)];
    if (!stage.data) continue;
    std::swap(stage.data,payloads[k][g].disps);
    retired.adopt(stage.data);
    payloads[k][g].level=level;payloads[k][g].totdisp=area;
  }
  mesh->vert_positions_for_write().copy_from(new_positions);mesh->tag_positions_changed();
  weight_hot_delta_cache_invalidate();payload_index_invalidate();
  return true;
}
