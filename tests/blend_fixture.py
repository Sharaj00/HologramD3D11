"""Create two saved revisions for probe.py --blend in factory-startup Blender."""
from pathlib import Path
import sys

import bpy

root = Path(sys.argv[-1])
print("Fixture Blender", bpy.app.version_string, bpy.app.build_hash)
obj = bpy.context.active_object
obj.keyframe_insert(data_path="rotation_euler", frame=1)
obj.rotation_euler.z = 1.0
obj.keyframe_insert(data_path="rotation_euler", frame=24)
bpy.context.scene.frame_set(1)
bpy.context.scene.frame_end = 24
tree = obj.active_material.node_tree
tex = tree.nodes.new("ShaderNodeTexImage")
tree.links.new(tex.outputs["Color"], tree.nodes.get("Principled BSDF").inputs["Base Color"])
for name, color in [("red", (1, 0, 0, 1)), ("green", (0, 1, 0, 1))]:
    image = bpy.data.images.new(name, 8, 8)
    image.pixels[:] = color * 64
    image.pack()
    tex.image = image
    bpy.ops.wm.save_as_mainfile(filepath=str(root / (name + ".blend")), copy=True)
