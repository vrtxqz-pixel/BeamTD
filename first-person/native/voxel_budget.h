// Levels too big to hold unpacked. On phones with 4 GB or more (MemTier 3) the engine unpacks every
// shape's voxels at load (1 byte per cell, expandShapeVoxels) and keeps a physics map of the same
// size (buildAllVoxelSurfaces), and the GPU holds a volume of every shape with its LODs: about
// kBytesPerCell bytes per voxel cell of the level. Below 4 GB (MemTier 0-2) the engine keeps the
// voxels compressed (each shape's RLE), unpacks a shape while it is used (VoxelScope,
// tdExpandVoxels: every reader of voxels does) and VoxelStore::sweep packs the least recently used
// ones again above its budget - the world is the same, only memory differs.
//
// A level that does not fit kShare of the phone's RAM (New York mini MODERN as PC builds it: three
// stacked copies of its terrain, 948 M cells, 3.0 GB) is loaded that way whatever the tier, so the
// map is built as its files describe it and the engine copes. While such a level loads, the shim
// sweeps every kSweepEvery shapes, so the unpacked voxels never pile up beyond the budget.
#pragma once
#include <stddef.h>
#include <stdint.h>

#include "car.h"

namespace vbud {

const double kBytesPerCell = 3.15;           // unpacked voxel + physics map + GPU volume with LODs
const int kShare = 5;                        // a level may take a fifth of the phone's RAM
const long long kStoreBudget = 256ll << 20;  // MemTier::voxelBudgetBytes at tier 2 (phones of 2.5-4 GB)
const int kSweepEvery = 16;                  // shapes between sweeps while a level loads

// Voxel cells of every shape (ShapeInstance dims +0x1c, both ABIs).
inline long long cells(const void* scene) {
    car::Span s = car::span(scene, car::kSdShapes);
    const size_t n = s.n(car::kShapeSz);
    long long total = 0;
    for (size_t i = 0; i < n; ++i) {
        const int* d = (const int*)(s.b + i * car::kShapeSz + car::kShDims);
        if (d[0] > 0 && d[1] > 0 && d[2] > 0) total += (long long)d[0] * d[1] * d[2];
    }
    return total;
}

// Whether a level of `cells` voxel cells is loaded with compressed voxels on a phone with
// `totalMB` MB of RAM (0 or less: unknown, left to the engine's tier).
inline bool pack(long long cells, int totalMB) {
    return totalMB > 0 && (double)cells * kBytesPerCell > (double)totalMB * 1048576.0 / kShare;
}

// The VoxelStore budget while a level is packed: the tier's own when it has one, else kStoreBudget.
inline long long budget(long long tierBudget) { return tierBudget > 0 && tierBudget < kStoreBudget ? tierBudget : kStoreBudget; }

}  // namespace vbud
