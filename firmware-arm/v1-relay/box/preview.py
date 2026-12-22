# The box's picture (box/preview.sh): the three STLs in Blender, the lid
# lifted over the base, rendered with EEVEE on the GPU.
#   blender -b --python preview.py -- out/ out/relay-preview.png
import math
import sys

import bpy

out_dir, png = sys.argv[sys.argv.index("--") + 1:][:2]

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
    bpy.ops.wm.stl_import(filepath=f"{out_dir}/relay-{name}.stl")
    o = bpy.context.selected_objects[0]
    o.data.materials.append(mat)
    o.location = loc
    o.rotation_euler = rot
    bpy.ops.object.shade_auto_smooth()
    return o


violet = material("violet", (0.30, 0.10, 0.85), 0.45)
dark = material("dark", (0.10, 0.07, 0.18), 0.55)
white = material("white", (0.92, 0.92, 0.92), 0.4)

H = 14.1 + 9          # the lid lifted 9 mm over the base
stl("base", dark, (0, 0, 0), (0, 0, 0))
stl("lid", violet, (0, 33.55, H), (math.pi, 0, 0))
stl("logo", white, (0, 33.55, H), (math.pi, 0, 0))

bpy.ops.mesh.primitive_plane_add(size=400, location=(14, 17, -0.01))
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

bpy.ops.object.camera_add(location=(-42, -52, 52))
cam = bpy.context.object
scene.camera = cam
target = bpy.data.objects.new("target", None)
target.location = (14, 17, 11)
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
