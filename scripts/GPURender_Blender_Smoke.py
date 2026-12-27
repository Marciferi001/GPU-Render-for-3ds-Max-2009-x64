# GPU Render: exports smoke and fire from Blender for 3ds Max.
#
# Works with a smoke simulation (the fluid Domain, baked to an OpenVDB cache)
# and with Volume objects (a .vdb file or sequence). Writes one .grv file per
# frame, which scripts\GPURender_Smoke.ms places in Max.
#
# Use: open this file in Blender's Text Editor and press Run Script. A panel
# "GPU Render" appears in the 3D view's sidebar (N key). Select the Domain or
# the Volume object, choose a folder and press Export.
# Without the window: blender -b file.blend -P GPURender_Blender_Smoke.py -- "Domain" "C:\out\smoke" 1 100
import os
import struct
import sys

import bpy
import numpy as np
from bpy.props import FloatProperty, IntProperty, PointerProperty, StringProperty

try:
    import openvdb as vdb          # Blender 4.4 and newer
except ImportError:
    import pyopenvdb as vdb


def read_grids(path):
    """Density and heat (flame, else temperature) grids of a .vdb file."""
    grids = {g.name: g for g in vdb.readAll(path)[0]}
    density = grids.get("density")
    heat = grids.get("flame") or grids.get("flames") or grids.get("temperature")
    return density, heat


def to_bytes(grid, lo, size, top):
    """The grid's voxels lo .. lo + size as bytes (top = 255), array [z][y][x]."""
    a = np.zeros(size, dtype=np.float32)               # [x][y][z]
    grid.copyToArray(a, ijk=lo)
    a = np.clip(a * (255.0 / max(top, 1e-6)) + 0.5, 0, 255).astype(np.uint8)
    return a.transpose(2, 1, 0)


def write_grv(path, density, heat, to_metres, top_density, top_heat):
    """One frame. to_metres(ijk corner) -> position in metres. False if it is empty."""
    boxes = [g.evalActiveVoxelBoundingBox() for g in (density, heat) if g is not None and g.activeVoxelCount() > 0]
    if not boxes:
        lo, hi = (0, 0, 0), (0, 0, 0)
    else:
        lo = tuple(min(b[0][a] for b in boxes) for a in range(3))
        hi = tuple(max(b[1][a] for b in boxes) for a in range(3))
    size = tuple(hi[a] - lo[a] + 1 for a in range(3))
    vox = np.zeros((size[2], size[1], size[0], 2), dtype=np.uint8)
    if boxes and density is not None:
        vox[..., 0] = to_bytes(density, lo, size, top_density)
    if boxes and heat is not None:
        vox[..., 1] = to_bytes(heat, lo, size, top_heat)
    p, q = to_metres(lo), to_metres(tuple(h + 1 for h in hi))
    box_lo = [min(p[a], q[a]) for a in range(3)]
    box_hi = [max(p[a], q[a]) for a in range(3)]
    with open(path, "wb") as f:
        f.write(b"GRV1")
        f.write(struct.pack("<3i", *size))
        f.write(struct.pack("<6f", *box_lo, *box_hi))
        f.write(vox.tobytes())
    return bool(boxes)


def domain_of(obj):
    for m in obj.modifiers:
        if m.type == 'FLUID' and m.fluid_type == 'DOMAIN':
            return m.domain_settings
    return None


def cache_file(domain, frame):
    """The baked .vdb of a frame (Blender names it fluid_data_0001.vdb)."""
    root = bpy.path.abspath(domain.cache_directory)
    # The high-resolution noise files are used when they are there.
    for name in ("noise/fluid_noise_%04d.vdb", "data/fluid_data_%04d.vdb"):
        p = os.path.join(root, name % frame)
        if os.path.exists(p):
            return p
    return None


def scale_metres(context):
    return context.scene.unit_settings.scale_length or 1.0


def export(context, obj, folder, first, last, top_density, top_heat, report=print):
    os.makedirs(folder, exist_ok=True)
    name = "".join(c if c.isalnum() or c in "-_" else "_" for c in obj.name)
    dom = domain_of(obj)
    if dom is None and obj.type != 'VOLUME':
        report("Select a fluid Domain or a Volume object")
        return 0
    if dom is not None and getattr(dom, "cache_data_format", "OPENVDB") != 'OPENVDB':
        report("The simulation must be baked with the OpenVDB cache format (Domain > Cache > Format)")
        return 0
    n = 0
    for frame in range(first, last + 1):
        if dom is not None:
            path = cache_file(dom, frame)
        else:
            context.scene.frame_set(frame)
            obj.data.grids.load()
            path = bpy.path.abspath(obj.data.grids.frame_filepath or obj.data.filepath)
        if not path or not os.path.exists(path):
            report("Frame %d: no .vdb file (is the simulation baked?)" % frame)
            continue
        density, heat = read_grids(path)
        if density is None and heat is None:
            report("Frame %d: no density or flame grid in %s" % (frame, path))
            continue
        if dom is not None:
            k = scale_metres(context)
            dim = [d * k for d in obj.dimensions]
            # "Resolution Divisions" along the longest side (domain_resolution
            # is 0 until Blender has shown the simulation).
            res = max(1, dom.resolution_max)
            if os.path.basename(path).startswith("fluid_noise"):
                res *= dom.noise_scale
            h = max(dim) / res
            to_m = lambda c: (c[0] * h - dim[0] / 2, c[1] * h - dim[1] / 2, c[2] * h)
        else:
            t = (density if density is not None else heat).transform
            k = scale_metres(context)
            s = obj.scale
            # Voxel centres are at whole numbers: a voxel's corner is half a voxel lower.
            to_m = lambda c: tuple(v * s[a] * k for a, v in enumerate(t.indexToWorld(tuple(x - 0.5 for x in c))))
        write_grv(os.path.join(folder, "%s_%04d.grv" % (name, frame)), density, heat, to_m, top_density, top_heat)
        n += 1
    report("%d frame(s) written to %s" % (n, folder))
    return n


class GRSmokeSettings(bpy.types.PropertyGroup):
    folder: StringProperty(name="Folder", subtype='DIR_PATH', default="//gpurender_smoke")
    first: IntProperty(name="First frame", default=1)
    last: IntProperty(name="Last frame", default=100)
    top_density: FloatProperty(name="Full density", default=1.0, min=0.001,
                               description="Smoke density that counts as solid (255 in the file)")
    top_heat: FloatProperty(name="Full flame", default=1.0, min=0.001,
                            description="Flame value that counts as hottest")


class GR_OT_export_smoke(bpy.types.Operator):
    bl_idname = "gpurender.export_smoke"
    bl_label = "Export smoke"

    def execute(self, context):
        s = context.scene.gr_smoke
        obj = context.object
        if obj is None:
            self.report({'ERROR'}, "Select the Domain or a Volume object")
            return {'CANCELLED'}
        n = export(context, obj, bpy.path.abspath(s.folder), s.first, s.last, s.top_density, s.top_heat,
                   lambda m: self.report({'INFO'}, m))
        return {'FINISHED'} if n else {'CANCELLED'}


class GR_PT_smoke(bpy.types.Panel):
    bl_label = "GPU Render smoke"
    bl_space_type = 'VIEW_3D'
    bl_region_type = 'UI'
    bl_category = "GPU Render"

    def draw(self, context):
        s = context.scene.gr_smoke
        for p in ("folder", "first", "last", "top_density", "top_heat"):
            self.layout.prop(s, p)
        self.layout.operator("gpurender.export_smoke")


def register():
    for c in (GRSmokeSettings, GR_OT_export_smoke, GR_PT_smoke):
        bpy.utils.register_class(c)
    bpy.types.Scene.gr_smoke = PointerProperty(type=GRSmokeSettings)


if __name__ == "__main__":
    args = sys.argv[sys.argv.index("--") + 1:] if "--" in sys.argv else []
    if len(args) >= 4:
        export(bpy.context, bpy.data.objects[args[0]], args[1], int(args[2]), int(args[3]), 1.0, 1.0)
    else:
        register()
