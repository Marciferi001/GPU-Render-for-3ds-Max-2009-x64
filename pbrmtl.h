/**********************************************************************
    pbrmtl.h - GPU PBR Material (metal/roughness)
 **********************************************************************/
#ifndef GPURENDER_PBRMTL_H
#define GPURENDER_PBRMTL_H

#include "max.h"
#include "iparamm2.h"

#define GPUPBR_CLASS_ID Class_ID(0x3b7a52d1, 0x6c2e1f94)

// Parameter block
enum { pbr_params };
enum
{
    pbr_base_color, pbr_base_map,
    pbr_metallic, pbr_metallic_map,
    pbr_roughness, pbr_roughness_map,
    pbr_normal_map, pbr_normal_strength, pbr_normal_flipgreen,
    pbr_emission_color, pbr_emission_strength, pbr_emission_map,
    pbr_opacity, pbr_opacity_map,
    pbr_transmission, pbr_ior,
    pbr_absorb_color, pbr_absorb_dist,     // absorption inside (water, tinted glass)
    pbr_transl, pbr_transl_color,          // translucency (leaves, paper, curtains)
    pbr_transl_map,
    pbr_aniso, pbr_aniso_rot,              // anisotropy (brushed metal)
    pbr_sheen,                             // soft rim (velvet, cloth)
    pbr_coat, pbr_coat_rough,              // clear coat (car paint, varnish)
    pbr_sss_radius,                        // subsurface scattering distance (wax, skin, marble)
    pbr_dispersion,                        // IOR spread red..blue (diamond, prisms)
    pbr_priority,                          // nesting priority of glass and liquids (0 = off)
    pbr_flakes, pbr_flake_size,            // metal flakes (car paint)
    pbr_film, pbr_film_vary,               // thin film in nanometres (soap bubbles, oil)
    pbr_hair                               // hair shading: 1 soft, 2 realistic
};

// Sub-texmap slots (Material Editor / Track View order)
enum { PBR_MAP_BASE, PBR_MAP_METAL, PBR_MAP_ROUGH, PBR_MAP_NORMAL, PBR_MAP_EMISSION, PBR_MAP_OPACITY, PBR_MAP_TRANSL, PBR_NUM_MAPS };

ClassDesc2* GetPbrMtlDesc();

#endif
