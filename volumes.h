/**********************************************************************
    volumes.h - smoke and fire: voxel files and particles -> RtVolume

    A node becomes a volume through its user properties (set by
    scripts\GPURender_Smoke.ms):
      gr_volume   = path of a .grv voxel file; #### stands for the frame
      gr_smoke    = 1 on a particle system (Particle Flow source, or any
                    other): its particles render as smoke
    The look, on both: gr_density, gr_color ("r g b"), gr_fire,
    gr_fire_low, gr_fire_high (Kelvin), gr_forward; files: gr_frame_offset;
    particles: gr_radius, gr_grow, gr_voxel, gr_fire_time (frames).
 **********************************************************************/
#ifndef GPURENDER_VOLUMES_H
#define GPURENDER_VOLUMES_H
#include "max.h"
#include "rtbuild.h"

// True if the node was a volume (then it has no other geometry to export).
bool ExportVolumeNode(INode* node, const ObjectState& os, TimeValue t, RtSceneData& out);
#endif
