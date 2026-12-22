# The box's picture (box/preview.sh): the three STLs in Blender, the lid
# lifted over the base, rendered with EEVEE on the GPU.
#   blender -b --python preview.py -- out/ out/relay-preview.png [relay-xiao]
# The third argument is the STLs' prefix (render.sh: relay, relay-xiao,
# relay-xiao-slot); another box than the SuperMini's is framed by its size.
import math
import sys

import bpy

args = sys.argv[sys.argv.index("--") + 1:]
out_dir, png = args[:2]
prefix = args[2] if len(args) > 2 else "relay"

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene


def material(name, rgb, rough):
    m = bpy.data.materials.new(name)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*rgb, 1)
    b.inputs["Roughness"].default_value = rough
    return m


def stl(name, mat, loc, rot):
    bpy.ops.wm.stl_import(filepath=f"{out_dir}/{prefix}-{name}.stl")
    o = bpy.context.selected_objects[0]
    o.data.materials.append(mat)
    o.location = loc
    o.rotation_euler = rot
    bpy.ops.object.shade_auto_smooth()
    return o


violet = material("violet", (0.30, 0.10, 0.85), 0.45)
dark = material("dark", (0.10, 0.07, 0.18), 0.55)
white = material("white", (0.92, 0.92, 0.92), 0.4)

base = stl("base", dark, (0, 0, 0), (0, 0, 0))
if prefix == "relay":
    H = 14.1 + 9          # the lid lifted 9 mm over the base
    lid_y, k, mid = 33.55, 1.0, (14, 17, 11)
else:
    # The same picture for a box of another size: the lid as far up and
    # back, the camera and the lights as far away, for its length.
    bx, by, bz = base.dimensions
    H = bz + 1.6 + 2 + 9
    lid_y = by * 33.55 / 21.8
    k = max(1.0, bx / 27.5 * 0.8)
    mid = (bx / 2, lid_y / 2, 11)
stl("lid", violet, (0, lid_y, H), (math.pi, 0, 0))
stl("logo", white, (0, lid_y, H), (math.pi, 0, 0))

bpy.ops.mesh.primitive_plane_add(size=400, location=(mid[0], mid[1], -0.01))
bpy.context.object.data.materials.append(material("table", (0.85, 0.83, 0.80), 0.8))

bpy.ops.object.light_add(type="AREA", location=(-30, -40, 70))
key = bpy.context.object
key.data.energy = 90000
key.data.size = 60
key.rotation_euler = (math.radians(35), 0, math.radians(-35))
bpy.ops.object.light_add(type="AREA", location=(70, 40, 40))
bpy.context.object.data.energy = 25000
bpy.context.object.data.size = 40
bpy.context.object.rotation_euler = (math.radians(55), 0, math.radians(120))

bpy.ops.object.camera_add(location=(mid[0] - 56 * k, mid[1] - 69 * k, 11 + 41 * k))
cam = bpy.context.object
scene.camera = cam
target = bpy.data.objects.new("target", None)
target.location = mid
scene.collection.objects.link(target)
c = cam.constraints.new("TRACK_TO")
c.target = target
c.track_axis = "TRACK_NEGATIVE_Z"
c.up_axis = "UP_Y"
cam.data.lens = 60

world = bpy.data.worlds.new("w")
world.use_nodes = True
world.node_tree.nodes["Background"].inputs["Color"].default_value = (0.95, 0.94, 0.92, 1)
world.node_tree.nodes["Background"].inputs["Strength"].default_value = 0.6
scene.world = world

scene.render.engine = "BLENDER_EEVEE"
scene.render.resolution_x, scene.render.resolution_y = 1600, 1200
scene.render.filepath = png
bpy.ops.render.render(write_still=True)
print("rendered", png)
